/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoPnpRemove test driver: a PnP driver deletes its last device in IRP_MN_REMOVE_DEVICE
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * The driver reports a root device (IoReportDetectedDevice) from a work item, after its DriverEntry
 * has returned without a device (so it is a PnP driver), and attaches its device on top of it. The
 * user-mode part disables the device. While the driver handles IRP_MN_REMOVE_DEVICE it detaches and
 * deletes its only device and then goes on running in its dispatch routine, as drivers do: its Unload
 * routine must not have run yet. The PnP manager unloads the driver after the request has returned.
 * The progress is written to the service key (Reported, Removed, Unloaded) for the user-mode part.
 */

#include <kmt_test.h>

#define NDEBUG
#include <debug.h>

static PDRIVER_OBJECT TestDriver;
static PDEVICE_OBJECT Fdo;
static PDEVICE_OBJECT LowerDevice;
static UNICODE_STRING ServiceKey;
static WCHAR ServiceKeyBuffer[256];
static WORK_QUEUE_ITEM ReportItem;
static volatile LONG InRemove;
static volatile LONG RemoveSeen;
static volatile LONG UnloadRan;

static DRIVER_DISPATCH TestPassDown;
static DRIVER_DISPATCH TestPnp;
static DRIVER_DISPATCH TestPower;
static DRIVER_ADD_DEVICE TestAddDevice;
static WORKER_THREAD_ROUTINE ReportWorker;

static
VOID
WriteServiceValue(
    _In_ PCWSTR Name,
    _In_ ULONG Value)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING ValueName;
    HANDLE Key;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &ServiceKey, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_SET_VALUE, &ObjectAttributes);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    RtlInitUnicodeString(&ValueName, Name);
    Status = ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
    ok_eq_hex(Status, STATUS_SUCCESS);
    ZwClose(Key);
}

static
VOID
NTAPI
ReportWorker(
    _In_ PVOID Context)
{
    PDEVICE_OBJECT Pdo = NULL;
    PDEVICE_OBJECT Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    Status = IoReportDetectedDevice(TestDriver, InterfaceTypeUndefined, -1, -1, NULL, NULL, FALSE, &Pdo);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Pdo)
    {
        WriteServiceValue(L"Reported", 2);
        return;
    }

    Status = IoCreateDevice(TestDriver, 0, NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        WriteServiceValue(L"Reported", 2);
        return;
    }

    LowerDevice = IoAttachDeviceToDeviceStack(Device, Pdo);
    ok(LowerDevice != NULL, "IoAttachDeviceToDeviceStack failed\n");
    if (!LowerDevice)
    {
        IoDeleteDevice(Device);
        WriteServiceValue(L"Reported", 2);
        return;
    }

    Fdo = Device;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    WriteServiceValue(L"Reported", 1);
}

static
NTSTATUS
NTAPI
TestAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    /* The device of this driver is reported by the driver itself */
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(PhysicalDeviceObject);
    return STATUS_UNSUCCESSFUL;
}

static
NTSTATUS
NTAPI
TestPassDown(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    if (!LowerDevice)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TestPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TestPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_OBJECT Lower = LowerDevice;
    NTSTATUS Status;

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_REMOVE_DEVICE:
            break;

        /* The function driver of the stack agrees: the root bus driver leaves the status as it is */
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_STOP_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            return TestPassDown(DeviceObject, Irp);

        default:
            return TestPassDown(DeviceObject, Irp);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;

    InterlockedExchange(&InRemove, 1);

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Lower, Irp);

    IoDetachDevice(Lower);
    LowerDevice = NULL;
    Fdo = NULL;
    IoDeleteDevice(DeviceObject);

    /* The driver has no device now, and it is still running here */
    ok(!UnloadRan, "The driver was unloaded inside IoDeleteDevice while it handled IRP_MN_REMOVE_DEVICE\n");

    InterlockedExchange(&RemoveSeen, 1);
    InterlockedExchange(&InRemove, 0);
    WriteServiceValue(L"Removed", 1);
    return Status;
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    ULONG i;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(DeviceName);

    /* No device in DriverEntry: the driver is a PnP driver */
    *Flags = TESTENTRY_NO_CREATE_DEVICE | TESTENTRY_NO_REGISTER_DISPATCH;

    TestDriver = DriverObject;

    /* A static buffer: the unload frees nothing which the dispatch routine may still use */
    RtlInitEmptyUnicodeString(&ServiceKey, ServiceKeyBuffer, sizeof(ServiceKeyBuffer));
    RtlCopyUnicodeString(&ServiceKey, RegistryPath);
    ok(ServiceKey.Length == RegistryPath->Length, "Service key path too long\n");

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        DriverObject->MajorFunction[i] = TestPassDown;
    DriverObject->MajorFunction[IRP_MJ_PNP] = TestPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = TestPower;
    DriverObject->DriverExtension->AddDevice = TestAddDevice;

    ExInitializeWorkItem(&ReportItem, ReportWorker, NULL);
    ExQueueWorkItem(&ReportItem, DelayedWorkQueue);

    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    ok(!InRemove, "Unload runs while the driver handles IRP_MN_REMOVE_DEVICE\n");
    InterlockedExchange(&UnloadRan, 1);

    WriteServiceValue(L"Unloaded", RemoveSeen ? 1 : 2);
}
