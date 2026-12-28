/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/generic/reboot.c
 * PURPOSE:         Reboot functions
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include <hal.h>

/* GLOBALS *******************************************************************/

/* Set by the ACPI HAL when the FADT describes a reset register (ACPI spec, FADT RESET_REG / RESET_VALUE) */
VOID (NTAPI *HalpAcpiResetRoutine)(VOID) = NULL;

/* PRIVATE FUNCTIONS *********************************************************/

static VOID
HalpWriteResetCommand(VOID)
{
    USHORT NoIdt[5] = { 0 };
    ULONG i;

    /* The mechanism that the firmware names comes first (it is an I/O port or a memory register that is not
       the same on every machine). The keyboard controller, the chipset register and a triple fault follow, each
       only when the one before has not reset the machine */
    if (HalpAcpiResetRoutine)
    {
        HalpAcpiResetRoutine();
        for (i = 0; i < 20; i++)
            KeStallExecutionProcessor(1000);
    }

    /* Generate RESET signal via keyboard controller */
    WRITE_PORT_UCHAR((PUCHAR)0x64, 0xFE);

    /* The controller needs some time to pulse the reset line. If it has not
       reset the machine after 20 ms there is no keyboard controller (machines
       with only USB input devices have none): use the reset control register
       of the chipset, first requesting a system reset, then the hard reset. */
    for (i = 0; i < 20; i++)
        KeStallExecutionProcessor(1000);

    WRITE_PORT_UCHAR((PUCHAR)0xCF9, 0x02);
    KeStallExecutionProcessor(50);
    WRITE_PORT_UCHAR((PUCHAR)0xCF9, 0x06);
    for (i = 0; i < 20; i++)
        KeStallExecutionProcessor(1000);

    /* Nothing has reset the machine. The last resort needs no device: with an empty interrupt descriptor table the
       exception cannot be delivered, nor the double fault that follows, and the processor shuts down. The chipset
       answers that with a reset. Limit and base of the table are 6 bytes on i386 and 10 on amd64. */
    __lidt(NoIdt);
    __debugbreak();
};

DECLSPEC_NORETURN
VOID
HalpReboot(VOID)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    UCHAR Data;
    PVOID ZeroPageMapping;
    ULONG Tries;
    BOOLEAN Locked = FALSE;

    /* Map the first physical page */
    PhysicalAddress.QuadPart = 0;
    ZeroPageMapping = HalpMapPhysicalMemory64(PhysicalAddress, 1);

    /* Enable warm reboot */
    ((PUSHORT)ZeroPageMapping)[0x239] = 0x1234;

    /* Lock CMOS access with interrupts disabled, but wait only about 10 ms:
       a processor frozen by the debugger or a bugcheck can own the lock */
    _disable();
    for (Tries = 0; Tries < 10000; Tries++)
    {
        if (!InterlockedBitTestAndSet((PLONG)&HalpSystemHardwareLock, 0))
        {
            Locked = TRUE;
            break;
        }
        KeStallExecutionProcessor(1);
    }

    /* Without the lock leave the CMOS alone: a live owner could redirect these writes */
    if (Locked)
    {
        /* Setup control register B */
        WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0B);
        KeStallExecutionProcessor(1);

        /* Read periodic register and clear the interrupt enable */
        Data = READ_PORT_UCHAR((PUCHAR)0x71);
        WRITE_PORT_UCHAR((PUCHAR)0x71, Data & ~0x40);
        KeStallExecutionProcessor(1);

        /* Setup control register A */
        WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0A);
        KeStallExecutionProcessor(1);

        /* Read divider rate and reset it */
        Data = READ_PORT_UCHAR((PUCHAR)0x71);
        WRITE_PORT_UCHAR((PUCHAR)0x71, (Data & ~0x9) | 0x06);
        KeStallExecutionProcessor(1);

        /* Reset neutral CMOS address */
        WRITE_PORT_UCHAR((PUCHAR)0x70, 0x15);
        KeStallExecutionProcessor(1);
    }

    /* Flush write buffers and send the reset command */
    KeFlushWriteBuffer();
    HalpWriteResetCommand();

    /* Halt the CPU */
    __halt();
    UNREACHABLE;
}

/* PUBLIC FUNCTIONS **********************************************************/

#ifndef _MINIHAL_
/*
 * @implemented
 */
VOID
NTAPI
HalReturnToFirmware(
    _In_ FIRMWARE_REENTRY Action)
{
    /* Check what kind of action this is */
    switch (Action)
    {
        /* All recognized actions */
        case HalHaltRoutine:
        case HalPowerDownRoutine:
        case HalRestartRoutine:
        case HalRebootRoutine:
        {
            /* Acquire the display */
            InbvAcquireDisplayOwnership();

            /* Call the internal reboot function */
            HalpReboot();
        }

        /* Anything else */
        default:
        {
            /* Print message and break */
            DbgPrint("HalReturnToFirmware called!\n");
            DbgBreakPoint();
        }
    }
}
#endif // _MINIHAL_

/* EOF */
