/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"
#include <ntddstor.h>
#include <mountdev.h>
#include <ntddvol.h>
#include <wdmsec.h>

static PDEVICE_OBJECT ControlDevice;
static UNICODE_STRING ServiceKey;

/*
 * The driver comes and goes with the "ReFS (read-only, beta)" entry of Optional Features. Turning the entry off deletes the
 * service: the key goes at once, or, if the service manager reports the driver as running, the service is set to Start = 4
 * and its key goes at the next restart. A file system driver is not unloaded while the system runs. fs_rec already leaves a
 * volume unrecognised then; a driver that is still loaded must not take new volumes either. Volumes mounted before stay
 * until they are dismounted or removed. Turning the entry on again brings the key back and mounting resumes.
 * Runs at the start of every mount request this driver gets while it is loaded (IRP_MN_MOUNT_VOLUME on the control device:
 * PASSIVE_LEVEL, in the thread whose open or access made the I/O manager mount the volume, inside FsRtlEnterFileSystem):
 * one ZwOpenKey and one ZwQueryValueKey, before the boot record is read.
 */
static BOOLEAN ServiceRemoved(VOID)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Value = RTL_CONSTANT_STRING(L"Start");
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    HANDLE Key;
    ULONG Length;
    NTSTATUS Status;

    PAGED_CODE();
    InitializeObjectAttributes(&Attributes, &ServiceKey, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes)))
        return TRUE;
    Status = ZwQueryValueKey(Key, &Value, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
    ZwClose(Key);
    /* A key or a start value that cannot be read counts as removed: the volume is left alone, nothing else happens */
    return !NT_SUCCESS(Status) || Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG) ||
           *(PULONG)Info->Data == SERVICE_DISABLED;
}

/*
 * The last step of a volume, on the failure path of Mount and after the last reference at teardown: everything Mount took is
 * released here and only here, the target device reference (taken once RefsInitDisk has succeeded) included.  The device
 * extension holds the volume, so the target is read before the device goes.
 */
static VOID Destroy(REFS_VOLUME *Volume)
{
    PDEVICE_OBJECT Target = Volume->Disk.Target, Real = Volume->Real;
    refs_ns_close(Volume->Namespace);
    refs_volume_close(Volume->Core);
    if (Volume->NotifySync)
        FsRtlNotifyUninitializeSync(&Volume->NotifySync);
    ExDeleteResourceLite(&Volume->Gate);
    if (Volume->Spare)
        ExFreePool(Volume->Spare);
    if (Volume->Reaper)
        IoFreeWorkItem(Volume->Reaper);
    IoDeleteDevice(Volume->Device);
    if (Target)
        ObDereferenceObject(Target);
    /* Last: the real device may go with this reference, and with it the spare VPB Dismount gave it (IopDeleteDevice). */
    if (Real)
        ObDereferenceObject(Real);
}

/*
 * Teardown, driven by references only (no timer, no polling).  A volume goes once it is unpinned (dismounted, every file
 * object closed, no request inside the driver) and the VPB holds no reference but the one Mount took.  The I/O manager drops
 * a file object's VPB reference before it sends IRP_MJ_CLOSE, so after the last close that is normally true at once.  An open
 * that took the VPB before the dismount swapped it out still holds a reference until its create has come back: such a volume
 * waits on the retired list and is looked at again on the next mount request, as fastfat and cdfs look at their dismounted
 * volumes when a mount comes in.  The VPB itself goes as cdfs leaves it: freed here when it was swapped out and this was its
 * last reference, else left to the I/O manager (IopDereferenceVpbAndFree frees a swapped-out VPB at its last reference).
 */
static LIST_ENTRY RetiredVolumes;
static KSPIN_LOCK RetiredLock;

static BOOLEAN Release(REFS_VOLUME *Volume)
{
    PVPB Vpb = Volume->Vpb;
    KIRQL Level;
    BOOLEAN Ready, Free = FALSE;

    IoAcquireVpbSpinLock(&Level);
    Ready = !Volume->Pins && Vpb->ReferenceCount == 1;
    if (Ready)
    {
        Vpb->ReferenceCount--;
        if (Vpb->RealDevice->Vpb == Vpb)
        {
            /* not swapped out (no spare was needed): the device keeps its VPB, unmounted, for the next mount */
            Vpb->DeviceObject = NULL;
            Vpb->Flags &= ~(VPB_MOUNTED | VPB_LOCKED);
        }
        else
            Free = !(Vpb->Flags & VPB_PERSISTENT);
    }
    IoReleaseVpbSpinLock(Level);
    if (!Ready)
        return FALSE;
    if (Free)
        ExFreePool(Vpb);
    Destroy(Volume);
    return TRUE;
}

/* The volumes the reaper could not release yet, at the next mount request: each is released or put back. */
static VOID ReleaseRetired(VOID)
{
    LIST_ENTRY Batch, *Link;
    KIRQL Level;

    InitializeListHead(&Batch);
    KeAcquireSpinLock(&RetiredLock, &Level);
    while (!IsListEmpty(&RetiredVolumes))
        InsertTailList(&Batch, RemoveHeadList(&RetiredVolumes));
    KeReleaseSpinLock(&RetiredLock, Level);
    while (!IsListEmpty(&Batch))
    {
        Link = RemoveHeadList(&Batch);
        if (!Release(CONTAINING_RECORD(Link, REFS_VOLUME, Retired)))
        {
            KeAcquireSpinLock(&RetiredLock, &Level);
            InsertTailList(&RetiredVolumes, Link);
            KeReleaseSpinLock(&RetiredLock, Level);
        }
    }
}

/* Queued once, when the volume became unpinned (RefsUnpin); the work item holds the device until it returns. */
static VOID NTAPI Reap(PDEVICE_OBJECT Device, PVOID Context)
{
    REFS_VOLUME *Volume = Context;
    KIRQL Level;

    UNREFERENCED_PARAMETER(Device);
    if (Release(Volume))
        return;
    KeAcquireSpinLock(&RetiredLock, &Level);
    InsertTailList(&RetiredVolumes, &Volume->Retired);
    KeReleaseSpinLock(&RetiredLock, Level);
}

VOID RefsUnpin(REFS_VOLUME *Volume)
{
    if (!InterlockedDecrement(&Volume->Pins) && !InterlockedExchange(&Volume->Queued, 1))
        IoQueueWorkItem(Volume->Reaper, Reap, DelayedWorkQueue, Volume);
}

static NTSTATUS Mount(PIO_STACK_LOCATION Stack)
{
    PVPB Vpb = Stack->Parameters.MountVolume.Vpb;
    PDEVICE_OBJECT Target = Stack->Parameters.MountVolume.DeviceObject, Device;
    REFS_VOLUME *Volume;
    WCHAR Label[REFS_LABEL_MAX_UNITS];
    u32 Units = 0;
    NTSTATUS Status;
    KIRQL Level;
    int Error;

    if (ServiceRemoved())
        return STATUS_UNRECOGNIZED_VOLUME;
    Status = IoCreateDevice(ControlDevice->DriverObject, sizeof(*Volume), NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_READ_ONLY_DEVICE, FALSE, &Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Volume = Device->DeviceExtension;
    Volume->Device = Device;
    Volume->Vpb = Vpb;
    Volume->Pins = 1;
    InitializeListHead(&Volume->Files);
    InitializeListHead(&Volume->Notifications);
    InitializeListHead(&Volume->Streams);
    ExInitializeResourceLite(&Volume->Gate);
    Status = RefsInitDisk(&Volume->Disk, Target);
    if (!NT_SUCCESS(Status))
        goto Fail;
    /* Held for the life of the volume: every disk request and the PnP pass-down use it; Destroy releases it once. */
    ObReferenceObject(Target);
    /*
     * The real device too: Dismount and Release read and write its VPB pointer, and a removed disk can be deleted before the
     * volume hears of the removal.  Its delete routine then runs at Destroy, after the spare VPB is in place, and frees it.
     */
    Volume->Real = Vpb->RealDevice;
    ObReferenceObject(Volume->Real);
    Error = refs_volume_open(&Volume->Disk.Device, NULL, &Volume->Core);
    if (!Error)
        Error = refs_ns_open(Volume->Core, &Volume->Namespace);
    if (Error || Volume->Core->vbr.sector_size != Volume->Disk.Sector)
    {
        Status = Error == -ENOMEM ? STATUS_INSUFFICIENT_RESOURCES : STATUS_UNRECOGNIZED_VOLUME;
        goto Fail;
    }
    Volume->Spare = ExAllocatePoolWithTag(NonPagedPool, sizeof(VPB), ' BPV');
    Volume->Reaper = IoAllocateWorkItem(Device);
    if (!Volume->Spare || !Volume->Reaper)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    RtlZeroMemory(Volume->Spare, sizeof(VPB));
    Volume->Spare->Type = IO_TYPE_VPB;
    Volume->Spare->Size = sizeof(VPB);
    Volume->Spare->RealDevice = Vpb->RealDevice;
    _SEH2_TRY
    {
        FsRtlNotifyInitializeSync(&Volume->NotifySync);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Fail;
    /*
     * No label row (-ENOENT) or a version without one (-EOPNOTSUPP) is an empty label.  Both copies of the label table
     * damaged is reported on the debug port and also mounts with an empty label: the label is the one thing on the
     * volume that no read depends on, and every file read still meets its own errors.
     */
    Error = refs_volume_label(Volume->Core, (u8 *)Label, &Units);
    if (Error)
    {
        if (Error != -ENOENT && Error != -EOPNOTSUPP)
            DbgPrint("ReFS: volume label unreadable (%d), mounted without it\n", Error);
        Units = 0;
    }
    Vpb->VolumeLabelLength = min(Units * sizeof(WCHAR), sizeof(Vpb->VolumeLabel));
    RtlCopyMemory(Vpb->VolumeLabel, Label, Vpb->VolumeLabelLength);
    Vpb->SerialNumber = (ULONG)Volume->Core->vbr.serial;
    Device->StackSize = Target->StackSize + 1;
    Device->AlignmentRequirement = Target->AlignmentRequirement;
    Device->SectorSize = (USHORT)Volume->Disk.Sector;
    IoAcquireVpbSpinLock(&Level);
    Vpb->ReferenceCount++;
    Vpb->DeviceObject = Device;
    IoReleaseVpbSpinLock(Level);
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    /*
     * The I/O manager referenced the target before it called us and leaves that reference to a file system whose mount
     * succeeds (it drops it itself only on failure).  The volume holds its own reference, so the I/O manager's goes now:
     * kept, it pinned the disk device, and with it the disk's VPB, for ever after the disk was removed.
     */
    ObDereferenceObject(Target);
    DbgPrint("ReFS: %u.%u read-only, checkpoint %I64u, no log replay\n",
             Volume->Core->vbr.major, Volume->Core->vbr.minor, Volume->Core->ck.clock);
    return STATUS_SUCCESS;
Fail:
    Destroy(Volume);
    return Status;
}

static VOID Dismount(REFS_VOLUME *Volume)
{
    KIRQL Level;
    PVPB Old = Volume->Vpb;
    if (Volume->Gone)
        return;
    Volume->Gone = TRUE;
    IoAcquireVpbSpinLock(&Level);
    if (Old->RealDevice->Vpb == Old)
    {
        Volume->Spare->Flags = Old->Flags & VPB_REMOVE_PENDING;
        Old->RealDevice->Vpb = Volume->Spare;
        Volume->Spare = NULL;
    }
    IoReleaseVpbSpinLock(Level);
    RefsUnpin(Volume);
}

static NTSTATUS FsControl(REFS_VOLUME *Volume, REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    ULONG Code = Stack->Parameters.FileSystemControl.FsControlCode;
    REFS_HANDLE *Handle = Stack->FileObject ? Stack->FileObject->FsContext2 : NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    if (Stack->MinorFunction == IRP_MN_VERIFY_VOLUME)
    {
        ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
        Dismount(Volume);
        ExReleaseResourceLite(&Volume->Gate);
        RefsPurgeFiles(Volume);
        return STATUS_WRONG_VOLUME;
    }
    if (!File || Stack->MinorFunction != IRP_MN_USER_FS_REQUEST)
        return STATUS_INVALID_DEVICE_REQUEST;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    switch (Code)
    {
        case FSCTL_IS_VOLUME_MOUNTED:
            break;
        case FSCTL_GET_REPARSE_POINT:
            Status = RefsReparse(Volume, &File->Entry, Irp, Stack->Parameters.FileSystemControl.OutputBufferLength, FALSE);
            break;
        /* Lock, unlock and dismount: a raw volume handle with manage-volume access only (RefsManageVolume). */
        case FSCTL_LOCK_VOLUME:
            if (!File->Raw || !Handle || !Handle->ManageVolume || Volume->Handles != 1 || Volume->LockOwner)
                Status = STATUS_ACCESS_DENIED;
            else
                Volume->LockOwner = Stack->FileObject;
            break;
        case FSCTL_UNLOCK_VOLUME:
            if (!File->Raw || !Handle || !Handle->ManageVolume)
                Status = STATUS_ACCESS_DENIED;
            else if (Volume->LockOwner != Stack->FileObject)
                Status = STATUS_NOT_LOCKED;
            else
                Volume->LockOwner = NULL;
            break;
        case FSCTL_DISMOUNT_VOLUME:
            if (!File->Raw || !Handle || !Handle->ManageVolume ||
                (Volume->LockOwner && Volume->LockOwner != Stack->FileObject))
                Status = STATUS_ACCESS_DENIED;
            else
                Dismount(Volume);
            break;
        case FSCTL_GET_COMPRESSION:
            if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(USHORT))
                Status = STATUS_BUFFER_TOO_SMALL;
            else
            {
                *(PUSHORT)Irp->AssociatedIrp.SystemBuffer = COMPRESSION_FORMAT_NONE;
                Irp->IoStatus.Information = sizeof(USHORT);
            }
            break;
        /* fsutil dirty query: the volume is never written, so it is never dirty (no log replay either) */
        case FSCTL_IS_VOLUME_DIRTY:
            if (!File->Raw)
                Status = STATUS_INVALID_PARAMETER;
            else if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(ULONG))
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                *(PULONG)Irp->AssociatedIrp.SystemBuffer = 0;
                Irp->IoStatus.Information = sizeof(ULONG);
            }
            break;
        /* No object IDs are read from the volume: the answer NTFS gives for a file without one */
        case FSCTL_GET_OBJECT_ID:
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            break;
        /* As ntfsng: oplocks are never granted, callers fall back to uncached sharing */
        case FSCTL_REQUEST_OPLOCK_LEVEL_1:
        case FSCTL_REQUEST_OPLOCK_LEVEL_2:
        case FSCTL_REQUEST_BATCH_OPLOCK:
        case FSCTL_REQUEST_FILTER_OPLOCK:
            Status = STATUS_OPLOCK_NOT_GRANTED;
            break;
        case FSCTL_OPLOCK_BREAK_ACKNOWLEDGE:
        case FSCTL_OPBATCH_ACK_CLOSE_PENDING:
        case FSCTL_OPLOCK_BREAK_NOTIFY:
        case FSCTL_OPLOCK_BREAK_ACK_NO_2:
            Status = STATUS_INVALID_OPLOCK_PROTOCOL;
            break;
        /* Requests that would change the volume: what ntfsng answers on a read-only volume */
        case FSCTL_SET_COMPRESSION:
        case FSCTL_SET_REPARSE_POINT:
        case FSCTL_DELETE_REPARSE_POINT:
        case FSCTL_SET_SPARSE:
        case FSCTL_SET_ZERO_DATA:
        case FSCTL_MARK_VOLUME_DIRTY:
        case FSCTL_SET_OBJECT_ID:
        case FSCTL_SET_OBJECT_ID_EXTENDED:
        case FSCTL_DELETE_OBJECT_ID:
        case FSCTL_CREATE_OR_GET_OBJECT_ID:
        case FSCTL_EXTEND_VOLUME:
        case FSCTL_MOVE_FILE:
        case FSCTL_MARK_HANDLE:
        case FSCTL_SET_ENCRYPTION:
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            break;
        /* Anything else is not known to this driver: ntfsng's answer to an unknown request */
        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    ExReleaseResourceLite(&Volume->Gate);
    if (Code == FSCTL_DISMOUNT_VOLUME && NT_SUCCESS(Status))
        RefsPurgeFiles(Volume);
    return Status;
}

/*
 * Device controls on a volume handle that only read: the disk below answers them (geometry, partition, device number,
 * the mount manager's queries).  Nothing that changes the disk or the medium is passed down.
 */
static BOOLEAN ReadOnlyIoctl(ULONG Code)
{
    switch (Code)
    {
        case IOCTL_DISK_GET_DRIVE_GEOMETRY:
        case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX:
        case IOCTL_DISK_GET_LENGTH_INFO:
        case IOCTL_DISK_GET_PARTITION_INFO:
        case IOCTL_DISK_GET_PARTITION_INFO_EX:
        case IOCTL_DISK_GET_DRIVE_LAYOUT:
        case IOCTL_DISK_GET_DRIVE_LAYOUT_EX:
        case IOCTL_DISK_GET_MEDIA_TYPES:
        case IOCTL_DISK_GET_CACHE_INFORMATION:
        case IOCTL_DISK_IS_WRITABLE:
        case IOCTL_DISK_CHECK_VERIFY:
        case IOCTL_STORAGE_CHECK_VERIFY:
        case IOCTL_STORAGE_CHECK_VERIFY2:
        case IOCTL_STORAGE_GET_DEVICE_NUMBER:
        case IOCTL_STORAGE_GET_HOTPLUG_INFO:
        case IOCTL_STORAGE_GET_MEDIA_TYPES:
        case IOCTL_STORAGE_GET_MEDIA_TYPES_EX:
        case IOCTL_STORAGE_QUERY_PROPERTY:
        case IOCTL_MOUNTDEV_QUERY_DEVICE_NAME:
        case IOCTL_MOUNTDEV_QUERY_UNIQUE_ID:
        case IOCTL_MOUNTDEV_QUERY_STABLE_GUID:
        case IOCTL_MOUNTDEV_QUERY_SUGGESTED_LINK_NAME:
        case IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS:
        case IOCTL_VOLUME_IS_CLUSTERED:
            return TRUE;
    }
    return FALSE;
}

/*
 * IRP_MJ_DEVICE_CONTROL.  A volume handle passes the read-only controls above to the disk, also after a dismount, as a
 * dismounted volume handle stays usable for them; any other control is refused: write protected when its code asks for
 * write access, else unknown.  A file or directory handle gets STATUS_INVALID_PARAMETER as on ntfsng (kernel32 takes a
 * directory whose handle answers IOCTL_MOUNTDEV_QUERY_DEVICE_NAME for a volume root).  *Passed: the disk completes it.
 */
static NTSTATUS DeviceControl(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Passed)
{
    REFS_FILE *File = Stack->FileObject ? Stack->FileObject->FsContext : NULL;
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    *Passed = FALSE;
    if (!File)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!File->Raw)
        return STATUS_INVALID_PARAMETER;
    if (!ReadOnlyIoctl(Code))
        return (((Code >> 14) & 3) & FILE_WRITE_ACCESS) ? STATUS_MEDIA_WRITE_PROTECTED : STATUS_INVALID_DEVICE_REQUEST;
    *Passed = TRUE;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Volume->Disk.Target, Irp);
}

static NTSTATUS Pnp(REFS_VOLUME *Volume, UCHAR Minor)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ExAcquireResourceExclusiveLite(&Volume->Gate, TRUE);
    if (Minor == IRP_MN_QUERY_REMOVE_DEVICE)
    {
        if (!IsListEmpty(&Volume->Files))
            Status = STATUS_DEVICE_BUSY;
        else
            Volume->Removing = TRUE;
    }
    else if (Minor == IRP_MN_CANCEL_REMOVE_DEVICE)
        Volume->Removing = FALSE;
    else if (Minor == IRP_MN_REMOVE_DEVICE || Minor == IRP_MN_SURPRISE_REMOVAL)
        Dismount(Volume);
    ExReleaseResourceLite(&Volume->Gate);
    if (Volume->Gone)
        RefsPurgeFiles(Volume);
    return Status;
}

static NTSTATUS Request(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT Object = Stack->FileObject;
    REFS_FILE *File = Object ? Object->FsContext : NULL;
    switch (Stack->MajorFunction)
    {
        case IRP_MJ_CLOSE:
            if (File)
                RefsClose(Volume, Object);
            return STATUS_SUCCESS;
        case IRP_MJ_CLEANUP:
            if (File)
                RefsCleanup(Volume, Irp, Object);
            return STATUS_SUCCESS;
        case IRP_MJ_SHUTDOWN:
        case IRP_MJ_FLUSH_BUFFERS:
            return STATUS_SUCCESS;
        case IRP_MJ_WRITE:
        case IRP_MJ_SET_INFORMATION:
        case IRP_MJ_SET_VOLUME_INFORMATION:
        case IRP_MJ_SET_EA:
        case IRP_MJ_SET_SECURITY:
            return STATUS_MEDIA_WRITE_PROTECTED;
    }
    if (Volume->Gone)
        return STATUS_VOLUME_DISMOUNTED;
    if (Stack->MajorFunction == IRP_MJ_CREATE)
        return RefsCreate(Volume, Irp, Stack);
    if (Stack->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL)
        return FsControl(Volume, File, Irp, Stack);
    if (!File)
        return STATUS_INVALID_DEVICE_REQUEST;
    switch (Stack->MajorFunction)
    {
        case IRP_MJ_READ: return RefsRead(File, Irp, Stack);
        case IRP_MJ_DIRECTORY_CONTROL: return RefsDirectory(File, Irp, Stack);
        case IRP_MJ_QUERY_INFORMATION: return RefsQuery(File, Irp, Stack);
        case IRP_MJ_QUERY_VOLUME_INFORMATION: return RefsQueryVolume(Volume, Irp, Stack);
        case IRP_MJ_QUERY_SECURITY: return RefsQuerySecurity(File, Irp, Stack);
        case IRP_MJ_QUERY_EA: return STATUS_NO_EAS_ON_FILE;
        default: return STATUS_INVALID_DEVICE_REQUEST;
    }
}

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    REFS_VOLUME *Volume = Device->DeviceExtension;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    BOOLEAN Complete = TRUE, Top = IoGetTopLevelIrp() == NULL;
    FsRtlEnterFileSystem();
    if (Top)
        IoSetTopLevelIrp(Irp);
    Irp->IoStatus.Information = 0;
    if (Device == ControlDevice)
    {
        if (Stack->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL && Stack->MinorFunction == IRP_MN_MOUNT_VOLUME)
        {
            ReleaseRetired();
            Status = Mount(Stack);
        }
        else if (Stack->MajorFunction == IRP_MJ_CREATE || Stack->MajorFunction == IRP_MJ_CLEANUP ||
                 Stack->MajorFunction == IRP_MJ_CLOSE || Stack->MajorFunction == IRP_MJ_SHUTDOWN)
            Status = STATUS_SUCCESS;
    }
    else
    {
        InterlockedIncrement(&Volume->Pins);
        if (Stack->MajorFunction == IRP_MJ_PNP)
        {
            Status = Pnp(Volume, Stack->MinorFunction);
            if (NT_SUCCESS(Status))
            {
                Complete = FALSE;
                IoSkipCurrentIrpStackLocation(Irp);
                Status = IoCallDriver(Volume->Disk.Target, Irp);
            }
        }
        else if (Stack->MajorFunction == IRP_MJ_LOCK_CONTROL && Stack->FileObject &&
                 Stack->FileObject->FsContext && !Volume->Gone)
        {
            REFS_FILE *File = Stack->FileObject->FsContext;
            Complete = FALSE;
            Status = FsRtlProcessFileLock(&File->Locks, Irp, NULL);
        }
        else if (Stack->MajorFunction == IRP_MJ_DEVICE_CONTROL)
        {
            BOOLEAN Passed;
            Status = DeviceControl(Volume, Irp, Stack, &Passed);
            Complete = !Passed;
        }
        else
            Status = Request(Volume, Irp, Stack);
        RefsUnpin(Volume);
    }
    if (Top)
        IoSetTopLevelIrp(NULL);
    FsRtlExitFileSystem();
    if (Complete && Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    return Status;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\ReFS");
    UNICODE_STRING Sddl = RTL_CONSTANT_STRING(SDDL_DEVOBJ_SYS_ALL_ADM_ALL);
    ULONG Index;
    NTSTATUS Status;
#ifdef REFS_FIXTURE
    refs_vbr_any_container_size = true;
#endif
    InitializeListHead(&RetiredVolumes);
    KeInitializeSpinLock(&RetiredLock);
    /* Kept for the life of the driver: it is never unloaded */
    ServiceKey.Buffer = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length, 'kSeR');
    if (!ServiceKey.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(ServiceKey.Buffer, RegistryPath->Buffer, RegistryPath->Length);
    ServiceKey.Length = ServiceKey.MaximumLength = RegistryPath->Length;
    /*
     * Nothing is requested on this device from user mode: the mount request comes from the I/O manager and every
     * file system request goes to a volume device.  So only SYSTEM and the administrators may open it (the same
     * pattern as the SMB engine device: IoCreateDeviceSecure with an SDDL string, and secure open so that a name
     * below the device is checked too).
     */
    Status = IoCreateDeviceSecure(Driver, 0, &Name, FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN, FALSE,
                                  &Sddl, NULL, &ControlDevice);
    if (!NT_SUCCESS(Status))
        return Status;
    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
        Driver->MajorFunction[Index] = Dispatch;
    Driver->FastIoDispatch = &RefsFastIo;
    ControlDevice->Flags &= ~DO_DEVICE_INITIALIZING;
    IoRegisterFileSystem(ControlDevice);
    return STATUS_SUCCESS;
}
