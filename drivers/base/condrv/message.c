/*
 * PROJECT:     NitroOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages between console clients and their server
 *
 * A client request (a create, a read, a write, a user-defined call, a close)
 * becomes a message. It waits in the server's queue until the server reads it
 * with READ_IO, stays "in flight" while the server works on it (READ_INPUT,
 * WRITE_OUTPUT) and ends when the server completes it, when the client
 * cancels it or when the server goes away. A message holds the client IRP and
 * the locked client buffers; both are released only with its last reference,
 * so a copy the server is doing never races the completion of the request.
 */

#include "condrv.h"

#define NDEBUG
#include <debug.h>

#ifdef _WIN64
/* Layouts seen by 32-bit processes on a 64-bit system */
typedef struct _CD_IO_DESCRIPTOR32
{
    LUID Identifier;
    ULONG Process;
    ULONG Object;
    ULONG Function;
    ULONG InputSize;
    ULONG OutputSize;
    ULONG Reserved;
} CD_IO_DESCRIPTOR32;

typedef struct _CD_IO_BUFFER_DESCRIPTOR32
{
    ULONG Data;
    ULONG Size;
    ULONG Offset;
} CD_IO_BUFFER_DESCRIPTOR32;

typedef struct _CD_IO_COMPLETE32
{
    LUID Identifier;
    NTSTATUS Status;
    ULONG Information;
    CD_IO_BUFFER_DESCRIPTOR32 Write;
} CD_IO_COMPLETE32;

typedef struct _CD_IO_OPERATION32
{
    LUID Identifier;
    CD_IO_BUFFER_DESCRIPTOR32 Buffer;
} CD_IO_OPERATION32;

typedef struct _CD_CONNECTION_INFORMATION32
{
    ULONG Process;
    ULONG Input;
    ULONG Output;
} CD_CONNECTION_INFORMATION32;
#endif

/* A completion or a transfer request, in the native layout */
typedef struct _CD_CAPTURED_OP
{
    LUID Identifier;
    NTSTATUS Status;
    ULONG_PTR Information;
    PVOID Data;
    ULONG Size;
    ULONG Offset;
} CD_CAPTURED_OP, *PCD_CAPTURED_OP;

static DRIVER_CANCEL CdCancelClientIrp;
static DRIVER_CANCEL CdCancelReadIrp;

/* Message identifiers: a counter, unique for the life of the system and never an address */
static LARGE_INTEGER CdNextIdentifier = { { 1, 0 } };
static KSPIN_LOCK CdIdentifierLock;

/* Bytes of client buffers held by requests that have not ended (CD_MAX_HELD_BYTES) */
static LONG CdHeldBytes;

VOID
CdInitializeMessages(VOID)
{
    KeInitializeSpinLock(&CdIdentifierLock);
}

BOOLEAN
CdHoldBytes(
    _In_ ULONG Bytes)
{
    LONG Old;

    if (!Bytes)
        return TRUE;
    if (Bytes > CD_MAX_HELD_BYTES)
        return FALSE;

    do
    {
        Old = *(volatile LONG *)&CdHeldBytes;
        if ((ULONG)Old > CD_MAX_HELD_BYTES - Bytes)
            return FALSE;
    } while (InterlockedCompareExchange(&CdHeldBytes, Old + (LONG)Bytes, Old) != Old);

    return TRUE;
}

VOID
CdReleaseBytes(
    _In_ ULONG Bytes)
{
    LONG Left;

    if (!Bytes)
        return;
    Left = InterlockedExchangeAdd(&CdHeldBytes, -(LONG)Bytes) - (LONG)Bytes;
    ASSERT(Left >= 0);
    DBG_UNREFERENCED_LOCAL_VARIABLE(Left);
}

PCD_MESSAGE
CdAllocateMessage(
    _In_ PCD_SERVER Server,
    _In_ ULONG Function,
    _In_ ULONG InCount,
    _In_ ULONG OutCount,
    _In_ ULONG InlineSize)
{
    PCD_MESSAGE Message;
    SIZE_T Size;

    ASSERT(InCount + OutCount <= 2 * CD_MAX_BUFFERS);
    ASSERT(InlineSize <= CD_MAX_SERVER_MSG + 64);

    Size = FIELD_OFFSET(CD_MESSAGE, Segments) +
           (InCount + OutCount + 1) * sizeof(CD_SEGMENT) + InlineSize;
    Message = ExAllocatePoolWithTag(NonPagedPool, Size, CD_MSG_TAG);
    if (!Message)
        return NULL;

    RtlZeroMemory(Message, Size);
    InitializeListHead(&Message->Link);
    Message->RefCount = 1;
    Message->State = CD_MSG_NEW;
    Message->Server = Server;
    CdReferenceServer(Server);
    {
        static const LARGE_INTEGER One = { { 1, 0 } };
        LARGE_INTEGER Id = ExInterlockedAddLargeInteger(&CdNextIdentifier, One, &CdIdentifierLock);
        Message->Descriptor.Identifier.LowPart = Id.LowPart;
        Message->Descriptor.Identifier.HighPart = Id.HighPart;
    }
    Message->Descriptor.Function = Function;
    Message->InCount = InCount;
    Message->OutCount = OutCount;
    Message->In = &Message->Segments[0];
    Message->Out = &Message->Segments[InCount];
    Message->Inline = (PUCHAR)&Message->Segments[InCount + OutCount + 1];
    return Message;
}

static
VOID
CdFinishMessage(
    _In_ PCD_MESSAGE Message)
{
    PIRP Irp = Message->Irp;
    ULONG i;

    for (i = 0; i < Message->InCount + Message->OutCount; i++)
    {
        PMDL Mdl = Message->Segments[i].Mdl;
        if (Mdl)
        {
            MmUnlockPages(Mdl);
            IoFreeMdl(Mdl);
        }
    }

    if (Message->CreateFile)
    {
        /* A create: the new file gets its context only on success */
        if (NT_SUCCESS(Message->Status))
        {
            Message->CreateFileObject->FsContext = Message->CreateFile;
            Message->Information = FILE_OPENED;
        }
        else
        {
            CdFreeFile(Message->CreateFile);
            Message->Information = 0;
        }
    }

    if (Irp)
    {
        Irp->IoStatus.Status = Message->Status;
        Irp->IoStatus.Information = NT_SUCCESS(Message->Status) ? Message->Information : 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }

    /* The client buffers are unlocked (ours above, the I/O manager's with the request) */
    CdReleaseBytes(Message->HeldBytes);

    CdDereferenceServer(Message->Server);
    ExFreePoolWithTag(Message, CD_MSG_TAG);
}

VOID
CdReleaseMessage(
    _In_ PCD_MESSAGE Message)
{
    if (InterlockedDecrement(&Message->RefCount) == 0)
        CdFinishMessage(Message);
}

NTSTATUS
CdLockUserBuffer(
    _In_ PCD_SEGMENT Segment,
    _In_ PVOID Buffer,
    _In_ ULONG Size,
    _In_ KPROCESSOR_MODE Mode,
    _In_ LOCK_OPERATION Operation)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PMDL Mdl;

    Segment->Va = NULL;
    Segment->Size = 0;
    Segment->Mdl = NULL;
    if (!Size)
        return STATUS_SUCCESS;
    if (!Buffer)
        return STATUS_INVALID_PARAMETER;

    Mdl = IoAllocateMdl(Buffer, Size, FALSE, FALSE, NULL);
    if (!Mdl)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(Buffer, Size, 1);
        MmProbeAndLockPages(Mdl, Mode, Operation);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        IoFreeMdl(Mdl);
        return Status;
    }

    Segment->Va = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    if (!Segment->Va)
    {
        MmUnlockPages(Mdl);
        IoFreeMdl(Mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Segment->Size = Size;
    Segment->Mdl = Mdl;
    return STATUS_SUCCESS;
}

/* Copies between a stream of segments and a flat buffer; the range is checked by the caller */
static
VOID
CdCopyStream(
    _In_reads_(Count) PCD_SEGMENT Segments,
    _In_ ULONG Count,
    _In_ ULONG Offset,
    _Inout_updates_bytes_(Size) PUCHAR Buffer,
    _In_ ULONG Size,
    _In_ BOOLEAN FromStream)
{
    ULONG i;

    for (i = 0; i < Count && Size; i++)
    {
        ULONG Chunk;

        if (Offset >= Segments[i].Size)
        {
            Offset -= Segments[i].Size;
            continue;
        }

        Chunk = min(Segments[i].Size - Offset, Size);
        if (FromStream)
            RtlCopyMemory(Buffer, Segments[i].Va + Offset, Chunk);
        else
            RtlCopyMemory(Segments[i].Va + Offset, Buffer, Chunk);

        Buffer += Chunk;
        Size -= Chunk;
        Offset = 0;
    }
}

PCD_CONNECTION
CdFindCallerConnectionLocked(
    _In_ PCD_SERVER Server)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PLIST_ENTRY Entry;

    /* The newest connection of the process wins */
    for (Entry = Server->Connections.Blink; Entry != &Server->Connections; Entry = Entry->Blink)
    {
        PCD_CONNECTION Connection = CONTAINING_RECORD(Entry, CD_CONNECTION, ServerLink);
        if (Connection->Live && Connection->Process == Process)
            return Connection;
    }

    return NULL;
}

/* Takes a message out of its list and ends it; the list's reference is left to the caller */
static
VOID
CdRetireLocked(
    _In_ PCD_MESSAGE Message,
    _In_ NTSTATUS Status)
{
    ASSERT(Message->State == CD_MSG_QUEUED || Message->State == CD_MSG_INFLIGHT);

    RemoveEntryList(&Message->Link);
    InitializeListHead(&Message->Link);
    Message->State = CD_MSG_DONE;
    Message->Status = Status;

    /* A cancel routine that is already on its way gets a reference of its own */
    if (Message->Irp && !Message->CreateFile &&
        IoSetCancelRoutine(Message->Irp, NULL) == NULL)
    {
        InterlockedIncrement(&Message->RefCount);
        Message->CancelRef = TRUE;
    }
}

static
VOID
CdWriteDescriptor(
    _In_ PCD_SERVER Server,
    _Out_ PUCHAR Va,
    _In_ PCD_IO_DESCRIPTOR Descriptor,
    _Out_ PULONG Size)
{
#ifdef _WIN64
    if (Server->Server32)
    {
        CD_IO_DESCRIPTOR32 Descriptor32;

        Descriptor32.Identifier = Descriptor->Identifier;
        Descriptor32.Process = (ULONG)Descriptor->Process;
        Descriptor32.Object = (ULONG)Descriptor->Object;
        Descriptor32.Function = Descriptor->Function;
        Descriptor32.InputSize = Descriptor->InputSize;
        Descriptor32.OutputSize = Descriptor->OutputSize;
        Descriptor32.Reserved = 0;
        RtlCopyMemory(Va, &Descriptor32, sizeof(Descriptor32));
        *Size = sizeof(Descriptor32);
        return;
    }
#endif
    RtlCopyMemory(Va, Descriptor, sizeof(*Descriptor));
    ((PCD_IO_DESCRIPTOR)Va)->Reserved = 0;
    *Size = sizeof(*Descriptor);
}

/* Hands the oldest queued message to a waiting READ_IO; returns that IRP to be completed after unlocking */
static
PIRP
CdDeliverLocked(
    _In_ PCD_SERVER Server)
{
    PLIST_ENTRY Entry;
    PCD_MESSAGE Message;
    PIO_STACK_LOCATION Stack;
    PIRP ReadIrp = NULL;
    PUCHAR Va;
    ULONG Length, DescriptorSize, Copy;

    if (IsListEmpty(&Server->Queue))
        return NULL;

    /* Find a READ_IO whose cancellation is not under way */
    for (Entry = Server->ReadIrps.Flink; Entry != &Server->ReadIrps; Entry = Entry->Flink)
    {
        PIRP Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (IoSetCancelRoutine(Irp, NULL) != NULL)
        {
            RemoveEntryList(Entry);
            InitializeListHead(Entry);
            ReadIrp = Irp;
            break;
        }
    }
    if (!ReadIrp)
        return NULL;

    /*
     * The server's buffer is mapped only now: READ_IO requests that wait
     * hold no system address space. The I/O manager unmaps it with the
     * completion. Without a mapping the message waits for the next READ_IO.
     */
    Va = MmGetSystemAddressForMdlSafe(ReadIrp->MdlAddress, NormalPagePriority);
    if (!Va)
    {
        ReadIrp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        ReadIrp->IoStatus.Information = 0;
        return ReadIrp;
    }

    Message = CONTAINING_RECORD(Server->Queue.Flink, CD_MESSAGE, Link);
    Stack = IoGetCurrentIrpStackLocation(ReadIrp);
    Length = Stack->Parameters.DeviceIoControl.OutputBufferLength;

    CdWriteDescriptor(Server, Va, &Message->Descriptor, &DescriptorSize);
    Copy = min(Message->Descriptor.InputSize, Length - DescriptorSize);
    CdCopyStream(Message->In, Message->InCount, 0, Va + DescriptorSize, Copy, TRUE);

    RemoveEntryList(&Message->Link);
    Message->State = CD_MSG_INFLIGHT;
    InsertTailList(&Server->InFlight, &Message->Link);

    ReadIrp->IoStatus.Status = STATUS_SUCCESS;
    ReadIrp->IoStatus.Information = DescriptorSize + Copy;
    return ReadIrp;
}

NTSTATUS
CdSubmitMessage(
    _In_ PCD_MESSAGE Message,
    _In_opt_ PCD_FILE File,
    _In_ BOOLEAN StampCaller)
{
    PCD_SERVER Server = Message->Server;
    PIRP Irp = Message->Irp;
    PIRP ReadIrp;
    NTSTATUS Status;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);

    if (Server->Dead)
    {
        Status = STATUS_PIPE_DISCONNECTED;
        goto Fail;
    }

    if (StampCaller)
    {
        PCD_CONNECTION Connection = CdFindCallerConnectionLocked(Server);

        /* A process with no connection of its own uses the one the handle came from */
        if (!Connection && File && File->Connection && File->Connection->Live &&
            File->Connection->Server == Server)
        {
            Connection = File->Connection;
        }
        if (!Connection)
        {
            Status = STATUS_INVALID_HANDLE;
            goto Fail;
        }

        Message->Descriptor.Process = Connection->ProcessCookie;
        Message->Descriptor.Object = 0;
        if (File)
        {
            if (File->Kind == CD_KIND_INPUT)
                Message->Descriptor.Object = Connection->InputCookie;
            else if (File->Kind == CD_KIND_OUTPUT)
                Message->Descriptor.Object = Connection->OutputCookie;
            else if (File->Kind == CD_KIND_OBJECT)
                Message->Descriptor.Object = File->ObjectCookie;
        }
    }

    if (Irp)
    {
        if (!Message->CreateFile)
        {
            Irp->Tail.Overlay.DriverContext[0] = Message;
            IoSetCancelRoutine(Irp, CdCancelClientIrp);
            if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
            {
                Status = STATUS_CANCELLED;
                goto Fail;
            }
        }
        IoMarkIrpPending(Irp);
    }

    /* The queue takes over the creator's reference */
    Message->State = CD_MSG_QUEUED;
    InsertTailList(&Server->Queue, &Message->Link);
    ReadIrp = CdDeliverLocked(Server);
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    if (ReadIrp)
        IoCompleteRequest(ReadIrp, IO_NO_INCREMENT);
    return STATUS_PENDING;

Fail:
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    Message->Status = Status;
    CdReleaseMessage(Message);
    return Status;
}

static
VOID
NTAPI
CdCancelClientIrp(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PCD_MESSAGE Message = Irp->Tail.Overlay.DriverContext[0];
    PCD_SERVER Server = Message->Server;
    BOOLEAN Release = FALSE;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);
    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    if (Message->State == CD_MSG_QUEUED || Message->State == CD_MSG_INFLIGHT)
    {
        RemoveEntryList(&Message->Link);
        InitializeListHead(&Message->Link);
        Message->State = CD_MSG_DONE;
        Message->Status = STATUS_CANCELLED;
        Release = TRUE;
    }
    else if (Message->CancelRef)
    {
        /* Ended by someone else, who left us a reference */
        Message->CancelRef = FALSE;
        Release = TRUE;
    }
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    if (Release)
        CdReleaseMessage(Message);
}

static
VOID
NTAPI
CdCancelReadIrp(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PCD_FILE File = IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext;
    PCD_SERVER Server = File->Server;
    BOOLEAN Owned = FALSE;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);
    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    if (!IsListEmpty(&Irp->Tail.Overlay.ListEntry))
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        InitializeListHead(&Irp->Tail.Overlay.ListEntry);
        Owned = TRUE;
    }
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    if (Owned)
    {
        Irp->IoStatus.Status = STATUS_CANCELLED;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

/* Moves every waiting READ_IO of an idle server (no client left, nothing queued) to a local list */
static
VOID
CdTakeIdleReadIrpsLocked(
    _In_ PCD_SERVER Server,
    _Inout_ PLIST_ENTRY Irps)
{
    PLIST_ENTRY Entry, Next;

    if (!(Server->Dead || (Server->HadClient && Server->Clients == 0 && IsListEmpty(&Server->Queue))))
        return;

    for (Entry = Server->ReadIrps.Flink; Entry != &Server->ReadIrps; Entry = Next)
    {
        PIRP Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Next = Entry->Flink;
        if (IoSetCancelRoutine(Irp, NULL) != NULL)
        {
            RemoveEntryList(Entry);
            InsertTailList(Irps, Entry);
        }
    }
}

static
VOID
CdCompleteIrpList(
    _Inout_ PLIST_ENTRY Irps,
    _In_ NTSTATUS Status)
{
    while (!IsListEmpty(Irps))
    {
        PLIST_ENTRY Entry = RemoveHeadList(Irps);
        PIRP Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);

        InitializeListHead(Entry);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

VOID
CdFailReadIrpsIfIdle(
    _In_ PCD_SERVER Server)
{
    LIST_ENTRY Irps;
    KIRQL OldIrql;

    InitializeListHead(&Irps);
    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    CdTakeIdleReadIrpsLocked(Server, &Irps);
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    CdCompleteIrpList(&Irps, STATUS_PIPE_DISCONNECTED);
}

static
VOID
CdReleaseMessageList(
    _Inout_ PLIST_ENTRY Messages)
{
    while (!IsListEmpty(Messages))
    {
        PLIST_ENTRY Entry = RemoveHeadList(Messages);
        PCD_MESSAGE Message = CONTAINING_RECORD(Entry, CD_MESSAGE, Link);

        InitializeListHead(Entry);
        CdReleaseMessage(Message);
    }
}

static
VOID
CdRetireListLocked(
    _Inout_ PLIST_ENTRY List,
    _Inout_ PLIST_ENTRY Retired,
    _In_opt_ PFILE_OBJECT FileObject,
    _In_ NTSTATUS Status)
{
    PLIST_ENTRY Entry, Next;

    for (Entry = List->Flink; Entry != List; Entry = Next)
    {
        PCD_MESSAGE Message = CONTAINING_RECORD(Entry, CD_MESSAGE, Link);
        Next = Entry->Flink;

        if (FileObject &&
            (!Message->Irp || Message->CreateFile ||
             IoGetCurrentIrpStackLocation(Message->Irp)->FileObject != FileObject))
        {
            continue;
        }

        CdRetireLocked(Message, Status);
        InsertTailList(Retired, &Message->Link);
    }
}

VOID
CdShutdownServer(
    _In_ PCD_SERVER Server)
{
    LIST_ENTRY Retired, Irps;
    PKEVENT Event;
    KIRQL OldIrql;

    InitializeListHead(&Retired);
    InitializeListHead(&Irps);

    KeAcquireSpinLock(&CdGlobalLock, &OldIrql);
    if (!IsListEmpty(&Server->GlobalLink))
    {
        RemoveEntryList(&Server->GlobalLink);
        InitializeListHead(&Server->GlobalLink);
    }
    KeReleaseSpinLock(&CdGlobalLock, OldIrql);

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    Server->Dead = TRUE;
    CdRetireListLocked(&Server->Queue, &Retired, NULL, STATUS_PIPE_DISCONNECTED);
    CdRetireListLocked(&Server->InFlight, &Retired, NULL, STATUS_PIPE_DISCONNECTED);
    CdTakeIdleReadIrpsLocked(Server, &Irps);
    while (!IsListEmpty(&Server->Connections))
    {
        PCD_CONNECTION Connection =
            CONTAINING_RECORD(RemoveHeadList(&Server->Connections), CD_CONNECTION, ServerLink);
        InitializeListHead(&Connection->ServerLink);
        Connection->Live = FALSE;
    }
    Event = Server->InputEvent;
    Server->InputEvent = NULL;
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    CdReleaseMessageList(&Retired);
    CdCompleteIrpList(&Irps, STATUS_PIPE_DISCONNECTED);
    if (Event)
        ObDereferenceObject(Event);
}

VOID
CdCancelFileMessages(
    _In_ PCD_SERVER Server,
    _In_ PFILE_OBJECT FileObject)
{
    LIST_ENTRY Retired;
    KIRQL OldIrql;

    InitializeListHead(&Retired);
    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    CdRetireListLocked(&Server->Queue, &Retired, FileObject, STATUS_CANCELLED);
    CdRetireListLocked(&Server->InFlight, &Retired, FileObject, STATUS_CANCELLED);
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    CdReleaseMessageList(&Retired);
}

/* Finds an in-flight message of this server and references it */
static
PCD_MESSAGE
CdReferenceInFlight(
    _In_ PCD_SERVER Server,
    _In_ PLUID Identifier)
{
    PLIST_ENTRY Entry;
    PCD_MESSAGE Found = NULL;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    for (Entry = Server->InFlight.Flink; Entry != &Server->InFlight; Entry = Entry->Flink)
    {
        PCD_MESSAGE Message = CONTAINING_RECORD(Entry, CD_MESSAGE, Link);
        if (Message->Descriptor.Identifier.LowPart == Identifier->LowPart &&
            Message->Descriptor.Identifier.HighPart == Identifier->HighPart)
        {
            InterlockedIncrement(&Message->RefCount);
            Found = Message;
            break;
        }
    }
    KeReleaseSpinLock(&Server->Lock, OldIrql);
    return Found;
}

/* Reads a CD_IO_COMPLETE (WithStatus) or a CD_IO_OPERATION from a captured or user buffer */
static
NTSTATUS
CdCaptureOperation(
    _In_ PCD_SERVER Server,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ KPROCESSOR_MODE Mode,
    _In_ BOOLEAN WithStatus,
    _Out_ PCD_CAPTURED_OP Op)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Needed;

    RtlZeroMemory(Op, sizeof(*Op));

#ifdef _WIN64
    if (Server->Server32)
        Needed = WithStatus ? sizeof(CD_IO_COMPLETE32) : sizeof(CD_IO_OPERATION32);
    else
#endif
        Needed = WithStatus ? sizeof(CD_IO_COMPLETE) : sizeof(CD_IO_OPERATION);

    if (!Buffer || Length < Needed)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(Buffer, Needed, sizeof(ULONG));

#ifdef _WIN64
        if (Server->Server32)
        {
            if (WithStatus)
            {
                CD_IO_COMPLETE32 Complete = *(volatile CD_IO_COMPLETE32 *)Buffer;
                Op->Identifier = Complete.Identifier;
                Op->Status = Complete.Status;
                Op->Information = Complete.Information;
                Op->Data = ULongToPtr(Complete.Write.Data);
                Op->Size = Complete.Write.Size;
                Op->Offset = Complete.Write.Offset;
            }
            else
            {
                CD_IO_OPERATION32 Operation = *(volatile CD_IO_OPERATION32 *)Buffer;
                Op->Identifier = Operation.Identifier;
                Op->Data = ULongToPtr(Operation.Buffer.Data);
                Op->Size = Operation.Buffer.Size;
                Op->Offset = Operation.Buffer.Offset;
            }
        }
        else
#endif
        if (WithStatus)
        {
            CD_IO_COMPLETE Complete = *(volatile CD_IO_COMPLETE *)Buffer;
            Op->Identifier = Complete.Identifier;
            Op->Status = Complete.IoStatus.Status;
            Op->Information = Complete.IoStatus.Information;
            Op->Data = Complete.Write.Data;
            Op->Size = Complete.Write.Size;
            Op->Offset = Complete.Write.Offset;
        }
        else
        {
            CD_IO_OPERATION Operation = *(volatile CD_IO_OPERATION *)Buffer;
            Op->Identifier = Operation.Identifier;
            Op->Data = Operation.Buffer.Data;
            Op->Size = Operation.Buffer.Size;
            Op->Offset = Operation.Buffer.Offset;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/* Copies between the server's buffer and a message stream, range-checked */
static
NTSTATUS
CdTransfer(
    _In_ PCD_MESSAGE Message,
    _In_ PCD_CAPTURED_OP Op,
    _In_ KPROCESSOR_MODE Mode,
    _In_ BOOLEAN ToServer)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG StreamSize = ToServer ? Message->Descriptor.InputSize : Message->Descriptor.OutputSize;

    if (!Op->Size)
        return STATUS_SUCCESS;
    if (Op->Offset > StreamSize || Op->Size > StreamSize - Op->Offset || !Op->Data)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (ToServer)
        {
            if (Mode != KernelMode)
                ProbeForWrite(Op->Data, Op->Size, 1);
            CdCopyStream(Message->In, Message->InCount, Op->Offset, Op->Data, Op->Size, TRUE);
        }
        else
        {
            if (Mode != KernelMode)
                ProbeForRead(Op->Data, Op->Size, 1);
            CdCopyStream(Message->Out, Message->OutCount, Op->Offset, Op->Data, Op->Size, FALSE);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/* Records what a successful connect or object creation returned */
static
NTSTATUS
CdPostProcessLocked(
    _In_ PCD_SERVER Server,
    _In_ PCD_MESSAGE Message,
    _In_ PCD_CAPTURED_OP Op)
{
    PCD_FILE File = Message->CreateFile;

    if (!NT_SUCCESS(Op->Status))
        return Op->Status;

    switch (Message->Descriptor.Function)
    {
        case CONSOLE_IO_CONNECT:
        {
            PCD_CONNECTION Connection = File->Connection;
            ULONG Needed;

#ifdef _WIN64
            if (Server->Server32)
            {
                CD_CONNECTION_INFORMATION32 *Info = (PVOID)Message->Out[0].Va;
                Needed = sizeof(*Info);
                Connection->ProcessCookie = Info->Process;
                Connection->InputCookie = Info->Input;
                Connection->OutputCookie = Info->Output;
            }
            else
#endif
            {
                PCD_CONNECTION_INFORMATION Info = (PVOID)Message->Out[0].Va;
                Needed = sizeof(*Info);
                Connection->ProcessCookie = Info->Process;
                Connection->InputCookie = Info->Input;
                Connection->OutputCookie = Info->Output;
            }
            if (Op->Information < Needed)
                return STATUS_UNSUCCESSFUL;

            Connection->Live = TRUE;
            InsertTailList(&Server->Connections, &Connection->ServerLink);
            break;
        }

        case CONSOLE_IO_CREATE_OBJECT:
            File->ObjectCookie = Op->Information;
            break;

        case CONSOLE_IO_RAW_WRITE:
            Message->Information = min(Op->Information, (ULONG_PTR)Message->Descriptor.InputSize);
            break;

        case CONSOLE_IO_RAW_READ:
        case CONSOLE_IO_USER_DEFINED:
            Message->Information = min(Op->Information, (ULONG_PTR)Message->Descriptor.OutputSize);
            break;

        default:
            Message->Information = 0;
            break;
    }

    return Op->Status;
}

/*
 * The status a server answers with becomes the status of the client's
 * request. Some values mean something to the I/O manager itself: a request
 * is not completed STATUS_PENDING (or with the "no status" value), and an
 * open completes as an open or as a failure, never with another success
 * code such as STATUS_REPARSE, which would make the I/O manager parse the
 * name again.
 */
static
BOOLEAN
CdIsServerStatusValid(
    _In_ PCD_MESSAGE Message,
    _In_ NTSTATUS Status)
{
    if (Status == STATUS_PENDING || Status == (NTSTATUS)0xFFFFFFFF)
        return FALSE;
    if (Message->CreateFile && NT_SUCCESS(Status) && Status != STATUS_SUCCESS)
        return FALSE;
    return TRUE;
}

static
NTSTATUS
CdCompleteMessage(
    _In_ PCD_SERVER Server,
    _In_ PCD_CAPTURED_OP Op,
    _In_ KPROCESSOR_MODE Mode)
{
    PCD_MESSAGE Message;
    BOOLEAN Release = FALSE;
    NTSTATUS Status;
    KIRQL OldIrql;

    Message = CdReferenceInFlight(Server, &Op->Identifier);
    if (!Message)
        return STATUS_NOT_FOUND;

    /* Refused before anything is written: the message stays in flight */
    if (!CdIsServerStatusValid(Message, Op->Status))
    {
        CdReleaseMessage(Message);
        return STATUS_INVALID_PARAMETER;
    }

    Status = CdTransfer(Message, Op, Mode, FALSE);
    if (NT_SUCCESS(Status))
    {
        KeAcquireSpinLock(&Server->Lock, &OldIrql);
        if (Message->State == CD_MSG_INFLIGHT)
        {
            NTSTATUS Result = CdPostProcessLocked(Server, Message, Op);
            CdRetireLocked(Message, Result);
            Release = TRUE;
        }
        KeReleaseSpinLock(&Server->Lock, OldIrql);
    }

    if (Release)
        CdReleaseMessage(Message);
    CdReleaseMessage(Message);
    return Status;
}

NTSTATUS
CdServerCompleteIo(
    _In_ PCD_SERVER Server,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    CD_CAPTURED_OP Op;
    NTSTATUS Status;

    Status = CdCaptureOperation(Server,
                                Stack->Parameters.DeviceIoControl.Type3InputBuffer,
                                Stack->Parameters.DeviceIoControl.InputBufferLength,
                                Irp->RequestorMode, TRUE, &Op);
    if (!NT_SUCCESS(Status))
        return Status;

    return CdCompleteMessage(Server, &Op, Irp->RequestorMode);
}

NTSTATUS
CdServerTransfer(
    _In_ PCD_SERVER Server,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ BOOLEAN ToServer)
{
    CD_CAPTURED_OP Op;
    PCD_MESSAGE Message;
    NTSTATUS Status;

    Status = CdCaptureOperation(Server,
                                Stack->Parameters.DeviceIoControl.Type3InputBuffer,
                                Stack->Parameters.DeviceIoControl.InputBufferLength,
                                Irp->RequestorMode, FALSE, &Op);
    if (!NT_SUCCESS(Status))
        return Status;

    Message = CdReferenceInFlight(Server, &Op.Identifier);
    if (!Message)
        return STATUS_NOT_FOUND;

    Status = CdTransfer(Message, &Op, Irp->RequestorMode, ToServer);
    CdReleaseMessage(Message);
    return Status;
}

NTSTATUS
CdServerReadIo(
    _In_ PCD_SERVER Server,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG DescriptorSize;
    LIST_ENTRY Irps;
    NTSTATUS Status;
    PIRP ReadIrp;
    KIRQL OldIrql;

#ifdef _WIN64
    DescriptorSize = Server->Server32 ? sizeof(CD_IO_DESCRIPTOR32) : sizeof(CD_IO_DESCRIPTOR);
#else
    DescriptorSize = sizeof(CD_IO_DESCRIPTOR);
#endif

    /* The reply to the previous message comes first; one the client gave up on is not an error */
    if (InputLength)
    {
        CD_CAPTURED_OP Op;

        Status = CdCaptureOperation(Server, Irp->AssociatedIrp.SystemBuffer, InputLength,
                                    KernelMode, TRUE, &Op);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = CdCompleteMessage(Server, &Op, Irp->RequestorMode);
        if (!NT_SUCCESS(Status) && Status != STATUS_NOT_FOUND)
            return Status;
    }

    if (OutputLength < DescriptorSize || !Irp->MdlAddress)
        return STATUS_BUFFER_TOO_SMALL;

    InitializeListHead(&Irps);

    KeAcquireSpinLock(&Server->Lock, &OldIrql);
    if (Server->Dead)
    {
        KeReleaseSpinLock(&Server->Lock, OldIrql);
        return STATUS_PIPE_DISCONNECTED;
    }

    IoSetCancelRoutine(Irp, CdCancelReadIrp);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
    {
        KeReleaseSpinLock(&Server->Lock, OldIrql);
        return STATUS_CANCELLED;
    }
    IoMarkIrpPending(Irp);
    InsertTailList(&Server->ReadIrps, &Irp->Tail.Overlay.ListEntry);

    ReadIrp = CdDeliverLocked(Server);
    CdTakeIdleReadIrpsLocked(Server, &Irps);
    KeReleaseSpinLock(&Server->Lock, OldIrql);

    if (ReadIrp)
        IoCompleteRequest(ReadIrp, IO_NO_INCREMENT);
    CdCompleteIrpList(&Irps, STATUS_PIPE_DISCONNECTED);
    return STATUS_PENDING;
}
