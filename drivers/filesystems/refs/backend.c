/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "backend.h"

/*
 * The core's memory and the front end's buffers are paged: the core runs only at PASSIVE_LEVEL or APC_LEVEL (requests and
 * paging reads), holds no spin lock, and is never called from a completion routine.  What is touched at DISPATCH_LEVEL or
 * holds dispatcher objects comes from RefsAllocNonPaged: a disk request (its event and its release in the completion
 * routine) and a file (its resources, byte-range locks and section pointers, used by the cache and memory managers).
 * refs_free frees either kind.
 */
void *refs_alloc(size_t Size)
{
    if (!Size || Size > REFS_ALLOC_MAX)
        return NULL;
    return ExAllocatePoolWithTag(PagedPool, Size, REFS_TAG);
}

void *RefsAllocNonPaged(size_t Size)
{
    void *Buffer;
    if (!Size || Size > REFS_ALLOC_MAX)
        return NULL;
    Buffer = ExAllocatePoolWithTag(NonPagedPool, Size, REFS_TAG);
    if (Buffer)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}

void *refs_zalloc(size_t Size)
{
    void *Buffer = refs_alloc(Size);
    if (Buffer)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}

void refs_free(void *Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, REFS_TAG);
}

void refs_log(enum refs_log_level Level, const char *Format, ...) {}
void refs_log_ratelimited(enum refs_log_level Level, const char *Format, ...) {}

NTSTATUS RefsStatus(int Error)
{
    switch (Error)
    {
        case 0: return STATUS_SUCCESS;
        case -ENOMEM: return STATUS_INSUFFICIENT_RESOURCES;
        case -ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
        case -ENOTDIR: return STATUS_NOT_A_DIRECTORY;
        case -EISDIR: return STATUS_FILE_IS_A_DIRECTORY;
        case -ENAMETOOLONG: return STATUS_NAME_TOO_LONG;
        case -EOPNOTSUPP: return STATUS_NOT_SUPPORTED;
        case -EACCES: return STATUS_ACCESS_DENIED;
        case -EIO: case -EBADMSG: return STATUS_IO_DEVICE_ERROR;
        default: return STATUS_FILE_CORRUPT_ERROR;
    }
}

typedef struct
{
    KEVENT Event;
    LONG References;
    IO_STATUS_BLOCK Result;
    PDEVICE_OBJECT Target;
    PETHREAD Thread;
    PUCHAR Data;
} DISK_REQUEST;

static VOID ReleaseRequest(DISK_REQUEST *Request)
{
    if (!InterlockedDecrement(&Request->References))
    {
        ObDereferenceObject(Request->Thread);
        ObDereferenceObject(Request->Target);
        ExFreePoolWithTag(Request->Data, REFS_IO_TAG);
        ExFreePoolWithTag(Request, REFS_TAG);
    }
}

static NTSTATUS NTAPI CompleteDiskRead(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    DISK_REQUEST *Request = Context;
    Request->Result = Irp->IoStatus;
    if (Irp->MdlAddress)
        IoFreeMdl(Irp->MdlAddress);
    IoFreeIrp(Irp);
    KeSetEvent(&Request->Event, IO_NO_INCREMENT, FALSE);
    ReleaseRequest(Request);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS DiskRequest(PDEVICE_OBJECT Target, ULONG Control, ULONGLONG Offset,
                            ULONG Length, ULONG Skip, PVOID Buffer, ULONG Count)
{
    DISK_REQUEST *Request;
    PIRP Irp;
    PIO_STACK_LOCATION Stack;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (Control && Control != IOCTL_DISK_GET_LENGTH_INFO && Control != IOCTL_DISK_GET_DRIVE_GEOMETRY)
        return STATUS_INVALID_DEVICE_REQUEST;
    Request = RefsAllocNonPaged(sizeof(*Request));
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;
    Request->Data = ExAllocatePoolWithTag(NonPagedPool, max(PAGE_SIZE, Length), REFS_IO_TAG);
    if (!Request->Data)
    {
        ExFreePoolWithTag(Request, REFS_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeInitializeEvent(&Request->Event, NotificationEvent, FALSE);
    Request->Target = Target;
    Request->Thread = PsGetCurrentThread();
    ObReferenceObject(Target);
    ObReferenceObject(Request->Thread);
    Request->References = 1;
    Irp = IoAllocateIrp(Target->StackSize, FALSE);
    if (!Irp)
    {
        ReleaseRequest(Request);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Irp->Tail.Overlay.Thread = Request->Thread;
    Irp->RequestorMode = KernelMode;
    Irp->UserBuffer = Request->Data;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->Flags = SL_OVERRIDE_VERIFY_VOLUME;
    if (Control)
    {
        Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
        Stack->Parameters.DeviceIoControl.IoControlCode = Control;
        Stack->Parameters.DeviceIoControl.OutputBufferLength = Length;
        Irp->AssociatedIrp.SystemBuffer = Request->Data;
        Irp->Flags = IRP_BUFFERED_IO;
    }
    else
    {
        Stack->MajorFunction = IRP_MJ_READ;
        Stack->Parameters.Read.ByteOffset.QuadPart = Offset;
        Stack->Parameters.Read.Length = Length;
        Irp->Flags = IRP_READ_OPERATION | IRP_NOCACHE;
        if (Target->Flags & DO_BUFFERED_IO)
        {
            Irp->AssociatedIrp.SystemBuffer = Request->Data;
            Irp->Flags |= IRP_BUFFERED_IO;
        }
        else if (Target->Flags & DO_DIRECT_IO)
        {
            if (!IoAllocateMdl(Request->Data, Length, FALSE, FALSE, Irp))
            {
                IoFreeIrp(Irp);
                ReleaseRequest(Request);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            MmBuildMdlForNonPagedPool(Irp->MdlAddress);
        }
    }
    Request->References++;
    IoSetCompletionRoutine(Irp, CompleteDiskRead, Request, TRUE, TRUE, TRUE);
    IoCallDriver(Target, Irp);
    Timeout.QuadPart = -15LL * 10000000;
    Status = KeWaitForSingleObject(&Request->Event, Executive, KernelMode, FALSE, &Timeout);
    if (Status == STATUS_TIMEOUT)
        Status = STATUS_IO_TIMEOUT;
    else if (Status == STATUS_SUCCESS)
    {
        Status = Request->Result.Status;
        if (NT_SUCCESS(Status) && Request->Result.Information != Length)
            Status = STATUS_DEVICE_DATA_ERROR;
        if (NT_SUCCESS(Status))
            RtlCopyMemory(Buffer, Request->Data + Skip, Count);
    }
    ReleaseRequest(Request);
    return Status;
}

static int Transfer(void *Target, u64 Offset, u32 Length, u32 Skip, void *Buffer, u32 Count)
{
    NTSTATUS Status = DiskRequest(Target, 0, Offset, Length, Skip, Buffer, Count);
    return NT_SUCCESS(Status) ? 0 : -EIO;
}

NTSTATUS RefsInitDisk(REFS_DISK *Disk, PDEVICE_OBJECT Target)
{
    GET_LENGTH_INFORMATION Size;
    DISK_GEOMETRY Geometry;
    if (!NT_SUCCESS(DiskRequest(Target, IOCTL_DISK_GET_DRIVE_GEOMETRY, 0,
                                sizeof(Geometry), 0, &Geometry, sizeof(Geometry))) ||
        (Geometry.BytesPerSector != 512 && Geometry.BytesPerSector != 4096) ||
        !NT_SUCCESS(DiskRequest(Target, IOCTL_DISK_GET_LENGTH_INFO, 0,
                                sizeof(Size), 0, &Size, sizeof(Size))) ||
        Size.Length.QuadPart < 4096)
        return STATUS_UNRECOGNIZED_VOLUME;
    Disk->Device.ops = &RefsDeviceOps;
    Disk->Device.size = Size.Length.QuadPart;
    Disk->Device.priv = Disk;
    Disk->Target = Target;
    Disk->Sector = Geometry.BytesPerSector;
    Disk->Transfer = Transfer;
    return STATUS_SUCCESS;
}
