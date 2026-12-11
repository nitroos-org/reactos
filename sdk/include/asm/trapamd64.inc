/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ASM macros for x64 trap handling
 * COPYRIGHT:   Copyright 2011-2024 Timo Kreuzer (timo.kreuzer@reactos.org)
 */

MACRO(ASSERT_TRAP_FRAME_INTS_ENABLED, Register)
#if DBG
    LOCAL IntsAreEnabled
    test dword ptr [Register + KTRAP_FRAME_EFlags], HEX(200)
    jnz IntsAreEnabled
    int HEX(2C)
IntsAreEnabled:
#endif
ENDM

MACRO(ASSERT_TRAP_FRAME_IRQL_VALID, Register)
#if DBG
    LOCAL IrqlIsValid
    mov rax, cr8
    cmp byte ptr [Register + KTRAP_FRAME_PreviousIrql], al
    je IrqlIsValid
    int HEX(2C)
IrqlIsValid:
#endif
ENDM

MACRO(ASSERT_IRQL_PASSIVE)
#if DBG
    LOCAL IrqlIsPassive
    mov rax, cr8
    test rax, rax
    jz IrqlIsPassive
    int HEX(2C)
IrqlIsPassive:
#endif
ENDM

// Checks for user APCs and delivers them if necessary.
// Clobbers all volatile registers except rax.
MACRO(HANDLE_USER_APCS, ThreadReg, TrapFrame)
    LOCAL NoUserApcPending

    /* Check for pending user APC */
    cmp byte ptr [ThreadReg + ThApcState + AsUserApcPending], 0
    jz NoUserApcPending
    lea rcx, [TrapFrame]
    call KiInitiateUserApc
NoUserApcPending:
ENDM

APIC_EOI = HEX(0FFFFFFFFFFFE00B0)
APIC_ESR = HEX(0FFFFFFFFFFFE0280)
X2APIC_MSR_EOI = HEX(80B)

/* The BOOLEAN that tells whether the local APIC is in x2APIC mode */
#ifndef APIC_X2APIC_MODE
#define APIC_X2APIC_MODE KiX2ApicMode
#endif
EXTERN APIC_X2APIC_MODE:BYTE

/*
 * SendApicEoi - End the interrupt at the local APIC, preserving all registers
 */
MACRO(SendApicEoi)
    LOCAL x2apic_eoi, eoi_done

    cmp byte ptr [rip+APIC_X2APIC_MODE], 0
    jne x2apic_eoi
    mov dword ptr [APIC_EOI], 0
    jmp eoi_done
x2apic_eoi:
    push rax
    push rcx
    push rdx
    mov ecx, X2APIC_MSR_EOI
    xor eax, eax
    xor edx, edx
    wrmsr
    pop rdx
    pop rcx
    pop rax
eoi_done:
ENDM

/*
 * User hardware breakpoints, as on Windows x64. The DR0-3/DR6/DR7 a thread sets with a context
 * live in its base trap frame and are in the processor only while the thread runs in user mode
 * with KTHREAD.Header.DebugActive & DEBUG_ACTIVE_DR7 (set by KeContextToTrapFrame when a user
 * context enables a breakpoint). In kernel mode the processor always holds the kernel debugger's
 * registers (Prcb.ProcessorState.SpecialRegisters.KernelDr*). A thread can only leave the
 * processor from kernel mode, so another thread or process never runs with its breakpoints and
 * nothing is needed on a context switch. Threads that never set a breakpoint pay one test.
 */

/*
 * SaveUserDebugRegisters - On entry from user mode: save the thread's breakpoints in the trap
 * frame and load the kernel's, or record that it has none (DR7 = 0, which a context read then
 * reports as no debug state). Needs the kernel GS. Clobbers rax.
 */
MACRO(SaveUserDebugRegisters, Frame)
    LOCAL NoUserDebugState, UserDebugStateSaved

    mov rax, gs:[PcCurrentThread]
    test byte ptr [rax + ThDebugActive], DEBUG_ACTIVE_DR7
    jz NoUserDebugState
    mov rax, dr0
    mov [Frame + KTRAP_FRAME_Dr0], rax
    mov rax, dr1
    mov [Frame + KTRAP_FRAME_Dr1], rax
    mov rax, dr2
    mov [Frame + KTRAP_FRAME_Dr2], rax
    mov rax, dr3
    mov [Frame + KTRAP_FRAME_Dr3], rax
    mov rax, dr6
    mov [Frame + KTRAP_FRAME_Dr6], rax
    mov rax, dr7
    mov [Frame + KTRAP_FRAME_Dr7], rax

    /* Disarm the user breakpoints before the kernel runs. DR6 is sticky status the processor
     * never clears: clear it so stale B0-B3 are not reloaded or seen by the kernel debugger.
     * Then load the kernel debugger breakpoints. */
    xor eax, eax
    mov dr7, rax
    mov dr6, rax
    mov rax, gs:[PcKernelDr0]
    mov dr0, rax
    mov rax, gs:[PcKernelDr1]
    mov dr1, rax
    mov rax, gs:[PcKernelDr2]
    mov dr2, rax
    mov rax, gs:[PcKernelDr3]
    mov dr3, rax
    mov rax, gs:[PcKernelDr7]
    mov dr7, rax
    jmp UserDebugStateSaved

NoUserDebugState:
    mov qword ptr [Frame + KTRAP_FRAME_Dr7], 0

UserDebugStateSaved:
ENDM

/*
 * RestoreUserDebugRegisters - On the way back to user mode, with interrupts disabled and the
 * kernel GS: load the thread's breakpoints from the trap frame if it has any. The addresses were
 * limited to user space and DR7 to DR7_LEGAL when they were set (KeContextToTrapFrame); DR7 is
 * loaded with a 32-bit read and masked again, so no frame content can make the MOV DR fault
 * (bits 63:32) or arm general detect. DR6 is not reloaded from the frame (that is the status of
 * the last event, already reported): it gets DR6_NO_EVENT, or a stale B0-B3/BS would be ORed
 * into the next event. Clobbers Scratch64/Scratch32.
 */
MACRO(RestoreUserDebugRegisters, Frame, Scratch64, Scratch32)
    LOCAL NoUserDebugRegisters

    mov Scratch64, gs:[PcCurrentThread]
    test byte ptr [Scratch64 + ThDebugActive], DEBUG_ACTIVE_DR7
    jz NoUserDebugRegisters

    /* Disarm the kernel debugger breakpoints while DR0-3 change (as the save macro does) */
    xor Scratch32, Scratch32
    mov dr7, Scratch64
    mov Scratch64, [Frame + KTRAP_FRAME_Dr0]
    mov dr0, Scratch64
    mov Scratch64, [Frame + KTRAP_FRAME_Dr1]
    mov dr1, Scratch64
    mov Scratch64, [Frame + KTRAP_FRAME_Dr2]
    mov dr2, Scratch64
    mov Scratch64, [Frame + KTRAP_FRAME_Dr3]
    mov dr3, Scratch64
    mov Scratch32, DR6_NO_EVENT
    mov dr6, Scratch64
    mov Scratch32, dword ptr [Frame + KTRAP_FRAME_Dr7]
    and Scratch32, DR7_LEGAL
    mov dr7, Scratch64

NoUserDebugRegisters:
ENDM

/* DR6 with no event: the reserved bits as the processor reports them, no B0-B3/BS/BD status.
 * (oracle, Windows 10 22H2: after a hit and a step, the next hit reads ffff0ff1) */
DR6_NO_EVENT = HEX(0FFFF0FF0)

TF_SEGMENTS             = HEX(08)
TF_DEBUG                = HEX(10)
TF_IRQL                 = HEX(20)
TF_SAVE_ALL             = (TF_SEGMENTS)
TF_HAS_ERROR_CODE       = HEX(40)
TF_SEND_EOI             = HEX(80)
//TF_SYSTEMSERVICE        = (TRAPFLAG_VOLATILES or TRAPFLAG_DEBUG)
TF_CHECKUSERAPC         = HEX(100)

/*
 * Stack Layout:
 * |-------------------|
 * | KTRAP_FRAME       |
 * |-------------------| <- rbp
 * | EXCEPTION_RECORD  |
 * |-------------------|
 * | KEXCEPTION_FRAME  |
 * |-------------------| <- rsp
 *
 */

/*
 * EnterTrap - Allocate KTRAP_FRAME_LENGTH and save registers to it
 */
MACRO(EnterTrap, Flags)
    LOCAL kernel_mode_entry

    /* Save the trap flags for this trap */
    CurrentTrapFlags = VAL(Flags)

    /* Size of hardware trap frame */
    if (Flags AND TF_HAS_ERROR_CODE)
        .pushframe code
        SIZE_INITIAL_FRAME = 6 * 8
    else
        .pushframe
        SIZE_INITIAL_FRAME = 5 * 8
    endif

    /* Make room for a KTRAP_FRAME */
    sub rsp, (KTRAP_FRAME_LENGTH - SIZE_INITIAL_FRAME)
    .allocstack (KTRAP_FRAME_LENGTH - SIZE_INITIAL_FRAME)

    /* Save rbp */
    mov [rsp + KTRAP_FRAME_Rbp], rbp
    .savereg rbp, KTRAP_FRAME_Rbp

    /* Point rbp to the KTRAP_FRAME */
    lea rbp, [rsp]
    .setframe rbp, 0

    .endprolog

    /* Save volatile registers */
    mov [rbp + KTRAP_FRAME_Rax], rax
    mov [rbp + KTRAP_FRAME_Rcx], rcx
    mov [rbp + KTRAP_FRAME_Rdx], rdx
    mov [rbp + KTRAP_FRAME_R8], r8
    mov [rbp + KTRAP_FRAME_R9], r9
    mov [rbp + KTRAP_FRAME_R10], r10
    mov [rbp + KTRAP_FRAME_R11], r11

    /* Save volatile xmm registers */
    movaps [rbp + KTRAP_FRAME_Xmm0], xmm0
    movaps [rbp + KTRAP_FRAME_Xmm1], xmm1
    movaps [rbp + KTRAP_FRAME_Xmm2], xmm2
    movaps [rbp + KTRAP_FRAME_Xmm3], xmm3
    movaps [rbp + KTRAP_FRAME_Xmm4], xmm4
    movaps [rbp + KTRAP_FRAME_Xmm5], xmm5

    if (Flags AND TF_SEGMENTS)
        /* Save segment selectors */
        mov [rbp + KTRAP_FRAME_SegDs], ds
        mov [rbp + KTRAP_FRAME_SegEs], es
        mov [rbp + KTRAP_FRAME_SegFs], fs
        mov [rbp + KTRAP_FRAME_SegGs], gs
    endif

    /* Save MCXSR */
    stmxcsr [rbp + KTRAP_FRAME_MxCsr]

#if DBG
    mov ecx, MSR_GS_BASE
    rdmsr
    mov [rbp + KTRAP_FRAME_GsBase], eax
    mov [rbp + KTRAP_FRAME_GsBase + 4], edx
#endif

    /* Save previous mode and check if it was user mode */
    mov ax, [rbp + KTRAP_FRAME_SegCs]
    and al, 1
    mov [rbp + KTRAP_FRAME_PreviousMode], al
    jz kernel_mode_entry

    /* Set sane segments */
    mov ax, (KGDT64_R3_DATA or RPL_MASK)
    mov ds, ax
    mov es, ax
    swapgs

    /* Load kernel MXCSR */
    ldmxcsr gs:[PcMxCsr]

    /* Save the user hardware breakpoints, load the kernel's */
    SaveUserDebugRegisters rbp

    ASSERT_IRQL_PASSIVE

kernel_mode_entry:

//    if (Flags AND TF_IRQL)
        /* Save previous irql */
        mov rax, cr8
        mov [rbp + KTRAP_FRAME_PreviousIrql], al
//    endif

    /* Interrupts are not exceptions, anything else is (CONTEXT_EXCEPTION_ACTIVE) */
    if (Flags AND TF_IRQL)
        mov byte ptr [rbp + KTRAP_FRAME_ExceptionActive], 0
    else
        mov byte ptr [rbp + KTRAP_FRAME_ExceptionActive], 2
    endif

    if (Flags AND TF_DEBUG)
        /* Save debug registers */
        mov rax, dr0
        mov [rbp + KTRAP_FRAME_Dr0], rax
        mov rax, dr1
        mov [rbp + KTRAP_FRAME_Dr1], rax
        mov rax, dr2
        mov [rbp + KTRAP_FRAME_Dr2], rax
        mov rax, dr3
        mov [rbp + KTRAP_FRAME_Dr3], rax
        mov rax, dr6
        mov [rbp + KTRAP_FRAME_Dr6], rax
        mov rax, dr7
        mov [rbp + KTRAP_FRAME_Dr7], rax
    endif

    /* Make sure the direction flag is cleared */
    cld
ENDM

/*
 * MakeUserRipReturnable - the user mode return address in Reg (64-bit code) becomes one that
 * sysretq and iretq take. A context (NtSetContextThread, NtContinue, a new thread's) can hold
 * any value there, and both instructions fault on a non-canonical one BEFORE they leave kernel
 * mode, after swapgs (iretq on Intel and AMD, sysretq on Intel): the fault handler then runs on
 * the user's stack (sysretq) or GS. A non-canonical address gets bits 63:47 set: an address in
 * the kernel half, which the processor takes, and whose first fetch in user mode faults: the
 * thread gets an access violation it can handle.
 */
MACRO(MakeUserRipReturnable, Reg, Scratch)
    LOCAL RipIsCanonical
    mov Scratch, Reg
    sar Scratch, 47
    inc Scratch
    cmp Scratch, 1
    jbe RipIsCanonical
    mov Scratch, HEX(0FFFF800000000000)
    or Reg, Scratch
RipIsCanonical:
ENDM

/*
 *  ExitTrap - Restore registers and free stack space
 */
MACRO(ExitTrap, Flags)
    LOCAL kernel_mode_return, compat_mode_rip, user_rip_ready

    ASSERT_TRAP_FRAME_IRQL_VALID rbp

    if (Flags AND TF_SEGMENTS)
        /* Restore segment selectors */
        mov ds, [rbp + KTRAP_FRAME_SegDs]
        mov es, [rbp + KTRAP_FRAME_SegEs]
        mov fs, [rbp + KTRAP_FRAME_SegFs]
    endif

    if (Flags AND TF_IRQL)
        /* Restore previous irql */
        movzx rax, byte ptr [rbp + KTRAP_FRAME_PreviousIrql]
        mov cr8, rax
    endif

    /* Check if we came from user mode */
    test byte ptr [rbp + KTRAP_FRAME_SegCs], 1
    jz kernel_mode_return

    if (Flags AND TF_CHECKUSERAPC)
        /* With interrupts disabled from the check to the return: an APC interrupt taken after
           the check runs kernel APCs that can make a user APC pending (the termination of a
           thread does), and the thread would return to user mode with it pending.
           KiInitiateUserApc enables interrupts while it delivers and returns with them disabled */
        cli
        mov r10, gs:[PcCurrentThread]
        HANDLE_USER_APCS r10, rbp
    endif

    ASSERT_TRAP_FRAME_INTS_ENABLED rbp
    ASSERT_IRQL_PASSIVE

#if defined(BUILD_WOW64_ENABLED)
    /* Reached from both ntoskrnl and the HAL trap-exit on the WoW64-thread user
     * return. KiRestoreWow64Gs is exported from ntoskrnl so the HAL links to the
     * same definition; it runs before the volatile registers are restored, so
     * its clobbers are harmless, and it only rewrites KERNEL_GS_BASE for a
     * WoW64 process, leaving native-thread GS untouched. */
    EXTERN KiRestoreWow64Gs:PROC
    call KiRestoreWow64Gs
#endif
    cli

    /* Load the user hardware breakpoints */
    RestoreUserDebugRegisters rbp, rax, eax

    /* The return address must be one iretq takes (see MakeUserRipReturnable): in 64-bit code a
       canonical one; compatibility mode code uses 32 bits of it (the 4 GB segment limit) */
    mov rax, [rbp + KTRAP_FRAME_Rip]
    cmp word ptr [rbp + KTRAP_FRAME_SegCs], (KGDT64_R3_CODE or RPL_MASK)
    jne compat_mode_rip
    MakeUserRipReturnable rax, rcx
    jmp user_rip_ready
compat_mode_rip:
    mov eax, eax
user_rip_ready:
    mov [rbp + KTRAP_FRAME_Rip], rax

    /* Swap gs to user mode */
    swapgs

kernel_mode_return:

    /* Restore volatile registers */
    mov rax, [rbp + KTRAP_FRAME_Rax]
    mov rcx, [rbp + KTRAP_FRAME_Rcx]
    mov rdx, [rbp + KTRAP_FRAME_Rdx]
    mov r8, [rbp + KTRAP_FRAME_R8]
    mov r9, [rbp + KTRAP_FRAME_R9]
    mov r10, [rbp + KTRAP_FRAME_R10]
    mov r11, [rbp + KTRAP_FRAME_R11]

    /* Restore xmm registers */
    movaps xmm0, [rbp + KTRAP_FRAME_Xmm0]
    movaps xmm1, [rbp + KTRAP_FRAME_Xmm1]
    movaps xmm2, [rbp + KTRAP_FRAME_Xmm2]
    movaps xmm3, [rbp + KTRAP_FRAME_Xmm3]
    movaps xmm4, [rbp + KTRAP_FRAME_Xmm4]
    movaps xmm5, [rbp + KTRAP_FRAME_Xmm5]

    /* Restore MCXSR */
    ldmxcsr [rbp + KTRAP_FRAME_MxCsr]

    /* Restore rbp */
    mov rbp, [rbp + KTRAP_FRAME_Rbp]

    /* Adjust stack pointer */
    add rsp, KTRAP_FRAME_Rip

    if (Flags AND TF_SEND_EOI)
        SendApicEoi
    endif

    /* Return from the trap */
    iretq
ENDM


MACRO(TRAP_ENTRY, Trap, Flags)
    EXTERN Trap&Handler :PROC
    PUBLIC &Trap
    FUNC &Trap
        /* Common code to create the trap frame */
        EnterTrap Flags

        /* Call the C handler */
        mov rcx, rbp
        call Trap&Handler

        /* Leave */
        ExitTrap Flags
    ENDFUNC
ENDM
