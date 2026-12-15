/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoPnpRemove test driver: a PnP driver deletes its last device in IRP_MN_REMOVE_DEVICE
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The driver reports two root devices (IoReportDetectedDevice) from a work item, usually after its
 * DriverEntry has returned without a device (so it is a PnP driver); when the user-mode part asks for it,
 * DriverEntry waits until the work item is done, as happens by chance on another processor, and it is
 * still a PnP driver. It attaches its own devices on top of the root devices:
 * two devices on the first one (the driver is in that stack twice), one on the second. The user-mode
 * part disables the two devices one after the other. While the driver handles IRP_MN_REMOVE_DEVICE it
 * detaches and deletes its device and then goes on running in its dispatch routine, as drivers do: its
 * Unload routine must not have run yet. The removal of the first stack leaves the driver a device in
 * the other stack, so it must stay loaded; the PnP manager unloads it after the removal of the second
 * stack has returned. The progress is written to the service key (Reported, Removed0, Removed1,
 * Unloaded) for the user-mode part.
 * In the legacy case the driver reports nothing: a work item creates a device of the driver before
 * DriverEntry returns, and DriverEntry deletes that device and keeps one it created itself
 * (KeptOwnDevice). The driver is a legacy driver, which the service stop unloads.
 */

#include <kmt_test.h>

#define NDEBUG
#include <debug.h>

#define TEST_STACKS 2

typedef struct _TEST_DEVICE_EXTENSION
{
    PDEVICE_OBJECT LowerDevice;
    ULONG Stack;
    BOOLEAN Top;
} TEST_DEVICE_EXTENSION, *PTEST_DEVICE_EXTENSION;

static PDRIVER_OBJECT TestDriver;
static UNICODE_STRING ServiceKey;
static WCHAR ServiceKeyBuffer[256];
static WORK_QUEUE_ITEM ReportItem;
static KEVENT ReportedEvent;
static volatile LONG InRemove;
static volatile LONG RemovedStacks;
static volatile LONG UnloadRan;
static BOOLEAN LegacyCase;
static PDEVICE_OBJECT WorkerDevice;
static PDEVICE_OBJECT OwnDevice;

static DRIVER_DISPATCH TestPassDown;
static DRIVER_DISPATCH TestPnp;
static DRIVER_DISPATCH TestPower;
static DRIVER_ADD_DEVICE TestAddDevice;
static WORKER_THREAD_ROUTINE ReportWorker;
static WORKER_THREAD_ROUTINE LegacyWorker;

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

/* Creates a device of this driver and attaches it on top of Target */
static
PDEVICE_OBJECT
AttachTestDevice(
    _In_ PDEVICE_OBJECT Target,
    _In_ ULONG Stack,
    _In_ BOOLEAN Top)
{
    PTEST_DEVICE_EXTENSION Extension;
    PDEVICE_OBJECT Device;
    NTSTATUS Status;

    Status = IoCreateDevice(TestDriver, sizeof(*Extension), NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return NULL;

    Extension = Device->DeviceExtension;
    Extension->Stack = Stack;
    Extension->Top = Top;
    Extension->LowerDevice = IoAttachDeviceToDeviceStack(Device, Target);
    ok(Extension->LowerDevice != NULL, "IoAttachDeviceToDeviceStack failed\n");
    if (!Extension->LowerDevice)
    {
        IoDeleteDevice(Device);
        return NULL;
    }

    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return Device;
}

static
BOOLEAN
ReportStack(
    _In_ ULONG Stack)
{
    PDEVICE_OBJECT Pdo = NULL;
    PDEVICE_OBJECT Device;
    NTSTATUS Status;

    Status = IoReportDetectedDevice(TestDriver, InterfaceTypeUndefined, -1, -1, NULL, NULL, FALSE, &Pdo);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Pdo)
        return FALSE;

    /* The first stack has two devices of this driver */
    Device = AttachTestDevice(Pdo, Stack, Stack != 0);
    if (!Device)
        return FALSE;
    if (Stack == 0 && !AttachTestDevice(Device, Stack, TRUE))
        return FALSE;

    return TRUE;
}

static
VOID
NTAPI
ReportWorker(
    _In_ PVOID Context)
{
    ULONG Stack;

    UNREFERENCED_PARAMETER(Context);

    for (Stack = 0; Stack < TEST_STACKS; Stack++)
    {
        if (!ReportStack(Stack))
        {
            WriteServiceValue(L"Reported", 2);
            KeSetEvent(&ReportedEvent, IO_NO_INCREMENT, FALSE);
            return;
        }
    }

    WriteServiceValue(L"Reported", 1);
    KeSetEvent(&ReportedEvent, IO_NO_INCREMENT, FALSE);
}

/* Work item of the legacy case: creates a device of the driver, which DriverEntry deletes */
static
VOID
NTAPI
LegacyWorker(
    _In_ PVOID Context)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    Status = IoCreateDevice(TestDriver, 0, NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &WorkerDevice);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        WorkerDevice = NULL;
    KeSetEvent(&ReportedEvent, IO_NO_INCREMENT, FALSE);
}

/*
 * The legacy case: a work item creates a device of the driver before DriverEntry returns; DriverEntry
 * deletes that device and keeps a device it created itself. The driver is a legacy driver: it stays
 * loaded and the service stop unloads it, and its Unload routine deletes its device.
 */
static
VOID
DriverEntryKeepsOwnDevice(VOID)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    KeInitializeEvent(&ReportedEvent, NotificationEvent, FALSE);
    ExInitializeWorkItem(&ReportItem, LegacyWorker, NULL);
    ExQueueWorkItem(&ReportItem, DelayedWorkQueue);

    Timeout.QuadPart = -10LL * 1000 * 1000 * 10;
    Status = KeWaitForSingleObject(&ReportedEvent, Executive, KernelMode, FALSE, &Timeout);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS || !WorkerDevice)
    {
        WriteServiceValue(L"KeptOwnDevice", 2);
        return;
    }

    Status = IoCreateDevice(TestDriver, 0, NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &OwnDevice);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        OwnDevice = NULL;
    else
        OwnDevice->Flags &= ~DO_DEVICE_INITIALIZING;

    IoDeleteDevice(WorkerDevice);
    WorkerDevice = NULL;

    WriteServiceValue(L"KeptOwnDevice", OwnDevice ? 1 : 2);
}

/* The user-mode part asks for the devices to be reported and attached before DriverEntry returns
 * (HKLM\SOFTWARE\ReactOS-Kmtest\IoPnpRemove, ReportBeforeReturn = 1), or for the legacy case (= 2) */
static
ULONG
ReportBeforeReturn(VOID)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SOFTWARE\\ReactOS-Kmtest\\IoPnpRemove");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"ReportBeforeReturn");
    OBJECT_ATTRIBUTES ObjectAttributes;
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    ULONG Length;
    HANDLE Key;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return 0;
    Status = ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
    ZwClose(Key);
    if (!NT_SUCCESS(Status) || Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG))
        return 0;
    return *(PULONG)Info->Data;
}

static
NTSTATUS
NTAPI
TestAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    /* The devices of this driver are reported by the driver itself */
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
    PTEST_DEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    if (!Extension || !Extension->LowerDevice)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Extension->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TestPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PTEST_DEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Extension->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TestPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PTEST_DEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
    PDEVICE_OBJECT Lower = Extension->LowerDevice;
    ULONG Stack = Extension->Stack;
    BOOLEAN Top = Extension->Top;
    LONG Removed;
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

    InterlockedIncrement(&InRemove);

    /* In the first stack the lower device of this driver deletes itself in here */
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Lower, Irp);

    Extension->LowerDevice = NULL;
    IoDetachDevice(Lower);
    IoDeleteDevice(DeviceObject);

    /* The device is deleted, and the driver is still running here */
    ok(!UnloadRan, "The driver was unloaded inside IoDeleteDevice while it handled IRP_MN_REMOVE_DEVICE (stack %lu)\n", Stack);

    if (Top)
    {
        Removed = InterlockedIncrement(&RemovedStacks);
        WriteServiceValue(Stack ? L"Removed1" : L"Removed0", (ULONG)Removed);
    }
    InterlockedDecrement(&InRemove);
    return Status;
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    ULONG i, Option;
    NTSTATUS Status;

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

    Option = ReportBeforeReturn();
    if (Option == 2)
    {
        LegacyCase = TRUE;
        DriverEntryKeepsOwnDevice();
        return STATUS_SUCCESS;
    }

    KeInitializeEvent(&ReportedEvent, NotificationEvent, FALSE);
    ExInitializeWorkItem(&ReportItem, ReportWorker, NULL);
    ExQueueWorkItem(&ReportItem, DelayedWorkQueue);

    /* The work item has created the driver's devices before DriverEntry returns (as it can on another
     * processor): the driver is still a PnP driver, since DriverEntry created no device itself */
    if (Option == 1)
    {
        LARGE_INTEGER Timeout;

        Timeout.QuadPart = -10LL * 1000 * 1000 * 10;
        Status = KeWaitForSingleObject(&ReportedEvent, Executive, KernelMode, FALSE, &Timeout);
        WriteServiceValue(L"ReportedBeforeReturn", Status == STATUS_SUCCESS ? 1 : 2);
    }

    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    /* The legacy case: the service stop unloads the driver, which deletes its device */
    if (LegacyCase)
    {
        InterlockedExchange(&UnloadRan, 1);
        if (OwnDevice)
            IoDeleteDevice(OwnDevice);
        OwnDevice = NULL;
        WriteServiceValue(L"Unloaded", 1);
        return;
    }

    ok(!InRemove, "Unload runs while the driver handles IRP_MN_REMOVE_DEVICE\n");
    ok(RemovedStacks == TEST_STACKS, "Unload runs while the driver has a device in a stack (%ld of %d removed)\n",
       RemovedStacks, TEST_STACKS);
    InterlockedExchange(&UnloadRan, 1);

    /* 1: after the last removal had returned; 2: inside a removal or with a stack left */
    WriteServiceValue(L"Unloaded", (!InRemove && RemovedStacks == TEST_STACKS) ? 1 : 2);
}
