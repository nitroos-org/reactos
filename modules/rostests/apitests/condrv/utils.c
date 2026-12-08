/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Helpers of the console driver tests: the test is both server and client
 */

#include "precomp.h"

NTSTATUS
CdtOpen(
    _In_ PCWSTR Name,
    _In_opt_ HANDLE Root,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Options,
    _In_opt_ PVOID Ea,
    _In_ ULONG EaLength,
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING String;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, Root, NULL);
    return NtCreateFile(Handle, Access | SYNCHRONIZE, &Attributes, &IoStatus, NULL, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                        Options, Ea, EaLength);
}

PVOID
CdtMakeEa(
    _In_ PCSTR Name,
    _In_reads_bytes_(Length) const VOID *Value,
    _In_ USHORT Length,
    _Out_ PULONG EaLength)
{
    UCHAR NameLength = (UCHAR)strlen(Name);
    ULONG Size = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + NameLength + 1 + Length;
    PFILE_FULL_EA_INFORMATION Ea = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);

    *EaLength = Size;
    if (!Ea)
        return NULL;
    Ea->EaNameLength = NameLength;
    Ea->EaValueLength = Length;
    memcpy(Ea->EaName, Name, NameLength + 1);
    memcpy(Ea->EaName + NameLength + 1, Value, Length);
    return Ea;
}

NTSTATUS
CdtIoctl(
    _In_ HANDLE Handle,
    _In_ ULONG Code,
    _In_opt_ PVOID Input,
    _In_ ULONG InputLength,
    _Out_opt_ PVOID Output,
    _In_ ULONG OutputLength,
    _Out_opt_ PULONG_PTR Information)
{
    IO_STATUS_BLOCK IoStatus;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    NTSTATUS Status;

    IoStatus.Status = STATUS_PENDING;
    IoStatus.Information = 0;
    Status = NtDeviceIoControlFile(Handle, Event, NULL, NULL, &IoStatus, Code,
                                   Input, InputLength, Output, OutputLength);
    if (Status == STATUS_PENDING)
    {
        if (WaitForSingleObject(Event, CDT_TIMEOUT) == WAIT_TIMEOUT)
        {
            IO_STATUS_BLOCK Cancel;
            NtCancelIoFile(Handle, &Cancel);
            WaitForSingleObject(Event, CDT_TIMEOUT);
        }
        Status = IoStatus.Status;
    }
    if (Information)
        *Information = IoStatus.Information;
    CloseHandle(Event);
    return Status;
}

NTSTATUS
CdtReadIo(
    _In_ HANDLE Server,
    _In_opt_ PCD_IO_COMPLETE Reply,
    _Out_ PTEST_MESSAGE Message,
    _In_ ULONG MessageSize,
    _In_ ULONG TimeoutMs,
    _Out_opt_ PULONG_PTR Information)
{
    IO_STATUS_BLOCK IoStatus;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    NTSTATUS Status;

    memset(Message, 0xcc, MessageSize);
    IoStatus.Status = STATUS_PENDING;
    IoStatus.Information = 0;
    Status = NtDeviceIoControlFile(Server, Event, NULL, NULL, &IoStatus, IOCTL_CONDRV_READ_IO,
                                   Reply, Reply ? sizeof(*Reply) : 0, Message, MessageSize);
    if (Status == STATUS_PENDING)
    {
        if (WaitForSingleObject(Event, TimeoutMs) == WAIT_TIMEOUT)
        {
            IO_STATUS_BLOCK Cancel;
            NtCancelIoFile(Server, &Cancel);
            WaitForSingleObject(Event, CDT_TIMEOUT);
        }
        Status = IoStatus.Status;
    }
    if (Information)
        *Information = IoStatus.Information;
    CloseHandle(Event);
    return Status;
}

NTSTATUS
CdtComplete(
    _In_ HANDLE Server,
    _In_ PLUID Identifier,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information,
    _In_opt_ PVOID Data,
    _In_ ULONG Size,
    _In_ ULONG Offset)
{
    CD_IO_COMPLETE Complete;

    memset(&Complete, 0, sizeof(Complete));
    Complete.Identifier = *Identifier;
    Complete.IoStatus.Status = Status;
    Complete.IoStatus.Information = Information;
    Complete.Write.Data = Data;
    Complete.Write.Size = Size;
    Complete.Write.Offset = Offset;
    return CdtIoctl(Server, IOCTL_CONDRV_COMPLETE_IO, &Complete, sizeof(Complete), NULL, 0, NULL);
}

NTSTATUS
CdtTransfer(
    _In_ HANDLE Server,
    _In_ ULONG Code,
    _In_ PLUID Identifier,
    _In_opt_ PVOID Data,
    _In_ ULONG Size,
    _In_ ULONG Offset)
{
    CD_IO_OPERATION Operation;

    memset(&Operation, 0, sizeof(Operation));
    Operation.Identifier = *Identifier;
    Operation.Buffer.Data = Data;
    Operation.Buffer.Size = Size;
    Operation.Buffer.Offset = Offset;
    return CdtIoctl(Server, Code, &Operation, sizeof(Operation), NULL, 0, NULL);
}

NTSTATUS
CdtStartServer(
    _Out_ PTEST_SERVER Server)
{
    CD_IO_SERVER_INFORMATION Info;
    NTSTATUS Status;

    memset(Server, 0, sizeof(*Server));
    Status = CdtOpen(L"\\Device\\ConDrv\\Server", NULL, GENERIC_ALL, 0, NULL, 0, &Server->Server);
    if (!NT_SUCCESS(Status))
        return Status;

    Server->InputEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Info.InputAvailableEvent = Server->InputEvent;
    Status = CdtIoctl(Server->Server, IOCTL_CONDRV_SET_SERVER_INFORMATION, &Info, sizeof(Info), NULL, 0, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    return CdtOpen(L"\\Reference", Server->Server, GENERIC_READ | GENERIC_WRITE,
                   FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Server->Reference);
}

VOID
CdtStopServer(
    _Inout_ PTEST_SERVER Server)
{
    if (Server->Reference)
        NtClose(Server->Reference);
    if (Server->Server)
        NtClose(Server->Server);
    if (Server->InputEvent)
        CloseHandle(Server->InputEvent);
    memset(Server, 0, sizeof(*Server));
}

static
DWORD
WINAPI
CdtAsyncThread(
    _In_ LPVOID Parameter)
{
    PTEST_ASYNC Async = Parameter;
    Async->Status = Async->Routine(Async);
    return 0;
}

VOID
CdtStartAsync(
    _Inout_ PTEST_ASYNC Async)
{
    Async->Status = STATUS_PENDING;
    Async->Information = 0;
    Async->Thread = CreateThread(NULL, 0, CdtAsyncThread, Async, 0, NULL);
}

NTSTATUS
CdtWaitAsync(
    _Inout_ PTEST_ASYNC Async,
    _In_ ULONG TimeoutMs)
{
    if (!Async->Thread)
        return STATUS_UNSUCCESSFUL;
    if (WaitForSingleObject(Async->Thread, TimeoutMs) == WAIT_TIMEOUT)
        return STATUS_TIMEOUT;
    CloseHandle(Async->Thread);
    Async->Thread = NULL;
    return Async->Status;
}

NTSTATUS
CdtConnectRoutine(
    _Inout_ PTEST_ASYNC Async)
{
    /* Asynchronous, so a call through it can be answered by the same thread */
    return CdtOpen(L"\\Connect", Async->Root, GENERIC_READ | GENERIC_WRITE, 0,
                   Async->Buffer, Async->Length, &Async->Handle);
}

NTSTATUS
CdtCurrentOutRoutine(
    _Inout_ PTEST_ASYNC Async)
{
    return CdtOpen(L"\\Device\\ConDrv\\CurrentOut", NULL, GENERIC_READ | GENERIC_WRITE,
                   FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Async->Handle);
}

NTSTATUS
CdtCurrentInRoutine(
    _Inout_ PTEST_ASYNC Async)
{
    return CdtOpen(L"\\Device\\ConDrv\\CurrentIn", NULL, FILE_READ_ATTRIBUTES, 0, NULL, 0, &Async->Handle);
}

NTSTATUS
CdtWriteRoutine(
    _Inout_ PTEST_ASYNC Async)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = NtWriteFile(Async->Handle, NULL, NULL, NULL, &IoStatus, Async->Buffer, Async->Length, NULL, NULL);
    if (NT_SUCCESS(Status))
        Async->Information = IoStatus.Information;
    return Status;
}

NTSTATUS
CdtReadRoutine(
    _Inout_ PTEST_ASYNC Async)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = NtReadFile(Async->Handle, NULL, NULL, NULL, &IoStatus, Async->Buffer, Async->Length, NULL, NULL);
    if (NT_SUCCESS(Status))
        Async->Information = IoStatus.Information;
    return Status;
}

/* Attaches a client through Root (a reference or a connection) and answers its CONNECT */
NTSTATUS
CdtConnect(
    _In_ PTEST_SERVER Server,
    _In_ HANDLE Root,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Input,
    _In_ ULONG_PTR Output,
    _Out_ PHANDLE Connection)
{
    static const char ServerMsg[] = "server-message";
    CD_CONNECTION_INFORMATION Info = { Process, Input, Output };
    TEST_MESSAGE Message;
    TEST_ASYNC Async;
    NTSTATUS Status;

    *Connection = NULL;
    memset(&Async, 0, sizeof(Async));
    Async.Routine = CdtConnectRoutine;
    Async.Root = Root;
    Async.Buffer = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &Async.Length);
    CdtStartAsync(&Async);

    Status = CdtReadIo(Server->Server, NULL, &Message, sizeof(Message), CDT_TIMEOUT, NULL);
    if (NT_SUCCESS(Status) && Message.Descriptor.Function == CONSOLE_IO_CONNECT)
    {
        Status = CdtComplete(Server->Server, &Message.Descriptor.Identifier, STATUS_SUCCESS,
                             sizeof(Info), &Info, sizeof(Info), 0);
    }
    else if (NT_SUCCESS(Status))
    {
        Status = STATUS_UNSUCCESSFUL;
    }

    if (NT_SUCCESS(Status))
        Status = CdtWaitAsync(&Async, CDT_TIMEOUT);
    else
        CdtWaitAsync(&Async, CDT_TIMEOUT);
    HeapFree(GetProcessHeap(), 0, Async.Buffer);
    *Connection = Async.Handle;
    return Status;
}

/* EOF */
