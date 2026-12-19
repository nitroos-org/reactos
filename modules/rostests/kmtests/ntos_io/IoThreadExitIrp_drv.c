/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver: a request built for a thread during the close of its process's handles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The cleanup of a handle of the test device, run by the end of the process that held it (the handles of a process
 * are closed by its last thread on its way out), builds a device control request with
 * IoBuildDeviceIoControlRequest (which gives it the current thread), with an event and a status block of this driver,
 * sends it to a second device of this driver and returns without waiting for it. The second device keeps it
 * IOTEI_HOLD_MS and then completes it from a timer; it has no cancel routine. The request must be finished: its event
 * signalled and its status block written.
 */

#include <kmt_test.h>
#include "IoThreadExitIrp.h"

#define NDEBUG
#include <debug.h>

#define IOCTL_IOTEI_TARGET CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_NEITHER, FILE_ANY_ACCESS)

static KMT_MESSAGE_HANDLER TestMessageHandler;
static KMT_IRP_HANDLER TestCleanup;
static KMT_IRP_HANDLER TargetDeviceControl;

static PDEVICE_OBJECT TargetDevice;
static KSPIN_LOCK StateLock;
static BOOLEAN Armed;
static IOTEI_RESULT State;
static KEVENT RequestEvent;
static IO_STATUS_BLOCK RequestIosb;
static PIRP HeldIrp;
static KTIMER HoldTimer;
static KDPC HoldDpc;
static KEVENT DeviceIdle;

static
VOID
NTAPI
HoldExpired(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2)
{
    PIRP Irp;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    KeAcquireSpinLockAtDpcLevel(&StateLock);
    Irp = HeldIrp;
    HeldIrp = NULL;
    if (Irp)
        State.DeviceCompleted = 1;
    KeReleaseSpinLockFromDpcLevel(&StateLock);

    if (Irp)
    {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    KeSetEvent(&DeviceIdle, IO_NO_INCREMENT, FALSE);
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    UNICODE_STRING TargetName = RTL_CONSTANT_STRING(L"\\Device\\Kmtest-IoThreadExitIrpTarget");
    NTSTATUS Status;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(RegistryPath);

    *DeviceName = L"IoThreadExitIrp";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;

    KeInitializeSpinLock(&StateLock);
    KeInitializeEvent(&RequestEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&DeviceIdle, NotificationEvent, TRUE);
    KeInitializeTimer(&HoldTimer);
    KeInitializeDpc(&HoldDpc, HoldExpired, NULL);

    Status = IoCreateDevice(DriverObject, 0, &TargetName, FILE_DEVICE_UNKNOWN, 0, FALSE, &TargetDevice);
    if (!NT_SUCCESS(Status))
        return Status;

    KmtRegisterIrpHandler(IRP_MJ_DEVICE_CONTROL, TargetDevice, TargetDeviceControl);
    KmtRegisterIrpHandler(IRP_MJ_CLEANUP, NULL, TestCleanup);
    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);

    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    LARGE_INTEGER Timeout;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    /* A request the second device still holds is completed by its timer first */
    Timeout.QuadPart = -10LL * 10000000;
    KeWaitForSingleObject(&DeviceIdle, Executive, KernelMode, FALSE, &Timeout);
    KeFlushQueuedDpcs();

    if (TargetDevice)
        IoDeleteDevice(TargetDevice);
}

/* The second device: holds the request, no cancel routine, completes it from the timer */
static
NTSTATUS
TargetDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IoStackLocation)
{
    LARGE_INTEGER Due;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (IoStackLocation->Parameters.DeviceIoControl.IoControlCode != IOCTL_IOTEI_TARGET)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    IoMarkIrpPending(Irp);
    KeAcquireSpinLock(&StateLock, &OldIrql);
    HeldIrp = Irp;
    KeClearEvent(&DeviceIdle);
    KeReleaseSpinLock(&StateLock, OldIrql);

    Due.QuadPart = -(LONGLONG)IOTEI_HOLD_MS * 10000;
    KeSetTimer(&HoldTimer, Due, &HoldDpc);
    return STATUS_PENDING;
}

/* The cleanup of a handle of the test device: issue the request once per arm, do not wait for it */
static
NTSTATUS
TestCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IoStackLocation)
{
    PIRP Request;
    KIRQL OldIrql;
    BOOLEAN Issue;

    UNREFERENCED_PARAMETER(IoStackLocation);

    KeAcquireSpinLock(&StateLock, &OldIrql);
    Issue = (DeviceObject != TargetDevice) && Armed && !State.Issued;
    if (Issue)
    {
        State.Issued = 1;
        State.CleanupThreadTerminating = PsIsThreadTerminating(PsGetCurrentThread()) ? 1 : 0;
    }
    KeReleaseSpinLock(&StateLock, OldIrql);

    if (Issue)
    {
        KeClearEvent(&RequestEvent);
        RequestIosb.Status = STATUS_PENDING;
        Request = IoBuildDeviceIoControlRequest(IOCTL_IOTEI_TARGET, TargetDevice, NULL, 0, NULL, 0, FALSE,
                                                &RequestEvent, &RequestIosb);
        if (Request)
            State.CallStatus = IoCallDriver(TargetDevice, Request);
        else
            State.CallStatus = STATUS_INSUFFICIENT_RESOURCES;
        /* no wait: the request goes on after this cleanup and after the thread that ran it */
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
TestMessageHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(InLength);

    switch (ControlCode)
    {
        case IOCTL_IOTEI_ARM:
            KeAcquireSpinLock(&StateLock, &OldIrql);
            if (HeldIrp)
            {
                /* the last round's request is still held */
                KeReleaseSpinLock(&StateLock, OldIrql);
                *OutLength = 0;
                return STATUS_DEVICE_BUSY;
            }
            RtlZeroMemory(&State, sizeof(State));
            Armed = TRUE;
            KeReleaseSpinLock(&StateLock, OldIrql);
            *OutLength = 0;
            return STATUS_SUCCESS;

        case IOCTL_IOTEI_RESULT:
            if (!Buffer || *OutLength < sizeof(IOTEI_RESULT))
            {
                *OutLength = 0;
                return STATUS_INVALID_PARAMETER;
            }
            KeAcquireSpinLock(&StateLock, &OldIrql);
            State.EventSignalled = KeReadStateEvent(&RequestEvent) ? 1 : 0;
            State.IosbStatus = RequestIosb.Status;
            RtlCopyMemory(Buffer, &State, sizeof(State));
            KeReleaseSpinLock(&StateLock, OldIrql);
            *OutLength = sizeof(IOTEI_RESULT);
            return STATUS_SUCCESS;

        default:
            *OutLength = 0;
            return STATUS_NOT_SUPPORTED;
    }
}
