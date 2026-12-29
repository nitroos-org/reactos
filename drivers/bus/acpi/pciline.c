/*
 * PROJECT:     ReactOS ACPI bus driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     I/O APIC inputs of PCI line interrupts from the routing tables of the firmware
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <initguid.h>
#include <acpi/pciline.h>

#define NDEBUG
#include <debug.h>

/* More bridges in a row than this are not followed */
#define PCI_LINE_MAX_PATH   16

/* The firmware was told that the I/O APIC is in use, so _PRT describes its inputs */
static BOOLEAN AcpiPciLineIoApic;

/*
 * Tells the firmware which interrupt controller is in use (_PIC, ACPI specification, "_PIC Method"). Without the call it
 * describes the wiring to the 8259.
 */
CODE_SEG("PAGE")
VOID
AcpiPciLineInitialize(VOID)
{
    HAL_PCI_LINE_INPUT_INFORMATION Information = { 0 };
    ACPI_OBJECT Argument;
    ACPI_OBJECT_LIST Arguments = { 1, &Argument };
    ACPI_STATUS AcpiStatus;

    PAGED_CODE();

    /* With the 8259 the firmware's own numbers are right */
    if (!NT_SUCCESS(HalSetSystemInformation(HalPciLineInputInformation, sizeof(Information), &Information)))
        return;

    Argument.Type = ACPI_TYPE_INTEGER;
    Argument.Integer.Value = 1; /* APIC */
    AcpiStatus = AcpiEvaluateObject(NULL, (ACPI_STRING)"\\_PIC", &Arguments, NULL);

    /* Firmware without the method has one set of tables */
    if (ACPI_FAILURE(AcpiStatus) && (AcpiStatus != AE_NOT_FOUND))
    {
        DPRINT1("_PIC failed: %s, PCI interrupts keep the numbers of the firmware\n", AcpiFormatException(AcpiStatus));
        return;
    }

    AcpiPciLineIoApic = TRUE;
}

/* The object of a PCI function below the object of its bus, NULL if the firmware does not describe it.
   Firmware can have several objects for one function: the one that is present is the right one. */
static
CODE_SEG("PAGE")
ACPI_HANDLE
AcpiPciLineFindChild(
    _In_ ACPI_HANDLE Parent,
    _In_ PCI_SLOT_NUMBER Slot)
{
    ACPI_HANDLE Child = NULL, Absent = NULL;
    ACPI_OBJECT Object;
    ACPI_BUFFER Buffer;

    PAGED_CODE();

    while (ACPI_SUCCESS(AcpiGetNextObject(ACPI_TYPE_DEVICE, Parent, Child, &Child)))
    {
        Buffer.Length = sizeof(Object);
        Buffer.Pointer = &Object;
        if (ACPI_FAILURE(AcpiEvaluateObjectTyped(Child, (ACPI_STRING)"_ADR", NULL, &Buffer, ACPI_TYPE_INTEGER)) ||
            (Object.Integer.Value != (((ULONG)Slot.u.bits.DeviceNumber << 16) | Slot.u.bits.FunctionNumber)))
        {
            continue;
        }

        /* An object without _STA is present */
        Buffer.Length = sizeof(Object);
        Buffer.Pointer = &Object;
        if (ACPI_FAILURE(AcpiEvaluateObjectTyped(Child, (ACPI_STRING)"_STA", NULL, &Buffer, ACPI_TYPE_INTEGER)) ||
            (Object.Integer.Value & ACPI_STA_DEVICE_PRESENT))
        {
            return Child;
        }

        if (!Absent)
            Absent = Child;
    }

    /* The function was found on the bus, whatever its only object says */
    return Absent;
}

static
CODE_SEG("PAGE")
NTSTATUS
NTAPI
AcpiPciLineFindInput(
    _In_ PVOID Context,
    _In_reads_(PathLength) const PCI_SLOT_NUMBER *Path,
    _In_ ULONG PathLength,
    _In_ UCHAR Pin,
    _Out_ PULONG Input)
{
    PPDO_DEVICE_DATA DeviceData = Context;
    ACPI_HANDLE Buses[PCI_LINE_MAX_PATH];
    ACPI_BUFFER Buffer;
    ACPI_PCI_ROUTING_TABLE *Entry;
    ACPI_STATUS AcpiStatus;
    HAL_PCI_LINE_INPUT_INFORMATION Information;
    ULONG Level, Device;
    NTSTATUS Status;

    PAGED_CODE();

    if ((PathLength == 0) || (PathLength > RTL_NUMBER_OF(Buses)) || (Pin < 1) || (Pin > 4))
        return STATUS_INVALID_PARAMETER;

    /* The object of every bus on the way: the root bus, then each bridge */
    Buses[0] = DeviceData->AcpiHandle;
    for (Level = 1; Level < PathLength; Level++)
        Buses[Level] = Buses[Level - 1] ? AcpiPciLineFindChild(Buses[Level - 1], Path[Level - 1]) : NULL;

    /* The table of the nearest bus that has one */
    Pin--;
    for (Level = PathLength - 1; ; Level--)
    {
        Device = Path[Level].u.bits.DeviceNumber;

        Buffer.Length = ACPI_ALLOCATE_BUFFER;
        Buffer.Pointer = NULL;
        AcpiStatus = Buses[Level] ? AcpiGetIrqRoutingTable(Buses[Level], &Buffer) : AE_NOT_FOUND;
        if (ACPI_SUCCESS(AcpiStatus))
            break;
        if (AcpiStatus != AE_NOT_FOUND)
        {
            DPRINT1("_PRT failed: %s\n", AcpiFormatException(AcpiStatus));
            return STATUS_ACPI_INVALID_DATA;
        }
        if (Level == 0)
            return STATUS_NOT_FOUND;

        /* A bridge without a table connects the pins of its bus to its own pins in turn, by device number
           (PCI-to-PCI Bridge Architecture Specification 1.2, "Interrupt Support") */
        Pin = (UCHAR)((Pin + Device) % 4);
    }

    Status = STATUS_NOT_FOUND;
    for (Entry = Buffer.Pointer; Entry->Length != 0; Entry = (PVOID)((ULONG_PTR)Entry + Entry->Length))
    {
        if ((((Entry->Address >> 16) & 0xFFFF) != Device) || (Entry->Pin != Pin))
            continue;

        /* An entry with a source names a link device: its setting is what the interrupt line register tells */
        if ((Entry->Source[0] == ANSI_NULL) &&
            (Entry->SourceIndex >= PCI_LINE_FIRST_INPUT) &&
            (Entry->SourceIndex <= PCI_LINE_LAST_INPUT))
        {
            *Input = Entry->SourceIndex;
            Status = STATUS_SUCCESS;
        }
        break;
    }
    ACPI_FREE(Buffer.Pointer);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Such an entry has no mode of its own: PCI interrupts are level triggered and active low */
    Information.Input = *Input;
    Information.ActiveLow = TRUE;
    return HalSetSystemInformation(HalPciLineInputInformation, sizeof(Information), &Information);
}

/* The device object lives as long as the PCI bus driver is attached to it */
static
VOID
NTAPI
AcpiPciLineReference(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

CODE_SEG("PAGE")
NTSTATUS
AcpiPciLineQueryInterface(
    _In_ PPDO_DEVICE_DATA DeviceData,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PPCI_LINE_INTERFACE Interface;

    PAGED_CODE();

    if (!AcpiPciLineIoApic || !DeviceData->AcpiHandle)
        return STATUS_NOT_SUPPORTED;
    if (IrpSp->Parameters.QueryInterface.Size < sizeof(*Interface))
        return STATUS_BUFFER_TOO_SMALL;

    Interface = (PPCI_LINE_INTERFACE)IrpSp->Parameters.QueryInterface.Interface;
    Interface->Size = sizeof(*Interface);
    Interface->Version = PCI_LINE_INTERFACE_VERSION;
    Interface->Context = DeviceData;
    Interface->InterfaceReference = AcpiPciLineReference;
    Interface->InterfaceDereference = AcpiPciLineReference;
    Interface->FindInput = AcpiPciLineFindInput;
    return STATUS_SUCCESS;
}
