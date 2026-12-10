/* ReactOS WoW64 mode transition. SPDX-License-Identifier: GPL-2.0-or-later */
#include <asm.inc>
#include <ksamd64.inc>
#include <reactos/wow64cpuseq.inc>
EXTERN Wow64Service:QWORD

.code
/* The sequences of wow64cpuseq.inc are published in WOW64_LAYER_CODE (wow64.h): a context request that
 * finds the thread in one of them completes or restarts it instead of failing with STATUS_RETRY */
PUBLIC Wow64CpuDispatch
.PROC Wow64CpuDispatch
    .endprolog
    /* The low-address gate enters with the i386 stub's return on ESP.
     * No caller argument is read until we are on the native stack.
     * The guest's x87 and SSE registers are not saved here: Wow64SystemService saves them
     * (Wow64CpuSaveFp) before it runs anything that could change them, and leaves them
     * alone for the services that cannot. Nothing before it touches them. */
    WOW64_SEQ_ENTRY
    cld
    mov ecx, eax
    lea edx, [r10 + 8]
    call qword ptr Wow64Service[rip]
PUBLIC Wow64CpuServiceReturn
Wow64CpuServiceReturn:
    WOW64_SEQ_SERVICE_RESULT
    WOW64_SEQ_SERVICE_COMMIT
.ENDP

/* Runs the guest with the CPU area in RCX (a new one: a thread's first, or one of an APC or a callback). The area is
 * the thread's from the store to the TLS slot on; that store is the last instruction before the general return, with
 * R11 the area already: a context request that finds the thread after it finds it in the Return sequence, which it
 * restarts with the area (ntoskrnl/ps/amd64/psctx.c), and before it the thread still has the area it had. */
PUBLIC Wow64CpuRun
.PROC Wow64CpuRun
    sub rsp, 88
    .allocstack 88
    .endprolog
    mov [rcx], rsp
    mov dword ptr [rcx + 52], 1
    mov r11, rcx
    mov gs:[TeTlsSlots + 8], rcx
PUBLIC Wow64CpuReturn
Wow64CpuReturn:
    WOW64_SEQ_RETURN
.ENDP

PUBLIC Wow64CpuSaveFp
.PROC Wow64CpuSaveFp
    .endprolog
    WOW64_SEQ_SAVE_FP
    WOW64_SEQ_SAVE_FP_END
    ret
.ENDP
END
