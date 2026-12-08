/*
 * PROJECT:     NitroOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     \Device\ConDrv: console servers, their clients and their objects
 *
 * A file opened as \Device\ConDrv\Server is a new console server. Clients
 * reach it only through a handle to one of its files: a \Reference keeps it
 * alive, a \Connect attaches a process (CONNECT message), \Input and \Output
 * are the standard handles of the attached process, and \CurrentIn,
 * \CurrentOut are CONIN$ and CONOUT$ (CREATE_OBJECT message). The server reads
 * the messages with READ_IO and answers them with COMPLETE_IO.
 */

#include "condrv.h"

#define NDEBUG
#include <debug.h>

NTKERNELAPI
NTSTATUS
NTAPI
ObSetSecurityObjectByPointer(
    _In_ PVOID Object,
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor);

#ifdef _WIN64
typedef struct _CD_IO_BUFFER32
{
    ULONG Size;
    ULONG Buffer;
} CD_IO_BUFFER32;

typedef struct _CD_USER_DEFINED_IO32
{
    ULONG Client;
    ULONG InputCount;
    ULONG OutputCount;
    CD_IO_BUFFER32 Buffers[ANYSIZE_ARRAY];
} CD_USER_DEFINED_IO32;
#endif

PDEVICE_OBJECT CdDeviceObject;
KSPIN_LOCK CdGlobalLock;
LIST_ENTRY CdServerList;

DRIVER_INITIALIZE DriverEntry;
static DRIVER_DISPATCH CdDispatchCreate;
static DRIVER_DISPATCH CdDispatchCleanup;
static DRIVER_DISPATCH CdDispatchClose;
static DRIVER_DISPATCH CdDispatchReadWrite;
static DRIVER_DISPATCH CdDispatchDeviceControl;
static DRIVER_DISPATCH CdDispatchUnsupported;

/* OBJECTS *******************************************************************/

VOID
CdReferenceServer(
    _In_ PCD_SERVER Server)
{
    InterlockedIncrement(&Server->RefCount);
}

VOID
CdDereferenceServer(
    _In_ PCD_SERVER Server)
{
    if (InterlockedDecrement(&Server->RefCount) == 0)
    {
        ASSERT(IsListEmpty(&Server->Queue));
        ASSERT(IsListEmpty(&Server->InFlight));
        ASSERT(IsListEmpty(&Server->ReadIrps));
        ASSERT(IsListEmpty(&Server->GlobalLink));
        if (Server->InputEvent)
            ObDereferenceObject(Server->InputEvent);
        ExFreePoolWithTag(Server, CD_TAG);
    }
}

VOID
CdReferenceConnection(
    _In_ PCD_CONNECTION Connection)
{
    InterlockedIncrement(&Connection->RefCount);
}

VOID
CdDereferenceConnection(
    _In_ PCD_CONNECTION Connection)
{
    if (InterlockedDecrement(&Connection->RefCount) == 0)
    {
        ASSERT(!Connection->Live);
        ObDereferenceObject(Connection->Process);
        CdDereferenceServer(Connection->Server);
        ExFreePoolWithTag(Connection, CD_TAG);
    }
}

VOID
CdDropClient(
    _In_ PCD_SERVER Server)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    ASSERT(Server->Clients > 0);
    Server->Clients--;
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    /* The server learns from READ_IO that its last client is gone */
    CdFailReadIrpsIfIdle(Server);
}

static
NTSTATUS
CdAddClient(
    _In_ PCD_SERVER Server)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    if (Server->Dead)
    {
        Status = STATUS_PIPE_DISCONNECTED;
    }
    else
    {
        Server->Clients++;
        Server->HadClient = TRUE;
    }
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    return Status;
}

static
PCD_FILE
CdAllocateFile(
    _In_ ULONG Kind,
    _In_ PCD_SERVER Server)
{
    PCD_FILE File = ExAllocatePoolWithTag(NonPagedPool, sizeof(*File), CD_TAG);
    if (!File)
        return NULL;

    RtlZeroMemory(File, sizeof(*File));
    File->Kind = Kind;
    File->Server = Server;
    CdReferenceServer(Server);
    return File;
}

VOID
CdFreeFile(
    _In_ PCD_FILE File)
{
    if (File->CountsAsClient)
    {
        File->CountsAsClient = FALSE;
        CdDropClient(File->Server);
    }
    if (File->Connection)
        CdDereferenceConnection(File->Connection);
    CdDereferenceServer(File->Server);
    ExFreePoolWithTag(File, CD_TAG);
}

/* The live connection of the calling process to any server, referenced */
static
PCD_CONNECTION
CdFindCallerConnection(VOID)
{
    PCD_CONNECTION Found = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql, ServerIrql;

    KeAcquireSpinLock(&CdGlobalLock, &OldIrql);
    for (Entry = CdServerList.Blink; Entry != &CdServerList && !Found; Entry = Entry->Blink)
    {
        PCD_SERVER Server = CONTAINING_RECORD(Entry, CD_SERVER, GlobalLink);

        KeAcquireSpinLock(&Server->Lock, &ServerIrql);
        if (!Server->Dead)
        {
            Found = CdFindCallerConnectionLocked(Server);
            if (Found)
                CdReferenceConnection(Found);
        }
        KeReleaseSpinLock(&Server->Lock, ServerIrql);
    }
    KeReleaseSpinLock(&CdGlobalLock, OldIrql);
    return Found;
}

/* CREATE ********************************************************************/

static
BOOLEAN
CdNameIs(
    _In_ PCUNICODE_STRING Name,
    _In_ PCWSTR Expected)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Expected);
    return RtlEqualUnicodeString(Name, &String, TRUE);
}

/* Finds the value of a named extended attribute in a captured EA list */
static
NTSTATUS
CdFindEa(
    _In_reads_bytes_opt_(Length) PFILE_FULL_EA_INFORMATION Ea,
    _In_ ULONG Length,
    _In_ PCSTR Name,
    _Out_ PUCHAR *Value,
    _Out_ PULONG ValueLength)
{
    ULONG NameLength = (ULONG)strlen(Name);
    ULONG Offset = 0;

    *Value = NULL;
    *ValueLength = 0;
    if (!Ea || !Length)
        return STATUS_NOT_FOUND;

    for (;;)
    {
        PFILE_FULL_EA_INFORMATION Entry = (PFILE_FULL_EA_INFORMATION)((PUCHAR)Ea + Offset);
        ULONG Remaining = Length - Offset;
        ULONG EntrySize;

        if (Remaining < FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName))
            return STATUS_EA_LIST_INCONSISTENT;

        EntrySize = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + Entry->EaNameLength + 1 +
                    Entry->EaValueLength;
        if (EntrySize > Remaining)
            return STATUS_EA_LIST_INCONSISTENT;

        if (Entry->EaNameLength == NameLength &&
            _strnicmp(Entry->EaName, Name, NameLength) == 0)
        {
            *Value = (PUCHAR)Entry->EaName + Entry->EaNameLength + 1;
            *ValueLength = Entry->EaValueLength;
            return STATUS_SUCCESS;
        }

        if (!Entry->NextEntryOffset)
            return STATUS_NOT_FOUND;
        if (Entry->NextEntryOffset < EntrySize || Entry->NextEntryOffset >= Remaining ||
            (Entry->NextEntryOffset & 3))
        {
            return STATUS_EA_LIST_INCONSISTENT;
        }
        Offset += Entry->NextEntryOffset;
    }
}

static
NTSTATUS
CdCreateServer(
    _In_ PIRP Irp,
    _In_ PFILE_OBJECT FileObject)
{
    PCD_SERVER Server;
    PCD_FILE File;
    KIRQL OldIrql;

    Server = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Server), CD_TAG);
    if (!Server)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Server, sizeof(*Server));
    Server->RefCount = 1;
    KeInitializeSpinLock(&Server->Lock);
    InitializeListHead(&Server->GlobalLink);
    InitializeListHead(&Server->Queue);
    InitializeListHead(&Server->InFlight);
    InitializeListHead(&Server->ReadIrps);
    InitializeListHead(&Server->Connections);
    Server->ProcessId = PsGetCurrentProcessId();
#ifdef _WIN64
    Server->Server32 = IoIs32bitProcess(Irp);
#else
    UNREFERENCED_PARAMETER(Irp);
#endif

    File = CdAllocateFile(CD_KIND_SERVER, Server);
    CdDereferenceServer(Server);
    if (!File)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeAcquireSpinLock(&CdGlobalLock, &OldIrql);
    InsertTailList(&CdServerList, &Server->GlobalLink);
    KeReleaseSpinLock(&CdGlobalLock, OldIrql);

    FileObject->FsContext = File;
    return STATUS_SUCCESS;
}

/* Reference, Input and Output: client files that need no message */
static
NTSTATUS
CdCreatePlainClient(
    _In_ ULONG Kind,
    _In_ PFILE_OBJECT FileObject,
    _In_ PCD_FILE Related)
{
    PCD_FILE File;
    NTSTATUS Status;

    File = CdAllocateFile(Kind, Related->Server);
    if (!File)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = CdAddClient(Related->Server);
    if (!NT_SUCCESS(Status))
    {
        CdFreeFile(File);
        return Status;
    }
    File->CountsAsClient = TRUE;

    if (Kind != CD_KIND_REFERENCE && Related->Kind == CD_KIND_CONNECTION)
    {
        File->Connection = Related->Connection;
        CdReferenceConnection(File->Connection);
    }

    FileObject->FsContext = File;
    return STATUS_SUCCESS;
}

/* \Device\ConDrv\Input and \Output: the standard handles of the console the caller is attached to */
static
NTSTATUS
CdCreateCallerClient(
    _In_ ULONG Kind,
    _In_ PFILE_OBJECT FileObject)
{
    PCD_CONNECTION Connection;
    PCD_FILE File;
    NTSTATUS Status;

    /* Windows: STATUS_INVALID_HANDLE from a process without a console */
    Connection = CdFindCallerConnection();
    if (!Connection)
        return STATUS_INVALID_HANDLE;

    File = CdAllocateFile(Kind, Connection->Server);
    if (!File)
    {
        CdDereferenceConnection(Connection);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    File->Connection = Connection;

    Status = CdAddClient(Connection->Server);
    if (!NT_SUCCESS(Status))
    {
        CdFreeFile(File);
        return Status;
    }
    File->CountsAsClient = TRUE;

    FileObject->FsContext = File;
    return STATUS_SUCCESS;
}

static
NTSTATUS
CdCreateConnection(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ PCD_FILE Related,
    _Out_ PBOOLEAN Submitted)
{
    PCD_SERVER Server = Related->Server;
    PCD_CONNECTION Connection;
    PCD_MESSAGE Message;
    PCD_FILE File;
    PUCHAR Value;
    ULONG ValueLength, InfoSize;
    NTSTATUS Status;

    Status = CdFindEa(Irp->AssociatedIrp.SystemBuffer, Stack->Parameters.Create.EaLength,
                      CD_SERVER_EA_NAME, &Value, &ValueLength);
    if (Status == STATUS_NOT_FOUND)
    {
        /* Attaching by process id (AttachConsole) is not implemented */
        Status = CdFindEa(Irp->AssociatedIrp.SystemBuffer, Stack->Parameters.Create.EaLength,
                          CD_ATTACH_EA_NAME, &Value, &ValueLength);
        return NT_SUCCESS(Status) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
    }
    if (!NT_SUCCESS(Status))
        return Status;
    if (!ValueLength || ValueLength > CD_MAX_SERVER_MSG)
        return STATUS_INVALID_PARAMETER;

#ifdef _WIN64
    InfoSize = Server->Server32 ? 3 * sizeof(ULONG) : sizeof(CD_CONNECTION_INFORMATION);
#else
    InfoSize = sizeof(CD_CONNECTION_INFORMATION);
#endif

    Connection = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Connection), CD_TAG);
    if (!Connection)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Connection, sizeof(*Connection));
    InitializeListHead(&Connection->ServerLink);
    Connection->RefCount = 1;
    Connection->Server = Server;
    CdReferenceServer(Server);
    Connection->Process = PsGetCurrentProcess();
    ObReferenceObject(Connection->Process);

    File = CdAllocateFile(CD_KIND_CONNECTION, Server);
    if (!File)
    {
        CdDereferenceConnection(Connection);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    File->Connection = Connection;

    Status = CdAddClient(Server);
    if (!NT_SUCCESS(Status))
    {
        CdFreeFile(File);
        return Status;
    }
    File->CountsAsClient = TRUE;

    Message = CdAllocateMessage(Server, CONSOLE_IO_CONNECT, 1, 1, ValueLength + InfoSize);
    if (!Message)
    {
        CdFreeFile(File);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Message->In[0].Va = Message->Inline;
    Message->In[0].Size = ValueLength;
    RtlCopyMemory(Message->Inline, Value, ValueLength);
    Message->Out[0].Va = Message->Inline + ValueLength;
    Message->Out[0].Size = InfoSize;
    Message->Descriptor.InputSize = ValueLength;
    Message->Descriptor.OutputSize = InfoSize;
    Message->Descriptor.Process = (ULONG_PTR)PsGetCurrentProcessId();
    Message->Descriptor.Object = (ULONG_PTR)PsGetCurrentThreadId();
    Message->Irp = Irp;
    Message->CreateFileObject = Stack->FileObject;
    Message->CreateFile = File;

    /* From here on the message completes the IRP and frees the file */
    *Submitted = TRUE;
    return CdSubmitMessage(Message, NULL, FALSE);
}

static
NTSTATUS
CdCreateObject(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ ULONG ObjectType,
    _In_opt_ PCD_FILE Related,
    _Out_ PBOOLEAN Submitted)
{
    PCD_CREATE_OBJECT_INFORMATION Info;
    PCD_CONNECTION Connection;
    PCD_MESSAGE Message;
    PCD_FILE File;
    ACCESS_MASK Access = 0;
    NTSTATUS Status;

    if (Related)
    {
        if (Related->Kind != CD_KIND_CONNECTION)
            return STATUS_INVALID_PARAMETER;
        Connection = Related->Connection;
        CdReferenceConnection(Connection);
    }
    else
    {
        Connection = CdFindCallerConnection();
        if (!Connection)
            return STATUS_INVALID_HANDLE;
    }

    if (Stack->Parameters.Create.SecurityContext &&
        Stack->Parameters.Create.SecurityContext->AccessState)
    {
        PACCESS_STATE AccessState = Stack->Parameters.Create.SecurityContext->AccessState;
        ACCESS_MASK Mapped = AccessState->OriginalDesiredAccess |
                             Stack->Parameters.Create.SecurityContext->DesiredAccess;

        /* The server checks reads and writes by the generic rights */
        Access = Mapped & (GENERIC_READ | GENERIC_WRITE);
        if (Mapped & FILE_READ_DATA)
            Access |= GENERIC_READ;
        if (Mapped & (FILE_WRITE_DATA | FILE_APPEND_DATA))
            Access |= GENERIC_WRITE;
    }

    File = CdAllocateFile(CD_KIND_OBJECT, Connection->Server);
    if (!File)
    {
        CdDereferenceConnection(Connection);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    File->Connection = Connection;

    Status = CdAddClient(Connection->Server);
    if (!NT_SUCCESS(Status))
    {
        CdFreeFile(File);
        return Status;
    }
    File->CountsAsClient = TRUE;

    Message = CdAllocateMessage(Connection->Server, CONSOLE_IO_CREATE_OBJECT, 1, 0, sizeof(*Info));
    if (!Message)
    {
        CdFreeFile(File);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Info = (PCD_CREATE_OBJECT_INFORMATION)Message->Inline;
    Info->ObjectType = ObjectType;
    Info->ShareMode = Stack->Parameters.Create.ShareAccess;
    Info->DesiredAccess = Access;
    Message->In[0].Va = Message->Inline;
    Message->In[0].Size = sizeof(*Info);
    Message->Descriptor.InputSize = sizeof(*Info);
    Message->Irp = Irp;
    Message->CreateFileObject = Stack->FileObject;
    Message->CreateFile = File;

    *Submitted = TRUE;
    return CdSubmitMessage(Message, File, TRUE);
}

static
NTSTATUS
NTAPI
CdDispatchCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFILE_OBJECT RelatedObject = FileObject->RelatedFileObject;
    PCUNICODE_STRING Name = &FileObject->FileName;
    PCD_FILE Related = NULL;
    BOOLEAN Submitted = FALSE;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (RelatedObject)
    {
        if (RelatedObject->DeviceObject != CdDeviceObject || !RelatedObject->FsContext)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Related = RelatedObject->FsContext;

        /* Windows: an empty name below a console file is STATUS_NOT_FOUND (Wine's console test) */
        if (!Name->Length)
        {
            Status = STATUS_NOT_FOUND;
            goto Done;
        }
    }

    if (CdNameIs(Name, L"\\Server"))
    {
        Status = Related ? STATUS_INVALID_PARAMETER : CdCreateServer(Irp, FileObject);
    }
    else if (CdNameIs(Name, L"\\Reference"))
    {
        if (!Related || (Related->Kind != CD_KIND_SERVER && Related->Kind != CD_KIND_REFERENCE &&
                         Related->Kind != CD_KIND_CONNECTION))
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = CdCreatePlainClient(CD_KIND_REFERENCE, FileObject, Related);
    }
    else if (CdNameIs(Name, L"\\Connect"))
    {
        if (!Related || (Related->Kind != CD_KIND_REFERENCE && Related->Kind != CD_KIND_CONNECTION))
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = CdCreateConnection(Irp, Stack, Related, &Submitted);
    }
    else if (CdNameIs(Name, L"\\Input") || CdNameIs(Name, L"\\Output"))
    {
        ULONG Kind = CdNameIs(Name, L"\\Input") ? CD_KIND_INPUT : CD_KIND_OUTPUT;

        if (!Related)
            Status = CdCreateCallerClient(Kind, FileObject);
        else if (Related->Kind != CD_KIND_SERVER && Related->Kind != CD_KIND_CONNECTION)
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = CdCreatePlainClient(Kind, FileObject, Related);
    }
    else if (CdNameIs(Name, L"\\CurrentIn") || CdNameIs(Name, L"\\CurrentOut"))
    {
        ULONG Type = CdNameIs(Name, L"\\CurrentIn") ? CD_IO_OBJECT_TYPE_CURRENT_INPUT
                                                    : CD_IO_OBJECT_TYPE_CURRENT_OUTPUT;
        Status = CdCreateObject(Irp, Stack, Type, Related, &Submitted);
    }
    else if (CdNameIs(Name, L"\\Console"))
    {
        PCD_CONNECTION Connection = CdFindCallerConnection();

        /* Windows: STATUS_INVALID_PARAMETER from a console process, STATUS_INVALID_HANDLE otherwise */
        Status = Connection ? STATUS_INVALID_PARAMETER : STATUS_INVALID_HANDLE;
        if (Connection)
            CdDereferenceConnection(Connection);
    }
    else
    {
        /* Windows: names the driver does not have are STATUS_NOT_FOUND */
        Status = STATUS_NOT_FOUND;
    }

    /* A submitted message completes the IRP itself, whatever the outcome */
    if (Submitted)
        return Status;

Done:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = NT_SUCCESS(Status) ? FILE_OPENED : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* CLEANUP AND CLOSE *********************************************************/

static
NTSTATUS
CdCompleteIrp(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Sends a message that has no client request behind it (disconnect, close object) */
static
VOID
CdNotifyServer(
    _In_ PCD_SERVER Server,
    _In_ ULONG Function,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Object)
{
    PCD_MESSAGE Message = CdAllocateMessage(Server, Function, 0, 0, 0);

    if (!Message)
    {
        DPRINT1("ConDrv: no memory for message %lu to the server\n", Function);
        return;
    }

    Message->Descriptor.Process = Process;
    Message->Descriptor.Object = Object;
    CdSubmitMessage(Message, NULL, FALSE);
}

static
NTSTATUS
NTAPI
CdDispatchCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCD_FILE File = Stack->FileObject->FsContext;
    PCD_SERVER Server;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!File)
        return CdCompleteIrp(Irp, STATUS_SUCCESS, 0);

    Server = File->Server;
    switch (File->Kind)
    {
        case CD_KIND_SERVER:
            CdShutdownServer(Server);
            break;

        case CD_KIND_CONNECTION:
        {
            PCD_CONNECTION Connection = File->Connection;
            BOOLEAN WasLive;

            CdCancelFileMessages(Server, Stack->FileObject);

            /* No message names this connection after it stops being live */
            KeAcquireSpinLock(&Server->Lock, &OldIrql);
            WasLive = Connection->Live;
            if (WasLive)
            {
                Connection->Live = FALSE;
                RemoveEntryList(&Connection->ServerLink);
                InitializeListHead(&Connection->ServerLink);
            }
            KeReleaseSpinLock(&Server->Lock, OldIrql);

            if (WasLive)
                CdNotifyServer(Server, CONSOLE_IO_DISCONNECT, Connection->ProcessCookie, 0);
            break;
        }

        case CD_KIND_OBJECT:
        {
            ULONG_PTR Process = 0;

            CdCancelFileMessages(Server, Stack->FileObject);
            if (File->ObjectCookie)
            {
                PCD_CONNECTION Connection;

                KeAcquireSpinLock(&Server->Lock, &OldIrql);
                Connection = CdFindCallerConnectionLocked(Server);
                if (!Connection && File->Connection && File->Connection->Live)
                    Connection = File->Connection;
                if (Connection)
                    Process = Connection->ProcessCookie;
                KeReleaseSpinLock(&Server->Lock, OldIrql);

                CdNotifyServer(Server, CONSOLE_IO_CLOSE_OBJECT, Process, File->ObjectCookie);
            }
            break;
        }

        case CD_KIND_INPUT:
        case CD_KIND_OUTPUT:
            CdCancelFileMessages(Server, Stack->FileObject);
            break;

        default:
            break;
    }

    /* The last client going away is what ends the server's READ_IO loop */
    if (File->CountsAsClient)
    {
        File->CountsAsClient = FALSE;
        CdDropClient(Server);
    }

    return CdCompleteIrp(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
NTAPI
CdDispatchClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCD_FILE File = Stack->FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (File)
    {
        Stack->FileObject->FsContext = NULL;
        CdFreeFile(File);
    }

    return CdCompleteIrp(Irp, STATUS_SUCCESS, 0);
}

/* CLIENT I/O ****************************************************************/

static
BOOLEAN
CdIsClientKind(
    _In_ ULONG Kind)
{
    return Kind == CD_KIND_CONNECTION || Kind == CD_KIND_INPUT ||
           Kind == CD_KIND_OUTPUT || Kind == CD_KIND_OBJECT;
}

/* ReadFile, WriteFile and FlushFileBuffers on a console handle */
static
NTSTATUS
NTAPI
CdDispatchReadWrite(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCD_FILE File = Stack->FileObject->FsContext;
    PCD_MESSAGE Message;
    ULONG Function, Length = 0;
    PVOID Va = NULL;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!File || (File->Kind != CD_KIND_INPUT && File->Kind != CD_KIND_OUTPUT &&
                  File->Kind != CD_KIND_OBJECT))
    {
        return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }

    switch (Stack->MajorFunction)
    {
        case IRP_MJ_READ:
            Function = CONSOLE_IO_RAW_READ;
            Length = Stack->Parameters.Read.Length;
            break;
        case IRP_MJ_WRITE:
            Function = CONSOLE_IO_RAW_WRITE;
            Length = Stack->Parameters.Write.Length;
            break;
        default:
            Function = CONSOLE_IO_RAW_FLUSH;
            break;
    }

    if (Length > CD_MAX_STREAM || (Length && !Irp->MdlAddress))
        return CdCompleteIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    Message = CdAllocateMessage(File->Server, Function,
                                Function == CONSOLE_IO_RAW_WRITE, Function == CONSOLE_IO_RAW_READ, 0);
    if (!Message)
        return CdCompleteIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);

    /* The buffer stays locked and mapped while the request waits */
    if (!CdHoldBytes(Length))
    {
        CdReleaseMessage(Message);
        return CdCompleteIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }
    Message->HeldBytes = Length;

    if (Length)
    {
        Va = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
        if (!Va)
        {
            CdReleaseMessage(Message);
            return CdCompleteIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        }
    }

    /* The I/O manager owns the MDL of the request: the segment only borrows it */
    if (Function == CONSOLE_IO_RAW_WRITE)
    {
        Message->In[0].Va = Va;
        Message->In[0].Size = Length;
        Message->Descriptor.InputSize = Length;
    }
    else if (Function == CONSOLE_IO_RAW_READ)
    {
        Message->Out[0].Va = Va;
        Message->Out[0].Size = Length;
        Message->Descriptor.OutputSize = Length;
    }
    Message->Irp = Irp;

    return CdSubmitMessage(Message, File, TRUE);
}

/* Size and address of one CD_IO_BUFFER of a request (the I/O manager's copy of it) */
static
ULONG
CdUserBuffer(
    _In_ PUCHAR Entry,
    _In_ BOOLEAN Is32,
    _Out_opt_ PVOID *Data)
{
#ifdef _WIN64
    if (Is32)
    {
        if (Data)
            *Data = ULongToPtr(((CD_IO_BUFFER32 *)Entry)->Buffer);
        return ((CD_IO_BUFFER32 *)Entry)->Size;
    }
#else
    UNREFERENCED_PARAMETER(Is32);
#endif
    if (Data)
        *Data = ((PCD_IO_BUFFER)Entry)->Buffer;
    return ((PCD_IO_BUFFER)Entry)->Size;
}

/* IOCTL_CONDRV_ISSUE_USER_IO: a console API call of a client */
static
NTSTATUS
CdIssueUserIo(
    _In_ PCD_FILE File,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    ULONG Length = Stack->Parameters.DeviceIoControl.InputBufferLength;
    PUCHAR Buffer = Irp->AssociatedIrp.SystemBuffer;
    PFILE_OBJECT ClientObject = NULL;
    PCD_FILE Target = File;
    PCD_MESSAGE Message = NULL;
    HANDLE Client = NULL;
    ULONG InCount = 0, OutCount = 0, Header = 0, EntrySize = 0, i;
    ULONG InSize = 0, OutSize = 0;
    BOOLEAN Is32 = FALSE;
    NTSTATUS Status;

#ifdef _WIN64
    Is32 = IoIs32bitProcess(Irp);
#endif

    if (Is32)
    {
#ifdef _WIN64
        Header = FIELD_OFFSET(CD_USER_DEFINED_IO32, Buffers);
        EntrySize = sizeof(CD_IO_BUFFER32);
        if (!Buffer || Length < Header)
            return CdCompleteIrp(Irp, STATUS_INVALID_PARAMETER, 0);
        Client = ULongToHandle(((CD_USER_DEFINED_IO32 *)Buffer)->Client);
        InCount = ((CD_USER_DEFINED_IO32 *)Buffer)->InputCount;
        OutCount = ((CD_USER_DEFINED_IO32 *)Buffer)->OutputCount;
#endif
    }
    else
    {
        Header = FIELD_OFFSET(CD_USER_DEFINED_IO, Buffers);
        EntrySize = sizeof(CD_IO_BUFFER);
        if (!Buffer || Length < Header)
            return CdCompleteIrp(Irp, STATUS_INVALID_PARAMETER, 0);
        Client = ((PCD_USER_DEFINED_IO)Buffer)->Client;
        InCount = ((PCD_USER_DEFINED_IO)Buffer)->InputCount;
        OutCount = ((PCD_USER_DEFINED_IO)Buffer)->OutputCount;
    }

    if (InCount > CD_MAX_BUFFERS || OutCount > CD_MAX_BUFFERS ||
        Length < Header + (InCount + OutCount) * EntrySize)
    {
        return CdCompleteIrp(Irp, STATUS_INVALID_PARAMETER, 0);
    }

    /* The call may name another console object of the same server than the handle it went through */
    if (Client)
    {
        Status = ObReferenceObjectByHandle(Client, 0, *IoFileObjectType, Irp->RequestorMode,
                                           (PVOID *)&ClientObject, NULL);
        if (!NT_SUCCESS(Status))
            return CdCompleteIrp(Irp, Status, 0);

        Target = ClientObject->FsContext;
        if (ClientObject->DeviceObject != CdDeviceObject || !Target ||
            !CdIsClientKind(Target->Kind) || Target->Server != File->Server)
        {
            ObDereferenceObject(ClientObject);
            return CdCompleteIrp(Irp, STATUS_INVALID_HANDLE, 0);
        }
    }

    /* The sizes first: nothing is locked for a request that is refused */
    for (i = 0; i < InCount + OutCount; i++)
    {
        ULONG Size = CdUserBuffer(Buffer + Header + i * EntrySize, Is32, NULL);

        if (i < InCount ? (Size > CD_MAX_STREAM - InSize) : (Size > CD_MAX_STREAM - OutSize))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Fail;
        }
        if (i < InCount)
            InSize += Size;
        else
            OutSize += Size;
    }

    Message = CdAllocateMessage(File->Server, CONSOLE_IO_USER_DEFINED, InCount, OutCount, 0);
    if (!Message)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    /* The buffers stay locked and mapped while the request waits */
    if (!CdHoldBytes(InSize + OutSize))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    Message->HeldBytes = InSize + OutSize;

    for (i = 0; i < InCount + OutCount; i++)
    {
        PVOID Data;
        ULONG Size = CdUserBuffer(Buffer + Header + i * EntrySize, Is32, &Data);
        BOOLEAN Input = (i < InCount);

        Status = CdLockUserBuffer(Input ? &Message->In[i] : &Message->Out[i - InCount],
                                  Data, Size, Irp->RequestorMode,
                                  Input ? IoReadAccess : IoWriteAccess);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Message->Descriptor.InputSize = InSize;
    Message->Descriptor.OutputSize = OutSize;
    Message->Irp = Irp;
    Status = CdSubmitMessage(Message, Target, TRUE);
    if (ClientObject)
        ObDereferenceObject(ClientObject);
    return Status;

Fail:
    if (Message)
        CdReleaseMessage(Message);
    if (ClientObject)
        ObDereferenceObject(ClientObject);
    return CdCompleteIrp(Irp, Status, 0);
}

/* DEVICE CONTROL ************************************************************/

static
NTSTATUS
CdSetServerInformation(
    _In_ PCD_SERVER Server,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PVOID Input = Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    ULONG Length = Stack->Parameters.DeviceIoControl.InputBufferLength;
    HANDLE EventHandle = NULL;
    PKEVENT Event, Old;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Needed = sizeof(HANDLE);
    KIRQL OldIrql;

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
        Needed = sizeof(ULONG);
#endif
    if (!Input || Length < Needed)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (Irp->RequestorMode != KernelMode)
            ProbeForRead(Input, Needed, sizeof(ULONG));
        if (Needed == sizeof(ULONG))
            EventHandle = ULongToHandle(*(volatile ULONG *)Input);
        else
            EventHandle = *(volatile HANDLE *)Input;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(EventHandle, EVENT_MODIFY_STATE | SYNCHRONIZE, *ExEventObjectType,
                                       Irp->RequestorMode, (PVOID *)&Event, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    Old = Server->InputEvent;
    Server->InputEvent = Event;
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    if (Old)
        ObDereferenceObject(Old);
    return STATUS_SUCCESS;
}

static
NTSTATUS
CdGetServerPid(
    _In_ PCD_FILE File,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PVOID Output = Irp->UserBuffer;
    ULONG Length = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG Needed = sizeof(ULONG_PTR);
    NTSTATUS Status = STATUS_SUCCESS;

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
        Needed = sizeof(ULONG);
#endif
    if (!Output || Length < Needed)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (Irp->RequestorMode != KernelMode)
            ProbeForWrite(Output, Needed, sizeof(ULONG));
        if (Needed == sizeof(ULONG))
            *(PULONG)Output = HandleToULong(File->Server->ProcessId);
        else
            *(PULONG_PTR)Output = (ULONG_PTR)File->Server->ProcessId;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = Needed;
    return Status;
}

static
NTSTATUS
CdQueryObject(
    _In_ PCD_FILE File,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PCD_NITRO_OBJECT_INFO Info = Irp->AssociatedIrp.SystemBuffer;
    PCD_SERVER Server = File->Server;
    KIRQL OldIrql;

    if (!Info || Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(*Info))
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(Info, sizeof(*Info));
    Info->Kind = File->Kind;
    Info->ServerProcessId = (ULONG64)(ULONG_PTR)Server->ProcessId;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    if (Server->Dead)
        Info->Flags |= CD_NITRO_FLAG_SERVER_DEAD;
    if (CdFindCallerConnectionLocked(Server))
        Info->Flags |= CD_NITRO_FLAG_CONNECTED;
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    Irp->IoStatus.Information = sizeof(*Info);
    return STATUS_SUCCESS;
}

static
NTSTATUS
CdGetInputEvent(
    _In_ PCD_FILE File,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PCD_SERVER Server = File->Server;
    ULONG Needed = sizeof(HANDLE);
    PKEVENT Event;
    HANDLE Handle;
    NTSTATUS Status;
    KIRQL OldIrql;

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
        Needed = sizeof(ULONG);
#endif
    if (!Irp->AssociatedIrp.SystemBuffer ||
        Stack->Parameters.DeviceIoControl.OutputBufferLength < Needed)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    Event = Server->InputEvent;
    if (Event)
        ObReferenceObject(Event);
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    if (!Event)
        return STATUS_NOT_FOUND;

    /* The client may only wait on it */
    Status = ObOpenObjectByPointer(Event,
                                   Irp->RequestorMode == KernelMode ? OBJ_KERNEL_HANDLE : 0,
                                   NULL, SYNCHRONIZE, *ExEventObjectType, KernelMode, &Handle);
    ObDereferenceObject(Event);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Needed == sizeof(ULONG))
        *(PULONG)Irp->AssociatedIrp.SystemBuffer = HandleToULong(Handle);
    else
        *(PHANDLE)Irp->AssociatedIrp.SystemBuffer = Handle;
    Irp->IoStatus.Information = Needed;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CdDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCD_FILE File = Stack->FileObject->FsContext;
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Information = 0;
    if (!File)
        return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    switch (Code)
    {
        /* The server side: only on a server file */
        case IOCTL_CONDRV_READ_IO:
        case IOCTL_CONDRV_COMPLETE_IO:
        case IOCTL_CONDRV_READ_INPUT:
        case IOCTL_CONDRV_WRITE_OUTPUT:
        case IOCTL_CONDRV_SET_SERVER_INFORMATION:
        case IOCTL_CONDRV_ALLOW_VIA_UIACCESS:
            if (File->Kind != CD_KIND_SERVER)
                return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

            if (Code == IOCTL_CONDRV_READ_IO)
            {
                Status = CdServerReadIo(File->Server, Irp, Stack);
                if (Status == STATUS_PENDING)
                    return Status;
                return CdCompleteIrp(Irp, Status, 0);
            }
            if (Code == IOCTL_CONDRV_COMPLETE_IO)
                Status = CdServerCompleteIo(File->Server, Irp, Stack);
            else if (Code == IOCTL_CONDRV_READ_INPUT)
                Status = CdServerTransfer(File->Server, Irp, Stack, TRUE);
            else if (Code == IOCTL_CONDRV_WRITE_OUTPUT)
                Status = CdServerTransfer(File->Server, Irp, Stack, FALSE);
            else if (Code == IOCTL_CONDRV_SET_SERVER_INFORMATION)
                Status = CdSetServerInformation(File->Server, Irp, Stack);
            else
                Status = STATUS_SUCCESS; /* no UIAccess separation on this desktop */
            return CdCompleteIrp(Irp, Status, 0);

        /* The client side */
        case IOCTL_CONDRV_ISSUE_USER_IO:
            if (!CdIsClientKind(File->Kind))
                return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
            return CdIssueUserIo(File, Irp, Stack);

        case IOCTL_CONDRV_GET_SERVER_PID:
            Status = CdGetServerPid(File, Irp, Stack);
            return CdCompleteIrp(Irp, Status, Irp->IoStatus.Information);

        case IOCTL_CONDRV_NITRO_QUERY_OBJECT:
            Status = CdQueryObject(File, Irp, Stack);
            return CdCompleteIrp(Irp, Status, Irp->IoStatus.Information);

        case IOCTL_CONDRV_NITRO_GET_INPUT_EVENT:
            if (!CdIsClientKind(File->Kind))
                return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
            Status = CdGetInputEvent(File, Irp, Stack);
            return CdCompleteIrp(Irp, Status, Irp->IoStatus.Information);

        /* Full-screen display, the broker and the legacy pipe are not provided */
        case IOCTL_CONDRV_DISCONNECT_PIPE:
        case IOCTL_CONDRV_GET_DISPLAY_SIZE:
        case IOCTL_CONDRV_UPDATE_DISPLAY:
        case IOCTL_CONDRV_SET_CURSOR:
        case IOCTL_CONDRV_LAUNCH_SERVER:
        case IOCTL_CONDRV_GET_FONT_SIZE:
            return CdCompleteIrp(Irp, STATUS_NOT_SUPPORTED, 0);

        default:
            return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static
NTSTATUS
NTAPI
CdDispatchUnsupported(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return CdCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

/* INITIALIZATION ************************************************************/

typedef struct _CD_LABEL_SACL
{
    ACL Acl;
    struct
    {
        ACE_HEADER Header;
        ACCESS_MASK Mask;
        SID Sid;
    } Label;
} CD_LABEL_SACL;

/*
 * Console programs run at every integrity level, and a device without a
 * label counts as Medium: a Low process could not open it for write. Label
 * the device Low, no write up, as \Device\Null is.
 */
static
VOID
CdLabelDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    static const CD_LABEL_SACL Sacl =
    {
        { ACL_REVISION, 0, sizeof(CD_LABEL_SACL), 1, 0 },
        {
            { SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0, sizeof(((CD_LABEL_SACL *)0)->Label) },
            SYSTEM_MANDATORY_LABEL_NO_WRITE_UP,
            { SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {SECURITY_MANDATORY_LOW_RID} }
        }
    };
    SECURITY_DESCRIPTOR Sd;
    NTSTATUS Status;

    RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    Status = RtlSetSaclSecurityDescriptor(&Sd, TRUE, (PACL)&Sacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = ObSetSecurityObjectByPointer(DeviceObject, LABEL_SECURITY_INFORMATION, &Sd);
    if (!NT_SUCCESS(Status))
        DPRINT1("ConDrv: the device label could not be set (0x%lx)\n", Status);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(CONDRV_DEVICE_NAME);
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    KeInitializeSpinLock(&CdGlobalLock);
    InitializeListHead(&CdServerList);
    CdInitializeMessages();

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        DriverObject->MajorFunction[i] = CdDispatchUnsupported;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdDispatchCreate;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = CdDispatchCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdDispatchClose;
    DriverObject->MajorFunction[IRP_MJ_READ] = CdDispatchReadWrite;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = CdDispatchReadWrite;
    DriverObject->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = CdDispatchReadWrite;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = CdDispatchDeviceControl;

    Status = IoCreateDevice(DriverObject, 0, &DeviceName, FILE_DEVICE_CONSOLE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ConDrv: IoCreateDevice failed (0x%lx)\n", Status);
        return Status;
    }

    CdLabelDevice(DeviceObject);
    DeviceObject->Flags |= DO_DIRECT_IO;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    CdDeviceObject = DeviceObject;

    /* Servers and clients hold files of the device: it is never unloaded */
    return STATUS_SUCCESS;
}
