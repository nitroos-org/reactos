/*
 * PROJECT:     ReactOS ACPI and PCI bus drivers, HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private interfaces for the I/O APIC inputs of PCI line interrupts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _REACTOS_ACPI_PCILINE_H_
#define _REACTOS_ACPI_PCILINE_H_

/* The inputs that only PCI lines use. The inputs below carry the ISA interrupts, the HAL has none above */
#define PCI_LINE_FIRST_INPUT    16
#define PCI_LINE_LAST_INPUT     23

/*
 * HalSetSystemInformation class (only this HAL knows it): how a line interrupt input is driven. The HAL uses it when
 * the input is enabled for a level triggered interrupt. Input 0 changes nothing: it only asks whether the HAL
 * uses the I/O APIC; the HAL of the 8259 fails every call. Fails when the input is enabled already in another way.
 */
#define HalPciLineInputInformation  ((HAL_SET_INFORMATION_CLASS)0x4C494E45)

typedef struct _HAL_PCI_LINE_INPUT_INFORMATION
{
    ULONG Input;
    BOOLEAN ActiveLow;
} HAL_PCI_LINE_INPUT_INFORMATION, *PHAL_PCI_LINE_INPUT_INFORMATION;

/*
 * HalSetSystemInformation class: the input an interrupt pin of a device is wired to. HalAssignSlotResources gives this
 * number to a driver that finds its device on its own. Fails when the HAL has no room for the device.
 */
#define HalPciLineDeviceInformation ((HAL_SET_INFORMATION_CLASS)0x4C494E46)

typedef struct _HAL_PCI_LINE_DEVICE_INFORMATION
{
    ULONG BusNumber;
    PCI_SLOT_NUMBER SlotNumber;
    UCHAR Pin;
    UCHAR Input;
} HAL_PCI_LINE_DEVICE_INFORMATION, *PHAL_PCI_LINE_DEVICE_INFORMATION;

/*
 * Finds the input a PCI interrupt pin is wired to. Path has the slot numbers (PCI_SLOT_NUMBER) from the root bus down:
 * the bridges first, the device last. Pin is the value of the interrupt pin register, 1 to 4.
 * Fails when the firmware does not name an input from PCI_LINE_FIRST_INPUT to PCI_LINE_LAST_INPUT itself.
 * PASSIVE_LEVEL only.
 */
typedef
NTSTATUS
(NTAPI *PPCI_LINE_FIND_INPUT)(
    _In_ PVOID Context,
    _In_reads_(PathLength) const PCI_SLOT_NUMBER *Path,
    _In_ ULONG PathLength,
    _In_ UCHAR Pin,
    _Out_ PULONG Input);

#define PCI_LINE_INTERFACE_VERSION  1

typedef struct _PCI_LINE_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PPCI_LINE_FIND_INPUT FindInput;
} PCI_LINE_INTERFACE, *PPCI_LINE_INTERFACE;

#endif /* _REACTOS_ACPI_PCILINE_H_ */

/* The ACPI bus driver offers the interface on the device object of a PCI root bus.
   Outside the guard: a source file includes this header again after initguid.h to define the GUID. */
DEFINE_GUID(GUID_PCI_LINE_INTERFACE,
            0x8d0b8f8e, 0x2c1e, 0x4c5b, 0x9a, 0x35, 0x61, 0x0c, 0x7d, 0x4e, 0x52, 0xb1);
