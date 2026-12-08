/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The console driver rejects malformed requests cleanly
 */

#include "precomp.h"

/* Requests of the wrong side, on the wrong kind of file */
static
VOID
TestWrongObjects(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection)
{
    TEST_MESSAGE Message;
    CD_IO_COMPLETE Complete;
    CD_USER_DEFINED_IO Io;
    HANDLE Handle, Event;
    NTSTATUS Status;
    ULONG Ea;
    PVOID EaBuffer;

    memset(&Complete, 0, sizeof(Complete));
    memset(&Io, 0, sizeof(Io));

    /* Server requests on client files */
    Status = CdtIoctl(Connection, IOCTL_CONDRV_READ_IO, NULL, 0, &Message, sizeof(Message), NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Server->Reference, IOCTL_CONDRV_COMPLETE_IO, &Complete, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_READ_INPUT, &Complete, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_SET_SERVER_INFORMATION, &Complete, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);

    /* Client requests on the server and on a reference */
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_ISSUE_USER_IO, &Io, sizeof(Io), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Server->Reference, IOCTL_CONDRV_ISSUE_USER_IO, &Io, sizeof(Io), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_NITRO_GET_INPUT_EVENT, NULL, 0, &Handle, sizeof(Handle), NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);

    /* Unknown and unsupported control codes */
    Status = CdtIoctl(Server->Server, CTL_CODE(FILE_DEVICE_CONSOLE, 0x7ff, METHOD_NEITHER, FILE_ANY_ACCESS),
                      NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_LAUNCH_SERVER, NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_NOT_SUPPORTED);

    /* Relative opens through the wrong kind of file */
    Status = CdtOpen(L"\\Connect", Server->Server, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtOpen(L"\\Server", Server->Server, GENERIC_ALL, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtOpen(L"\\Input", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtOpen(L"\\Device\\ConDrv\\Reference", NULL, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtOpen(L"", Server->Server, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtOpen(L"\\NoSuchObject", Server->Server, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtOpen(L"\\Device\\ConDrv\\Connect", NULL, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* A connect needs the "server" attribute; attaching by process id is not provided */
    Status = CdtOpen(L"\\Connect", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    EaBuffer = CdtMakeEa("other", "x", 1, &Ea);
    Status = CdtOpen(L"\\Connect", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, EaBuffer, Ea, &Handle);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    HeapFree(GetProcessHeap(), 0, EaBuffer);
    {
        CD_ATTACH_INFORMATION Attach = { ULongToHandle(GetCurrentProcessId()) };
        EaBuffer = CdtMakeEa(CD_ATTACH_EA_NAME, &Attach, sizeof(Attach), &Ea);
        Status = CdtOpen(L"\\Connect", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, EaBuffer, Ea, &Handle);
        ok_hex(Status, STATUS_NOT_SUPPORTED);
        HeapFree(GetProcessHeap(), 0, EaBuffer);
    }
    {
        static UCHAR Big[CD_MAX_SERVER_MSG_TEST];
        EaBuffer = CdtMakeEa(CD_SERVER_EA_NAME, Big, sizeof(Big), &Ea);
        Status = CdtOpen(L"\\Connect", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, EaBuffer, Ea, &Handle);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        HeapFree(GetProcessHeap(), 0, EaBuffer);
    }

    /* The input event must be an event */
    Event = CreateMutexW(NULL, FALSE, NULL);
    {
        CD_IO_SERVER_INFORMATION Info = { Event };
        Status = CdtIoctl(Server->Server, IOCTL_CONDRV_SET_SERVER_INFORMATION, &Info, sizeof(Info), NULL, 0, NULL);
        ok_hex(Status, STATUS_OBJECT_TYPE_MISMATCH);
        Status = CdtIoctl(Server->Server, IOCTL_CONDRV_SET_SERVER_INFORMATION, &Info, sizeof(Info) - 1, NULL, 0, NULL);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        Status = CdtIoctl(Server->Server, IOCTL_CONDRV_SET_SERVER_INFORMATION, CDT_BAD_POINTER, sizeof(Info), NULL, 0, NULL);
        ok_hex(Status, STATUS_ACCESS_VIOLATION);
    }
    CloseHandle(Event);
}

/* Bad sizes, identifiers, offsets and pointers on the server side */
static
VOID
TestServerRequests(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Output)
{
    TEST_MESSAGE Message;
    TEST_ASYNC Async;
    CD_IO_COMPLETE Complete;
    LUID Unknown = { 0x12345678, 0x7abc };
    UCHAR Small[8], Data[16];
    NTSTATUS Status;

    /* READ_IO needs room for a descriptor */
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_READ_IO, NULL, 0, Small, sizeof(Small), NULL);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);

    /* Completions and transfers of messages that do not exist */
    memset(&Complete, 0, sizeof(Complete));
    Complete.Identifier = Unknown;
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_COMPLETE_IO, &Complete, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_COMPLETE_IO, &Complete, sizeof(Complete) - 1, NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_COMPLETE_IO, NULL, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_COMPLETE_IO, CDT_BAD_POINTER, sizeof(Complete), NULL, 0, NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Unknown, Data, 1, 0);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_WRITE_OUTPUT, &Unknown, Data, 1, 0);
    ok_hex(Status, STATUS_NOT_FOUND);

    /* A real message: a 4-byte write with no output */
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = Output;
    Async.Buffer = "data";
    Async.Length = 4;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_RAW_WRITE);

    /* Input ranges past the end, wrapping offsets, bad server buffers */
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Data, 5, 0);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Data, 1, 4);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Data, 2, 0xffffffff);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, (PVOID)1, 4, 0);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, NULL, 4, 0);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Data, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    /* This message has no output at all */
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_WRITE_OUTPUT, &Message.Descriptor.Identifier, Data, 1, 0);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, Data, 1, 0);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    /* The message survived all of that and still completes */
    ok_hex(CdtWaitAsync(&Async, 0), STATUS_TIMEOUT);
    Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
    ok(Async.Information == 4, "written %Iu\n", Async.Information);
    /* Completed once: gone */
    Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
    ok_hex(Status, STATUS_NOT_FOUND);
}

/* Bad user-defined calls from a client */
static
VOID
TestClientRequests(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection)
{
    struct { CD_USER_DEFINED_IO Io; CD_IO_BUFFER More[2]; } Call;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE ReadPipe, WritePipe;
    UCHAR Data[4];
    NTSTATUS Status;

    memset(&Call, 0, sizeof(Call));
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(ULONG), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* More buffers than the request holds, or than the driver takes */
    Call.Io.InputCount = 3;
    Call.Io.OutputCount = 1;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Call.Io.InputCount = 1000;
    Call.Io.OutputCount = 0;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Call.Io.InputCount = 0x80000000;
    Call.Io.OutputCount = 0x80000001;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* Buffers that are not there */
    Call.Io.InputCount = 1;
    Call.Io.OutputCount = 0;
    Call.Io.Buffers[0].Buffer = (PVOID)1;
    Call.Io.Buffers[0].Size = 16;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Call.Io.Buffers[0].Buffer = NULL;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Call.Io.Buffers[0].Buffer = Data;
    Call.Io.Buffers[0].Size = 0x7fffffff;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    /* A read-only page as an output buffer */
    Call.Io.InputCount = 0;
    Call.Io.OutputCount = 1;
    Call.Io.Buffers[0].Buffer = (PVOID)GetModuleHandleW(NULL);
    Call.Io.Buffers[0].Size = 4;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);

    /* Client must be a console handle of the same server */
    Call.Io.OutputCount = 0;
    Call.Io.Buffers[0].Buffer = Data;
    Call.Io.Buffers[0].Size = sizeof(Data);
    Call.Io.InputCount = 1;
    Call.Io.Client = Event;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_OBJECT_TYPE_MISMATCH);
    CreatePipe(&ReadPipe, &WritePipe, NULL, 0);
    Call.Io.Client = ReadPipe;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_HANDLE);
    Call.Io.Client = Server->Server;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_HANDLE);
    Call.Io.Client = (HANDLE)(ULONG_PTR)0x7ffc;
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_HANDLE);
    CloseHandle(ReadPipe);
    CloseHandle(WritePipe);

    /* No input event was refused; this server has one */
    {
        HANDLE Wait = NULL;
        Status = CdtIoctl(Connection, IOCTL_CONDRV_NITRO_GET_INPUT_EVENT, NULL, 0, &Wait, sizeof(Wait), NULL);
        ok_hex(Status, STATUS_SUCCESS);
        ok(Wait != NULL && Wait != Server->InputEvent, "handle %p\n", Wait);
        if (Wait)
        {
            /* Only good for waiting */
            ok(!SetEvent(Wait), "SetEvent worked\n");
            ok_long(GetLastError(), ERROR_ACCESS_DENIED);
            SetEvent(Server->InputEvent);
            ok_long(WaitForSingleObject(Wait, 0), WAIT_OBJECT_0);
            ResetEvent(Server->InputEvent);
            CloseHandle(Wait);
        }
        Status = CdtIoctl(Connection, IOCTL_CONDRV_NITRO_GET_INPUT_EVENT, NULL, 0, &Wait, 1, NULL);
        ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    }

    CloseHandle(Event);
}

/*
 * Names below \Device\ConDrv opened for FILE_READ_ATTRIBUTES, with the
 * statuses measured on Windows 10 19041 from a process with and without a
 * console.
 */
static
VOID
TestNames(
    _In_ PTEST_SERVER Server,
    _In_ BOOLEAN Attached)
{
    static const struct
    {
        PCWSTR Name;
        NTSTATUS Attached;
        NTSTATUS NotAttached;
    } Rows[] =
    {
        { L"\\Device\\ConDrv\\Console", STATUS_INVALID_PARAMETER, STATUS_INVALID_HANDLE },
        { L"\\Device\\ConDrv\\Server", STATUS_SUCCESS, STATUS_SUCCESS },
        { L"\\Device\\ConDrv\\Input", STATUS_SUCCESS, STATUS_INVALID_HANDLE },
        { L"\\Device\\ConDrv\\Output", STATUS_SUCCESS, STATUS_INVALID_HANDLE },
        { L"\\Device\\ConDrv\\NoSuchName", STATUS_NOT_FOUND, STATUS_NOT_FOUND },
        { L"\\Device\\ConDrv\\CurrentIn", STATUS_SUCCESS, STATUS_INVALID_HANDLE },
        { L"\\Device\\ConDrv\\CurrentOut", STATUS_SUCCESS, STATUS_INVALID_HANDLE },
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        TEST_MESSAGE Message;
        TEST_ASYNC Async;
        NTSTATUS Status;

        /* An attached CONIN$ / CONOUT$ asks the server, which this test plays */
        if (Attached && wcsstr(Rows[i].Name, L"Current"))
        {
            memset(&Async, 0, sizeof(Async));
            Async.Routine = wcsstr(Rows[i].Name, L"CurrentOut") ? CdtCurrentOutRoutine : CdtCurrentInRoutine;
            CdtStartAsync(&Async);
            Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
            ok(NT_SUCCESS(Status) && Message.Descriptor.Function == CONSOLE_IO_CREATE_OBJECT,
               "%S: 0x%lx function %lu\n", Rows[i].Name, Status, Message.Descriptor.Function);
            if (NT_SUCCESS(Status))
                CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 0x99, NULL, 0, 0);
            Status = CdtWaitAsync(&Async, CDT_TIMEOUT);
            ok(Status == Rows[i].Attached, "%S: 0x%lx\n", Rows[i].Name, Status);
            if (Async.Handle)
            {
                NtClose(Async.Handle);
                /* Its CLOSE_OBJECT; nobody waits for the answer */
                CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
            }
            continue;
        }

        {
            HANDLE Handle;
            Status = CdtOpen(Rows[i].Name, NULL, FILE_READ_ATTRIBUTES, 0, NULL, 0, &Handle);
            ok(Status == (Attached ? Rows[i].Attached : Rows[i].NotAttached), "%S %s: 0x%lx\n",
               Rows[i].Name, Attached ? "attached" : "not attached", Status);
            if (NT_SUCCESS(Status))
                NtClose(Handle);
        }
    }
}

/* A process with no connection: CONIN$ fails, and so does I/O through an unconnected handle */
static
VOID
TestNotAttached(
    _In_ PTEST_SERVER Server)
{
    HANDLE Handle, Output;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    TestNames(Server, FALSE);

    Status = CdtOpen(L"\\Device\\ConDrv\\CurrentIn", NULL, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Handle);
    ok_hex(Status, STATUS_INVALID_HANDLE);

    Status = CdtOpen(L"\\Output", Server->Server, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtWriteFile(Output, NULL, NULL, NULL, &IoStatus, "x", 1, NULL, NULL);
        ok_hex(Status, STATUS_INVALID_HANDLE);
        NtClose(Output);
    }
}

/* A client request cancelled while the server holds it */
static
VOID
TestCancel(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection)
{
    TEST_MESSAGE Message;
    IO_STATUS_BLOCK IoStatus, Cancel;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE Input;
    CHAR Buffer[8];
    LARGE_INTEGER Offset = { { 0, 0 } };
    NTSTATUS Status;

    /* An asynchronous handle so this thread can cancel its own request */
    Status = CdtOpen(L"\\Input", Connection, GENERIC_READ, 0, NULL, 0, &Input);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    IoStatus.Status = STATUS_PENDING;
    Status = NtReadFile(Input, Event, NULL, NULL, &IoStatus, Buffer, sizeof(Buffer), &Offset, NULL);
    ok_hex(Status, STATUS_PENDING);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Message.Descriptor.Function, CONSOLE_IO_RAW_READ);

    NtCancelIoFile(Input, &Cancel);
    ok_long(WaitForSingleObject(Event, CDT_TIMEOUT), WAIT_OBJECT_0);
    ok_hex(IoStatus.Status, STATUS_CANCELLED);

    /* The server's late answer finds nothing */
    Status = CdtTransfer(Server->Server, IOCTL_CONDRV_WRITE_OUTPUT, &Message.Descriptor.Identifier, "ab", 2, 0);
    ok_hex(Status, STATUS_NOT_FOUND);
    Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 2, NULL, 0, 0);
    ok_hex(Status, STATUS_NOT_FOUND);

    /* A queued request cancelled before the server read it never reaches it */
    ResetEvent(Event);
    IoStatus.Status = STATUS_PENDING;
    Status = NtReadFile(Input, Event, NULL, NULL, &IoStatus, Buffer, sizeof(Buffer), &Offset, NULL);
    ok_hex(Status, STATUS_PENDING);
    NtCancelIoFile(Input, &Cancel);
    ok_long(WaitForSingleObject(Event, CDT_TIMEOUT), WAIT_OBJECT_0);
    ok_hex(IoStatus.Status, STATUS_CANCELLED);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), 300, NULL);
    ok_hex(Status, STATUS_CANCELLED);

    NtClose(Input);
    CloseHandle(Event);
}

/* The server goes away under its clients */
static
VOID
TestDeadServer(VOID)
{
    TEST_SERVER Server;
    TEST_MESSAGE Message;
    HANDLE Connection, Output, Input, Handle;
    IO_STATUS_BLOCK IoStatus, Pending;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    CD_NITRO_OBJECT_INFO Info;
    CHAR Buffer[8];
    LARGE_INTEGER Offset = { { 0, 0 } };
    NTSTATUS Status;

    if (!NT_SUCCESS(CdtStartServer(&Server)))
        return;
    Status = CdtConnect(&Server, Server.Reference, 1, 2, 3, &Connection);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtOpen(L"\\Output", Connection, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtOpen(L"\\Input", Connection, GENERIC_READ, 0, NULL, 0, &Input);
    ok_hex(Status, STATUS_SUCCESS);

    /* One request in flight, one queued */
    Pending.Status = STATUS_PENDING;
    Status = NtReadFile(Input, Event, NULL, NULL, &Pending, Buffer, sizeof(Buffer), &Offset, NULL);
    ok_hex(Status, STATUS_PENDING);
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);

    NtClose(Server.Server);
    Server.Server = NULL;

    ok_long(WaitForSingleObject(Event, CDT_TIMEOUT), WAIT_OBJECT_0);
    ok_hex(Pending.Status, STATUS_PIPE_DISCONNECTED);

    /* Windows 10 19041 (measured): after its host is gone a client's writes, reads and console calls fail
     * with STATUS_PIPE_DISCONNECTED (ERROR_PIPE_NOT_CONNECTED), a read at once; the client is not ended */
    Status = NtWriteFile(Output, NULL, NULL, NULL, &IoStatus, "x", 1, NULL, NULL);
    ok_hex(Status, STATUS_PIPE_DISCONNECTED);
    Status = NtReadFile(Input, NULL, NULL, NULL, &IoStatus, Buffer, sizeof(Buffer), &Offset, NULL);
    ok_hex(Status, STATUS_PIPE_DISCONNECTED);
    {
        struct { CD_USER_DEFINED_IO Io; CD_IO_BUFFER More[1]; } Call;
        ULONG Message[3] = { 0x01000001, 4, 0 };

        Call.Io.Client = Output;
        Call.Io.InputCount = 1;
        Call.Io.OutputCount = 1;
        Call.Io.Buffers[0].Buffer = Message;
        Call.Io.Buffers[0].Size = sizeof(Message);
        Call.More[0].Buffer = &Message[2];
        Call.More[0].Size = sizeof(ULONG);
        Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
        ok_hex(Status, STATUS_PIPE_DISCONNECTED);
    }
    Status = CdtOpen(L"\\Reference", Connection, GENERIC_READ, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_PIPE_DISCONNECTED);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_NITRO_QUERY_OBJECT, NULL, 0, &Info, sizeof(Info), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Info.Flags & CD_NITRO_FLAG_SERVER_DEAD, "flags 0x%lx\n", Info.Flags);

    NtClose(Input);
    NtClose(Output);
    NtClose(Connection);
    CloseHandle(Event);
    CdtStopServer(&Server);
}

START_TEST(MalformedInput)
{
    TEST_SERVER Server;
    HANDLE Connection, Output;
    NTSTATUS Status;

    Status = CdtStartServer(&Server);
    if (!NT_SUCCESS(Status))
    {
        skip("no console driver (0x%lx)\n", Status);
        return;
    }

    TestNotAttached(&Server);

    Status = CdtConnect(&Server, Server.Reference, 0x10, 0x20, 0x30, &Connection);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        CdtStopServer(&Server);
        return;
    }
    Status = CdtOpen(L"\\Output", Connection, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
    ok_hex(Status, STATUS_SUCCESS);

    TestNames(&Server, TRUE);
    TestWrongObjects(&Server, Connection);
    TestServerRequests(&Server, Output);
    TestClientRequests(&Server, Connection);
    TestCancel(&Server, Connection);

    NtClose(Output);
    NtClose(Connection);
    CdtStopServer(&Server);

    TestDeadServer();
}
