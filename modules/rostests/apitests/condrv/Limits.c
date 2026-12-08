/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a console server may answer, how much its clients may keep waiting,
 *              and requests of either side the other tests do not reach
 */

#include "precomp.h"
#include <stdio.h>
#include <sddl.h>

/* The largest buffer one request may carry */
#define LIMITS_BIG (64 * 1024 * 1024)
#define LIMITS_MAX_REQUESTS 16

static
NTSTATUS
LimitsOpen(
    _In_ PCWSTR Name,
    _In_opt_ HANDLE Root,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE Handle)
{
    /* Asynchronous: one thread keeps several requests waiting */
    return CdtOpen(Name, Root, Access, 0, NULL, 0, Handle);
}

/* A completion status the I/O manager keeps for itself is refused, and the request still completes */
static
VOID
TestCompletionStatus(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Output)
{
    static const NTSTATUS Refused[] = { STATUS_PENDING, (NTSTATUS)0xFFFFFFFF };
    TEST_MESSAGE Message, Next;
    TEST_ASYNC Async;
    CD_IO_COMPLETE Reply;
    NTSTATUS Status;
    ULONG i;

    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = Output;
    Async.Buffer = "abcd";
    Async.Length = 4;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (i = 0; i < ARRAYSIZE(Refused); i++)
    {
        Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, Refused[i], 4, NULL, 0, 0);
        ok(Status == STATUS_INVALID_PARAMETER, "completion status 0x%lx: 0x%lx\n", Refused[i], Status);
    }

    /* The same answer as the reply part of READ_IO: refused before the server waits */
    memset(&Reply, 0, sizeof(Reply));
    Reply.Identifier = Message.Descriptor.Identifier;
    Reply.IoStatus.Status = STATUS_PENDING;
    Reply.IoStatus.Information = 4;
    Status = CdtReadIo(Server->Server, &Reply, &Next, sizeof(Next), 300, NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    ok_hex(CdtWaitAsync(&Async, 0), STATUS_TIMEOUT);
    Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);
    ok(Async.Information == 4, "written %Iu\n", Async.Information);

    /* An error or a warning is the server's to give */
    Async.Buffer = "ef";
    Async.Length = 2;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_DEVICE_BUSY, 0, NULL, 0, 0);
        ok_hex(Status, STATUS_SUCCESS);
    }
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_DEVICE_BUSY);
}

/* An open completes as an open or fails: a connect or CONIN$ answered with another success code is refused */
static
VOID
TestCreateStatus(VOID)
{
    static const char ServerMsg[] = "server-message";
    static const NTSTATUS Refused[] = { STATUS_REPARSE, STATUS_OBJECT_NAME_EXISTS, STATUS_PENDING };
    CD_CONNECTION_INFORMATION Info = { 0x41, 0x42, 0x43 };
    TEST_SERVER Server;
    TEST_MESSAGE Message;
    TEST_ASYNC Async;
    NTSTATUS Status;
    ULONG i;

    if (!NT_SUCCESS(CdtStartServer(&Server)))
        return;

    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtConnectRoutine;
    Async.Root = Server.Reference;
    Async.Buffer = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &Async.Length);
    CdtStartAsync(&Async);

    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_long(Message.Descriptor.Function, CONSOLE_IO_CONNECT);
        for (i = 0; i < ARRAYSIZE(Refused); i++)
        {
            Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, Refused[i],
                                 sizeof(Info), &Info, sizeof(Info), 0);
            ok(Status == STATUS_INVALID_PARAMETER, "connect answered 0x%lx: 0x%lx\n", Refused[i], Status);
        }
        ok_hex(CdtWaitAsync(&Async, 0), STATUS_TIMEOUT);

        Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS,
                             sizeof(Info), &Info, sizeof(Info), 0);
        ok_hex(Status, STATUS_SUCCESS);
    }

    /* Closing the server ends a connect it never answered, whatever happened above */
    if (CdtWaitAsync(&Async, CDT_TIMEOUT) == STATUS_TIMEOUT)
    {
        NtClose(Server.Server);
        Server.Server = NULL;
        ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_PIPE_DISCONNECTED);
    }
    ok_hex(Async.Status, STATUS_SUCCESS);

    /* CONIN$ of that connection */
    if (NT_SUCCESS(Async.Status) && Async.Handle && Server.Server)
    {
        TEST_ASYNC Open;

        memset(&Open, 0, sizeof(Open));
        Open.Routine = CdtCurrentInRoutine;
        CdtStartAsync(&Open);
        Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_long(Message.Descriptor.Function, CONSOLE_IO_CREATE_OBJECT);
            Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_REPARSE, 0x77, NULL, 0, 0);
            ok_hex(Status, STATUS_INVALID_PARAMETER);
            Status = CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_ACCESS_DENIED, 0, NULL, 0, 0);
            ok_hex(Status, STATUS_SUCCESS);
        }
        ok_hex(CdtWaitAsync(&Open, CDT_TIMEOUT), STATUS_ACCESS_DENIED);
        ok(Open.Handle == NULL, "handle %p\n", Open.Handle);
    }

    if (Async.Handle)
        NtClose(Async.Handle);
    HeapFree(GetProcessHeap(), 0, Async.Buffer);
    CdtStopServer(&Server);
}

/* Requests that wait keep client buffers locked: their total is bounded, and comes back */
static
VOID
TestHeldBytes(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection)
{
    IO_STATUS_BLOCK IoStatus[LIMITS_MAX_REQUESTS], Cancel;
    HANDLE Events[LIMITS_MAX_REQUESTS];
    LARGE_INTEGER Offset = { { 0, 0 } };
    HANDLE Output = NULL;
    PVOID Big;
    NTSTATUS Status, Refusal = STATUS_SUCCESS;
    ULONG i, Held = 0, Count;

    Big = VirtualAlloc(NULL, LIMITS_BIG, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Big)
    {
        skip("no memory for %u bytes\n", LIMITS_BIG);
        return;
    }
    for (i = 0; i < LIMITS_MAX_REQUESTS; i++)
        Events[i] = CreateEventW(NULL, TRUE, FALSE, NULL);

    Status = LimitsOpen(L"\\Output", Connection, GENERIC_WRITE, &Output);
    ok_hex(Status, STATUS_SUCCESS);

    /* Writes of the largest size, none read by the server */
    for (i = 0; i < LIMITS_MAX_REQUESTS && Output; i++)
    {
        IoStatus[i].Status = STATUS_PENDING;
        Status = NtWriteFile(Output, Events[i], NULL, NULL, &IoStatus[i], Big, LIMITS_BIG, &Offset, NULL);
        if (Status != STATUS_PENDING)
        {
            Refusal = Status;
            break;
        }
        Held++;
    }
    trace("%lu writes of %u bytes waited\n", Held, LIMITS_BIG);
    ok(Held >= 1, "no write of the largest size waited\n");
    ok_hex(Refusal, STATUS_INSUFFICIENT_RESOURCES);

    /* Given up: all of it is released */
    NtCancelIoFile(Output, &Cancel);
    for (i = 0; i < Held; i++)
    {
        ok_long(WaitForSingleObject(Events[i], CDT_TIMEOUT), WAIT_OBJECT_0);
        ok_hex(IoStatus[i].Status, STATUS_CANCELLED);
    }

    /* The same with user-defined calls: one input buffer of the largest size each */
    Count = Held;
    Held = 0;
    Refusal = STATUS_SUCCESS;
    for (i = 0; i < LIMITS_MAX_REQUESTS; i++)
    {
        CD_USER_DEFINED_IO Call;

        Call.Client = NULL;
        Call.InputCount = 1;
        Call.OutputCount = 0;
        Call.Buffers[0].Buffer = Big;
        Call.Buffers[0].Size = LIMITS_BIG;
        ResetEvent(Events[i]);
        IoStatus[i].Status = STATUS_PENDING;
        Status = NtDeviceIoControlFile(Connection, Events[i], NULL, NULL, &IoStatus[i], IOCTL_CONDRV_ISSUE_USER_IO,
                                       &Call, sizeof(Call), NULL, 0);
        if (Status != STATUS_PENDING)
        {
            Refusal = Status;
            break;
        }
        Held++;
    }
    ok(Held == Count, "%lu calls waited, %lu writes\n", Held, Count);
    ok_hex(Refusal, STATUS_INSUFFICIENT_RESOURCES);
    NtCancelIoFile(Connection, &Cancel);
    for (i = 0; i < Held; i++)
    {
        ok_long(WaitForSingleObject(Events[i], CDT_TIMEOUT), WAIT_OBJECT_0);
        ok_hex(IoStatus[i].Status, STATUS_CANCELLED);
    }

    /* Nothing of the above reached the server */
    {
        TEST_MESSAGE Message;
        Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), 300, NULL);
        ok_hex(Status, STATUS_CANCELLED);
    }

    if (Output)
        NtClose(Output);
    for (i = 0; i < LIMITS_MAX_REQUESTS; i++)
        CloseHandle(Events[i]);
    VirtualFree(Big, 0, MEM_RELEASE);
}

/* Many READ_IO requests with large buffers wait; one gets the message, the others are given up */
static
VOID
TestManyReads(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Output)
{
    IO_STATUS_BLOCK IoStatus[8], Cancel;
    HANDLE Events[8];
    TEST_ASYNC Async;
    PUCHAR Big;
    NTSTATUS Status;
    ULONG i, Done = 0, Pending = 0;

    Big = VirtualAlloc(NULL, LIMITS_BIG, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Big)
    {
        skip("no memory for %u bytes\n", LIMITS_BIG);
        return;
    }

    for (i = 0; i < ARRAYSIZE(Events); i++)
    {
        Events[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
        IoStatus[i].Status = STATUS_PENDING;
        Status = NtDeviceIoControlFile(Server->Server, Events[i], NULL, NULL, &IoStatus[i], IOCTL_CONDRV_READ_IO,
                                       NULL, 0, Big, LIMITS_BIG);
        ok_hex(Status, STATUS_PENDING);
        if (Status == STATUS_PENDING)
            Pending++;
    }

    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = Output;
    Async.Buffer = "many";
    Async.Length = 4;
    CdtStartAsync(&Async);

    /* Exactly one of them is answered */
    ok_long(WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, CDT_TIMEOUT) < ARRAYSIZE(Events), TRUE);
    for (i = 0; i < ARRAYSIZE(Events); i++)
    {
        if (WaitForSingleObject(Events[i], 0) == WAIT_OBJECT_0)
        {
            PCD_IO_DESCRIPTOR Descriptor = (PCD_IO_DESCRIPTOR)Big;

            Done++;
            ok_hex(IoStatus[i].Status, STATUS_SUCCESS);
            ok(IoStatus[i].Information == sizeof(*Descriptor) + 4, "information %Iu\n", IoStatus[i].Information);
            ok_long(Descriptor->Function, CONSOLE_IO_RAW_WRITE);
            ok(!memcmp(Big + sizeof(*Descriptor), "many", 4), "input not delivered\n");
            Status = CdtComplete(Server->Server, &Descriptor->Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
            ok_hex(Status, STATUS_SUCCESS);
        }
    }
    ok_long(Done, 1);
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);

    NtCancelIoFile(Server->Server, &Cancel);
    for (i = 0; i < ARRAYSIZE(Events); i++)
    {
        ok_long(WaitForSingleObject(Events[i], CDT_TIMEOUT), WAIT_OBJECT_0);
        CloseHandle(Events[i]);
    }
    ok_long(Pending, ARRAYSIZE(Events));
    VirtualFree(Big, 0, MEM_RELEASE);
}

/* Control codes and sizes not reached by the other tests */
static
VOID
TestMoreRequests(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection)
{
    static const ULONG Unsupported[] =
    {
        IOCTL_CONDRV_DISCONNECT_PIPE, IOCTL_CONDRV_GET_DISPLAY_SIZE, IOCTL_CONDRV_UPDATE_DISPLAY,
        IOCTL_CONDRV_SET_CURSOR, IOCTL_CONDRV_LAUNCH_SERVER, IOCTL_CONDRV_GET_FONT_SIZE
    };
    static const ULONG Unknown[] =
    {
        CTL_CODE(FILE_DEVICE_CONSOLE, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS),
        CTL_CODE(FILE_DEVICE_CONSOLE, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS),
        CTL_CODE(FILE_DEVICE_CONSOLE, 1, METHOD_BUFFERED, FILE_ANY_ACCESS),
        CTL_CODE(FILE_DEVICE_NULL, 1, METHOD_OUT_DIRECT, FILE_ANY_ACCESS),
        CTL_CODE(FILE_DEVICE_CONSOLE, 5, METHOD_NEITHER, FILE_ANY_ACCESS),
    };
    CD_NITRO_OBJECT_INFO Info;
    TEST_MESSAGE Message;
    CD_IO_COMPLETE Reply;
    ULONG_PTR Pid = 0;
    UCHAR Small[2];
    HANDLE Event, Weak;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Unsupported); i++)
    {
        Status = CdtIoctl(Server->Server, Unsupported[i], NULL, 0, NULL, 0, NULL);
        ok(Status == STATUS_NOT_SUPPORTED, "0x%lx on the server: 0x%lx\n", Unsupported[i], Status);
        Status = CdtIoctl(Connection, Unsupported[i], NULL, 0, NULL, 0, NULL);
        ok(Status == STATUS_NOT_SUPPORTED, "0x%lx on a client: 0x%lx\n", Unsupported[i], Status);
    }
    for (i = 0; i < ARRAYSIZE(Unknown); i++)
    {
        Status = CdtIoctl(Server->Server, Unknown[i], Small, sizeof(Small), Small, sizeof(Small), NULL);
        ok(Status == STATUS_INVALID_DEVICE_REQUEST, "0x%lx on the server: 0x%lx\n", Unknown[i], Status);
        Status = CdtIoctl(Connection, Unknown[i], Small, sizeof(Small), Small, sizeof(Small), NULL);
        ok(Status == STATUS_INVALID_DEVICE_REQUEST, "0x%lx on a client: 0x%lx\n", Unknown[i], Status);
    }

    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_ALLOW_VIA_UIACCESS, NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_ALLOW_VIA_UIACCESS, NULL, 0, NULL, 0, NULL);
    ok_hex(Status, STATUS_INVALID_DEVICE_REQUEST);

    /* GET_SERVER_PID writes no more than the caller's buffer holds */
    Status = CdtIoctl(Connection, IOCTL_CONDRV_GET_SERVER_PID, NULL, 0, Small, sizeof(Small), NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_GET_SERVER_PID, NULL, 0, NULL, sizeof(Pid), NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = CdtIoctl(Connection, IOCTL_CONDRV_GET_SERVER_PID, NULL, 0, CDT_BAD_POINTER, sizeof(Pid), NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_GET_SERVER_PID, NULL, 0, &Pid, sizeof(Pid), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Pid == GetCurrentProcessId(), "pid %Iu\n", Pid);

    Status = CdtIoctl(Connection, IOCTL_CONDRV_NITRO_QUERY_OBJECT, NULL, 0, &Info, sizeof(Info) - 1, NULL);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);

    /* A reply shorter than CD_IO_COMPLETE */
    memset(&Reply, 0, sizeof(Reply));
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_READ_IO, &Reply, sizeof(Reply) - 1, &Message, sizeof(Message), NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* The input event needs the right to be set */
    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (DuplicateHandle(GetCurrentProcess(), Event, GetCurrentProcess(), &Weak, SYNCHRONIZE, FALSE, 0))
    {
        CD_IO_SERVER_INFORMATION ServerInfo = { Weak };
        Status = CdtIoctl(Server->Server, IOCTL_CONDRV_SET_SERVER_INFORMATION, &ServerInfo, sizeof(ServerInfo),
                          NULL, 0, NULL);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        CloseHandle(Weak);
    }
    CloseHandle(Event);
}

/* Names with more after them, and a broken attribute list */
static
VOID
TestMoreNames(
    _In_ PTEST_SERVER Server)
{
    static const PCWSTR Names[] =
    {
        L"\\Device\\ConDrv\\Server\\x",
        L"\\Device\\ConDrv\\Server\\",
        L"\\Device\\ConDrv\\Server:x",
        L"\\Device\\ConDrv\\Server ",
        L"\\Device\\ConDrv\\\\Server",
    };
    static const char ServerMsg[] = "server-message";
    PFILE_FULL_EA_INFORMATION Ea;
    HANDLE Handle;
    NTSTATUS Status;
    ULONG i, EaLength;

    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        Status = CdtOpen(Names[i], NULL, FILE_READ_ATTRIBUTES, 0, NULL, 0, &Handle);
        ok(!NT_SUCCESS(Status), "%S: 0x%lx\n", Names[i], Status);
        if (NT_SUCCESS(Status))
            NtClose(Handle);
    }
    Status = CdtOpen(L"\\Reference\\x", Server->Server, FILE_READ_ATTRIBUTES, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_NOT_FOUND);

    /* An attribute list whose next entry points past its end never reaches the driver */
    Ea = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &EaLength);
    if (Ea)
    {
        Ea->NextEntryOffset = 0x1000;
        Status = CdtOpen(L"\\Connect", Server->Reference, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, Ea, EaLength, &Handle);
        ok_hex(Status, STATUS_EA_LIST_INCONSISTENT);
        HeapFree(GetProcessHeap(), 0, Ea);
    }
}

/* Handles and messages of one console are nothing to another */
static
VOID
TestOtherServer(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Connection,
    _In_ HANDLE Output)
{
    TEST_SERVER Other;
    TEST_MESSAGE Message;
    TEST_ASYNC Async;
    HANDLE OtherConnection = NULL, OtherOutput = NULL;
    UCHAR Data[4] = { 1, 2, 3, 4 };
    NTSTATUS Status;

    if (!NT_SUCCESS(CdtStartServer(&Other)))
        return;
    Status = CdtConnect(&Other, Other.Reference, 0x51, 0x52, 0x53, &OtherConnection);
    ok_hex(Status, STATUS_SUCCESS);
    if (OtherConnection)
    {
        Status = CdtOpen(L"\\Output", OtherConnection, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &OtherOutput);
        ok_hex(Status, STATUS_SUCCESS);
    }

    /* A call through this console naming an object of the other one */
    if (OtherOutput)
    {
        CD_USER_DEFINED_IO Call;

        Call.Client = OtherOutput;
        Call.InputCount = 1;
        Call.OutputCount = 0;
        Call.Buffers[0].Buffer = Data;
        Call.Buffers[0].Size = sizeof(Data);
        Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
        ok_hex(Status, STATUS_INVALID_HANDLE);
    }

    /* A message of this console, held by its server: the other server cannot see or answer it */
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtWriteRoutine;
    Async.Handle = Output;
    Async.Buffer = "mine";
    Async.Length = 4;
    CdtStartAsync(&Async);
    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = CdtTransfer(Other.Server, IOCTL_CONDRV_READ_INPUT, &Message.Descriptor.Identifier, Data, 4, 0);
        ok_hex(Status, STATUS_NOT_FOUND);
        Status = CdtComplete(Other.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
        ok_hex(Status, STATUS_NOT_FOUND);
        Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, 4, NULL, 0, 0);
        ok_hex(Status, STATUS_SUCCESS);
    }
    ok_hex(CdtWaitAsync(&Async, CDT_TIMEOUT), STATUS_SUCCESS);

    if (OtherOutput)
        NtClose(OtherOutput);
    if (OtherConnection)
        NtClose(OtherConnection);
    CdtStopServer(&Other);
}

/* The security of a server file, as a caller sees it (compare with the Windows rows) */
static
VOID
TestSecurity(VOID)
{
    PSECURITY_DESCRIPTOR Sd;
    LPSTR Text = NULL;
    HANDLE Handle;
    ULONG Length = 0;
    NTSTATUS Status;

    Status = CdtOpen(L"\\Device\\ConDrv\\Server", NULL, READ_CONTROL, 0, NULL, 0, &Handle);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Sd = HeapAlloc(GetProcessHeap(), 0, 4096);
    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                   DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, Sd, 4096, &Length);
    trace("server file security: 0x%lx\n", Status);
    if (NT_SUCCESS(Status) &&
        ConvertSecurityDescriptorToStringSecurityDescriptorA(Sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION |
                                                             GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                                             LABEL_SECURITY_INFORMATION, &Text, NULL))
    {
        trace("server file security: %s\n", Text);
        LocalFree(Text);
    }
    HeapFree(GetProcessHeap(), 0, Sd);
    NtClose(Handle);
}

/* Started at low integrity: a server of its own, and a connect through a reference it was handed */
static
VOID
LowChild(
    _In_ HANDLE Reference)
{
    static const char ServerMsg[] = "low-client";
    HANDLE Server = NULL, Connection = NULL;
    NTSTATUS Opened, Connected;
    PVOID Ea;
    ULONG EaLength;

    Opened = CdtOpen(L"\\Device\\ConDrv\\Server", NULL, GENERIC_READ | GENERIC_WRITE, 0, NULL, 0, &Server);
    Ea = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &EaLength);
    Connected = CdtOpen(L"\\Connect", Reference, GENERIC_READ | GENERIC_WRITE, 0, Ea, EaLength, &Connection);
    if (Server)
        NtClose(Server);
    if (Connection)
        NtClose(Connection);
    ExitProcess((NT_SUCCESS(Opened) ? 0 : 1) | (NT_SUCCESS(Connected) ? 0 : 2));
}

static
VOID
TestLowIntegrity(
    _In_ PCSTR Exe)
{
    static SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    TOKEN_MANDATORY_LABEL Mandatory;
    CD_CONNECTION_INFORMATION Info = { 0x61, 0x62, 0x63 };
    TEST_SERVER Server;
    TEST_MESSAGE Message;
    HANDLE Token = NULL, Low = NULL, Reference = NULL;
    PSID LowSid = NULL;
    char Command[MAX_PATH + 64];
    DWORD ExitCode = 0xdead;
    NTSTATUS Status;

    if (!NT_SUCCESS(CdtStartServer(&Server)))
        return;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT,
                          &Token) ||
        !DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Low) ||
        !AllocateAndInitializeSid(&Label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid))
    {
        skip("no low-integrity token (%lu)\n", GetLastError());
        goto Done;
    }
    Mandatory.Label.Attributes = SE_GROUP_INTEGRITY;
    Mandatory.Label.Sid = LowSid;
    if (!SetTokenInformation(Low, TokenIntegrityLevel, &Mandatory, sizeof(Mandatory) + GetLengthSid(LowSid)))
    {
        skip("integrity level not set (%lu)\n", GetLastError());
        goto Done;
    }

    Status = CdtOpen(L"\\Reference", Server.Server, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT,
                     NULL, 0, &Reference);
    ok_hex(Status, STATUS_SUCCESS);
    if (!Reference || !SetHandleInformation(Reference, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
        goto Done;

    sprintf(Command, "\"%s\" Limits low %Ix", Exe, (ULONG_PTR)Reference);
    if (!CreateProcessAsUserA(Low, NULL, Command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
    {
        skip("CreateProcessAsUser failed %lu\n", GetLastError());
        goto Done;
    }

    /* The low process's connect reaches this (medium) server, which answers it */
    Status = CdtReadIo(Server.Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_long(Message.Descriptor.Function, CONSOLE_IO_CONNECT);
        ok(Message.Descriptor.Process == Process.dwProcessId, "connect from %Iu, child %lu\n",
           Message.Descriptor.Process, Process.dwProcessId);
        CdtComplete(Server.Server, &Message.Descriptor.Identifier, STATUS_SUCCESS, sizeof(Info), &Info, sizeof(Info), 0);
    }
    ok_long(WaitForSingleObject(Process.hProcess, CDT_TIMEOUT), WAIT_OBJECT_0);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    ok(ExitCode == 0, "low process: server open %s, connect %s\n", (ExitCode & 1) ? "failed" : "ok",
       (ExitCode & 2) ? "failed" : "ok");
    if (ExitCode == 0xdead || ExitCode == STILL_ACTIVE)
        TerminateProcess(Process.hProcess, 1);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

Done:
    if (Reference)
        NtClose(Reference);
    if (LowSid)
        FreeSid(LowSid);
    if (Low)
        CloseHandle(Low);
    if (Token)
        CloseHandle(Token);
    CdtStopServer(&Server);
}

START_TEST(Limits)
{
    TEST_SERVER Server;
    HANDLE Connection, Output;
    NTSTATUS Status;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "low"))
    {
        LowChild((HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 16));
        return;
    }

    TestSecurity();
    TestLowIntegrity(argv[0]);

    Status = CdtStartServer(&Server);
    if (!NT_SUCCESS(Status))
    {
        skip("no console driver (0x%lx)\n", Status);
        return;
    }

    Status = CdtConnect(&Server, Server.Reference, 0x10, 0x20, 0x30, &Connection);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        CdtStopServer(&Server);
        return;
    }
    Status = CdtOpen(L"\\Output", Connection, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
    ok_hex(Status, STATUS_SUCCESS);

    TestCompletionStatus(&Server, Output);
    TestHeldBytes(&Server, Connection);
    TestManyReads(&Server, Output);
    TestMoreRequests(&Server, Connection);
    TestMoreNames(&Server);
    TestOtherServer(&Server, Connection, Output);

    NtClose(Output);
    NtClose(Connection);
    CdtStopServer(&Server);

    TestCreateStatus();
}
