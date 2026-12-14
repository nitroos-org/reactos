/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"

static BOOLEAN NTAPI Acquire(PVOID Context, BOOLEAN Wait)
{
    REFS_FILE *File = Context;
    if (File->Volume->Gone || !ExAcquireResourceSharedLite(&File->Resource, Wait))
        return FALSE;
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
}

static VOID NTAPI Release(PVOID Context)
{
    REFS_FILE *File = Context;
    IoSetTopLevelIrp(NULL);
    ExReleaseResourceLite(&File->Resource);
}

static BOOLEAN NTAPI Check(PFILE_OBJECT Object, PLARGE_INTEGER Offset, ULONG Length,
                           BOOLEAN Wait, ULONG Key, BOOLEAN Reading, PIO_STATUS_BLOCK Result,
                           PDEVICE_OBJECT Device)
{
    REFS_FILE *File = Object->FsContext;
    LARGE_INTEGER Bytes;
    if (!Reading || !File || File->Raw || File->Entry.is_dir || File->Volume->Gone ||
        (File->Volume->Vpb->RealDevice->Flags & DO_VERIFY_VOLUME))
        return FALSE;
    Bytes.QuadPart = Length;
    return FsRtlFastCheckLockForRead(&File->Locks, Offset, &Bytes, Key, Object, PsGetCurrentProcess());
}

CACHE_MANAGER_CALLBACKS RefsCallbacks = {Acquire, Release, Acquire, Release};
FAST_IO_DISPATCH RefsFastIo = {
    .SizeOfFastIoDispatch = sizeof(FAST_IO_DISPATCH),
    .FastIoCheckIfPossible = Check,
    .FastIoRead = FsRtlCopyRead
};

NTSTATUS RefsMapBuffer(PIRP Irp, ULONG Length, PVOID *Buffer)
{
    NTSTATUS Status = STATUS_SUCCESS;
    if (!Irp->MdlAddress)
    {
        if (Irp->Flags & IRP_BUFFERED_IO)
        {
            *Buffer = Irp->AssociatedIrp.SystemBuffer;
            return *Buffer ? STATUS_SUCCESS : STATUS_INVALID_USER_BUFFER;
        }
        if (!IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, Irp))
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            MmProbeAndLockPages(Irp->MdlAddress, Irp->RequestorMode, IoWriteAccess);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(Irp->MdlAddress);
            Irp->MdlAddress = NULL;
            return Status;
        }
    }
    if (MmGetMdlByteCount(Irp->MdlAddress) < Length)
        return STATUS_INVALID_USER_BUFFER;
    *Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    return *Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* the file's data stream, opened if needed and made the most recently used (REFS_OPEN_STREAMS); the volume gate is held */
static int UseStream(REFS_FILE *File)
{
    REFS_VOLUME *Volume = File->Volume;
    REFS_FILE *Oldest;
    int Error;
    if (File->Stream)
    {
        RemoveEntryList(&File->StreamLink);
        InsertHeadList(&Volume->Streams, &File->StreamLink);
        return 0;
    }
    Error = refs_stream_open(Volume->Namespace, &File->Entry, REFS_S_DATA, NULL, 0, &File->Stream);
    if (Error)
    {
        File->Stream = NULL;
        return Error;
    }
    InsertHeadList(&Volume->Streams, &File->StreamLink);
    if (++Volume->OpenStreams > REFS_OPEN_STREAMS)
    {
        Oldest = CONTAINING_RECORD(Volume->Streams.Blink, REFS_FILE, StreamLink);
        RemoveEntryList(&Oldest->StreamLink);
        Volume->OpenStreams--;
        refs_stream_close(Oldest->Stream);
        Oldest->Stream = NULL;
    }
    return 0;
}

static NTSTATUS Direct(REFS_FILE *File, ULONGLONG Offset, PUCHAR Buffer, ULONG Length)
{
    REFS_VOLUME *Volume = File->Volume;
    int Error = 0;
    while (Length)
    {
        u32 Done = 0, Count = min(Length, 65536);
        ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
        if (Volume->Gone || (Volume->Vpb->RealDevice->Flags & DO_VERIFY_VOLUME))
            Error = -EIO;
        else if (File->Raw)
        {
            Error = refs_dev_read(&Volume->Disk.Device, Offset, Buffer, Count);
            Done = Count;
        }
        else
        {
            Error = UseStream(File);
            if (!Error)
                Error = refs_stream_read(File->Stream, Offset, Buffer, Count, &Done);
        }
        ExReleaseResourceLite(&Volume->Gate);
        if (Error || Done != Count)
            return Error ? RefsStatus(Error) : STATUS_IO_DEVICE_ERROR;
        Offset += Done;
        Buffer += Done;
        Length -= Done;
    }
    return STATUS_SUCCESS;
}

/*
 * A paging read can arrive deep in another driver's stack (a page fault in kernel mode).  The core needs a known amount
 * of stack for its tree walks and decompression, so when less than REFS_CORE_STACK remains, Direct runs on the stack
 * overflow thread of FsRtl and this thread waits for it.  The posted read takes only the volume gate, which no thread
 * holds while it touches memory that could fault into this volume (user buffers are locked before the gate is taken,
 * the core's own memory is backed by the paging file), so the wait cannot deadlock.
 */
#define REFS_CORE_STACK 0x3000

typedef struct
{
    REFS_FILE *File;
    ULONGLONG Offset;
    PUCHAR Buffer;
    ULONG Length;
    NTSTATUS Status;
} POSTED_READ;

static VOID NTAPI PostedRead(PVOID Context, PKEVENT Event)
{
    POSTED_READ *Read = Context;
    Read->Status = Direct(Read->File, Read->Offset, Read->Buffer, Read->Length);
    KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS PagingDirect(REFS_FILE *File, ULONGLONG Offset, PUCHAR Buffer, ULONG Length)
{
    POSTED_READ Read = {File, Offset, Buffer, Length, STATUS_UNSUCCESSFUL};
    KEVENT Event;
    if (IoGetRemainingStackSize() >= REFS_CORE_STACK)
        return Direct(File, Offset, Buffer, Length);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    FsRtlPostStackOverflow(&Read, &Event, PostedRead);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    return Read.Status;
}

NTSTATUS RefsRead(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT Object = Stack->FileObject;
    ULONG Length = Stack->Parameters.Read.Length, Count;
    LARGE_INTEGER Offset = Stack->Parameters.Read.ByteOffset;
    LONGLONG Size = File->Header.FileSize.QuadPart;
    BOOLEAN Paging = BooleanFlagOn(Irp->Flags, IRP_PAGING_IO);
    NTSTATUS Status;
    PVOID Buffer;
    if (File->Entry.is_dir || (Stack->MinorFunction & IRP_MN_MDL))
        return STATUS_INVALID_DEVICE_REQUEST;
    if (Offset.QuadPart == -2 && (Object->Flags & FO_SYNCHRONOUS_IO))
        Offset = Object->CurrentByteOffset;
    if (Offset.QuadPart < 0)
        return STATUS_INVALID_PARAMETER;
    if (!Length)
        return STATUS_SUCCESS;
    if (!Paging && !FsRtlCheckLockForReadAccess(&File->Locks, Irp))
        return STATUS_FILE_LOCK_CONFLICT;
    if (Offset.QuadPart >= Size)
        return STATUS_END_OF_FILE;
    Count = min(Size - Offset.QuadPart, Length);
    Status = RefsMapBuffer(Irp, Paging ? Length : Count, &Buffer);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Paging || (Irp->Flags & IRP_NOCACHE) || File->Raw)
    {
        Status = Paging ? PagingDirect(File, Offset.QuadPart, Buffer, Count) : Direct(File, Offset.QuadPart, Buffer, Count);
        if (NT_SUCCESS(Status))
        {
            if (Paging && Count < Length)
                RtlZeroMemory((PUCHAR)Buffer + Count, Length - Count);
            Irp->IoStatus.Information = Paging ? Length : Count;
        }
        else
            RtlZeroMemory(Buffer, Paging ? Length : Count);
    }
    else
    {
        ExAcquireResourceSharedLite(&File->Resource, TRUE);
        _SEH2_TRY
        {
            if (!Object->PrivateCacheMap)
                CcInitializeCacheMap(Object, (PCC_FILE_SIZES)&File->Header.AllocationSize,
                                     FALSE, &RefsCallbacks, File);
            Status = CcCopyRead(Object, &Offset, Count, TRUE, Buffer, &Irp->IoStatus) ?
                     Irp->IoStatus.Status : STATUS_IO_DEVICE_ERROR;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            Irp->IoStatus.Information = 0;
        }
        _SEH2_END;
        ExReleaseResourceLite(&File->Resource);
    }
    if (!Paging && NT_SUCCESS(Status) && (Object->Flags & FO_SYNCHRONOUS_IO))
        Object->CurrentByteOffset.QuadPart = Offset.QuadPart + Irp->IoStatus.Information;
    return Status;
}
