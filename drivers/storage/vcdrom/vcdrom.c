/*
 * PROJECT:     Virtual CD-ROM class driver
 * LICENSE:     GPL-2.0-or-later (see COPYING in the top level directory)
 * PURPOSE:     Serves an ISO image file as a read-only CD-ROM drive with a drive letter
 * COPYRIGHT:   Copyright 2012 Pierre Schweitzer <pierre@reactos.org>
 *              Reworked for use as the system's ISO mount driver
 *
 * The control device \Device\VirtualCdRom takes the private IOCTLs of vcdioctl.h. Every
 * drive is a device \Device\VirtualCdRomN with a drive letter link. The image is held through
 * a kernel handle and a file object reference taken from a handle that the caller opened with
 * its own rights; nothing is ever opened by name on behalf of a caller.
 */

#include <ntddk.h>
#include <ntifs.h>
#include <ntdddisk.h>
#include <ntddcdrm.h>

#define NDEBUG
#include <debug.h>

#include "vcdioctl.h"

/* Exported by the kernel (and documented), but not declared by the headers the driver uses */
NTKERNELAPI NTSTATUS NTAPI ObSetSecurityObjectByPointer(PVOID Object, SECURITY_INFORMATION SecurityInformation,
                                                        PSECURITY_DESCRIPTOR SecurityDescriptor);

#define VCD_TAG ' dCV'

/* A drive is a CD: the sector size is always 2048 bytes */
#define VCD_SECTOR_SIZE  2048
#define VCD_SECTOR_SHIFT 11
/* Largest image: its sector count has to fit the 32-bit fields of the CD structures */
#define VCD_MAX_SECTORS  0x7FFFFFFFULL
#define VCD_MAX_PATH_BYTES (255 * sizeof(WCHAR))
/*
 * The drive letter links are made in the global namespace: a link made through \??\ lands in the device
 * map of the caller, which can be the one of its logon session and then goes away at the log off, while the
 * drive stays. VCD_LETTER_INDEX is the position of the letter in the name.
 */
#define VCD_LETTER_PREFIX L"\\GLOBAL??\\"
#define VCD_LETTER_INDEX  10

typedef struct _DEVICE_EXTENSION
{
    PDEVICE_OBJECT DeviceObject;
    /* Protects VolumeObject, ImageHandle, HeldObject, HeldHandle, VolumeSize, ChangeCount, ImageName, Dying */
    FAST_MUTEX Lock;
    /* The ISO: a counted reference and a kernel handle that keeps the file open (no cleanup IRP) */
    PFILE_OBJECT VolumeObject;
    HANDLE ImageHandle;
    /*
     * The image of an ejected drive that IOCTL_VCDROM_ATTACH_IMAGE made for an owner (Owner): the drive stays, empty, and keeps the image
     * file open (nothing reads it) until the drive is deleted: the file is still the attached disk of its owner and
     * ViFindLetter (with Held) finds the drive through it
     */
    PFILE_OBJECT HeldObject;
    HANDLE HeldHandle;
    LARGE_INTEGER VolumeSize;
    ULONG ChangeCount;
    /* The drive letter link name, \GLOBAL??\X: */
    UNICODE_STRING GlobalName;
    UNICODE_STRING ImageName;
    ULONG Flags;
    BOOLEAN IsControl;
    /* Created by IOCTL_VCDROM_ATTACH_IMAGE: ejecting removes the drive; with an owner (Owner) it empties the drive, which goes
     * when it is deleted or its owner is gone */
    BOOLEAN AutoRemove;
    BOOLEAN Dying;
    /* The owner's handle went while a file system had the volume mounted: the sweep removes the drive (under ViMutex) */
    BOOLEAN RemovePending;
    /* Control file object whose cleanup removes the drive (compared only, never dereferenced) */
    PFILE_OBJECT Owner;
    /* The user who made the drive (NULL: made by the system or not known); only that user or an administrator can remove it */
    PSID OwnerSid;
    /* The logon session of the owner, and whether the owner was an administrator: the drives of anybody else go
     * when that session ends (ViSessionEnded) */
    LUID OwnerLogon;
    BOOLEAN OwnerAdmin;
    /* Entry in ViDrives (drives only, under ViMutex) */
    LIST_ENTRY DriveLink;
} DEVICE_EXTENSION, *PDEVICE_EXTENSION;

/* Taken from CDFS */
#define TOC_DATA_TRACK 0x04
#define TOC_LAST_TRACK 0xaa

/*
 * Serializes the creation and the removal of drives and the walks over the device list. No file I/O on an image
 * is done under it (the image is checked and flushed before it is taken, and closed after it is released:
 * ViReleaseDrives), but the removal of a drive deletes its letter and asks the file system about its volume, so it
 * is a kernel mutex and not a fast mutex: a fast mutex raises the IRQL to APC_LEVEL, where the special kernel APC
 * that completes a request that was not finished at once can never run.
 */
static KMUTEX ViMutex;
static ULONG ViDevicesCount;
/*
 * The drives that are not being removed, under ViMutex. The driver never walks DriverObject->DeviceObject:
 * a removed drive stays in that list until its last reference goes, and the I/O manager then unlinks and
 * frees it without any lock of this driver.
 */
static LIST_ENTRY ViDrives;
static PDEVICE_OBJECT ViControlDevice;
/* The sweep thread (ViSweepDrives): woken when a drive gets RemovePending, then once a second while one is left
 * (every 10 ms for the first VCD_SWEEP_QUICK_PASSES passes after a drive got RemovePending: the lock
 * of a volume that is ejected goes with the handle that ejects it, right after the eject) */
static KEVENT ViSweepEvent;
static PKTHREAD ViSweepThread;
static volatile BOOLEAN ViSweepStop;
static volatile LONG ViSweepQuick;
#define VCD_SWEEP_BATCH 16
#define VCD_SWEEP_QUICK_PASSES 30

/*
 * Images taken out of drives while ViMutex was held: they are closed after it is released. The close of an image
 * is a request to the file system that holds it (cleanup, close), which may take long (a slow or a stalled device):
 * every attach, removal and enumeration, and the sweep, would wait for it.
 */
typedef struct _VI_CLOSE
{
    struct _VI_CLOSE *Next;
    PFILE_OBJECT File;
    HANDLE Handle;
} VI_CLOSE, *PVI_CLOSE;
static PVI_CLOSE ViCloses;
static KSPIN_LOCK ViClosesLock;
/* The drives a non-administrator may have at the same time: the letters are global and shared by all users */
#define VCD_MAX_USER_DRIVES 4
/* Logon sessions that ended, for the sweep thread (ViSessionEnded) */
typedef struct _VI_SESSION_END
{
    struct _VI_SESSION_END *Next;
    LUID Logon;
} VI_SESSION_END, *PVI_SESSION_END;
static PVI_SESSION_END ViSessionEnds;

static VOID
ViAcquireDrives(VOID)
{
    KeWaitForSingleObject(&ViMutex, Executive, KernelMode, FALSE, NULL);
}

static BOOLEAN
ViHoldsDrives(VOID)
{
    return KeReadStateMutex(&ViMutex) <= 0 && ViMutex.OwnerThread == KeGetCurrentThread();
}

static VOID
ViCloseImage(PFILE_OBJECT File, HANDLE Handle)
{
    if (File != NULL)
    {
        ObDereferenceObject(File);
    }
    if (Handle != NULL)
    {
        ZwClose(Handle);
    }
}

static VOID
ViReleaseDrives(VOID)
{
    PVI_CLOSE Close, Next;
    KIRQL Irql;

    KeReleaseMutex(&ViMutex, FALSE);
    if (ViHoldsDrives())
    {
        /* Still held (taken twice by this thread): the outer release closes them */
        return;
    }
    KeAcquireSpinLock(&ViClosesLock, &Irql);
    Close = ViCloses;
    ViCloses = NULL;
    KeReleaseSpinLock(&ViClosesLock, Irql);
    for (; Close != NULL; Close = Next)
    {
        Next = Close->Next;
        ViCloseImage(Close->File, Close->Handle);
        ExFreePoolWithTag(Close, VCD_TAG);
    }
}

static NTSTATUS
ViAllocateUnicodeString(USHORT BufferLength, PUNICODE_STRING UnicodeString)
{
    PVOID Buffer;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, BufferLength, VCD_TAG);
    UnicodeString->Length = 0;
    UnicodeString->MaximumLength = (Buffer != NULL) ? BufferLength : 0;
    UnicodeString->Buffer = Buffer;

    return (Buffer != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static VOID
ViFreeUnicodeString(PUNICODE_STRING UnicodeString)
{
    if (UnicodeString->Buffer != NULL)
    {
        ExFreePoolWithTag(UnicodeString->Buffer, VCD_TAG);
        UnicodeString->Buffer = NULL;
    }

    UnicodeString->Length = 0;
    UnicodeString->MaximumLength = 0;
}

static NTSTATUS
ViSetIoStatus(NTSTATUS Status, ULONG_PTR Information, PIRP Irp)
{
    Irp->IoStatus.Information = Information;
    Irp->IoStatus.Status = Status;
    return Status;
}

static VOID
ViInitializeDeviceExtension(PDEVICE_OBJECT DeviceObject, BOOLEAN IsControl)
{
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    RtlZeroMemory(DeviceExtension, sizeof(*DeviceExtension));
    DeviceExtension->DeviceObject = DeviceObject;
    DeviceExtension->IsControl = IsControl;
    ExInitializeFastMutex(&DeviceExtension->Lock);
    InitializeListHead(&DeviceExtension->DriveLink);
}

NTSTATUS
NTAPI
VcdHandle(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_SUCCESS;

    /* CREATE of the device itself and CLOSE succeed; the devices have no names below them */
    if (Stack->MajorFunction == IRP_MJ_CREATE && Stack->FileObject != NULL &&
        (Stack->FileObject->FileName.Length != 0 || Stack->FileObject->RelatedFileObject != NULL))
    {
        Status = STATUS_OBJECT_PATH_NOT_FOUND;
    }
    ViSetIoStatus(Status, 0, Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/*
 * The token that acts for the thread that sent the request, referenced (ObDereferenceObject), or NULL. That is the
 * thread of the IRP, not the thread that runs this routine: a driver above (a file system that forwards an eject of
 * its volume) may pass the request on from a worker thread of the system, whose token would be the system's. A
 * thread that impersonates at the identification level (or anonymously) holds a token that only names its user: it
 * cannot act as that user, so it decides nothing here (it is neither the owner of a drive nor an administrator).
 */
static PACCESS_TOKEN
ViReferenceRequestorToken(PIRP Irp)
{
    PETHREAD Thread = (Irp != NULL && Irp->Tail.Overlay.Thread != NULL) ? Irp->Tail.Overlay.Thread : PsGetCurrentThread();
    PEPROCESS Process = (Irp != NULL && Irp->Tail.Overlay.Thread != NULL) ? IoGetRequestorProcess(Irp) : NULL;
    SECURITY_IMPERSONATION_LEVEL Level;
    BOOLEAN CopyOnOpen, EffectiveOnly;
    PACCESS_TOKEN Token;

    Token = PsReferenceImpersonationToken(Thread, &CopyOnOpen, &EffectiveOnly, &Level);
    if (Token != NULL)
    {
        if (Level >= SecurityImpersonation)
        {
            return Token;
        }
        PsDereferenceImpersonationToken(Token);
        return NULL;
    }
    return PsReferencePrimaryToken(Process != NULL ? Process : PsGetCurrentProcess());
}

/* What the driver needs to know about the sender of a request */
typedef struct _VI_CALLER
{
    /* The user (paged pool, VCD_TAG), or NULL when the token acts for nobody */
    PSID Sid;
    /* Its logon session */
    LUID Logon;
    /* The Administrators group is enabled in the token */
    BOOLEAN Admin;
    /* A restricted token, or one below the medium integrity level (an AppContainer token is at low) */
    BOOLEAN Sandboxed;
} VI_CALLER, *PVI_CALLER;

/*
 * Is the token restricted, below the medium integrity level, or an AppContainer token? The integrity level is not
 * one of the token's groups: it is read with the token information class, through a kernel handle (the routine
 * for drivers that takes the token object does not know the class).
 */
static BOOLEAN
ViTokenIsSandboxed(PACCESS_TOKEN Token)
{
    static SID_IDENTIFIER_AUTHORITY LabelAuthority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    union
    {
        TOKEN_MANDATORY_LABEL Label;
        UCHAR Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    } Integrity;
    ULONG AppContainer = 0, Length;
    HANDLE Handle;
    PISID Sid;

    if (SeTokenIsRestricted(Token))
    {
        return TRUE;
    }
    /* A token that cannot be read is taken as the less trusted one */
    if (!NT_SUCCESS(ObOpenObjectByPointer(Token, OBJ_KERNEL_HANDLE, NULL, TOKEN_QUERY, *SeTokenObjectType,
                                          KernelMode, &Handle)))
    {
        return TRUE;
    }
    if (!NT_SUCCESS(ZwQueryInformationToken(Handle, TokenIntegrityLevel, &Integrity, sizeof(Integrity), &Length)) ||
        !NT_SUCCESS(ZwQueryInformationToken(Handle, TokenIsAppContainer, &AppContainer, sizeof(AppContainer),
                                            &Length)))
    {
        ZwClose(Handle);
        return TRUE;
    }
    ZwClose(Handle);

    Sid = Integrity.Label.Label.Sid;
    if (AppContainer != 0 || Sid == NULL || !RtlValidSid(Sid) || Sid->SubAuthorityCount != 1 ||
        RtlCompareMemory(&Sid->IdentifierAuthority, &LabelAuthority, sizeof(LabelAuthority)) != sizeof(LabelAuthority) ||
        Sid->SubAuthority[0] < SECURITY_MANDATORY_MEDIUM_RID)
    {
        return TRUE;
    }
    return FALSE;
}

/* Fills Caller for the sender of Irp; free with ViReleaseCaller */
static NTSTATUS
ViQueryCaller(PIRP Irp, PVI_CALLER Caller)
{
    PACCESS_TOKEN Token;
    PTOKEN_USER User = NULL;
    ULONG Length;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Caller, sizeof(*Caller));
    Token = ViReferenceRequestorToken(Irp);
    if (Token == NULL)
    {
        Caller->Sandboxed = TRUE;
        return STATUS_SUCCESS;
    }
    Caller->Admin = SeTokenIsAdmin(Token);
    Caller->Sandboxed = ViTokenIsSandboxed(Token);
    Status = SeQueryAuthenticationIdToken(Token, &Caller->Logon);
    if (NT_SUCCESS(Status))
    {
        Status = SeQueryInformationToken(Token, TokenUser, (PVOID *)&User);
    }
    if (NT_SUCCESS(Status))
    {
        Length = RtlLengthSid(User->User.Sid);
        Caller->Sid = ExAllocatePoolWithTag(PagedPool, Length, VCD_TAG);
        if (Caller->Sid != NULL)
        {
            RtlCopySid(Length, Caller->Sid, User->User.Sid);
        }
        else
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        ExFreePool(User);
    }
    ObDereferenceObject(Token);
    return Status;
}

static VOID
ViReleaseCaller(PVI_CALLER Caller)
{
    if (Caller->Sid != NULL)
    {
        ExFreePoolWithTag(Caller->Sid, VCD_TAG);
        Caller->Sid = NULL;
    }
}

/* Is the sender of Irp an administrator (the Administrators group enabled in the token that acts for it)? */
static BOOLEAN
ViCallerIsAdmin(PIRP Irp)
{
    PACCESS_TOKEN Token = ViReferenceRequestorToken(Irp);
    BOOLEAN Admin;

    Admin = (Token != NULL) && SeTokenIsAdmin(Token);
    if (Token != NULL)
    {
        ObDereferenceObject(Token);
    }
    return Admin;
}

/*
 * May the sender of Irp remove or change this drive? The user who made it, and an administrator, may.
 * Anybody else may read the disc, but not take it away from the user who mounted it.
 */
static BOOLEAN
ViMayControl(PDEVICE_EXTENSION DeviceExtension, PIRP Irp)
{
    PACCESS_TOKEN Token;
    PTOKEN_USER User = NULL;
    BOOLEAN Allowed = FALSE;

    Token = ViReferenceRequestorToken(Irp);
    if (Token != NULL && NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID *)&User)))
    {
        /* The lock keeps the owner from being freed under the comparison (the removal of the drive) */
        ExAcquireFastMutex(&DeviceExtension->Lock);
        Allowed = DeviceExtension->OwnerSid != NULL && RtlEqualSid(DeviceExtension->OwnerSid, User->User.Sid);
        ExReleaseFastMutex(&DeviceExtension->Lock);
        ExFreePool(User);
    }
    if (!Allowed && Token != NULL)
    {
        Allowed = SeTokenIsAdmin(Token);
    }
    if (Token != NULL)
    {
        ObDereferenceObject(Token);
    }
    return Allowed;
}

/*
 * The descriptor of a drive that a user attached without giving one: the disc is for that user (UserSid), the
 * administrators and the system. Nobody else may open the drive, nor anything on it (the drive is
 * FILE_DEVICE_SECURE_OPEN, and the I/O manager checks traverse access on a CD-ROM device for every open of a file on
 * its volume). Free with ExFreePoolWithTag(VCD_TAG).
 */
static NTSTATUS
ViDefaultDescriptor(PSID UserSid, PSECURITY_DESCRIPTOR *Descriptor)
{
    PSECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    ULONG DaclLength;
    NTSTATUS Status;

    *Descriptor = NULL;
    DaclLength = sizeof(ACL) + 3 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
                 RtlLengthSid(SeExports->SeLocalSystemSid) + RtlLengthSid(SeExports->SeAliasAdminsSid) +
                 (UserSid != NULL ? RtlLengthSid(UserSid) : 0);
    Sd = ExAllocatePoolWithTag(PagedPool, sizeof(SECURITY_DESCRIPTOR) + DaclLength, VCD_TAG);
    if (Sd == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Dacl = (PACL)((PUCHAR)Sd + sizeof(SECURITY_DESCRIPTOR));
    Status = RtlCreateSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, DaclLength, ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeAliasAdminsSid);
    if (NT_SUCCESS(Status) && UserSid != NULL)
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, UserSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(Sd, TRUE, Dacl, FALSE);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Sd, VCD_TAG);
        return Status;
    }
    *Descriptor = Sd;
    return STATUS_SUCCESS;
}

/*
 * The descriptor the caller of IOCTL_VCDROM_ATTACH_IMAGE gave after the parameters (AttachVirtualDisk's
 * SecurityDescriptor), checked and copied out of the request; NULL if none was given or it has no DACL to apply.
 * Free with ExFreePoolWithTag(VCD_TAG).
 */
static NTSTATUS
ViCaptureCallerDescriptor(PIRP Irp, PSECURITY_DESCRIPTOR *Descriptor)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Length = Stack->Parameters.DeviceIoControl.InputBufferLength - sizeof(ATTACH_PARAMETERS);
    PSECURITY_DESCRIPTOR Given = (PUCHAR)Irp->AssociatedIrp.SystemBuffer + sizeof(ATTACH_PARAMETERS);
    PSECURITY_DESCRIPTOR Captured;
    BOOLEAN Present, Defaulted;
    PACL Dacl;
    NTSTATUS Status;

    *Descriptor = NULL;
    if (Length == 0)
    {
        return STATUS_SUCCESS;
    }
    /* The request buffer is the system's copy: no other thread changes it under the checks */
    if (Length > VCD_MAX_SD_LENGTH || !RtlValidRelativeSecurityDescriptor(Given, Length, 0))
    {
        return STATUS_INVALID_SECURITY_DESCR;
    }
    Captured = ExAllocatePoolWithTag(PagedPool, Length, VCD_TAG);
    if (Captured == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Captured, Given, Length);
    Status = RtlGetDaclSecurityDescriptor(Captured, &Present, &Dacl, &Defaulted);
    if (!NT_SUCCESS(Status) || !Present)
    {
        ExFreePoolWithTag(Captured, VCD_TAG);
        return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
    }
    /* A NULL DACL would open the drive, and what is on it, to everybody */
    if (Dacl == NULL)
    {
        ExFreePoolWithTag(Captured, VCD_TAG);
        return STATUS_INVALID_SECURITY_DESCR;
    }
    *Descriptor = Captured;
    return STATUS_SUCCESS;
}

/* Closes an image reference and its handle, at once, or a little later when ViMutex is held (ViReleaseDrives) */
static VOID
ViDisposeImage(PFILE_OBJECT File, HANDLE Handle)
{
    if (File == NULL && Handle == NULL)
    {
        return;
    }
    if (ViHoldsDrives())
    {
        PVI_CLOSE Close = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Close), VCD_TAG);
        KIRQL Irql;

        /* Without memory for the note, the close is done here, under the lock, as it always was */
        if (Close != NULL)
        {
            Close->File = File;
            Close->Handle = Handle;
            KeAcquireSpinLock(&ViClosesLock, &Irql);
            Close->Next = ViCloses;
            ViCloses = Close;
            KeReleaseSpinLock(&ViClosesLock, Irql);
            return;
        }
    }
    ViCloseImage(File, Handle);
}

/* Drops the media: the image reference and handle go (the held ones of an ejected drive too), the drive stays */
static VOID
ViReleaseImage(PDEVICE_EXTENSION DeviceExtension)
{
    PFILE_OBJECT File, Held;
    HANDLE Handle, HeldHandle;

    ExAcquireFastMutex(&DeviceExtension->Lock);
    File = DeviceExtension->VolumeObject;
    Handle = DeviceExtension->ImageHandle;
    Held = DeviceExtension->HeldObject;
    HeldHandle = DeviceExtension->HeldHandle;
    DeviceExtension->VolumeObject = NULL;
    DeviceExtension->ImageHandle = NULL;
    DeviceExtension->HeldObject = NULL;
    DeviceExtension->HeldHandle = NULL;
    DeviceExtension->VolumeSize.QuadPart = 0;
    ++DeviceExtension->ChangeCount;
    ExReleaseFastMutex(&DeviceExtension->Lock);

    ViDisposeImage(File, Handle);
    ViDisposeImage(Held, HeldHandle);
}

/*
 * The media goes, the image stays open: from here the drive reports no media (the data path sees VolumeObject NULL,
 * as after any eject). Only the removal of the drive lets go of the image (ViReleaseImage).
 */
static VOID
ViHoldImage(PDEVICE_EXTENSION DeviceExtension)
{
    ExAcquireFastMutex(&DeviceExtension->Lock);
    if (DeviceExtension->VolumeObject != NULL && DeviceExtension->HeldObject == NULL)
    {
        DeviceExtension->HeldObject = DeviceExtension->VolumeObject;
        DeviceExtension->HeldHandle = DeviceExtension->ImageHandle;
        DeviceExtension->VolumeObject = NULL;
        DeviceExtension->ImageHandle = NULL;
        DeviceExtension->VolumeSize.QuadPart = 0;
        ++DeviceExtension->ChangeCount;
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);
}

/*
 * cdfs or udfs still has a live volume on the drive: one that was not locked and dismounted first (a dismount of
 * cdfs swaps in a fresh VPB; udfs keeps its VPB locked until the locking handle goes). Deleting the drive then would
 * strand that volume: no request reaches the file system again, so it never dismounts, and its memory (megabytes of
 * cache for a UDF volume) stays allocated until restart. RAW is counted only with Raw (the removal and the sweep; an
 * eject goes on with a RAW volume, which can be the one of the caller's own handle): a verify mounts RAW on a drive
 * whose media went away without any open, and an open that fails on RAW drops its VPB reference only after RAW
 * looked whether it can go, so a RAW volume can be left idle with nothing that would ever close it. The sweep
 * dismounts it as any other volume.
 */
static BOOLEAN
ViLiveVolume(PDEVICE_OBJECT DeviceObject, BOOLEAN Raw)
{
    static const UNICODE_STRING RawName = RTL_CONSTANT_STRING(L"\\FileSystem\\RAW");
    PDEVICE_OBJECT FileSystem = NULL;
    BOOLEAN Live;
    KIRQL Irql;

    IoAcquireVpbSpinLock(&Irql);
    if (DeviceObject->Vpb != NULL && BooleanFlagOn(DeviceObject->Vpb->Flags, VPB_MOUNTED) &&
        !BooleanFlagOn(DeviceObject->Vpb->Flags, VPB_LOCKED) && DeviceObject->Vpb->DeviceObject != NULL)
    {
        FileSystem = DeviceObject->Vpb->DeviceObject;
        ObReferenceObject(FileSystem);
    }
    IoReleaseVpbSpinLock(Irql);

    if (FileSystem == NULL)
    {
        return FALSE;
    }
    Live = Raw || !RtlEqualUnicodeString(&FileSystem->DriverObject->DriverName, (PUNICODE_STRING)&RawName, TRUE);
    ObDereferenceObject(FileSystem);
    return Live;
}

static BOOLEAN
ViVpbLocked(PDEVICE_OBJECT DeviceObject)
{
    BOOLEAN Locked;
    KIRQL Irql;

    IoAcquireVpbSpinLock(&Irql);
    Locked = (DeviceObject->Vpb != NULL && BooleanFlagOn(DeviceObject->Vpb->Flags, VPB_LOCKED));
    IoReleaseVpbSpinLock(Irql);
    return Locked;
}

/*
 * A drive about to go must not get a volume mounted after the check that it has none: an open of the drive
 * (a directory listing, a read) that is already past the device checks of the I/O manager mounts it, the
 * deleted drive then holds a volume that no request reaches any more, and the drive, its VPB and the volume
 * stay allocated until restart. VPB_REMOVE_PENDING makes the I/O manager refuse every later mount; a mount
 * that is already running holds the device lock. With Wait, the caller waits for it to end (only a caller
 * that holds no lock and is not inside a request of a file system may: the mount and the verify, which hold
 * the device lock, wait for the file system's resources); without, FALSE tells that one is running.
 */
static BOOLEAN
ViBlockMounts(PDEVICE_OBJECT DeviceObject, BOOLEAN Wait)
{
    BOOLEAN Idle = TRUE;
    KIRQL Irql;

    if (Wait)
    {
        /* Holding the device lock: no mount and no verify runs, the VPB is the one that stays */
        KeWaitForSingleObject(&DeviceObject->DeviceLock, Executive, KernelMode, FALSE, NULL);
    }

    IoAcquireVpbSpinLock(&Irql);
    if (DeviceObject->Vpb != NULL)
    {
        SetFlag(DeviceObject->Vpb->Flags, VPB_REMOVE_PENDING);
    }
    IoReleaseVpbSpinLock(Irql);

    if (Wait)
    {
        KeSetEvent(&DeviceObject->DeviceLock, IO_NO_INCREMENT, FALSE);
    }
    else
    {
        /* Read after the flag is set: a mount that takes the device lock later sees the flag and does not mount,
         * and a verify that replaces the VPB later passes the flag on to the new one (IoVerifyVolume) */
        Idle = (KeReadStateEvent(&DeviceObject->DeviceLock) != 0);
    }
    return Idle;
}

/* The drive stays after all: it can be mounted again */
static VOID
ViAllowMounts(PDEVICE_OBJECT DeviceObject)
{
    KIRQL Irql;

    IoAcquireVpbSpinLock(&Irql);
    if (DeviceObject->Vpb != NULL)
    {
        ClearFlag(DeviceObject->Vpb->Flags, VPB_REMOVE_PENDING);
    }
    IoReleaseVpbSpinLock(Irql);
}

/* Removes the drive entirely: the letter, the image, the device. Caller holds ViMutex or is unloading. */
static NTSTATUS
ViDeleteDevice(PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    ExAcquireFastMutex(&DeviceExtension->Lock);
    if (DeviceExtension->Dying)
    {
        ExReleaseFastMutex(&DeviceExtension->Lock);
        return STATUS_DEVICE_DOES_NOT_EXIST;
    }
    DeviceExtension->Dying = TRUE;
    ExReleaseFastMutex(&DeviceExtension->Lock);

    /* Out of the list of drives: the device object can be freed by the I/O manager once its last reference goes */
    if (!DeviceExtension->IsControl)
    {
        RemoveEntryList(&DeviceExtension->DriveLink);
        InitializeListHead(&DeviceExtension->DriveLink);
    }

    if (DeviceExtension->GlobalName.Buffer != NULL)
    {
        Status = IoDeleteSymbolicLink(&DeviceExtension->GlobalName);
    }
    ViReleaseImage(DeviceExtension);
    ViFreeUnicodeString(&DeviceExtension->GlobalName);
    ExAcquireFastMutex(&DeviceExtension->Lock);
    ViFreeUnicodeString(&DeviceExtension->ImageName);
    if (DeviceExtension->OwnerSid != NULL)
    {
        ExFreePoolWithTag(DeviceExtension->OwnerSid, VCD_TAG);
        DeviceExtension->OwnerSid = NULL;
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);

    IoDeleteDevice(DeviceObject);
    return Status;
}

/*
 * The drive goes when no volume can be left on it: none is mounted, none is being mounted. Otherwise the media
 * goes at once (open handles get the media-gone errors) and the sweep removes the drive once the volume is down
 * (ViSweepDrives). Caller holds ViMutex.
 *
 * A volume that somebody holds locked is no live volume to ViLiveVolume, but it may be mounted all the same (the
 * file system keeps its VPB locked until the lock holder's handle goes, also after a dismount, and nothing tells
 * a dismounted volume from one that is not). The drive then stays until the lock is gone, whoever asks for the
 * removal (an eject through the lock holder's handle, the owner's handle closing, a delete request, a logon session
 * ending); the sweep dismounts the volume then if it is still there, and deletes the drive. An eject is the shell's
 * way (lock, dismount, eject, close): the sweep looks often for a short while, so the drive goes soon after.
 */
static VOID
ViRemoveDrive(PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    if (ViBlockMounts(DeviceObject, FALSE) && !ViLiveVolume(DeviceObject, TRUE) && !ViVpbLocked(DeviceObject))
    {
        ViDeleteDevice(DeviceObject);
        return;
    }
    SetFlag(DeviceObject->Flags, DO_VERIFY_VOLUME);
    ViReleaseImage(DeviceExtension);
    DeviceExtension->RemovePending = TRUE;
    InterlockedExchange(&ViSweepQuick, VCD_SWEEP_QUICK_PASSES);
    KeSetEvent(&ViSweepEvent, IO_NO_INCREMENT, FALSE);
}

/*
 * What the shell does before it ejects, done by the system for a drive of its own: open the volume, lock it,
 * dismount it. The lock fails while any handle of the volume is open: the next pass of the sweep tries again.
 * The name is the one of the drive device, never one a caller gave.
 */
static VOID
ViDismountVolume(PDEVICE_OBJECT DeviceObject)
{
    ULONG_PTR NameBuffer[(sizeof(OBJECT_NAME_INFORMATION) + 64 * sizeof(WCHAR)) / sizeof(ULONG_PTR)];
    POBJECT_NAME_INFORMATION Name = (POBJECT_NAME_INFORMATION)NameBuffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Volume;
    ULONG Length;
    NTSTATUS Status;

    Status = ObQueryNameString(DeviceObject, Name, sizeof(NameBuffer), &Length);
    if (!NT_SUCCESS(Status) || Name->Name.Length == 0)
    {
        return;
    }
    InitializeObjectAttributes(&ObjectAttributes, &Name->Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenFile(&Volume, SYNCHRONIZE | FILE_READ_DATA, &ObjectAttributes, &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        return;
    }
    Status = ZwFsControlFile(Volume, NULL, NULL, NULL, &IoStatus, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
    if (NT_SUCCESS(Status))
    {
        ZwFsControlFile(Volume, NULL, NULL, NULL, &IoStatus, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
    }
    ZwClose(Volume);
}

/*
 * A drive attached with ATTACH_FLAG_DETACH_ON_CLOSE loses its media when the owner's handle goes. When a file
 * system still has a volume mounted on it, nothing would remove the drive afterwards: no request reaches the
 * volume once its handles are closed (the handles of an exiting process close after the control handle), so it
 * never dismounts, and the drive, the volume and its cache stay allocated until restart, one set per attach.
 * The sweep removes such a drive once its volume can go: it dismounts the volume when no handle of it is left,
 * then deletes the drive. The dismount and the open are requests to the file system that can come back into
 * this driver, so they are sent without ViMutex.
 */
static VOID
NTAPI
ViSweepDrives(PVOID Context)
{
    PDEVICE_OBJECT Batch[VCD_SWEEP_BATCH];
    PDEVICE_EXTENSION DeviceExtension;
    LARGE_INTEGER Interval;
    PLIST_ENTRY Entry, NextEntry;
    PVI_SESSION_END Ended, NextEnded;
    KIRQL Irql;
    BOOLEAN Pending = FALSE;
    ULONG Count, i;

    UNREFERENCED_PARAMETER(Context);
    for (;;)
    {
        Interval.QuadPart = (ViSweepQuick > 0) ? -100000LL : -10000000LL;
        KeWaitForSingleObject(&ViSweepEvent, Executive, KernelMode, FALSE, Pending ? &Interval : NULL);
        if (ViSweepQuick > 0)
        {
            InterlockedDecrement(&ViSweepQuick);
        }
        if (ViSweepStop)
        {
            break;
        }

        /* The drives of non-administrators whose logon session ended go (at once, or by the pass below) */
        KeAcquireSpinLock(&ViClosesLock, &Irql);
        Ended = ViSessionEnds;
        ViSessionEnds = NULL;
        KeReleaseSpinLock(&ViClosesLock, Irql);
        for (; Ended != NULL; Ended = NextEnded)
        {
            NextEnded = Ended->Next;
            ViAcquireDrives();
            for (Entry = ViDrives.Flink; Entry != &ViDrives; Entry = NextEntry)
            {
                NextEntry = Entry->Flink;
                DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
                if (DeviceExtension->OwnerSid != NULL && !DeviceExtension->OwnerAdmin &&
                    !DeviceExtension->RemovePending && RtlEqualLuid(&DeviceExtension->OwnerLogon, &Ended->Logon))
                {
                    DeviceExtension->Owner = NULL;
                    ViRemoveDrive(DeviceExtension->DeviceObject);
                }
            }
            ViReleaseDrives();
            ExFreePoolWithTag(Ended, VCD_TAG);
        }

        Count = 0;
        Pending = FALSE;
        ViAcquireDrives();
        for (Entry = ViDrives.Flink; Entry != &ViDrives; Entry = Entry->Flink)
        {
            DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
            if (!DeviceExtension->RemovePending)
            {
                continue;
            }
            if (Count == VCD_SWEEP_BATCH)
            {
                Pending = TRUE;
                break;
            }
            ObReferenceObject(DeviceExtension->DeviceObject);
            Batch[Count++] = DeviceExtension->DeviceObject;
        }
        ViReleaseDrives();

        for (i = 0; i < Count; i++)
        {
            DeviceExtension = Batch[i]->DeviceExtension;
            /* No lock held here: wait out a mount that is still running (a file system may also have swapped in
             * a VPB of its own at a dismount, which then gets the flag too) */
            ViBlockMounts(Batch[i], TRUE);
            if (ViLiveVolume(Batch[i], TRUE))
            {
                ViDismountVolume(Batch[i]);
            }
            ViAcquireDrives();
            /* An eject or the unload may have removed it meanwhile */
            if (DeviceExtension->RemovePending && !DeviceExtension->Dying)
            {
                /* A volume somebody else holds locked is his to dismount: wait for the lock to go */
                if (ViLiveVolume(Batch[i], TRUE) || ViVpbLocked(Batch[i]))
                {
                    Pending = TRUE;
                }
                else
                {
                    ViDeleteDevice(Batch[i]);
                }
            }
            ViReleaseDrives();
            ObDereferenceObject(Batch[i]);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/*
 * A logon session ended (its last token went: the user logged off, or a process that ran with a logon of its own
 * ended). The drives that a non-administrator attached in it go: a drive letter is global, and nobody else would
 * remove them. Called by the security reference monitor from a worker thread with its database lock held, where
 * nothing may be done that touches a token: the sweep thread does the removal.
 */
static NTSTATUS
NTAPI
ViSessionEnded(PLUID LogonId)
{
    PVI_SESSION_END Ended;
    KIRQL Irql;

    Ended = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Ended), VCD_TAG);
    if (Ended == NULL)
    {
        /* The drives then stay until their owner or an administrator removes them */
        DPRINT1("No memory to note the end of logon session %lx:%lx\n", LogonId->HighPart, LogonId->LowPart);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Ended->Logon = *LogonId;
    KeAcquireSpinLock(&ViClosesLock, &Irql);
    Ended->Next = ViSessionEnds;
    ViSessionEnds = Ended;
    KeReleaseSpinLock(&ViClosesLock, Irql);
    KeSetEvent(&ViSweepEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

VOID
NTAPI
VcdUnload(PDRIVER_OBJECT DriverObject)
{
    PDEVICE_EXTENSION DeviceExtension;
    PVI_SESSION_END Ended;

    SeUnregisterLogonSessionTerminatedRoutine(ViSessionEnded);
    while (ViSessionEnds != NULL)
    {
        Ended = ViSessionEnds;
        ViSessionEnds = Ended->Next;
        ExFreePoolWithTag(Ended, VCD_TAG);
    }

    if (ViSweepThread != NULL)
    {
        ViSweepStop = TRUE;
        KeSetEvent(&ViSweepEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(ViSweepThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ViSweepThread);
        ViSweepThread = NULL;
    }

    ViAcquireDrives();
    while (!IsListEmpty(&ViDrives))
    {
        DeviceExtension = CONTAINING_RECORD(ViDrives.Flink, DEVICE_EXTENSION, DriveLink);
        ViDeleteDevice(DeviceExtension->DeviceObject);
    }
    if (ViControlDevice != NULL)
    {
        ViDeleteDevice(ViControlDevice);
        ViControlDevice = NULL;
    }
    ViReleaseDrives();
}

/*
 * Creates a drive device with a drive letter. Requested is the letter wanted, or 0 for the
 * first free one from D: upwards. Caller holds ViMutex.
 */
/*
 * Makes a drive with a letter. Descriptor (optional) supplies the DACL of the drive; it is set before the letter
 * exists, so nobody can open the drive under the default descriptor of the I/O manager in between.
 */
static NTSTATUS
ViCreateDriveLetter(PDRIVER_OBJECT DriverObject, WCHAR Requested, PSECURITY_DESCRIPTOR Descriptor,
                    PVI_CALLER Owner, WCHAR *EffectiveLetter, PDEVICE_OBJECT *DeviceObject)
{
    SECURITY_INFORMATION DaclOnly = DACL_SECURITY_INFORMATION;
    NTSTATUS Status;
    HANDLE LinkHandle;
    WCHAR First, Last, CurLetter, DriveLetter[3];
    WCHAR NameBuffer[64];
    PDEVICE_OBJECT LocalDeviceObject = NULL;
    PDEVICE_EXTENSION DeviceExtension;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING DeviceCount, DeviceName;
    WCHAR CountBuffer[16];

    *DeviceObject = NULL;

    if (Requested != 0)
    {
        if (Requested < L'A' || Requested > L'Z')
        {
            return STATUS_INVALID_PARAMETER;
        }
        First = Last = Requested;
    }
    else
    {
        First = L'D';
        Last = L'Z';
    }

    RtlInitEmptyUnicodeString(&DeviceName, NameBuffer, sizeof(NameBuffer));
    RtlInitEmptyUnicodeString(&DeviceCount, CountBuffer, sizeof(CountBuffer));

    Status = RtlIntegerToUnicodeString(ViDevicesCount++, 10, &DeviceCount);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = RtlAppendUnicodeToString(&DeviceName, L"\\Device\\VirtualCdRom");
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = RtlAppendUnicodeStringToString(&DeviceName, &DeviceCount);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = IoCreateDevice(DriverObject, sizeof(DEVICE_EXTENSION), &DeviceName,
                            FILE_DEVICE_CD_ROM, FILE_READ_ONLY_DEVICE | FILE_REMOVABLE_MEDIA | FILE_DEVICE_SECURE_OPEN,
                            FALSE, &LocalDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    ViInitializeDeviceExtension(LocalDeviceObject, FALSE);
    DeviceExtension = LocalDeviceObject->DeviceExtension;
    if (Descriptor != NULL)
    {
        Status = ObSetSecurityObjectByPointer(LocalDeviceObject, DaclOnly, Descriptor);
        if (!NT_SUCCESS(Status))
        {
            IoDeleteDevice(LocalDeviceObject);
            return Status;
        }
    }
    Status = ViAllocateUnicodeString(sizeof(VCD_LETTER_PREFIX L"X:") + sizeof(WCHAR), &DeviceExtension->GlobalName);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(LocalDeviceObject);
        return Status;
    }
    /* The owner is known before anybody can reach the drive by its letter */
    if (Owner != NULL && Owner->Sid != NULL)
    {
        ULONG Length = RtlLengthSid(Owner->Sid);

        DeviceExtension->OwnerSid = ExAllocatePoolWithTag(PagedPool, Length, VCD_TAG);
        if (DeviceExtension->OwnerSid == NULL)
        {
            ViFreeUnicodeString(&DeviceExtension->GlobalName);
            IoDeleteDevice(LocalDeviceObject);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopySid(Length, DeviceExtension->OwnerSid, Owner->Sid);
        DeviceExtension->OwnerLogon = Owner->Logon;
        DeviceExtension->OwnerAdmin = Owner->Admin;
    }

    Status = STATUS_INSUFFICIENT_RESOURCES;
    for (CurLetter = First; CurLetter <= Last; CurLetter++)
    {
        DriveLetter[0] = CurLetter;
        DriveLetter[1] = L':';
        DriveLetter[2] = UNICODE_NULL;

        DeviceExtension->GlobalName.Length = 0;
        RtlAppendUnicodeToString(&DeviceExtension->GlobalName, VCD_LETTER_PREFIX);
        RtlAppendUnicodeToString(&DeviceExtension->GlobalName, DriveLetter);

        /* A letter is free when no link of that name can be opened, in the global names or in the caller's own */
        InitializeObjectAttributes(&ObjectAttributes, &DeviceExtension->GlobalName,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        Status = ZwOpenSymbolicLinkObject(&LinkHandle, GENERIC_READ, &ObjectAttributes);
        if (NT_SUCCESS(Status))
        {
            ZwClose(LinkHandle);
            Status = STATUS_OBJECT_NAME_EXISTS;
            continue;
        }

        {
            WCHAR UserName[] = L"\\??\\X:";
            UNICODE_STRING UserLink;

            UserName[4] = CurLetter;
            RtlInitUnicodeString(&UserLink, UserName);
            InitializeObjectAttributes(&ObjectAttributes, &UserLink,
                                       OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
            Status = ZwOpenSymbolicLinkObject(&LinkHandle, GENERIC_READ, &ObjectAttributes);
            if (NT_SUCCESS(Status))
            {
                ZwClose(LinkHandle);
                Status = STATUS_OBJECT_NAME_EXISTS;
                continue;
            }
        }

        Status = IoCreateSymbolicLink(&DeviceExtension->GlobalName, &DeviceName);
        if (NT_SUCCESS(Status))
        {
            *EffectiveLetter = CurLetter;
            ClearFlag(LocalDeviceObject->Flags, DO_DEVICE_INITIALIZING);
            /* No caching, the FS gets MDLs */
            SetFlag(LocalDeviceObject->Flags, DO_DIRECT_IO);
            InsertTailList(&ViDrives, &DeviceExtension->DriveLink);
            *DeviceObject = LocalDeviceObject;
            return STATUS_SUCCESS;
        }
    }

    /* No letter: the one asked for is taken, or none is left */
    ViFreeUnicodeString(&DeviceExtension->GlobalName);
    if (DeviceExtension->OwnerSid != NULL)
    {
        ExFreePoolWithTag(DeviceExtension->OwnerSid, VCD_TAG);
        DeviceExtension->OwnerSid = NULL;
    }
    IoDeleteDevice(LocalDeviceObject);
    return (Requested != 0) ? STATUS_OBJECT_NAME_COLLISION : STATUS_INSUFFICIENT_RESOURCES;
}

/*
 * Checks the image behind File (KernelHandle is a handle of it in the system handle table) and returns its size.
 * This is file I/O on a file the caller chose (a query, and a flush of what is cached): never under ViMutex.
 */
static NTSTATUS
ViCheckImage(PDRIVER_OBJECT DriverObject, PFILE_OBJECT File, HANDLE KernelHandle, PLARGE_INTEGER Size)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatus;
    FILE_STANDARD_INFORMATION FileStdInfo;
    PDEVICE_OBJECT FsDevice;

    /*
     * A regular file on a local file system (also on a disc: an image can be read from a CD or DVD),
     * never a device, a share, a whole volume or a drive of this driver (checked below)
     */
    FsDevice = IoGetRelatedDeviceObject(File);
    if (FsDevice == NULL ||
        (FsDevice->DeviceType != FILE_DEVICE_DISK_FILE_SYSTEM &&
         FsDevice->DeviceType != FILE_DEVICE_CD_ROM_FILE_SYSTEM) ||
        (File->FileName.Length == 0 && File->RelatedFileObject == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (File->Vpb != NULL && File->Vpb->RealDevice != NULL &&
        File->Vpb->RealDevice->DriverObject == DriverObject)
    {
        return STATUS_NOT_SUPPORTED;
    }

    /*
     * Nothing may change the image while a file system has it mounted: the file system reads the same sectors more
     * than once and keeps what it read. The file object the drive keeps must not let others write (its share
     * mode then keeps every later open for write out, with a sharing violation), and must not write itself.
     */
    if (File->SharedWrite || File->WriteAccess)
    {
        return STATUS_SHARING_VIOLATION;
    }

    Status = ZwQueryInformationFile(KernelHandle, &IoStatus, &FileStdInfo,
                                    sizeof(FileStdInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    if (FileStdInfo.Directory ||
        FileStdInfo.EndOfFile.QuadPart < VCD_SECTOR_SIZE ||
        (FileStdInfo.EndOfFile.QuadPart >> VCD_SECTOR_SHIFT) > VCD_MAX_SECTORS)
    {
        return STATUS_UNRECOGNIZED_MEDIA;
    }

    /*
     * The reads of the drive are paging reads that go around the file's cache: what a writer
     * wrote before the open (a download that finished a moment ago) has to be on the disk first.
     */
    if (File->SectionObjectPointer != NULL && File->SectionObjectPointer->SharedCacheMap != NULL)
    {
        CcFlushCache(File->SectionObjectPointer, NULL, 0, &IoStatus);
        if (!NT_SUCCESS(IoStatus.Status))
        {
            return IoStatus.Status;
        }
    }

    /* Whole sectors only */
    Size->QuadPart = FileStdInfo.EndOfFile.QuadPart & ~((LONGLONG)VCD_SECTOR_SIZE - 1);
    return STATUS_SUCCESS;
}

/*
 * Puts the image behind File, checked by ViCheckImage, into the drive. KernelHandle (a handle in the system handle
 * table) and the reference on File are consumed on success only. No I/O: also under ViMutex.
 */
static NTSTATUS
ViInstallImage(PDEVICE_OBJECT DeviceObject, PFILE_OBJECT File, HANDLE KernelHandle, LARGE_INTEGER Size,
               PCWSTR Path, USHORT PathLength, ULONG Flags)
{
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    UNICODE_STRING Name;

    if (DeviceExtension->IsControl)
    {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (PathLength > VCD_MAX_PATH_BYTES || (PathLength & 1))
    {
        PathLength = 0;
    }

    ExAcquireFastMutex(&DeviceExtension->Lock);
    /* A drive on its way out (the sweep removes it) takes no new media either */
    if (DeviceExtension->Dying || DeviceExtension->RemovePending || DeviceExtension->VolumeObject != NULL ||
        DeviceExtension->HeldObject != NULL)
    {
        ExReleaseFastMutex(&DeviceExtension->Lock);
        return (DeviceExtension->Dying || DeviceExtension->RemovePending) ? STATUS_DEVICE_DOES_NOT_EXIST :
                                                                           STATUS_DEVICE_NOT_READY;
    }

    DeviceExtension->VolumeSize = Size;
    DeviceExtension->VolumeObject = File;
    DeviceExtension->ImageHandle = KernelHandle;
    DeviceExtension->Flags = Flags & (MOUNT_FLAG_SUPP_UDF | MOUNT_FLAG_SUPP_JOLIET);
    ++DeviceExtension->ChangeCount;
    /* The first access makes the file system mount */
    SetFlag(DeviceObject->Flags, DO_VERIFY_VOLUME);

    ViFreeUnicodeString(&DeviceExtension->ImageName);
    if (PathLength != 0 && NT_SUCCESS(ViAllocateUnicodeString(PathLength, &DeviceExtension->ImageName)))
    {
        Name.Buffer = (PWSTR)Path;
        Name.Length = Name.MaximumLength = PathLength;
        RtlCopyUnicodeString(&DeviceExtension->ImageName, &Name);
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);

    return STATUS_SUCCESS;
}

/*
 * Takes the image of a handle that the caller gave us (access check against the caller's mode): a reference on its
 * file object and a kernel handle of it, checked by ViCheckImage. Release both with ViCloseImage. Not under ViMutex.
 */
static NTSTATUS
ViOpenUserImage(PDRIVER_OBJECT DriverObject, ULONG64 UserHandle, KPROCESSOR_MODE Mode,
                PFILE_OBJECT *ImageFile, PHANDLE ImageHandle, PLARGE_INTEGER Size)
{
    NTSTATUS Status;
    PFILE_OBJECT File, CopiedFile;
    HANDLE KernelHandle, SystemProcess;

    *ImageFile = NULL;
    *ImageHandle = NULL;
    Status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)UserHandle, FILE_READ_DATA,
                                       *IoFileObjectType, Mode, (PVOID *)&File, NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /*
     * A handle of our own keeps the file open after the caller's handle is closed. It is a copy of the
     * caller's handle with the same access: a new handle made from the file object would query the
     * file's security descriptor from the file system while attached to the system process.
     */
    Status = ObOpenObjectByPointer(PsInitialSystemProcess, OBJ_KERNEL_HANDLE, NULL, PROCESS_DUP_HANDLE,
                                   *PsProcessType, KernelMode, &SystemProcess);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(File);
        return Status;
    }
    Status = ZwDuplicateObject(NtCurrentProcess(), (HANDLE)(ULONG_PTR)UserHandle, SystemProcess,
                               &KernelHandle, 0, OBJ_KERNEL_HANDLE, DUPLICATE_SAME_ACCESS);
    ZwClose(SystemProcess);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(File);
        return Status;
    }

    /*
     * The caller's handle value was checked above and copied just now: another thread of the caller can
     * close it and open something else under the same value in between. The copy has to lead to the file
     * object that was checked (and that passed the access check), or nothing is mounted.
     */
    Status = ObReferenceObjectByHandle(KernelHandle, 0, *IoFileObjectType, KernelMode, (PVOID *)&CopiedFile, NULL);
    if (NT_SUCCESS(Status))
    {
        if (CopiedFile != File)
        {
            Status = STATUS_INVALID_HANDLE;
        }
        ObDereferenceObject(CopiedFile);
    }
    if (NT_SUCCESS(Status))
    {
        Status = ViCheckImage(DriverObject, File, KernelHandle, Size);
    }
    if (!NT_SUCCESS(Status))
    {
        ZwClose(KernelHandle);
        ObDereferenceObject(File);
        return Status;
    }

    *ImageFile = File;
    *ImageHandle = KernelHandle;
    return STATUS_SUCCESS;
}

/* Mounts the image of a handle that the caller gave us into an existing drive (IOCTL_VCDROM_MOUNT_IMAGE) */
static NTSTATUS
ViMountHandle(PDEVICE_OBJECT DeviceObject, ULONG64 UserHandle, KPROCESSOR_MODE Mode,
              PCWSTR Path, USHORT PathLength, ULONG Flags)
{
    NTSTATUS Status;
    PFILE_OBJECT File;
    HANDLE KernelHandle;
    LARGE_INTEGER Size;

    Status = ViOpenUserImage(DeviceObject->DriverObject, UserHandle, Mode, &File, &KernelHandle, &Size);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = ViInstallImage(DeviceObject, File, KernelHandle, Size, Path, PathLength, Flags);
    if (!NT_SUCCESS(Status))
    {
        ViCloseImage(File, KernelHandle);
    }
    return Status;
}

/*
 * Mounts an image by name: the persistent mounts of the registry (system context, no caller), and the
 * reload of an ejected image. The name of a reload is the path a caller gave at the mount, which is only
 * a text: it is opened with the access checks of the calling thread (CallerAccess), so that nobody reads
 * through the drive a file that he cannot open himself.
 */
static NTSTATUS
ViMountPath(PDEVICE_OBJECT DeviceObject, PUNICODE_STRING Image, ULONG Flags, BOOLEAN CallerAccess)
{
    NTSTATUS Status;
    HANDLE ImgHandle;
    PFILE_OBJECT File;
    IO_STATUS_BLOCK IoStatus;
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER Size;

    InitializeObjectAttributes(&ObjectAttributes, Image,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | (CallerAccess ? OBJ_FORCE_ACCESS_CHECK : 0),
                               NULL, NULL);
    Status = ZwCreateFile(&ImgHandle, FILE_READ_DATA | SYNCHRONIZE, &ObjectAttributes,
                          &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                          FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = ObReferenceObjectByHandle(ImgHandle, FILE_READ_DATA, *IoFileObjectType, KernelMode,
                                       (PVOID *)&File, NULL);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(ImgHandle);
        return Status;
    }

    Status = ViCheckImage(DeviceObject->DriverObject, File, ImgHandle, &Size);
    if (NT_SUCCESS(Status))
    {
        Status = ViInstallImage(DeviceObject, File, ImgHandle, Size, Image->Buffer, Image->Length, Flags);
    }
    if (!NT_SUCCESS(Status))
    {
        ViCloseImage(File, ImgHandle);
    }
    return Status;
}

static VOID
ViLoadImagesFromRegistry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WCHAR Letter[2];
    WCHAR PathBuffer[100], ResBuffer[255];
    PWSTR Registry;

    /* The path of the service key: it has to be NUL terminated for the query */
    Registry = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length + sizeof(WCHAR), VCD_TAG);
    if (Registry == NULL)
    {
        return;
    }
    RtlCopyMemory(Registry, RegistryPath->Buffer, RegistryPath->Length);
    Registry[RegistryPath->Length / sizeof(WCHAR)] = UNICODE_NULL;

    /* Parameters\DeviceX\IMAGE = path: create drive X and mount that image */
    for (Letter[0] = L'A', Letter[1] = UNICODE_NULL; Letter[0] <= L'Z'; ++Letter[0])
    {
        NTSTATUS Status;
        UNICODE_STRING Path, ResString;
        RTL_QUERY_REGISTRY_TABLE QueryTable[3];
        PDEVICE_OBJECT DeviceObject;
        WCHAR Effective;

        RtlZeroMemory(PathBuffer, sizeof(PathBuffer));
        RtlInitEmptyUnicodeString(&Path, PathBuffer, sizeof(PathBuffer) - sizeof(WCHAR));
        RtlAppendUnicodeToString(&Path, L"Parameters\\Device");
        RtlAppendUnicodeToString(&Path, Letter);

        RtlZeroMemory(ResBuffer, sizeof(ResBuffer));
        RtlInitEmptyUnicodeString(&ResString, ResBuffer, sizeof(ResBuffer) - sizeof(WCHAR));

        RtlZeroMemory(&QueryTable[0], sizeof(QueryTable));
        QueryTable[0].Name = Path.Buffer;
        QueryTable[0].Flags = RTL_QUERY_REGISTRY_SUBKEY;
        QueryTable[1].Name = L"IMAGE";
        QueryTable[1].Flags = RTL_QUERY_REGISTRY_DIRECT;
        QueryTable[1].EntryContext = &ResString;

        Status = RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Registry, QueryTable, NULL, NULL);
        if (!NT_SUCCESS(Status))
        {
            continue;
        }

        ViAcquireDrives();
        /* Images an administrator configured for every boot: the I/O manager's default, readable by all, as before */
        Status = ViCreateDriveLetter(DriverObject, Letter[0], NULL, NULL, &Effective, &DeviceObject);
        ViReleaseDrives();
        if (NT_SUCCESS(Status))
        {
            Status = ViMountPath(DeviceObject, &ResString, 0, FALSE);
            if (!NT_SUCCESS(Status))
            {
                ViAcquireDrives();
                ViDeleteDevice(DeviceObject);
                ViReleaseDrives();
            }
        }
    }

    ExFreePoolWithTag(Registry, VCD_TAG);
}

static NTSTATUS
ViVerifyVolume(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    SetFlag(DeviceObject->Flags, DO_VERIFY_VOLUME);

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_VERIFY_REQUIRED;

    IoSetHardErrorOrVerifyDevice(Irp, DeviceObject);

    return STATUS_VERIFY_REQUIRED;
}

/*
 * Reads from the image the way the memory manager reads a page: a paging read on the file object,
 * waited for in this thread. The status and the byte count come from the file system.
 */
static NTSTATUS
ViReadFile(PFILE_OBJECT File, PMDL Mdl, PLARGE_INTEGER Offset, ULONG Length, PIO_STATUS_BLOCK IoStatusBlock)
{
    KEVENT Event;
    PIRP LowerIrp, TopLevel;
    PIO_STACK_LOCATION Stack;
    PDEVICE_OBJECT DeviceObject;

    DeviceObject = IoGetRelatedDeviceObject(File);
    LowerIrp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (LowerIrp == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    LowerIrp->RequestorMode = KernelMode;
    LowerIrp->UserIosb = IoStatusBlock;
    LowerIrp->MdlAddress = Mdl;
    LowerIrp->Flags = IRP_NOCACHE | IRP_PAGING_IO | IRP_SYNCHRONOUS_PAGING_IO;
    LowerIrp->UserEvent = &Event;
    LowerIrp->UserBuffer = (PVOID)((ULONG_PTR)Mdl->StartVa + Mdl->ByteOffset);
    LowerIrp->Tail.Overlay.OriginalFileObject = File;
    LowerIrp->Tail.Overlay.Thread = PsGetCurrentThread();

    Stack = IoGetNextIrpStackLocation(LowerIrp);
    Stack->MajorFunction = IRP_MJ_READ;
    Stack->FileObject = File;
    Stack->Parameters.Read.Length = Length;
    Stack->Parameters.Read.ByteOffset.QuadPart = Offset->QuadPart;

    IoStatusBlock->Status = STATUS_PENDING;
    IoStatusBlock->Information = 0;
    /*
     * The thread usually comes from the file system of the disc (CDFS, UDFS), which has set the top-level IRP
     * to a context of its own. The file system of the image must not take that for its own request or for a
     * recursive one of its own: it gets the thread as a top-level caller, and the value comes back afterwards.
     */
    TopLevel = IoGetTopLevelIrp();
    IoSetTopLevelIrp(NULL);
    (VOID)IoCallDriver(DeviceObject, LowerIrp);
    /* Always wait: the completion signals the event (and the status block) in every case */
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    IoSetTopLevelIrp(TopLevel);

    return IoStatusBlock->Status;
}

/* Hides the UDF or the Joliet descriptors of a hybrid disc from the file systems, when asked */
static VOID
ViSuppressDescriptors(PDEVICE_EXTENSION DeviceExtension, PUCHAR Buffer, ULONGLONG FirstSector, ULONG Sectors)
{
    ULONG i;

    for (i = 0; i < Sectors && (FirstSector + i) < 0x20; i++)
    {
        PUCHAR Sector = Buffer + (i << VCD_SECTOR_SHIFT);

        /* NSR0x of UDF becomes NSR00 */
        if (BooleanFlagOn(DeviceExtension->Flags, MOUNT_FLAG_SUPP_UDF) &&
            Sector[0] == 0 && Sector[1] == 'N' && Sector[2] == 'S' && Sector[3] == 'R' && Sector[4] == '0')
        {
            Sector[5] = '0';
        }

        /* The supplementary descriptor of Joliet loses its CD001 */
        if (BooleanFlagOn(DeviceExtension->Flags, MOUNT_FLAG_SUPP_JOLIET) &&
            Sector[0] == 2 && Sector[1] == 'C' && Sector[2] == 'D' && Sector[3] == '0' &&
            Sector[4] == '0' && Sector[5] == '1')
        {
            Sector[5] = '0';
        }
    }
}

NTSTATUS
NTAPI
VcdRead(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    PFILE_OBJECT File;
    LARGE_INTEGER Offset, Size;
    ULONG Length;
    PUCHAR Buffer;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    Offset = Stack->Parameters.Read.ByteOffset;
    Length = Stack->Parameters.Read.Length;

    if (DeviceExtension->IsControl)
    {
        Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
        goto Done;
    }

    /* Take our own reference on the image: an eject meanwhile cannot free it under this read */
    ExAcquireFastMutex(&DeviceExtension->Lock);
    File = DeviceExtension->VolumeObject;
    Size = DeviceExtension->VolumeSize;
    if (File != NULL)
    {
        ObReferenceObject(File);
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);

    if (File == NULL)
    {
        /* A user-induced error: the file system needs to know which device to verify */
        IoSetHardErrorOrVerifyDevice(Irp, DeviceObject);
        Status = ViSetIoStatus(STATUS_NO_MEDIA_IN_DEVICE, 0, Irp);
        goto Done;
    }

    /* A mounted file system reads with the verify override */
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        ObDereferenceObject(File);
        Status = ViVerifyVolume(DeviceObject, Irp);
        goto Done;
    }

    if (Length == 0)
    {
        Status = ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
    }
    else if (Irp->MdlAddress == NULL || Irp->MdlAddress->ByteCount < Length)
    {
        Status = ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }
    else if (Offset.QuadPart < 0 || (Offset.QuadPart & (VCD_SECTOR_SIZE - 1)) != 0 ||
             (Length & (VCD_SECTOR_SIZE - 1)) != 0)
    {
        /* Not a whole number of sectors */
        Status = ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }
    else if (Offset.QuadPart >= Size.QuadPart || (ULONGLONG)Length > (ULONGLONG)(Size.QuadPart - Offset.QuadPart))
    {
        /* Past the end of the disc */
        Status = ViSetIoStatus(STATUS_NONEXISTENT_SECTOR, 0, Irp);
    }
    else
    {
        Status = ViReadFile(File, Irp->MdlAddress, &Offset, Length, &IoStatus);
        if (NT_SUCCESS(Status))
        {
            Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
            if (Buffer == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                ViSetIoStatus(Status, 0, Irp);
            }
            else
            {
                /* A short read (a file that shrank): the rest of the sectors is zeros */
                if (IoStatus.Information < Length)
                {
                    RtlZeroMemory(Buffer + IoStatus.Information, Length - IoStatus.Information);
                }
                if (DeviceExtension->Flags != 0)
                {
                    ViSuppressDescriptors(DeviceExtension, Buffer,
                                          (ULONGLONG)Offset.QuadPart >> VCD_SECTOR_SHIFT, Length >> VCD_SECTOR_SHIFT);
                }
                ViSetIoStatus(STATUS_SUCCESS, Length, Irp);
            }
        }
        else
        {
            ViSetIoStatus(Status, 0, Irp);
        }
    }

    ObDereferenceObject(File);

Done:
    IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    return Status;
}

static NTSTATUS
ViCreateDevice(PDEVICE_OBJECT ControlObject, PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PDEVICE_OBJECT DeviceObject;
    WCHAR Letter = 0;
    VI_CALLER Caller;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(WCHAR))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(WCHAR), Irp);
    }

    /*
     * An empty drive holds a drive letter of the global namespace for nothing; mounting an image needs no empty
     * drive (IOCTL_VCDROM_ATTACH_IMAGE makes its own). Creating one is for administrators.
     */
    if (Irp->RequestorMode != KernelMode && !ViCallerIsAdmin(Irp))
    {
        return ViSetIoStatus(STATUS_ACCESS_DENIED, 0, Irp);
    }

    Status = ViQueryCaller(Irp, &Caller);
    if (!NT_SUCCESS(Status))
    {
        ViReleaseCaller(&Caller);
        return ViSetIoStatus(Status, 0, Irp);
    }
    ViAcquireDrives();
    /* An administrator's empty drive for the legacy tools: the I/O manager's default, readable by all, as before */
    Status = ViCreateDriveLetter(ControlObject->DriverObject, 0, NULL, &Caller, &Letter, &DeviceObject);
    ViReleaseDrives();
    ViReleaseCaller(&Caller);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    *(WCHAR *)Irp->AssociatedIrp.SystemBuffer = Letter;
    return ViSetIoStatus(STATUS_SUCCESS, sizeof(WCHAR), Irp);
}

/*
 * The letter of the drive that serves File: the same file object, or another open of the same
 * file (same FCB on the same volume). 0 if none. Caller holds ViMutex.
 * With Held, a drive that was ejected and keeps the image (HeldObject) is found too: the file is still the attached
 * disk of its owner (detach, query), but it is not in use for another attach (Windows 10: a second
 * attach of the image gets another letter, the emptied drive stays).
 * The exact file object is looked for first, in the served images and then in the held ones, and only then the same
 * file through another open: a handle that is held on one drive must not find the drive of a second attach of the
 * same image.
 */
static WCHAR
ViFindLetter(PDRIVER_OBJECT DriverObject, PFILE_OBJECT File, BOOLEAN Held)
{
    PLIST_ENTRY Entry;
    PDEVICE_EXTENSION DeviceExtension;
    PFILE_OBJECT Image;
    ULONG Pass;
    WCHAR Letter = 0;

    UNREFERENCED_PARAMETER(DriverObject);

    /* Pass 0: served, exact object. 1: held, exact object. 2: served, same file. 3: held, same file. */
    for (Pass = 0; Pass < 4 && Letter == 0; Pass++)
    {
        if ((Pass & 1) != 0 && !Held)
        {
            continue;
        }
        for (Entry = ViDrives.Flink; Entry != &ViDrives && Letter == 0; Entry = Entry->Flink)
        {
            DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
            if (DeviceExtension->GlobalName.Buffer == NULL)
            {
                continue;
            }

            ExAcquireFastMutex(&DeviceExtension->Lock);
            Image = (Pass & 1) ? DeviceExtension->HeldObject : DeviceExtension->VolumeObject;
            if (Image != NULL &&
                (Pass < 2 ? Image == File
                          : (Image->FsContext != NULL && Image->FsContext == File->FsContext &&
                             Image->Vpb == File->Vpb)))
            {
                Letter = DeviceExtension->GlobalName.Buffer[VCD_LETTER_INDEX];
            }
            ExReleaseFastMutex(&DeviceExtension->Lock);
        }
    }

    return Letter;
}

static NTSTATUS
ViAttachImage(PDEVICE_OBJECT ControlObject, PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PDEVICE_OBJECT DeviceObject = NULL;
    PATTACH_PARAMETERS Params;
    PDEVICE_EXTENSION DeviceExtension;
    PFILE_OBJECT File = NULL;
    HANDLE KernelHandle = NULL;
    LARGE_INTEGER Size;
    PSECURITY_DESCRIPTOR CallerDescriptor = NULL, DefaultDescriptor = NULL;
    WCHAR Letter = 0;
    VI_CALLER Caller;
    PLIST_ENTRY Entry;
    ULONG Count, Leaving, Tries;
    LARGE_INTEGER Wait;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(ATTACH_PARAMETERS))
    {
        return ViSetIoStatus(STATUS_INFO_LENGTH_MISMATCH, 0, Irp);
    }
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(WCHAR))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(WCHAR), Irp);
    }
    Params = Irp->AssociatedIrp.SystemBuffer;
    if ((Params->AttachFlags & ~ATTACH_FLAG_DETACH_ON_CLOSE) != 0)
    {
        return ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }
    /*
     * The links are global: a letter of the caller's choice could be one that a program or a service of another
     * user expects to find a disk of its own at later. Choosing the letter is for administrators; anybody else gets
     * the first free one.
     */
    Status = ViQueryCaller(Irp, &Caller);
    if (!NT_SUCCESS(Status))
    {
        goto Done;
    }
    if (Irp->RequestorMode != KernelMode)
    {
        /*
         * A sandboxed caller (a restricted token, a low integrity level, an AppContainer) does not make global drive
         * letters, nor a disc that the same user's other programs would then trust; neither does a caller that acts
         * for nobody. Administrators included: the sandbox is meant to hold for them too.
         */
        if (Caller.Sandboxed || Caller.Sid == NULL)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Done;
        }
        if (Params->Letter != 0 && !Caller.Admin)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Done;
        }
        /* The drives of a non-administrator go when the logon session ends (ViSessionEnded) */
        if (!Caller.Admin)
        {
            Status = SeMarkLogonSessionForTerminationNotification(&Caller.Logon);
            if (!NT_SUCCESS(Status))
            {
                goto Done;
            }
        }
    }

    /* The caller's descriptor for the drive, or the default one: the disc is not for other users */
    Status = ViCaptureCallerDescriptor(Irp, &CallerDescriptor);
    if (!NT_SUCCESS(Status))
    {
        goto Done;
    }
    if (CallerDescriptor == NULL)
    {
        Status = ViDefaultDescriptor(Caller.Sid, &DefaultDescriptor);
        if (!NT_SUCCESS(Status))
        {
            goto Done;
        }
    }

    /* The file is taken and checked (file I/O) before ViMutex */
    Status = ViOpenUserImage(ControlObject->DriverObject, Params->Mount.FileHandle, Irp->RequestorMode,
                             &File, &KernelHandle, &Size);
    if (!NT_SUCCESS(Status))
    {
        goto Done;
    }

    ViAcquireDrives();
    /*
     * The letters are global and few: a user who is not an administrator has at most VCD_MAX_USER_DRIVES drives
     * at a time, also those on their way out, which still hold their letter (and which a user could otherwise keep
     * there with an open handle of the volume). Those that the sweep is removing get two seconds to go.
     */
    for (Tries = 0; NT_SUCCESS(Status) && Irp->RequestorMode != KernelMode && !Caller.Admin; Tries++)
    {
        Count = Leaving = 0;
        for (Entry = ViDrives.Flink; Entry != &ViDrives; Entry = Entry->Flink)
        {
            DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
            if (DeviceExtension->OwnerSid != NULL && RtlEqualSid(DeviceExtension->OwnerSid, Caller.Sid))
            {
                Count++;
                Leaving += DeviceExtension->RemovePending ? 1 : 0;
            }
        }
        if (Count < VCD_MAX_USER_DRIVES)
        {
            break;
        }
        if (Leaving == 0 || Tries == 8)
        {
            Status = STATUS_QUOTA_EXCEEDED;
            break;
        }
        ViReleaseDrives();
        KeSetEvent(&ViSweepEvent, IO_NO_INCREMENT, FALSE);
        Wait.QuadPart = -2500000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &Wait);
        ViAcquireDrives();
    }
    /* One image is one drive: the file is in use already */
    if (NT_SUCCESS(Status) && ViFindLetter(ControlObject->DriverObject, File, FALSE) != 0)
    {
        Status = STATUS_SHARING_VIOLATION;
    }
    if (NT_SUCCESS(Status))
    {
        Status = ViCreateDriveLetter(ControlObject->DriverObject, (WCHAR)RtlUpcaseUnicodeChar(Params->Letter),
                                     CallerDescriptor != NULL ? CallerDescriptor : DefaultDescriptor,
                                     &Caller, &Letter, &DeviceObject);
    }
    if (NT_SUCCESS(Status))
    {
        Status = ViInstallImage(DeviceObject, File, KernelHandle, Size,
                                Params->Mount.Path, Params->Mount.Length, Params->Mount.Flags);
        if (!NT_SUCCESS(Status))
        {
            ViDeleteDevice(DeviceObject);
        }
        else
        {
            /* The drive has the image now */
            File = NULL;
            KernelHandle = NULL;
            DeviceExtension = DeviceObject->DeviceExtension;
            DeviceExtension->AutoRemove = TRUE;
            if (Params->AttachFlags & ATTACH_FLAG_DETACH_ON_CLOSE)
            {
                DeviceExtension->Owner = Stack->FileObject;
            }
        }
    }
    ViReleaseDrives();

Done:
    if (File != NULL || KernelHandle != NULL)
    {
        ViCloseImage(File, KernelHandle);
    }
    ViReleaseCaller(&Caller);
    /* The drive keeps a copy of its own */
    if (CallerDescriptor != NULL)
    {
        ExFreePoolWithTag(CallerDescriptor, VCD_TAG);
    }
    if (DefaultDescriptor != NULL)
    {
        ExFreePoolWithTag(DefaultDescriptor, VCD_TAG);
    }

    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    *(WCHAR *)Irp->AssociatedIrp.SystemBuffer = Letter;
    return ViSetIoStatus(STATUS_SUCCESS, sizeof(WCHAR), Irp);
}

static NTSTATUS
ViQueryImage(PDEVICE_OBJECT ControlObject, PIRP Irp)
{
    NTSTATUS Status;
    PFILE_OBJECT File;
    PIO_STACK_LOCATION Stack;
    PQUERY_IMAGE_PARAMETERS Params;
    WCHAR Letter = 0;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(QUERY_IMAGE_PARAMETERS))
    {
        return ViSetIoStatus(STATUS_INFO_LENGTH_MISMATCH, 0, Irp);
    }
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(WCHAR))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(WCHAR), Irp);
    }
    Params = Irp->AssociatedIrp.SystemBuffer;

    Status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)Params->FileHandle, 0, *IoFileObjectType,
                                       Irp->RequestorMode, (PVOID *)&File, NULL);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    ViAcquireDrives();
    Letter = ViFindLetter(ControlObject->DriverObject, File, TRUE);
    ViReleaseDrives();
    ObDereferenceObject(File);

    if (Letter == 0)
    {
        return ViSetIoStatus(STATUS_NOT_FOUND, 0, Irp);
    }
    *(WCHAR *)Irp->AssociatedIrp.SystemBuffer = Letter;
    return ViSetIoStatus(STATUS_SUCCESS, sizeof(WCHAR), Irp);
}

static NTSTATUS
ViGetDriveGeometry(PDEVICE_OBJECT DeviceObject, PIRP Irp, BOOLEAN Extended)
{
    PDISK_GEOMETRY DiskGeo;
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    LONGLONG Sectors;
    ULONG Length;

    ExAcquireFastMutex(&DeviceExtension->Lock);
    Sectors = (DeviceExtension->VolumeObject != NULL) ? (DeviceExtension->VolumeSize.QuadPart >> VCD_SECTOR_SHIFT) : -1;
    ExReleaseFastMutex(&DeviceExtension->Lock);
    if (Sectors < 0)
    {
        return ViSetIoStatus(STATUS_NO_MEDIA_IN_DEVICE, 0, Irp);
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        return ViVerifyVolume(DeviceObject, Irp);
    }

    Length = Extended ? FIELD_OFFSET(DISK_GEOMETRY_EX, Data) : sizeof(DISK_GEOMETRY);
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < Length)
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, Length, Irp);
    }

    DiskGeo = Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(DiskGeo, sizeof(*DiskGeo));
    DiskGeo->MediaType = RemovableMedia;
    DiskGeo->BytesPerSector = VCD_SECTOR_SIZE;
    DiskGeo->SectorsPerTrack = (ULONG)Sectors;
    DiskGeo->Cylinders.QuadPart = 1;
    DiskGeo->TracksPerCylinder = 1;
    if (Extended)
    {
        /* The size lets a file system see the whole disc when the lead-out of the TOC wraps (over 256 minutes) */
        ((PDISK_GEOMETRY_EX)DiskGeo)->DiskSize.QuadPart = Sectors << VCD_SECTOR_SHIFT;
    }

    return ViSetIoStatus(STATUS_SUCCESS, Length, Irp);
}

static NTSTATUS
ViCheckVerify(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    ULONG ChangeCount;
    BOOLEAN HasMedia;

    ExAcquireFastMutex(&DeviceExtension->Lock);
    HasMedia = (DeviceExtension->VolumeObject != NULL);
    ChangeCount = DeviceExtension->ChangeCount;
    ExReleaseFastMutex(&DeviceExtension->Lock);
    if (!HasMedia)
    {
        return ViSetIoStatus(STATUS_NO_MEDIA_IN_DEVICE, 0, Irp);
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        return ViVerifyVolume(DeviceObject, Irp);
    }

    /* The change count only when the caller has room for it */
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(ULONG))
    {
        *(PULONG)Irp->AssociatedIrp.SystemBuffer = ChangeCount;
        return ViSetIoStatus(STATUS_SUCCESS, sizeof(ULONG), Irp);
    }

    return ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
}

static ULONG
ViComputeAddress(ULONG Address)
{
    UCHAR Local[4];

    /* Convert LBA to MSF */
    Local[0] = 0;
    Local[1] = (UCHAR)(Address / 4500);
    Local[2] = (UCHAR)(Address % 4500 / 75);
    Local[3] = (UCHAR)(Address + 108 * Local[1] - 75 * Local[2]);

    return *(ULONG *)(&Local[0]);
}

static VOID
ViFillInTrackData(PTRACK_DATA TrackData, UCHAR Control, UCHAR Adr, UCHAR TrackNumber, ULONG Address)
{
    TrackData->Reserved = 0;
    TrackData->Reserved1 = 0;
    TrackData->Control = Control & 0xF;
    TrackData->Adr = Adr;
    TrackData->TrackNumber = TrackNumber;
    *(ULONG *)(&TrackData->Address[0]) = ViComputeAddress(Address);
}

static NTSTATUS
ViGetSectors(PDEVICE_EXTENSION DeviceExtension, PULONG Sectors)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&DeviceExtension->Lock);
    if (DeviceExtension->VolumeObject == NULL)
    {
        Status = STATUS_NO_MEDIA_IN_DEVICE;
    }
    else
    {
        *Sectors = (ULONG)(DeviceExtension->VolumeSize.QuadPart >> VCD_SECTOR_SHIFT);
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);
    return Status;
}

static VOID
ViFillToc(PCDROM_TOC Toc, ULONG Sectors)
{
    Toc->Length[0] = 0;
    Toc->Length[1] = 8;
    Toc->FirstTrack = 1;
    Toc->LastTrack = 1;
    /* An ISO file is a single data track with a 2 s gap */
    ViFillInTrackData(Toc->TrackData, TOC_DATA_TRACK, ADR_NO_MODE_INFORMATION, 1, 150);
    ViFillInTrackData(&Toc->TrackData[1], TOC_DATA_TRACK, ADR_NO_MODE_INFORMATION, TOC_LAST_TRACK, Sectors + 150);
}

static NTSTATUS
ViReadToc(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    ULONG Sectors;
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    Status = ViGetSectors(DeviceExtension, &Sectors);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        return ViVerifyVolume(DeviceObject, Irp);
    }

    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(CDROM_TOC))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(CDROM_TOC), Irp);
    }

    RtlZeroMemory(Irp->AssociatedIrp.SystemBuffer, sizeof(CDROM_TOC));
    ViFillToc(Irp->AssociatedIrp.SystemBuffer, Sectors);

    return ViSetIoStatus(STATUS_SUCCESS, sizeof(CDROM_TOC), Irp);
}

static NTSTATUS
ViReadTocEx(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    ULONG Sectors;
    PIO_STACK_LOCATION Stack;
    CDROM_READ_TOC_EX TocEx;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    Status = ViGetSectors(DeviceExtension, &Sectors);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        return ViVerifyVolume(DeviceObject, Irp);
    }

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(CDROM_READ_TOC_EX))
    {
        return ViSetIoStatus(STATUS_INFO_LENGTH_MISMATCH, sizeof(CDROM_READ_TOC_EX), Irp);
    }
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < MAXIMUM_CDROM_SIZE)
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, MAXIMUM_CDROM_SIZE, Irp);
    }

    /* The input and the output share one buffer: keep a copy of the request */
    RtlCopyMemory(&TocEx, Irp->AssociatedIrp.SystemBuffer, sizeof(TocEx));
    if ((TocEx.Reserved1 != 0) || (TocEx.Reserved2 != 0) || (TocEx.Reserved3 != 0))
    {
        return ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }

    if (((TocEx.Format == CDROM_READ_TOC_EX_FORMAT_SESSION) ||
         (TocEx.Format == CDROM_READ_TOC_EX_FORMAT_PMA) ||
         (TocEx.Format == CDROM_READ_TOC_EX_FORMAT_ATIP)) &&
        TocEx.SessionTrack != 0)
    {
        return ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }

    if ((TocEx.Format != CDROM_READ_TOC_EX_FORMAT_TOC) &&
        (TocEx.Format != CDROM_READ_TOC_EX_FORMAT_FULL_TOC) &&
        (TocEx.Format != CDROM_READ_TOC_EX_FORMAT_CDTEXT) &&
        (TocEx.Format != CDROM_READ_TOC_EX_FORMAT_SESSION) &&
        (TocEx.Format != CDROM_READ_TOC_EX_FORMAT_PMA) &&
        (TocEx.Format != CDROM_READ_TOC_EX_FORMAT_ATIP))
    {
        return ViSetIoStatus(STATUS_INVALID_PARAMETER, 0, Irp);
    }

    RtlZeroMemory(Irp->AssociatedIrp.SystemBuffer, MAXIMUM_CDROM_SIZE);
    ViFillToc(Irp->AssociatedIrp.SystemBuffer, Sectors);

    return ViSetIoStatus(STATUS_SUCCESS, sizeof(CDROM_TOC), Irp);
}

static NTSTATUS
ViGetLastSession(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    ULONG Sectors;
    PIO_STACK_LOCATION Stack;
    PCDROM_TOC_SESSION_DATA Toc;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    Status = ViGetSectors(DeviceExtension, &Sectors);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (BooleanFlagOn(DeviceObject->Flags, DO_VERIFY_VOLUME) &&
        !BooleanFlagOn(Stack->Flags, SL_OVERRIDE_VERIFY_VOLUME))
    {
        return ViVerifyVolume(DeviceObject, Irp);
    }

    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(CDROM_TOC_SESSION_DATA))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(CDROM_TOC_SESSION_DATA), Irp);
    }

    Toc = Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(Toc, sizeof(*Toc));
    Toc->Length[0] = 0;
    Toc->Length[1] = 8;
    Toc->FirstCompleteSession = 1;
    Toc->LastCompleteSession = 1;
    ViFillInTrackData(Toc->TrackData, TOC_DATA_TRACK, ADR_NO_MODE_INFORMATION, 1, 150);

    return ViSetIoStatus(STATUS_SUCCESS, sizeof(CDROM_TOC_SESSION_DATA), Irp);
}

static NTSTATUS
ViEnumerateDrives(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDRIVES_LIST DrivesList;
    PIO_STACK_LOCATION Stack;
    PLIST_ENTRY Entry;
    PDEVICE_EXTENSION DeviceExtension;

    UNREFERENCED_PARAMETER(DeviceObject);

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(DRIVES_LIST))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(DRIVES_LIST), Irp);
    }

    DrivesList = Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(DrivesList, sizeof(*DrivesList));

    ViAcquireDrives();
    for (Entry = ViDrives.Flink; Entry != &ViDrives; Entry = Entry->Flink)
    {
        DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
        if (DeviceExtension->GlobalName.Buffer == NULL ||
            DrivesList->Count >= RTL_NUMBER_OF(DrivesList->Drives))
        {
            continue;
        }
        /* \GLOBAL??\X: -> X */
        DrivesList->Drives[DrivesList->Count++] = DeviceExtension->GlobalName.Buffer[VCD_LETTER_INDEX];
    }
    ViReleaseDrives();

    return ViSetIoStatus(STATUS_SUCCESS, sizeof(DRIVES_LIST), Irp);
}

static NTSTATUS
ViGetImagePath(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIMAGE_PATH ImagePath;
    PIO_STACK_LOCATION Stack;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(IMAGE_PATH))
    {
        return ViSetIoStatus(STATUS_BUFFER_TOO_SMALL, sizeof(IMAGE_PATH), Irp);
    }

    ImagePath = Irp->AssociatedIrp.SystemBuffer;
    RtlZeroMemory(ImagePath, sizeof(*ImagePath));
    ExAcquireFastMutex(&DeviceExtension->Lock);
    ImagePath->Mounted = (DeviceExtension->VolumeObject != NULL);
    if (DeviceExtension->ImageName.Length != 0 && DeviceExtension->ImageName.Length <= VCD_MAX_PATH_BYTES)
    {
        ImagePath->Length = DeviceExtension->ImageName.Length;
        RtlCopyMemory(ImagePath->Path, DeviceExtension->ImageName.Buffer, DeviceExtension->ImageName.Length);
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);

    return ViSetIoStatus(STATUS_SUCCESS, sizeof(IMAGE_PATH), Irp);
}

static NTSTATUS
ViEjectMedia(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    if (DeviceExtension->IsControl)
    {
        return ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
    }

    if (DeviceExtension->AutoRemove)
    {
        BOOLEAN Ejected;

        /* An eject of a drive that is empty already (ejected before) is done: the drive stays as it is */
        ExAcquireFastMutex(&DeviceExtension->Lock);
        Ejected = (DeviceExtension->VolumeObject == NULL && DeviceExtension->HeldObject != NULL);
        ExReleaseFastMutex(&DeviceExtension->Lock);
        if (Ejected)
        {
            return ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
        }
    }

    if (DeviceExtension->AutoRemove && ViLiveVolume(DeviceObject, FALSE))
    {
        /* Lock and dismount the volume first (the shell and DetachVirtualDisk do) */
        return ViSetIoStatus(STATUS_DEVICE_BUSY, 0, Irp);
    }

    SetFlag(DeviceObject->Flags, DO_VERIFY_VOLUME);

    if (DeviceExtension->AutoRemove)
    {
        /* The media of an attached image goes, the drive letter does not */
        ViAcquireDrives();
        if (DeviceExtension->Dying)
        {
            ViReleaseDrives();
            return ViSetIoStatus(STATUS_DEVICE_DOES_NOT_EXIST, 0, Irp);
        }
        if (!ViBlockMounts(DeviceObject, FALSE) || ViLiveVolume(DeviceObject, FALSE))
        {
            /* Mounted, or being mounted, since the check above: refused as above (a drive the sweep is to
             * remove keeps refusing mounts) */
            if (!DeviceExtension->RemovePending)
            {
                ViAllowMounts(DeviceObject);
            }
            ViReleaseDrives();
            return ViSetIoStatus(STATUS_DEVICE_BUSY, 0, Irp);
        }
        if (DeviceExtension->RemovePending || DeviceExtension->Owner == NULL)
        {
            /* A drive without an owner (a permanent attach), or one that is on its way out already, goes with its
             * media: at once, or by the sweep when the volume is locked (by the handle that ejects) or a RAW volume
             * is left. The image is let go with it. */
            ViRemoveDrive(DeviceObject);
        }
        else
        {
            /* A drive whose owner still holds the handle of the attach keeps its letter, empty, and the image stays
             * open (the file is still the attached disk of its owner: a query finds it; another attach of the file
             * is not refused by it and gets another letter) until the drive is deleted (DetachVirtualDisk,
             * the owner's handle closing, a delete request) */
            ViHoldImage(DeviceExtension);
            ViAllowMounts(DeviceObject);
        }
        ViReleaseDrives();
        return ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
    }

    /* The drive stays, the image can be mounted again (IOCTL_STORAGE_LOAD_MEDIA) */
    ViReleaseImage(DeviceExtension);
    return ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
}

static NTSTATUS
ViRemountMedia(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    UNICODE_STRING Image;
    PDEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    /*
     * The open below is checked against the thread that runs here: for a request of a program that a driver
     * above passed on from another thread (a worker of the system), that would not be the program's access
     */
    if (Irp->RequestorMode != KernelMode && Irp->Tail.Overlay.Thread != PsGetCurrentThread())
    {
        return ViSetIoStatus(STATUS_ACCESS_DENIED, 0, Irp);
    }

    ExAcquireFastMutex(&DeviceExtension->Lock);
    Status = ViAllocateUnicodeString(DeviceExtension->ImageName.MaximumLength, &Image);
    if (NT_SUCCESS(Status))
    {
        RtlCopyUnicodeString(&Image, &DeviceExtension->ImageName);
    }
    ExReleaseFastMutex(&DeviceExtension->Lock);
    if (!NT_SUCCESS(Status))
    {
        return ViSetIoStatus(Status, 0, Irp);
    }

    /*
     * The name is the path given at the mount, not proof of what was mounted: open it with the access of the
     * caller, never with the access of the system (a user could name a file he cannot read)
     */
    Status = ViMountPath(DeviceObject, &Image, DeviceExtension->Flags, TRUE);
    ViFreeUnicodeString(&Image);

    return ViSetIoStatus(Status, 0, Irp);
}

NTSTATUS
NTAPI
VcdDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PMOUNT_PARAMETERS MountParameters;
    PDEVICE_EXTENSION DeviceExtension;

    DeviceExtension = DeviceObject->DeviceExtension;
    Stack = IoGetCurrentIrpStackLocation(Irp);

    /* What removes a disc or changes it is for the user who mounted it, and for administrators */
    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_VCDROM_DELETE_DRIVE:
        case IOCTL_VCDROM_MOUNT_IMAGE:
        case IOCTL_STORAGE_EJECT_MEDIA:
        case IOCTL_CDROM_EJECT_MEDIA:
        case IOCTL_STORAGE_LOAD_MEDIA:
            if (!DeviceExtension->IsControl && !ViMayControl(DeviceExtension, Irp))
            {
                Status = ViSetIoStatus(STATUS_ACCESS_DENIED, 0, Irp);
                goto Complete;
            }
            break;

        default:
            break;
    }

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        /* First of all, our private IOCTLs */
        case IOCTL_VCDROM_CREATE_DRIVE:
            if (!DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            Status = ViCreateDevice(DeviceObject, Irp);
            break;

        case IOCTL_VCDROM_ATTACH_IMAGE:
            if (!DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            Status = ViAttachImage(DeviceObject, Irp);
            break;

        case IOCTL_VCDROM_QUERY_IMAGE:
            if (!DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            Status = ViQueryImage(DeviceObject, Irp);
            break;

        case IOCTL_VCDROM_DELETE_DRIVE:
            /* Never the control device itself */
            if (DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            ViAcquireDrives();
            if (DeviceExtension->Dying)
            {
                Status = STATUS_DEVICE_DOES_NOT_EXIST;
            }
            else
            {
                /* With a volume still on it, the drive goes once the volume is down */
                ViRemoveDrive(DeviceObject);
                Status = STATUS_SUCCESS;
            }
            ViReleaseDrives();
            ViSetIoStatus(Status, 0, Irp);
            break;

        case IOCTL_VCDROM_MOUNT_IMAGE:
            if (DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(MOUNT_PARAMETERS))
            {
                Status = ViSetIoStatus(STATUS_INFO_LENGTH_MISMATCH, 0, Irp);
                break;
            }
            MountParameters = Irp->AssociatedIrp.SystemBuffer;
            Status = ViMountHandle(DeviceObject, MountParameters->FileHandle, Irp->RequestorMode,
                                   MountParameters->Path, MountParameters->Length, MountParameters->Flags);
            ViSetIoStatus(Status, 0, Irp);
            break;

        case IOCTL_VCDROM_ENUMERATE_DRIVES:
            Status = ViEnumerateDrives(DeviceObject, Irp);
            break;

        case IOCTL_VCDROM_GET_IMAGE_PATH:
            if (DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }
            Status = ViGetImagePath(DeviceObject, Irp);
            break;

        /* Now, IOCTLs we have to handle as class driver; none of them on the control device */
        case IOCTL_DISK_GET_DRIVE_GEOMETRY:
        case IOCTL_CDROM_GET_DRIVE_GEOMETRY:
        case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX:
        case IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX:
        case IOCTL_DISK_CHECK_VERIFY:
        case IOCTL_CDROM_CHECK_VERIFY:
        case IOCTL_STORAGE_CHECK_VERIFY:
        case IOCTL_STORAGE_CHECK_VERIFY2:
        case IOCTL_CDROM_READ_TOC:
        case IOCTL_CDROM_READ_TOC_EX:
        case IOCTL_CDROM_GET_LAST_SESSION:
        case IOCTL_STORAGE_EJECT_MEDIA:
        case IOCTL_CDROM_EJECT_MEDIA:
        case IOCTL_STORAGE_MEDIA_REMOVAL:
        case IOCTL_DISK_MEDIA_REMOVAL:
        case IOCTL_CDROM_MEDIA_REMOVAL:
        case IOCTL_STORAGE_LOAD_MEDIA:
            if (DeviceExtension->IsControl)
            {
                Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
                break;
            }

            switch (Stack->Parameters.DeviceIoControl.IoControlCode)
            {
                case IOCTL_DISK_GET_DRIVE_GEOMETRY:
                case IOCTL_CDROM_GET_DRIVE_GEOMETRY:
                    Status = ViGetDriveGeometry(DeviceObject, Irp, FALSE);
                    break;

                case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX:
                case IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX:
                    Status = ViGetDriveGeometry(DeviceObject, Irp, TRUE);
                    break;

                case IOCTL_DISK_CHECK_VERIFY:
                case IOCTL_CDROM_CHECK_VERIFY:
                case IOCTL_STORAGE_CHECK_VERIFY:
                case IOCTL_STORAGE_CHECK_VERIFY2:
                    Status = ViCheckVerify(DeviceObject, Irp);
                    break;

                case IOCTL_CDROM_READ_TOC:
                    Status = ViReadToc(DeviceObject, Irp);
                    break;

                case IOCTL_CDROM_READ_TOC_EX:
                    Status = ViReadTocEx(DeviceObject, Irp);
                    break;

                case IOCTL_CDROM_GET_LAST_SESSION:
                    Status = ViGetLastSession(DeviceObject, Irp);
                    break;

                case IOCTL_STORAGE_EJECT_MEDIA:
                case IOCTL_CDROM_EJECT_MEDIA:
                    Status = ViEjectMedia(DeviceObject, Irp);
                    break;

                case IOCTL_STORAGE_MEDIA_REMOVAL:
                case IOCTL_DISK_MEDIA_REMOVAL:
                case IOCTL_CDROM_MEDIA_REMOVAL:
                    /* The shell asks to allow the removal before it ejects: nothing here locks a disc in */
                    Status = ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
                    break;

                default: /* IOCTL_STORAGE_LOAD_MEDIA: mount again what the drive had before */
                    ExAcquireFastMutex(&DeviceExtension->Lock);
                    Status = (DeviceExtension->ImageName.Buffer == NULL || DeviceExtension->VolumeObject != NULL) ?
                             STATUS_SUCCESS : STATUS_PENDING;
                    ExReleaseFastMutex(&DeviceExtension->Lock);
                    if (Status == STATUS_PENDING)
                    {
                        Status = ViRemountMedia(DeviceObject, Irp);
                    }
                    else
                    {
                        ViSetIoStatus(Status, 0, Irp);
                    }
                    break;
            }
            break;

        default:
            Status = ViSetIoStatus(STATUS_INVALID_DEVICE_REQUEST, 0, Irp);
            DPRINT1("IOCTL: %x not supported\n", Stack->Parameters.DeviceIoControl.IoControlCode);
            break;
    }

Complete:
    /* Depending on the failure code, we may force a verify */
    if (!NT_SUCCESS(Status) && Status != STATUS_VERIFY_REQUIRED)
    {
        if (Status == STATUS_DEVICE_NOT_READY || Status == STATUS_IO_TIMEOUT ||
            Status == STATUS_MEDIA_WRITE_PROTECTED || Status == STATUS_NO_MEDIA_IN_DEVICE ||
            Status == STATUS_UNRECOGNIZED_MEDIA || Status == STATUS_WRONG_VOLUME)
        {
            IoSetHardErrorOrVerifyDevice(Irp, DeviceObject);
        }
    }

    IoCompleteRequest(Irp, IO_DISK_INCREMENT);

    return Status;
}

/* The control handle of a process that attached with ATTACH_FLAG_DETACH_ON_CLOSE is closed: its drives go */
NTSTATUS
NTAPI
VcdCleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PLIST_ENTRY Entry, Next;
    PDEVICE_EXTENSION DeviceExtension;
    PFILE_OBJECT File = IoGetCurrentIrpStackLocation(Irp)->FileObject;

    DeviceExtension = DeviceObject->DeviceExtension;
    if (DeviceExtension->IsControl && File != NULL)
    {
        ViAcquireDrives();
        for (Entry = ViDrives.Flink; Entry != &ViDrives; Entry = Next)
        {
            Next = Entry->Flink;
            DeviceExtension = CONTAINING_RECORD(Entry, DEVICE_EXTENSION, DriveLink);
            if (DeviceExtension->Owner == File)
            {
                DeviceExtension->Owner = NULL;
                ViRemoveDrive(DeviceExtension->DeviceObject);
            }
        }
        ViReleaseDrives();
    }

    ViSetIoStatus(STATUS_SUCCESS, 0, Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;
    UNICODE_STRING DeviceName;
    PDEVICE_OBJECT DeviceObject;
    PDEVICE_EXTENSION DeviceExtension;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Thread;

    KeInitializeMutex(&ViMutex, 0);
    InitializeListHead(&ViDrives);
    KeInitializeEvent(&ViSweepEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&ViClosesLock);

    DriverObject->DriverUnload = VcdUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = VcdHandle;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VcdHandle;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = VcdCleanup;
    DriverObject->MajorFunction[IRP_MJ_READ] = VcdRead;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VcdDeviceControl;

    /*
     * The control device receives the private IOCTLs. It is not a CD-ROM device: a CD-ROM device has a volume
     * parameter block, so an open of it mounts a file system (RAW at least) that then takes the cleanup of the
     * handle for itself, and the drives attached with ATTACH_FLAG_DETACH_ON_CLOSE would never go. An open with a
     * name below it is checked like an open of it.
     */
    RtlInitUnicodeString(&DeviceName, L"\\Device\\VirtualCdRom");
    Status = IoCreateDevice(DriverObject, sizeof(DEVICE_EXTENSION), &DeviceName,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    ViInitializeDeviceExtension(DeviceObject, TRUE);
    DeviceExtension = DeviceObject->DeviceExtension;

    Status = ViAllocateUnicodeString(sizeof(L"\\??\\VirtualCdRom") + sizeof(WCHAR), &DeviceExtension->GlobalName);
    if (NT_SUCCESS(Status))
    {
        RtlAppendUnicodeToString(&DeviceExtension->GlobalName, L"\\??\\VirtualCdRom");
        Status = IoCreateSymbolicLink(&DeviceExtension->GlobalName, &DeviceName);
    }
    if (!NT_SUCCESS(Status))
    {
        ViFreeUnicodeString(&DeviceExtension->GlobalName);
        IoDeleteDevice(DeviceObject);
        return Status;
    }
    ClearFlag(DeviceObject->Flags, DO_DEVICE_INITIALIZING);
    ViControlDevice = DeviceObject;

    /* Without the sweep a drive whose owner went with a volume mounted stays empty until an eject */
    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, SYNCHRONIZE, &ObjectAttributes, NULL, NULL, ViSweepDrives, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&ViSweepThread,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            ViSweepThread = NULL;
        }
        ZwClose(Thread);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("No sweep thread: %lx\n", Status);
    }
    else
    {
        /* The drives of non-administrators go with their logon session (the sweep thread removes them) */
        Status = SeRegisterLogonSessionTerminatedRoutine(ViSessionEnded);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("No logon session notification: %lx\n", Status);
        }
    }

    /* Images that were set up to be mounted at every start */
    ViLoadImagesFromRegistry(DriverObject, RegistryPath);

    return STATUS_SUCCESS;
}
