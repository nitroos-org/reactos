/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     ReactOS AMD64 user mode callback helper
 * COPYRIGHT:   Timo Kreuzer (timo.kreuzer@reactos.org)
 */

#include <ksamd64.inc>
#include <trapamd64.inc>

EXTERN KiInitiateUserApc:PROC
EXTERN KeUserCallbackDispatcher:QWORD

/*
 * NTSTATUS
 * KiUserModeCallout (
 *     _Inout_ PKCALLOUT_FRAME CalloutFrame);
 */
EXTERN KiUserModeCallout:PROC

.code64

/*
 * NTSTATUS
 * KiCallUserMode (
 *     _In_ PVOID *OutputBuffer@<rcx>,
 *     _In_ PULONG OutputLength@<rdx>);
 */
PUBLIC KiCallUserMode
.PROC KiCallUserMode

    /* Generate a KEXCEPTION_FRAME on the stack */
    /* This is identical to a KCALLOUT_FRAME */
    GENERATE_EXCEPTION_FRAME

    /* Save OutputBuffer and OutputLength */
    mov [rsp + ExOutputBuffer], rcx
    mov [rsp + ExOutputLength], rdx

    /* Call the C function */
    mov rcx, rsp
    call KiUserModeCallout

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Return */
    ret

.ENDP


/*!
 * \brief Exits to user mode on the callback stack, at KiUserCallbackDispatcher with the
 *        caller's user stack pointer, all other registers zeroed.
 *
 * Called with interrupts disabled, after the thread's initial stack was switched to the
 * callback stack. The callback's trap frame is built where the thread's trap frame is for
 * that stack (KeGetTrapFrame), and rsp points to it, before interrupts can be enabled again
 * (only while a pending user APC is delivered): a context request, a special APC that reads
 * that trap frame and unwinds the kernel stack up to it, then finds the frame it unwinds to,
 * as in every other kernel entry, and only the values the thread enters user mode with.
 *
 * DECLSPEC_NORETURN
 * VOID
 * KiUserCallbackExit(
 *     _In_ PKTRAP_FRAME TrapFrame@<rcx>,
 *     _In_ ULONG_PTR InitialStack@<rdx>);
 */
PUBLIC KiUserCallbackExit
.PROC KiUserCallbackExit
    /* The unwind info describes rsp pointing to the trap frame (as from the first
       instruction that can be interrupted on) */
    .PUSHFRAME
    .ALLOCSTACK (KTRAP_FRAME_LENGTH - MachineFrameLength)
    .ENDPROLOG

    /* Copy the caller's trap frame to the top of the callback stack and point rsp to it */
    lea rax, [rdx - KTRAP_FRAME_LENGTH]
    mov rsi, rcx
    mov rdi, rax
    mov rsp, rax
    mov ecx, KTRAP_FRAME_LENGTH / 8
    cld
    rep movsq

    /* The callback starts at the dispatcher with interrupts enabled; the volatile registers
       and rbp it gets are zero: so does the trap frame */
    mov rax, qword ptr KeUserCallbackDispatcher[rip]
    mov [rsp + KTRAP_FRAME_Rip], rax
    mov dword ptr [rsp + KTRAP_FRAME_EFlags], EFLAGS_IF_MASK
    xor eax, eax
    mov [rsp + KTRAP_FRAME_Rax], rax
    mov [rsp + KTRAP_FRAME_Rcx], rax
    mov [rsp + KTRAP_FRAME_Rdx], rax
    mov [rsp + KTRAP_FRAME_R8], rax
    mov [rsp + KTRAP_FRAME_R9], rax
    mov [rsp + KTRAP_FRAME_R10], rax
    mov [rsp + KTRAP_FRAME_R11], rax
    mov [rsp + KTRAP_FRAME_Rbp], rax
    pxor xmm0, xmm0
    movaps [rsp + KTRAP_FRAME_Xmm0], xmm0
    movaps [rsp + KTRAP_FRAME_Xmm1], xmm0
    movaps [rsp + KTRAP_FRAME_Xmm2], xmm0
    movaps [rsp + KTRAP_FRAME_Xmm3], xmm0
    movaps [rsp + KTRAP_FRAME_Xmm4], xmm0
    movaps [rsp + KTRAP_FRAME_Xmm5], xmm0

    /* Zero non-volatile registers for KiUserCallbackDispatcher.
       This must be done before dispatching a pending user APC. */
    xor rbx, rbx
    xor rdi, rdi
    xor rsi, rsi
    xor rbp, rbp
    xor r12, r12
    xor r13, r13
    xor r14, r14
    xor r15, r15
    pxor xmm6, xmm6
    pxor xmm7, xmm7
    pxor xmm8, xmm8
    pxor xmm9, xmm9
    pxor xmm10, xmm10
    pxor xmm11, xmm11
    pxor xmm12, xmm12
    pxor xmm13, xmm13
    pxor xmm14, xmm14
    pxor xmm15, xmm15

    /* Check for pending user APC with interrupts disabled, and keep them disabled up to the
       return: an APC interrupt taken after the check could make one pending (KiInitiateUserApc
       enables interrupts while it delivers APCs and returns with them disabled) */
    cli
    mov rdx, gs:[PcCurrentThread]
    HANDLE_USER_APCS rdx, rsp

    /* Zero volatile registers */
    xor rax, rax
    xor rdx, rdx
    xor r8, r8
    xor r9, r9
    xor r10, r10
    pxor xmm0, xmm0
    pxor xmm1, xmm1
    pxor xmm2, xmm2
    pxor xmm3, xmm3
    pxor xmm4, xmm4
    pxor xmm5, xmm5

    /* Disable interrupts for return */
    cli

    /* Load the user hardware breakpoints from the copy of the caller's trap frame */
    RestoreUserDebugRegisters rsp, rcx, ecx

    /* Prepare user mode return address (rcx) and eflags (r11) for sysret from the trap
       frame (as the system service exit does): the dispatcher, unless a user APC was
       initiated on the frame or a context request changed it meanwhile. Sysret takes
       only an address of the lower half: any other value enters the dispatcher, as
       before this exit used the trap frame */
    mov rcx, [rsp + KTRAP_FRAME_Rip]
    mov r11, rcx
    shr r11, 47
    jz KiUserCallbackExitRipOk
    mov rcx, qword ptr KeUserCallbackDispatcher[rip]
KiUserCallbackExitRipOk:
    mov r11, [rsp + KTRAP_FRAME_EFlags]

    /* Load user mode stack (It was copied to the trap frame) */
    mov rsp, [rsp + KTRAP_FRAME_Rsp]

    /* Swap gs back to user */
    swapgs

    /* return to user mode */
    sysretq

.ENDP


/*
 * DECLSPEC_NORETURN
 * VOID
 * KiCallbackReturn (
 *     _In_ PVOID Stack,
 *     _In_ NTSTATUS Status);
 *
 * Called with interrupts disabled, after the thread's initial stack and trap frame were set
 * back to the caller's. Until rsp is back at the return address of KiCallUserMode, the stack
 * this runs on is not the one those describe (and this function's unwind info cannot describe
 * it): a context request (a special APC that reads the trap frame of the initial stack and
 * unwinds the kernel stack up to it) must not run before. Interrupts are enabled only by the
 * sti before the ret, which takes effect after the ret.
 */
PUBLIC KiCallbackReturn
.PROC KiCallbackReturn

    .ENDPROLOG

    /* Restore the stack */
    mov rsp, rcx

    /* Set return status */
    mov eax, edx

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Enable interrupts and return */
    sti
    ret

.ENDP


END
