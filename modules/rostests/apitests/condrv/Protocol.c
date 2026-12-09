/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The console driver protocol: the test plays the server and its clients
 */

#include "precomp.h"

#define COOKIE_PROCESS ((ULONG_PTR)0x1111)
#define COOKIE_INPUT   ((ULONG_PTR)0x2222)
#define COOKIE_OUTPUT  ((ULONG_PTR)0x3333)
#define COOKIE_OBJECT  ((ULONG_PTR)0x4444)

static
VOID
TestDevice(VOID)
{
    FILE_FS_DEVICE_INFORMATION Device;
    IO_STATUS_BLOCK IoStatus;
    CD_NITRO_OBJECT_INFO Info;
    ULONG_PTR Pid = 0, Information = 0;
    TEST_SERVER Server;
    HANDLE Handle;
    NTSTATUS Status;

    Status = CdtStartServer(&Server);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        skip("no console driver\n");
        CdtStopServer(&Server);
        return;
    }

    /* A console handle is a character device: GetFileType says FILE_TYPE_CHAR */
    Status = NtQueryVolumeInformationFile(Server.Reference, &IoStatus, &Device, sizeof(Device),
                                          FileFsDeviceInformation);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(Device.DeviceType, FILE_DEVICE_CONSOLE);

    Status = CdtIoctl(Server.Reference, IOCTL_CONDRV_NITRO_QUERY_OBJECT, NULL, 0, &Info, sizeof(Info), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Info.Kind, CD_NITRO_KIND_REFERENCE);
    ok_long(Info.Flags, 0);
    ok(Info.ServerProcessId == GetCurrentProcessId(), "server pid %I64u\n", Info.ServerProcessId);

    Status = CdtIoctl(Server.Server, IOCTL_CONDRV_NITRO_QUERY_OBJECT, NULL, 0, &Info, sizeof(Info), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Info.Kind, CD_NITRO_KIND_SERVER);

    Status = CdtIoctl(Server.Reference, IOCTL_CONDRV_GET_SERVER_PID, NULL, 0, &Pid, sizeof(Pid), &Information);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Pid == GetCurrentProcessId(), "pid %Iu\n", Pid);
    ok(Information == sizeof(Pid), "information %Iu\n", Information);

    /* Names the driver does not have (Windows: STATUS_NOT_FOUND) */
    Status = CdtOpen(L"\\Device\\ConDrv\\NoSuchObject", NULL, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtOpen(L"\\Device\\ConDrv", NULL, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_NOT_FOUND);

    /* The UIAccess request is accepted */
    Status = CdtIoctl(Server.Server, IOCTL_CONDRV_ALLOW_VIA_UIACCESS, NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_SUCCESS);

    CdtStopServer(&Server);
}

static
VOID
TestSession(VOID)
{
    TEST_SERVER Server;
    TEST_MESSAGE Message;
    TEST_ASYNC Async;
    HANDLE Connection = NULL, Input = NULL, Output = NULL, CurrentOut;
    ULONG_PTR Information;
    CHAR Text[16];
    NTSTATUS Status;

    Status = CdtStartServer(&Server);
    if (!NT_SUCCESS(Status))
    {
        skip("no console driver (0x%lx)\n", Status);
        return;
    }

    /* CONNECT carries the client's process and thread and the "server" attribute */
    {
        static const char ServerMsg[] = "hello-server";
        CD_CONNECTION_INFORMATION Info = { COOKIE_PROCESS, COOKIE_INPUT, COOKIE_OUTPUT };

        memset(&Async, 0, sizeof(Async));
        Async.Routine = CdtConnectRoutine;
        Async.Root = Server.Reference;
        Async.Buffer = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &Async.Length);
        CdtStartAsync(&Async);

        Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, &Information);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Message.Descriptor.Function, CONSOLE_IO_CONNECT);
        ok(Message.Descriptor.Process == GetCurrentProcessId(), "process %Iu\n", Message.Descriptor.Process);
        ok(Message.Descriptor.Object == GetThreadId(Async.Thread), "thread %Iu\n", Message.Descriptor.Object);
        ok_long(Message.Descriptor.InputSize, sizeof(ServerMsg));
        ok_long(Message.Descriptor.OutputSize, sizeof(CD_CONNECTION_INFORMATION));
        ok_long(Message.Descriptor.Reserved, 0);
        ok(Information == sizeof(CD_IO_DESCRIPTOR) + sizeof(ServerMsg), "information %Iu\n", Information);
        ok(!memcmp(Message.Data, ServerMsg, sizeof(ServerMsg)), "data differs\n");

        /* The rest of the input can be read again at any offset */
        memset(Text, 0, sizeof(Text));
        Status = CdtTransfer(Server.Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Text, 6, 6);
        ok_hex(Status, STATUS_SUCCESS);
        ok(!memcmp(Text, "server", 6), "read input '%s'\n", Text);

        Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, sizeof(Info),
                             &Info, sizeof(Info), 0);
        ok_hex(Status, STATUS_SUCCESS);
        Status = CdtWaitAsync(&Async, CDT_TIMEOUT);
        ok_hex(Status, STATUS_SUCCESS);
        Connection = Async.Handle;
        HeapFree(GetProcessHeap(), 0, Async.Buffer);
    }
    if (!Connection)
    {
        CdtStopServer(&Server);
        return;
    }

    /* Input and Output need no message */
    Status = CdtOpen(L"\\Input", Connection, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Input);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtOpen(L"\\Output", Connection, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
    ok_hex(Status, STATUS_SUCCESS);

    /* WriteFile -> RAW_WRITE stamped with the process and output cookies */
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = Output;
    Async.Buffer = "abc";
    Async.Length = 3;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_RAW_WRITE);
    ok(Message.Descriptor.Process == COOKIE_PROCESS, "process %Ix\n", Message.Descriptor.Process);
    ok(Message.Descriptor.Object == COOKIE_OUTPUT, "object %Ix\n", Message.Descriptor.Object);
    ok_long(Message.Descriptor.InputSize, 3);
    ok(!memcmp(Message.Data, "abc", 3), "data differs\n");
    /* A reply that claims more than was written is cut to the request */
    Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 1000, NULL, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
    ok(Async.Information == 3, "written %Iu\n", Async.Information);

    /* ReadFile -> RAW_READ; the server fills the output with WRITE_OUTPUT */
    memset(Text, 0, sizeof(Text));
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtReadRoutine;
    Async.Handle = Input;
    Async.Buffer = Text;
    Async.Length = 10;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_RAW_READ);
    ok(Message.Descriptor.Object == COOKIE_INPUT, "object %Ix\n", Message.Descriptor.Object);
    ok_long(Message.Descriptor.OutputSize, 10);
    Status = CdtTransfer(Server.Server, IOCTL_CONDRV_WRITE_OUTPUT, &Message.Descriptor.Identifier, "xyz", 3, 0);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 3, NULL, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
    ok(Async.Information == 3, "read %Iu\n", Async.Information);
    ok(!strcmp(Text, "xyz"), "read '%s'\n", Text);

    /* A user-defined call through the connection naming the output handle */
    {
        struct { CD_USER_DEFINED_IO Io; CD_IO_BUFFER More[2]; } Call;
        ULONG Header[2] = { 0x01000007, 4 };
        UCHAR Body[4] = { 1, 2, 3, 4 }, Reply[8] = { 0 };
        IO_STATUS_BLOCK IoStatus;
        HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);

        Call.Io.Client = Output;
        Call.Io.InputCount = 2;
        Call.Io.OutputCount = 1;
        Call.Io.Buffers[0].Buffer = Header;
        Call.Io.Buffers[0].Size = sizeof(Header);
        Call.More[0].Buffer = Body;
        Call.More[0].Size = sizeof(Body);
        Call.More[1].Buffer = Reply;
        Call.More[1].Size = sizeof(Reply);

        IoStatus.Status = STATUS_PENDING;
        Status = NtDeviceIoControlFile(Connection, Event, NULL, NULL, &IoStatus, IOCTL_CONDRV_ISSUE_USER_IO,
                                       &Call, sizeof(Call), NULL, 0);
        ok(Status == STATUS_PENDING || Status == STATUS_SUCCESS, "issue 0x%lx\n", Status);

        Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Message.Descriptor.Function, CONSOLE_IO_USER_DEFINED);
        ok(Message.Descriptor.Process == COOKIE_PROCESS, "process %Ix\n", Message.Descriptor.Process);
        ok(Message.Descriptor.Object == COOKIE_OUTPUT, "object %Ix\n", Message.Descriptor.Object);
        ok_long(Message.Descriptor.InputSize, sizeof(Header) + sizeof(Body));
        ok_long(Message.Descriptor.OutputSize, sizeof(Reply));
        ok(!memcmp(Message.Data, Header, sizeof(Header)) && !memcmp(Message.Data + 8, Body, 4), "data differs\n");

        /* The reply goes in two parts: WRITE_OUTPUT at an offset, then the completion's own write */
        Status = CdtTransfer(Server.Server, IOCTL_CONDRV_WRITE_OUTPUT, &Message.Descriptor.Identifier, "WXYZ", 4, 4);
        ok_hex(Status, STATUS_SUCCESS);
        Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, 0x12345, 8, "abcd", 4, 0);
        ok_hex(Status, STATUS_SUCCESS);
        WaitForSingleObject(Event, CDT_TIMEOUT);
        ok_hex(IoStatus.Status, 0x12345);
        ok(IoStatus.Information == 8, "information %Iu\n", IoStatus.Information);
        ok(!memcmp(Reply, "abcdWXYZ", 8), "reply %.8s\n", Reply);
        CloseHandle(Event);
    }

    /* CONOUT$: CREATE_OBJECT, then the object's own cookie, then CLOSE_OBJECT */
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtCurrentOutRoutine;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_CREATE_OBJECT);
    ok(Message.Descriptor.Process == COOKIE_PROCESS, "process %Ix\n", Message.Descriptor.Process);
    ok_long(Message.Descriptor.InputSize, sizeof(CD_CREATE_OBJECT_INFORMATION));
    ok_long(((PCD_CREATE_OBJECT_INFORMATION)Message.Data)->ObjectType, CD_IO_OBJECT_TYPE_CURRENT_OUTPUT);
    ok(((PCD_CREATE_OBJECT_INFORMATION)Message.Data)->DesiredAccess & GENERIC_WRITE, "access 0x%lx\n",
       ((PCD_CREATE_OBJECT_INFORMATION)Message.Data)->DesiredAccess);
    Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, COOKIE_OBJECT, NULL, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
    CurrentOut = Async.Handle;

    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = CurrentOut;
    Async.Buffer = "q";
    Async.Length = 1;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Message.Descriptor.Object == COOKIE_OBJECT, "object %Ix\n", Message.Descriptor.Object);
    /* The next READ_IO carries this reply */
    {
        CD_IO_COMPLETE Reply;
        memset(&Reply, 0, sizeof(Reply));
        Reply.Identifier = Message.Descriptor.Identifier;
        Reply.IoStatus.Information = 1;
        ok_hex(CdtWaitAsync(&Async, 0), STATUS_TIMEOUT);
        Status = CdtReadIo(Server.Server, &Reply, &Message, sizeof(Message), 300, NULL);
        ok_hex(Status, STATUS_CANCELLED);
        ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
        ok(Async.Information == 1, "written %Iu\n", Async.Information);

        NtClose(CurrentOut);
        Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Message.Descriptor.Function, CONSOLE_IO_CLOSE_OBJECT);
        ok(Message.Descriptor.Object == COOKIE_OBJECT, "object %Ix\n", Message.Descriptor.Object);
        /* The server answers close messages too; nobody waits for that answer */
        Reply.Identifier = Message.Descriptor.Identifier;
        Reply.IoStatus.Information = 0;
        Status = CdtReadIo(Server.Server, &Reply, &Message, sizeof(Message), 300, NULL);
        ok_hex(Status, STATUS_CANCELLED);
    }

    /* The connection going away is a DISCONNECT; the last client going away ends READ_IO */
    NtClose(Input);
    NtClose(Output);
    NtClose(Connection);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_DISCONNECT);
    ok(Message.Descriptor.Process == COOKIE_PROCESS, "process %Ix\n", Message.Descriptor.Process);

    /* The reference is still a client: nothing to read yet */
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), 300, NULL);
    ok_hex(Status, STATUS_CANCELLED);

    NtClose(Server.Reference);
    Server.Reference = NULL;
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_PIPE_DISCONNECTED);

    CdtStopServer(&Server);
}

/* A child-to-be gets its own reference from a connection, then connects through it */
static
VOID
TestReferenceFromConnection(VOID)
{
    TEST_SERVER Server;
    HANDLE Connection, Reference, Second;
    NTSTATUS Status;

    if (!NT_SUCCESS(CdtStartServer(&Server)))
    {
        skip("no console driver\n");
        return;
    }

    Status = CdtConnect(&Server, Server.Reference, COOKIE_PROCESS, COOKIE_INPUT, COOKIE_OUTPUT, &Connection);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtOpen(L"\\Reference", Connection, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT,
                     NULL, 0, &Reference);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtConnect(&Server, Reference, 0x5555, 0x6666, 0x7777, &Second);
    ok_hex(Status, STATUS_SUCCESS);

    NtClose(Second);
    NtClose(Reference);
    NtClose(Connection);
    CdtStopServer(&Server);
}

START_TEST(Protocol)
{
    TestDevice();
    TestSession();
    TestReferenceFromConnection();
}
