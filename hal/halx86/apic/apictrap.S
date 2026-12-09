/*
 * FILE:            hal/halx86/apic/apictrap.S
 * COPYRIGHT:       See COPYING in the top level directory
 * PURPOSE:         System Traps, Entrypoints and Exitpoints
 * PROGRAMMER:      Timo Kreuzer (timo.kreuzer@reactos.org)
 * NOTE:            See asmmacro.S for the shared entry/exit code.
 */

/* INCLUDES ******************************************************************/

#include <asm.inc>

#ifdef _M_AMD64
#define APIC_X2APIC_MODE HalpX2ApicEnabled
#include <ksamd64.inc>
#include <trapamd64.inc>
.code

/* The clock handlers end the interrupt themselves (KiEndInterrupt -> HalEndSystemInterrupt sends the
   EOI): a second one at the trap exit would end the highest vector still in service, which can be the
   interrupt of a device that the clock interrupted. The profile handler does not end its interrupt
   on amd64, its trap exit sends the EOI. */
TRAP_ENTRY HalpClockInterrupt, 0
TRAP_ENTRY HalpClockIpi, 0
TRAP_ENTRY HalpProfileInterrupt, TF_SEND_EOI

PUBLIC ApicSpuriousService
ApicSpuriousService:
    iretq

#else
#include <ks386.inc>
#include <internal/i386/asmmacro.S>
.code

TRAP_ENTRY HalpClockInterrupt, KI_PUSH_FAKE_ERROR_CODE
TRAP_ENTRY HalpClockIpi, KI_PUSH_FAKE_ERROR_CODE
TRAP_ENTRY HalpProfileInterrupt, KI_PUSH_FAKE_ERROR_CODE
TRAP_ENTRY HalpTrap0D, 0
TRAP_ENTRY HalpApcInterrupt, KI_PUSH_FAKE_ERROR_CODE
TRAP_ENTRY HalpDispatchInterrupt, KI_PUSH_FAKE_ERROR_CODE

PUBLIC _ApicSpuriousService
_ApicSpuriousService:
    iret

#endif





END
