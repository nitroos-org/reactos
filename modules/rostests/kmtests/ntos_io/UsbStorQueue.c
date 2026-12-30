/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite for the request queue of the USB storage driver: cancelled SCSI requests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Needs a USB disk attached through usbstor (the test looks for a disk whose lowest device object belongs to
 * \Driver\USBSTOR, and skips without one). It sends SCSI READ requests for the first sectors straight to that device
 * object; it writes nothing to the disk. Every request must be completed exactly once, and the disk must still
 * answer a plain read afterwards.
 *
 * Each request (IRP, SRB, event, completion count) is allocated from pool. A request that does not complete within
 * WAIT_MS stays allocated for good, so a completion that comes later still writes into memory the test owns.
 */

#include <kmt_test.h>
#include <srb.h>

#define SECTOR          512
#define BIG_SECTORS     128         /* 64 KiB: the largest single transfer usbstor takes */
#define OP_READ10       0x28
#define WAIT_MS         10000
#define LATE_MS         2000
#define STRESS_ROUNDS   100
#define ROUND_PAUSE_MS  100         /* lets the disk become idle before the next round */
#define TAG_REQUEST     'qSUK'

typedef struct _TEST_REQUEST
{
    SCSI_REQUEST_BLOCK Srb;
    UCHAR Sense[18];
    KEVENT Done;
    LONG Completions;
    PIRP Irp;
    PVOID Buffer;
    LONG LowerRefs;             /* object reference count of SampleDevice when the request completed */
} TEST_REQUEST, *PTEST_REQUEST;

static PDEVICE_OBJECT UsbDisk;
static LONG
DevicePointerCount(
    _In_ PDEVICE_OBJECT Device)
{
    /* the object manager's count: the one a reference taken with ObReferenceObject changes */
    LONG_PTR Count = ObfReferenceObject(Device);

    ObfDereferenceObject(Device);
    return (LONG)(Count - 1);
}

static PDEVICE_OBJECT SampleDevice;     /* when set: its reference count is recorded at each completion */

static
NTSTATUS
NTAPI
RequestDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PTEST_REQUEST Request = Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    if (SampleDevice)
        Request->LowerRefs = DevicePointerCount(SampleDevice);
    InterlockedIncrement(&Request->Completions);
    KeSetEvent(&Request->Done, IO_NO_INCREMENT, FALSE);
    /* the test owns the IRP and frees it */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* only for a request that completed (or was never sent) */
static
VOID
FreeRead(
    _In_opt_ PTEST_REQUEST Request)
{
    if (!Request)
        return;
    if (Request->Irp)
    {
        if (Request->Irp->MdlAddress)
            IoFreeMdl(Request->Irp->MdlAddress);
        IoFreeIrp(Request->Irp);
    }
    if (Request->Buffer)
        ExFreePoolWithTag(Request->Buffer, TAG_REQUEST);
    ExFreePoolWithTag(Request, TAG_REQUEST);
}

/* a READ(10) of Sectors sectors from sector 0, or NULL; DataOut sends it with the data-out direction instead */
static
PTEST_REQUEST
NewRead(
    _In_ ULONG Sectors,
    _In_ BOOLEAN DataOut)
{
    PTEST_REQUEST Request;
    PIO_STACK_LOCATION Stack;
    ULONG Length = Sectors * SECTOR;

    Request = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Request), TAG_REQUEST);
    if (!Request)
    {
        ok(FALSE, "out of memory\n");
        return NULL;
    }
    RtlZeroMemory(Request, sizeof(*Request));
    KeInitializeEvent(&Request->Done, NotificationEvent, FALSE);
    Request->Buffer = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_REQUEST);
    Request->Irp = IoAllocateIrp(UsbDisk->StackSize, FALSE);
    if (!Request->Buffer || !Request->Irp ||
        !IoAllocateMdl(Request->Buffer, Length, FALSE, FALSE, Request->Irp))
    {
        ok(FALSE, "out of memory\n");
        FreeRead(Request);
        return NULL;
    }
    RtlFillMemory(Request->Buffer, Length, 0xA5);
    MmBuildMdlForNonPagedPool(Request->Irp->MdlAddress);

    Request->Srb.Length = sizeof(SCSI_REQUEST_BLOCK);
    Request->Srb.Function = SRB_FUNCTION_EXECUTE_SCSI;
    Request->Srb.CdbLength = 10;
    Request->Srb.SrbFlags = DataOut ? SRB_FLAGS_DATA_OUT : SRB_FLAGS_DATA_IN;
    Request->Srb.DataTransferLength = Length;
    Request->Srb.DataBuffer = Request->Buffer;
    Request->Srb.SenseInfoBuffer = Request->Sense;
    Request->Srb.SenseInfoBufferLength = sizeof(Request->Sense);
    Request->Srb.TimeOutValue = 10;
    Request->Srb.OriginalRequest = Request->Irp;
    Request->Srb.Cdb[0] = OP_READ10;
    Request->Srb.Cdb[7] = (UCHAR)(Sectors >> 8);
    Request->Srb.Cdb[8] = (UCHAR)Sectors;

    Stack = IoGetNextIrpStackLocation(Request->Irp);
    Stack->MajorFunction = IRP_MJ_SCSI;
    Stack->Parameters.Scsi.Srb = &Request->Srb;
    IoSetCompletionRoutine(Request->Irp, RequestDone, Request, TRUE, TRUE, TRUE);
    return Request;
}

/*
 * TRUE when it completed within WAIT_MS. FALSE: the request stays allocated (it is never freed), and the caller must
 * not free it.
 */
static
BOOLEAN
WaitDone(
    _In_ PTEST_REQUEST Request,
    _In_ PCSTR What)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    Timeout.QuadPart = -10000LL * WAIT_MS;
    Status = KeWaitForSingleObject(&Request->Done, Executive, KernelMode, FALSE, &Timeout);
    ok(Status == STATUS_SUCCESS, "%s: not completed within %u ms\n", What, WAIT_MS);
    if (Status != STATUS_SUCCESS)
    {
        trace("%s: not completed, the request stays allocated\n", What);
        return FALSE;
    }
    return TRUE;
}

/* gives a completion that should not come the time to come */
static
VOID
WaitForLateCompletions(VOID)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * LATE_MS;
    KeDelayExecutionThread(KernelMode, FALSE, &Timeout);
}

/* TRUE when it completed within WAIT_MS and not a second time within LATE_MS; FALSE: the caller must not free it */
static
BOOLEAN
WaitOnce(
    _In_ PTEST_REQUEST Request,
    _In_ PCSTR What)
{
    if (!WaitDone(Request, What))
        return FALSE;
    WaitForLateCompletions();
    ok(Request->Completions == 1, "%s: completed %ld times\n", What, Request->Completions);
    return Request->Completions == 1;
}

/* a plain read of one sector still works */
static
BOOLEAN
ExpectDiskAnswers(
    _In_ PCSTR After)
{
    PTEST_REQUEST Plain;

    Plain = NewRead(1, FALSE);
    if (!Plain)
        return FALSE;
    IoCallDriver(UsbDisk, Plain->Irp);
    if (!WaitOnce(Plain, After))
        return FALSE;
    ok(NT_SUCCESS(Plain->Irp->IoStatus.Status), "read after %s: status 0x%lx\n", After, Plain->Irp->IoStatus.Status);
    FreeRead(Plain);
    return TRUE;
}

/* the lowest device object of the first disk whose lowest device belongs to usbstor, referenced, or NULL */
static
PDEVICE_OBJECT
FindUsbDisk(VOID)
{
    static const UNICODE_STRING UsbStor = RTL_CONSTANT_STRING(L"\\Driver\\USBSTOR");
    WCHAR NameBuffer[64];
    UNICODE_STRING Name;
    PFILE_OBJECT File;
    PDEVICE_OBJECT Top, Base;
    ULONG Disk;

    for (Disk = 0; Disk < 16; Disk++)
    {
        RtlStringCbPrintfW(NameBuffer, sizeof(NameBuffer), L"\\Device\\Harddisk%lu\\Partition0", Disk);
        RtlInitUnicodeString(&Name, NameBuffer);
        if (!NT_SUCCESS(IoGetDeviceObjectPointer(&Name, FILE_READ_ATTRIBUTES, &File, &Top)))
            continue;
        Base = IoGetDeviceAttachmentBaseRef(Top);
        ObDereferenceObject(File);
        if (Base && RtlEqualUnicodeString(&Base->DriverObject->DriverName, &UsbStor, TRUE))
        {
            trace("USB disk: Harddisk%lu\n", Disk);
            return Base;
        }
        if (Base)
            ObDereferenceObject(Base);
    }
    return NULL;
}

/* cancelled before it is sent, to a disk with nothing else to do: completed once as cancelled */
static
VOID
TestCancelledBeforeIdle(VOID)
{
    PTEST_REQUEST Request;

    Request = NewRead(1, FALSE);
    if (!Request)
        return;
    Request->Irp->Cancel = TRUE;
    IoCallDriver(UsbDisk, Request->Irp);
    if (WaitOnce(Request, "cancelled before sent, disk idle"))
    {
        ok(Request->Irp->IoStatus.Status == STATUS_CANCELLED, "cancelled before sent, disk idle: status 0x%lx\n",
           Request->Irp->IoStatus.Status);
        FreeRead(Request);
    }
    ExpectDiskAnswers("a request cancelled before it was sent to an idle disk");
}

/* cancelled before it is sent, behind a 64 KiB read: completed once as cancelled; the read completes */
static
VOID
TestCancelledBeforeBusy(VOID)
{
    PTEST_REQUEST Big, Request;

    Big = NewRead(BIG_SECTORS, FALSE);
    Request = Big ? NewRead(1, FALSE) : NULL;
    if (!Request)
    {
        FreeRead(Big);
        return;
    }
    Request->Irp->Cancel = TRUE;
    IoCallDriver(UsbDisk, Big->Irp);
    IoCallDriver(UsbDisk, Request->Irp);
    if (WaitOnce(Request, "cancelled before sent, disk busy"))
    {
        ok(Request->Irp->IoStatus.Status == STATUS_CANCELLED, "cancelled before sent, disk busy: status 0x%lx\n",
           Request->Irp->IoStatus.Status);
        FreeRead(Request);
    }
    if (WaitOnce(Big, "64 KiB read before it"))
    {
        ok(NT_SUCCESS(Big->Irp->IoStatus.Status), "64 KiB read: status 0x%lx\n", Big->Irp->IoStatus.Status);
        FreeRead(Big);
    }
    ExpectDiskAnswers("a request cancelled before it was sent to a busy disk");
}

/*
 * Reads sent back to back and cancelled at once, while the one before them runs: each one is completed exactly once,
 * and the disk keeps answering. A request that was not cancelled must be read. A cancelled one is completed as
 * cancelled or as read, or, when the cancel reached it after usbstor had passed it down to the USB stack, as a device
 * error with the bus reset SRB status: the transfer is aborted and usbstor resets the device (traced).
 */
static
VOID
TestCancelWhileWaiting(VOID)
{
    /* the requests of all rounds stay allocated until one wait for late completions after the last round */
    static PTEST_REQUEST Completed[STRESS_ROUNDS * 3];
    PTEST_REQUEST Requests[3];
    BOOLEAN CancelledByTest[3];
    ULONG Round, i, j, Count = 0, Cancelled = 0, Read = 0, Aborted = 0;
    BOOLEAN AllDone = TRUE;
    NTSTATUS Status;
    UCHAR SrbStatus;
    LARGE_INTEGER Pause;

    Pause.QuadPart = -10000LL * ROUND_PAUSE_MS;
    for (Round = 0; Round < STRESS_ROUNDS && AllDone; Round++)
    {
        /* a round that follows the one before it at once is mostly read before the cancel reaches it */
        KeDelayExecutionThread(KernelMode, FALSE, &Pause);

        for (i = 0; i < 3; i++)
        {
            Requests[i] = NewRead(i == 0 ? BIG_SECTORS : 1, FALSE);
            if (!Requests[i])
            {
                for (j = 0; j < i; j++)
                    FreeRead(Requests[j]);
                break;
            }
        }
        if (i < 3)
        {
            AllDone = FALSE;
            break;
        }
        for (i = 0; i < 3; i++)
            IoCallDriver(UsbDisk, Requests[i]->Irp);
        CancelledByTest[0] = FALSE;
        CancelledByTest[1] = CancelledByTest[2] = (Round % 3 == 0);
        CancelledByTest[1 + Round % 2] = TRUE;
        IoCancelIrp(Requests[1 + Round % 2]->Irp);
        if (Round % 3 == 0)
            IoCancelIrp(Requests[2 - Round % 2]->Irp);
        for (i = 0; i < 3; i++)
        {
            if (!WaitDone(Requests[i], "cancelled while another runs"))
            {
                AllDone = FALSE;
                continue;
            }
            Status = Requests[i]->Irp->IoStatus.Status;
            SrbStatus = SRB_STATUS(Requests[i]->Srb.SrbStatus);
            if (CancelledByTest[i] && Status == STATUS_CANCELLED)
                Cancelled++;
            else if (CancelledByTest[i] && Status == STATUS_IO_DEVICE_ERROR && SrbStatus == SRB_STATUS_BUS_RESET)
            {
                trace("round %lu request %lu: cancelled after it was passed down: status 0x%lx, SRB status 0x%x\n",
                      Round, i, Status, Requests[i]->Srb.SrbStatus);
                Aborted++;
            }
            else
            {
                ok(NT_SUCCESS(Status), "round %lu request %lu (%s): status 0x%lx, SRB status 0x%x\n", Round, i,
                   CancelledByTest[i] ? "cancelled" : "not cancelled", Status, Requests[i]->Srb.SrbStatus);
                Read++;
            }
            Completed[Count++] = Requests[i];
        }
        if (!AllDone)
            trace("round %lu: a request did not complete, the rounds stop\n", Round);
    }

    WaitForLateCompletions();
    for (i = 0; i < Count; i++)
    {
        ok(Completed[i]->Completions == 1, "request %lu of the rounds: completed %ld times\n", i,
           Completed[i]->Completions);
        if (Completed[i]->Completions == 1)
            FreeRead(Completed[i]);
    }
    if (!AllDone)
        return;
    trace("%lu rounds: %lu requests cancelled, %lu cancelled after they were passed down, %lu read\n", STRESS_ROUNDS,
          Cancelled, Aborted, Read);
    ExpectDiskAnswers("requests cancelled while another ran");
}

/*
 * A request sent with the wrong data direction ends in a reset recovery (the bus reset status). A read sent right
 * after it waits for the recovery to finish, and is cancelled while it waits: it is completed once, and the disk
 * answers afterwards.
 */
static
VOID
TestCancelDuringReset(VOID)
{
    PTEST_REQUEST Wrong, Request;

    Wrong = NewRead(1, TRUE);
    Request = Wrong ? NewRead(1, FALSE) : NULL;
    if (!Request)
    {
        FreeRead(Wrong);
        return;
    }
    IoCallDriver(UsbDisk, Wrong->Irp);
    if (!WaitOnce(Wrong, "read with the data-out direction"))
    {
        FreeRead(Request);
        return;
    }
    if (SRB_STATUS(Wrong->Srb.SrbStatus) != SRB_STATUS_BUS_RESET)
    {
        skip(FALSE, "the wrong direction gave SRB status 0x%x, status 0x%lx: no reset recovery to cancel during\n",
             Wrong->Srb.SrbStatus, Wrong->Irp->IoStatus.Status);
        FreeRead(Wrong);
        FreeRead(Request);
        ExpectDiskAnswers("a read with the data-out direction");
        return;
    }
    IoCallDriver(UsbDisk, Request->Irp);
    IoCancelIrp(Request->Irp);
    if (WaitOnce(Request, "cancelled during a reset recovery"))
    {
        ok(Request->Irp->IoStatus.Status == STATUS_CANCELLED || NT_SUCCESS(Request->Irp->IoStatus.Status),
           "cancelled during a reset recovery: status 0x%lx\n", Request->Irp->IoStatus.Status);
        trace("cancelled during a reset recovery: status 0x%lx\n", Request->Irp->IoStatus.Status);
        FreeRead(Request);
    }
    FreeRead(Wrong);
    ExpectDiskAnswers("a request cancelled during a reset recovery");
}

START_TEST(UsbStorQueue)
{
    UsbDisk = FindUsbDisk();
    if (!UsbDisk)
    {
        skip(FALSE, "no disk on usbstor\n");
        return;
    }
    TestCancelledBeforeIdle();
    TestCancelledBeforeBusy();
    TestCancelWhileWaiting();
    ObDereferenceObject(UsbDisk);
    UsbDisk = NULL;
}

/*
 * The reset recovery on its own (it depends on how the device answers a request with the wrong data direction):
 * "kmtest UsbStorQueueReset". Before the last plain read, up to 10 reads 500 ms apart show when the disk answers
 * again after the recovery.
 * On QEMU's usb-storage disk this leaves the disk failing every command until it is attached again, with or without
 * the cancel; run it only when named, last, and never before other tests that use the same USB disk.
 */
START_TEST(UsbStorQueueReset)
{
    PTEST_REQUEST Probe;
    LARGE_INTEGER Delay;
    ULONG i, Failed = 0;

    UsbDisk = FindUsbDisk();
    if (!UsbDisk)
    {
        skip(FALSE, "no disk on usbstor\n");
        return;
    }
    TestCancelDuringReset();
    for (i = 0; i < 10; i++)
    {
        Probe = NewRead(1, FALSE);
        if (!Probe)
            break;
        IoCallDriver(UsbDisk, Probe->Irp);
        if (!WaitOnce(Probe, "read after the recovery"))
            break;
        trace("read %lu after the recovery: status 0x%lx, SRB status 0x%x\n", i, Probe->Irp->IoStatus.Status,
              Probe->Srb.SrbStatus);
        if (NT_SUCCESS(Probe->Irp->IoStatus.Status))
        {
            FreeRead(Probe);
            break;
        }
        Failed++;
        FreeRead(Probe);
        Delay.QuadPart = -10000LL * 500;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
    trace("%lu reads failed before one worked (or 10 tried)\n", Failed);
    ExpectDiskAnswers("the reads after the recovery");
    ObDereferenceObject(UsbDisk);
    UsbDisk = NULL;
}

/*
 * The lowest device object below usbstor's function device (the one usbstor attaches to), referenced, or NULL. The
 * disk's own device object (UsbDisk) is a child of the function device: of the objects of the driver, the one that
 * has a device below it is the function device.
 */
static
PDEVICE_OBJECT
FindLowerOfFunctionDevice(VOID)
{
    PDEVICE_OBJECT Devices[16], Lower = NULL;
    ULONG Count = 0, i;

    if (!NT_SUCCESS(IoEnumerateDeviceObjectList(UsbDisk->DriverObject, Devices, sizeof(Devices), &Count)))
        return NULL;
    if (Count > RTL_NUMBER_OF(Devices))
        Count = RTL_NUMBER_OF(Devices);
    for (i = 0; i < Count; i++)
    {
        if (!Lower)
            Lower = IoGetLowerDeviceObject(Devices[i]);
        ObDereferenceObject(Devices[i]);
    }
    return Lower;
}

/*
 * A reset work item of usbstor holds a reference on the device below the function device for as long as it can still
 * send a request to it, so that a removal that goes on without waiting for it cannot free that device under it. The
 * request with the wrong data direction ends in a reset recovery: when it completes, its work item has been queued
 * and cannot have run yet (it needs three requests to the device), so the count is above what it was before; some
 * time later it is back to the count before.
 * Needs a disk on usbstor; skips without one. Named only, like the other rows of this file.
 */
START_TEST(UsbStorResetRefs)
{
    PDEVICE_OBJECT Lower;
    PTEST_REQUEST Wrong;
    LARGE_INTEGER Delay;
    LONG Before;
    ULONG i;

    UsbDisk = FindUsbDisk();
    if (!UsbDisk)
    {
        skip(FALSE, "no disk on usbstor\n");
        return;
    }
    Lower = FindLowerOfFunctionDevice();
    if (!Lower)
    {
        skip(FALSE, "no device below the function device of usbstor\n");
        ObDereferenceObject(UsbDisk);
        UsbDisk = NULL;
        return;
    }
    Wrong = NewRead(1, TRUE);
    if (Wrong)
    {
        Before = DevicePointerCount(Lower);
        SampleDevice = Lower;
        IoCallDriver(UsbDisk, Wrong->Irp);
        if (WaitOnce(Wrong, "read with the data-out direction"))
        {
            SampleDevice = NULL;
            if (SRB_STATUS(Wrong->Srb.SrbStatus) != SRB_STATUS_BUS_RESET)
            {
                skip(FALSE, "the wrong direction gave SRB status 0x%x: no reset recovery\n", Wrong->Srb.SrbStatus);
            }
            else
            {
                ok(Wrong->LowerRefs > Before, "device below usbstor: %ld references when the request ended, %ld before\n",
                   Wrong->LowerRefs, Before);
                for (i = 0; i < 100 && DevicePointerCount(Lower) != Before; i++)
                {
                    Delay.QuadPart = -10000LL * 100;
                    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                }
                ok(DevicePointerCount(Lower) == Before, "device below usbstor: %ld references after the recovery, %ld before\n",
                   DevicePointerCount(Lower), Before);
            }
            FreeRead(Wrong);
        }
        SampleDevice = NULL;
    }
    ObDereferenceObject(Lower);
    ObDereferenceObject(UsbDisk);
    UsbDisk = NULL;
}
