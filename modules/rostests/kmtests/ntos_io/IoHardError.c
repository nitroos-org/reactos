/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel-Mode Test Suite IoRaiseHardError test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

static volatile LONG Completed;
static NTSTATUS CompletedStatus;

static
NTSTATUS
NTAPI
HardErrorCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    CompletedStatus = Irp->IoStatus.Status;
    InterlockedExchange(&Completed, 1);
    /* The IRP is ours: the test frees it */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* An IRP as a file system sees it when it raises a hard error for it */
static
PIRP
MakeIrp(
    _In_ ULONG Flags,
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction)
{
    PIRP Irp;
    PIO_STACK_LOCATION Stack;

    Irp = IoAllocateIrp(1, FALSE);
    if (!Irp)
        return NULL;

    Irp->Flags = Flags;
    Irp->RequestorMode = KernelMode;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    IoSetCompletionRoutine(Irp, HardErrorCompletion, NULL, TRUE, TRUE, TRUE);
    IoSetNextIrpStackLocation(Irp);
    Stack = IoGetCurrentIrpStackLocation(Irp);
    Stack->MajorFunction = MajorFunction;
    Stack->MinorFunction = MinorFunction;

    /* What the file system stores before it raises the hard error */
    Irp->IoStatus.Status = STATUS_NO_MEDIA_IN_DEVICE;
    Irp->IoStatus.Information = 0x1234;
    Completed = 0;
    CompletedStatus = STATUS_PENDING;
    return Irp;
}

static
VOID
TestWaitedRequest(
    _In_ ULONG Flags,
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction,
    _In_ PCSTR Name)
{
    PIRP Irp;

    Irp = MakeIrp(Flags, MajorFunction, MinorFunction);
    if (skip(Irp != NULL, "No IRP\n"))
        return;

    /* The I/O manager waits for a mount or a verify, and Mm for paging I/O,
     * with normal kernel APCs disabled: a hard error must not need an APC
     * of the waiting thread to complete the request */
    KeEnterCriticalRegion();
    IoRaiseHardError(Irp, NULL, NULL);
    ok(Completed == 1, "%s: the request was not completed by IoRaiseHardError\n", Name);
    KeLeaveCriticalRegion();

    /* Before the fix the APC ran only here */
    ok(Completed == 1, "%s: the request was not completed\n", Name);
    ok_eq_hex(CompletedStatus, STATUS_NO_MEDIA_IN_DEVICE);
    ok_eq_ulongptr(Irp->IoStatus.Information, (ULONG_PTR)0);
    IoFreeIrp(Irp);
}

START_TEST(IoHardError)
{
    PIRP Irp;

    ok_irql(PASSIVE_LEVEL);

    if (skip(!PsGetCurrentThread()->HardErrorsAreDisabled,
             "Hard errors are disabled on this thread\n"))
        return;

    TestWaitedRequest(IRP_MOUNT_COMPLETION | IRP_SYNCHRONOUS_PAGING_IO,
                      IRP_MJ_FILE_SYSTEM_CONTROL, IRP_MN_MOUNT_VOLUME, "mount");
    TestWaitedRequest(IRP_MOUNT_COMPLETION | IRP_SYNCHRONOUS_PAGING_IO,
                      IRP_MJ_FILE_SYSTEM_CONTROL, IRP_MN_VERIFY_VOLUME, "verify");
    TestWaitedRequest(IRP_PAGING_IO | IRP_NOCACHE,
                      IRP_MJ_READ, 0, "paging read");

    /* Another request: the pop-up runs in the thread of the request. Windows
     * shows a real pop-up there, so only on ReactOS, which has none yet: the
     * request completes with the error of the driver, not with another one */
    if (!is_reactos())
        return;

    Irp = MakeIrp(0, IRP_MJ_READ, 0);
    if (skip(Irp != NULL, "No IRP\n"))
        return;
    IoRaiseHardError(Irp, NULL, NULL);
    /* A kernel APC to the current thread at PASSIVE_LEVEL runs at once */
    ok(Completed == 1, "read: the request was not completed\n");
    ok_eq_hex(CompletedStatus, STATUS_NO_MEDIA_IN_DEVICE);
    IoFreeIrp(Irp);
}
