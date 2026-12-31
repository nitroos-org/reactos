/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Search for a free range when the first choice is taken
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

#define TAG_TEST 'rAmK'
#define NONE ((ULONGLONG)-1)

/* The ranges the test marks as taken, relative to the base of each resource type */
static const struct { ULONG Start, Length; } Taken[] =
{
    { 0x0000, 0x3000 },
    { 0x3800, 0x0800 },
};

/* Bases where no device of the machine has a range; the numbers are only compared, never accessed */
#define MEMORY_BASE 0x8000000000ULL
#define PORT_BASE   0x700000ULL
#define BUS_BASE    0x700000ULL

static
VOID
SetRange(
    _Out_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor,
    _In_ UCHAR Type,
    _In_ ULONGLONG Start,
    _In_ ULONG Length)
{
    RtlZeroMemory(Descriptor, sizeof(*Descriptor));
    Descriptor->Type = Type;
    Descriptor->ShareDisposition = CmResourceShareDeviceExclusive;
    if (Type == CmResourceTypeBusNumber)
    {
        Descriptor->u.BusNumber.Start = (ULONG)Start;
        Descriptor->u.BusNumber.Length = Length;
    }
    else
    {
        /* Ports and memory have the same layout */
        Descriptor->u.Memory.Start.QuadPart = Start;
        Descriptor->u.Memory.Length = Length;
    }
}

static
NTSTATUS
CreateMapKey(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Name,
    _Out_ PHANDLE Key)
{
    UNICODE_STRING NameString;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&NameString, Name);
    InitializeObjectAttributes(&Attributes, &NameString, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, Root, NULL);
    return ZwCreateKey(Key, KEY_ALL_ACCESS, &Attributes, 0, NULL, REG_OPTION_VOLATILE, NULL);
}

/* Enters the taken ranges of all three types in the resource map */
static
NTSTATUS
WriteTakenRanges(
    _In_ HANDLE Key)
{
    static const struct { UCHAR Type; ULONGLONG Base; } Types[] =
    {
        { CmResourceTypeMemory,    MEMORY_BASE },
        { CmResourceTypePort,      PORT_BASE },
        { CmResourceTypeBusNumber, BUS_BASE },
    };
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"\\Device\\KmtAssign.Raw");
    PCM_RESOURCE_LIST List;
    PCM_PARTIAL_RESOURCE_LIST Partial;
    ULONG Count = RTL_NUMBER_OF(Types) * RTL_NUMBER_OF(Taken), Size, i, j;
    NTSTATUS Status;

    Size = FIELD_OFFSET(CM_RESOURCE_LIST, List[0].PartialResourceList.PartialDescriptors[Count]);
    List = ExAllocatePoolWithTag(PagedPool, Size, TAG_TEST);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(List, Size);
    List->Count = 1;
    List->List[0].InterfaceType = Internal;
    Partial = &List->List[0].PartialResourceList;
    Partial->Version = 1;
    Partial->Revision = 1;
    for (i = 0; i < RTL_NUMBER_OF(Types); i++)
    {
        for (j = 0; j < RTL_NUMBER_OF(Taken); j++)
        {
            SetRange(&Partial->PartialDescriptors[Partial->Count++],
                     Types[i].Type, Types[i].Base + Taken[j].Start, Taken[j].Length);
        }
    }

    Status = ZwSetValueKey(Key, &ValueName, 0, REG_RESOURCE_LIST, List, Size);
    ExFreePoolWithTag(List, TAG_TEST);
    return Status;
}

/* The start of the range the I/O manager finds, or NONE */
static
ULONGLONG
Assign(
    _In_ UCHAR Type,
    _In_ ULONGLONG Minimum,
    _In_ ULONGLONG Maximum,
    _In_ ULONG Length,
    _In_ ULONG Alignment)
{
    UNICODE_STRING RegistryPath = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Kmtest");
    IO_RESOURCE_REQUIREMENTS_LIST Requirements;
    PIO_RESOURCE_DESCRIPTOR Descriptor = &Requirements.List[0].Descriptors[0];
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Result;
    PCM_RESOURCE_LIST Allocated = NULL;
    ULONGLONG Start;
    NTSTATUS Status;

    RtlZeroMemory(&Requirements, sizeof(Requirements));
    Requirements.ListSize = sizeof(Requirements);
    Requirements.InterfaceType = Internal;
    Requirements.AlternativeLists = 1;
    Requirements.List[0].Version = 1;
    Requirements.List[0].Revision = 1;
    Requirements.List[0].Count = 1;
    Descriptor->Type = Type;
    Descriptor->ShareDisposition = CmResourceShareDeviceExclusive;
    if (Type == CmResourceTypeBusNumber)
    {
        Descriptor->u.BusNumber.MinBusNumber = (ULONG)Minimum;
        Descriptor->u.BusNumber.MaxBusNumber = (ULONG)Maximum;
        Descriptor->u.BusNumber.Length = Length;
    }
    else
    {
        Descriptor->u.Memory.MinimumAddress.QuadPart = Minimum;
        Descriptor->u.Memory.MaximumAddress.QuadPart = Maximum;
        Descriptor->u.Memory.Length = Length;
        Descriptor->u.Memory.Alignment = Alignment;
    }

    Status = IoAssignResources(&RegistryPath, NULL, KmtDriverObject, NULL, &Requirements, &Allocated);
    if (!NT_SUCCESS(Status))
    {
        ok_eq_hex(Status, STATUS_CONFLICTING_ADDRESSES);
        return NONE;
    }

    /* A required range that is not found can also show as a success without a list */
    if (!Allocated)
        return NONE;
    ok_eq_ulong(Allocated->List[0].PartialResourceList.Count, 1UL);
    Result = &Allocated->List[0].PartialResourceList.PartialDescriptors[0];
    ok_eq_uint(Result->Type, Type);
    if (Type == CmResourceTypeBusNumber)
    {
        ok_eq_ulong(Result->u.BusNumber.Length, Length);
        Start = Result->u.BusNumber.Start;
    }
    else
    {
        ok_eq_ulong(Result->u.Memory.Length, Length);
        Start = Result->u.Memory.Start.QuadPart;
    }
    ExFreePool(Allocated);
    return Start;
}

static
VOID
TestType(
    _In_ UCHAR Type,
    _In_ ULONGLONG Base)
{
    static const struct
    {
        ULONG Minimum, Maximum, Length, Alignment;
        ULONG Expected; /* relative to the base, or -1: no place */
        BOOLEAN Aligned; /* not for bus numbers, which have no alignment */
    } Tests[] =
    {
        /* The first choice is free */
        { 0x3000, 0x0FFFF, 0x0800, 0x0800, 0x3000, FALSE },
        { 0x4000, 0x0FFFF, 0x1000, 0x1000, 0x4000, FALSE },
        /* ... also when it is not aligned */
        { 0x4100, 0x0FFFF, 0x0100, 0x1000, 0x4100, FALSE },
        /* The first choice is taken: the next free place directly behind */
        { 0x0000, 0x0FFFF, 0x0800, 0x0800, 0x3000, FALSE },
        { 0x1000, 0x0FFFF, 0x0800, 0x0800, 0x3000, FALSE },
        { 0x0000, 0x0FFFF, 0x0100, 0x0001, 0x3000, FALSE },
        /* The gap is too short: behind the second range */
        { 0x0000, 0x0FFFF, 0x1000, 0x1000, 0x4000, FALSE },
        { 0x3400, 0x0FFFF, 0x0800, 0x0001, 0x4000, FALSE },
        /* Aligned */
        { 0x0000, 0xFFFFF, 0x0100, 0x8000, 0x8000, TRUE },
        { 0x0100, 0x0FFFF, 0x0400, 0x0400, 0x3000, FALSE },
        { 0x3900, 0x0FFFF, 0x0010, 0x2000, 0x4000, FALSE },
        { 0x3900, 0x0FFFF, 0x0010, 0x8000, 0x8000, TRUE },
        /* The last place of the window, and one less */
        { 0x0000, 0x037FF, 0x0800, 0x0800, 0x3000, FALSE },
        { 0x0000, 0x037FE, 0x0800, 0x0800, (ULONG)-1, FALSE },
        { 0x0000, 0x02FFF, 0x0100, 0x0100, (ULONG)-1, FALSE },
    };
    ULONGLONG Start, Expected;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (Tests[i].Aligned && Type == CmResourceTypeBusNumber)
            continue;

        Start = Assign(Type, Base + Tests[i].Minimum, Base + Tests[i].Maximum, Tests[i].Length, Tests[i].Alignment);
        Expected = (Tests[i].Expected == (ULONG)-1) ? NONE : Base + Tests[i].Expected;
        ok(Start == Expected, "Type %u test %lu: start 0x%I64x, expected 0x%I64x\n", Type, i, Start, Expected);
    }

    /* Longer than the window */
    Start = Assign(Type, 0, 0xFFF, 0x2000, 1);
    ok(Start == NONE, "Type %u: start 0x%I64x for a range longer than its window\n", Type, Start);
}

START_TEST(IoAssignResources)
{
    HANDLE ClassKey, DeviceKey = NULL;
    NTSTATUS Status;

    Status = CreateMapKey(NULL, L"\\Registry\\Machine\\HARDWARE\\RESOURCEMAP\\KmtAssign", &ClassKey);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No key in the resource map\n"))
        return;

    Status = CreateMapKey(ClassKey, L"KmtAssign", &DeviceKey);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = WriteTakenRanges(DeviceKey);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!skip(NT_SUCCESS(Status), "No taken ranges\n"))
        {
            TestType(CmResourceTypeMemory, MEMORY_BASE);
            TestType(CmResourceTypePort, PORT_BASE);
            TestType(CmResourceTypeBusNumber, BUS_BASE);
        }
        ZwDeleteKey(DeviceKey);
        ZwClose(DeviceKey);
    }
    ZwDeleteKey(ClassKey);
    ZwClose(ClassKey);
}
