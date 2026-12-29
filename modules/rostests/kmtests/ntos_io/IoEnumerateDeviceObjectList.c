/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel-Mode Test Suite for IoEnumerateDeviceObjectList
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * The public documentation names two statuses: STATUS_SUCCESS, and
 * STATUS_BUFFER_TOO_SMALL for an array that cannot hold the whole list, with
 * the number of the devices of the driver in both cases, and a reference on
 * every device in the list. The answers for a driver without devices, and
 * what the array holds after STATUS_BUFFER_TOO_SMALL, are not in it: the first
 * is checked as it is on ReactOS, the second is not checked.
 */

#define MAX_DEVICES     5
#define ARRAY_ENTRIES   16
#define FILL            ((PDEVICE_OBJECT)(ULONG_PTR)0x5A5A5A5A)
#define NO_COUNT        0xDEADBEEF

NTKERNELAPI
NTSTATUS
NTAPI
IoCreateDriver(
    _In_opt_ PUNICODE_STRING DriverName,
    _In_ PDRIVER_INITIALIZE InitializationFunction);

NTKERNELAPI
VOID
NTAPI
IoDeleteDriver(
    _In_ PDRIVER_OBJECT DriverObject);

static PDRIVER_OBJECT TestDriver;

static DRIVER_INITIALIZE EmptyDriverEntry;

static
NTSTATUS
NTAPI
EmptyDriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    ObReferenceObject(DriverObject);
    TestDriver = DriverObject;
    return STATUS_SUCCESS;
}

static
LONG
PointerCount(
    _In_ PVOID Object)
{
    return (LONG)OBJECT_TO_OBJECT_HEADER(Object)->PointerCount;
}

/* One call with an array of ListSize bytes (NULL without one), for a driver with DeviceCount devices */
static
VOID
TestCall(
    _In_reads_(DeviceCount) PDEVICE_OBJECT *Devices,
    _In_ ULONG DeviceCount,
    _Inout_updates_opt_(ARRAY_ENTRIES) PDEVICE_OBJECT *List,
    _In_ ULONG ListSize)
{
    BOOLEAN Fits = (DeviceCount * sizeof(PDEVICE_OBJECT) <= ListSize);
    LONG Before[MAX_DEVICES], After;
    ULONG Count = NO_COUNT, i, j, Found;
    NTSTATUS Status;

    for (i = 0; i < DeviceCount; i++)
        Before[i] = PointerCount(Devices[i]);
    if (List)
    {
        for (i = 0; i < ARRAY_ENTRIES; i++)
            List[i] = FILL;
    }

    Status = IoEnumerateDeviceObjectList(TestDriver, List, ListSize, &Count);
    ok(Status == (Fits ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL),
       "%lu devices, list %p, %lu bytes: status 0x%lx\n", DeviceCount, List, ListSize, Status);
    ok(Count == DeviceCount, "%lu devices, list %p, %lu bytes: count %lu\n", DeviceCount, List, ListSize, Count);

    if (List)
    {
        /* Nothing is written behind the size given, or behind the last device */
        for (i = min(ListSize / sizeof(PDEVICE_OBJECT), DeviceCount); i < ARRAY_ENTRIES; i++)
            ok(List[i] == FILL, "%lu devices, %lu bytes: entry %lu is %p\n", DeviceCount, ListSize, i, List[i]);
    }

    for (i = 0; i < DeviceCount; i++)
    {
        After = PointerCount(Devices[i]);
        if (Fits)
        {
            for (j = Found = 0; List && j < DeviceCount; j++)
                Found += (List[j] == Devices[i]);
            ok(Found == (List ? 1 : 0), "%lu devices, %lu bytes: device %lu is %lu times in the list\n",
               DeviceCount, ListSize, i, Found);
            ok(After == Before[i] + (List ? 1 : 0), "%lu devices, list %p, %lu bytes: device %lu has %ld references, had %ld\n",
               DeviceCount, List, ListSize, i, After, Before[i]);
        }

        /* Give back what the call took, whatever it was */
        for (; After > Before[i]; After--)
            ObDereferenceObject(Devices[i]);
    }
}

static
VOID
TestSizes(
    _In_reads_(DeviceCount) PDEVICE_OBJECT *Devices,
    _In_ ULONG DeviceCount,
    _Inout_updates_(ARRAY_ENTRIES) PDEVICE_OBJECT *List)
{
    ULONG Entries;

    for (Entries = 0; Entries <= ARRAY_ENTRIES; Entries++)
        TestCall(Devices, DeviceCount, List, Entries * sizeof(PDEVICE_OBJECT));

    /* Sizes that are no multiple of a pointer */
    TestCall(Devices, DeviceCount, List, 1);
    TestCall(Devices, DeviceCount, List, DeviceCount * sizeof(PDEVICE_OBJECT) + 1);
    if (DeviceCount)
        TestCall(Devices, DeviceCount, List, DeviceCount * sizeof(PDEVICE_OBJECT) - 1);

    /* The size says more than any list needs */
    TestCall(Devices, DeviceCount, List, MAXULONG);

    /* Without an array: only the number */
    TestCall(Devices, DeviceCount, NULL, 0);
    TestCall(Devices, DeviceCount, NULL, ARRAY_ENTRIES * sizeof(PDEVICE_OBJECT));
}

START_TEST(IoEnumerateDeviceObjectList)
{
    PDEVICE_OBJECT Devices[MAX_DEVICES], *List;
    ULONG Count = 0;
    NTSTATUS Status;

    List = ExAllocatePoolWithTag(NonPagedPool, ARRAY_ENTRIES * sizeof(*List), 'LneI');
    if (skip(List != NULL, "No memory\n"))
        return;

    TestDriver = NULL;
    Status = IoCreateDriver(NULL, EmptyDriverEntry);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status) && TestDriver, "No driver object\n"))
    {
        ExFreePoolWithTag(List, 'LneI');
        return;
    }

    /* A driver that never had a device */
    ok_eq_pointer(TestDriver->DeviceObject, NULL);
    TestSizes(Devices, 0, List);

    while (Count < MAX_DEVICES)
    {
        Status = IoCreateDevice(TestDriver, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Devices[Count]);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            break;
        Count++;
        if (Count == 1 || Count == MAX_DEVICES)
            TestSizes(Devices, Count, List);
    }

    /* A driver whose devices are deleted again, down to none */
    while (Count)
    {
        IoDeleteDevice(Devices[--Count]);
        if (Count <= 1)
            TestSizes(Devices, Count, List);
    }
    ok_eq_pointer(TestDriver->DeviceObject, NULL);

    ObMakeTemporaryObject(TestDriver);
    ObDereferenceObject(TestDriver);
    IoDeleteDriver(TestDriver);
    ExFreePoolWithTag(List, 'LneI');
}
