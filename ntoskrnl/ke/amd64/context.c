/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CONTEXT related functions for x64
 * COPYRIGHT:   Copyright 2008-2020 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

/* The EFLAGS a 64-bit user thread can be given, as Windows reads them back (Windows 10 22H2):
 * CF PF AF ZF SF TF IF DF OF, RF and ID. NT, IOPL, VM, AC, VIF, VIP and the reserved bit 1 are
 * dropped; RF stays in the saved state (the CPU clears it after one instruction in user mode).
 * A WoW64 thread (compatibility-mode code) was filtered by wow64 and keeps EFLAGS_USER_SANITIZE. */
#define EFLAGS_USER_LONG_SANITIZE 0x210FD5

/* A breakpoint address from a user context: nothing above the highest user address */
static __inline ULONG64
KiSanitizeDrAddress(ULONG64 Address, KPROCESSOR_MODE PreviousMode)
{
    if (PreviousMode != KernelMode && Address > (ULONG64)MmHighestUserAddress)
        return 0;
    return Address;
}

/* FUNCTIONS *****************************************************************/
/* Always compiled on amd64 and exported from ntoskrnl so the shared trap-exit
 * macro can reach one definition from both ntoskrnl and the HAL. It is a no-op
 * outside a WoW64 process, where Wow64Process is always NULL. */
VOID NTAPI KiRestoreWow64Gs(VOID)
{
    PKTHREAD Thread = KeGetCurrentThread();
    /* A compatibility-mode segment reload can clear the base installed by
     * the scheduler. Native dispatchers and the WoW64 transition use GS to
     * reach the native TEB, including returns without a context switch. */
    if (PsGetCurrentProcess()->Wow64Process && Thread->Teb &&
        __readmsr(MSR_GS_SWAP) != (ULONG64)Thread->Teb)
        __writemsr(MSR_GS_SWAP, (ULONG64)Thread->Teb);
}

VOID
NTAPI
KeContextToTrapFrame(IN PCONTEXT Context,
                     IN OUT PKEXCEPTION_FRAME ExceptionFrame,
                     IN OUT PKTRAP_FRAME TrapFrame,
                     IN ULONG ContextFlags,
                     IN KPROCESSOR_MODE PreviousMode)
{
    KIRQL OldIrql;

    /* Make sure we have an amd64 context, then remove the flag */
    ASSERT(ContextFlags & CONTEXT_AMD64);
    ContextFlags &= ~CONTEXT_AMD64;

    /* Do this at APC_LEVEL */
    OldIrql = KeGetCurrentIrql();
    if (OldIrql < APC_LEVEL) KeRaiseIrql(APC_LEVEL, &OldIrql);

    /* Handle integer registers */
    if (ContextFlags & CONTEXT_INTEGER)
    {
        TrapFrame->Rax = Context->Rax;
        TrapFrame->Rcx = Context->Rcx;
        TrapFrame->Rdx = Context->Rdx;
        TrapFrame->Rbp = Context->Rbp;
        TrapFrame->R8 = Context->R8;
        TrapFrame->R9 = Context->R9;
        TrapFrame->R10 = Context->R10;
        TrapFrame->R11 = Context->R11;
        if (ExceptionFrame)
        {
            ExceptionFrame->Rbx = Context->Rbx;
            ExceptionFrame->Rsi = Context->Rsi;
            ExceptionFrame->Rdi = Context->Rdi;
            ExceptionFrame->R12 = Context->R12;
            ExceptionFrame->R13 = Context->R13;
            ExceptionFrame->R14 = Context->R14;
            ExceptionFrame->R15 = Context->R15;
        }
    }

    /* Handle floating point registers */
    if (ContextFlags & CONTEXT_FLOATING_POINT)
    {
#ifdef BUILD_WOW64_ENABLED
        /* The trap/exception frames hold SSE registers, but not the legacy
         * x87 state used by compatibility-mode code. Context operations run
         * in the target thread; never change the creator's FPU when building
         * a different thread's initial trap frame. */
        if (((ContextFlags & CONTEXT_CONTROL) ? Context->SegCs : TrapFrame->SegCs) ==
                (KGDT64_R3_CMCODE | RPL_MASK) &&
            KeGetCurrentThread() && TrapFrame == KeGetTrapFrame(KeGetCurrentThread()))
        {
            DECLSPEC_ALIGN(16) XMM_SAVE_AREA32 Floating;
            _ReadWriteBarrier();
            _fxsave(&Floating);
            _ReadWriteBarrier();
            RtlCopyMemory(&Floating, &Context->FltSave,
                          FIELD_OFFSET(XMM_SAVE_AREA32, XmmRegisters));
            Floating.MxCsr &= KiMxCsrMask;
            _ReadWriteBarrier();
            _fxrstor(&Floating);
        }
#endif
        /* Reserved MXCSR bits would fault on the return to user mode. */
        TrapFrame->MxCsr = Context->MxCsr & KiMxCsrMask;
        TrapFrame->Xmm0 = Context->Xmm0;
        TrapFrame->Xmm1 = Context->Xmm1;
        TrapFrame->Xmm2 = Context->Xmm2;
        TrapFrame->Xmm3 = Context->Xmm3;
        TrapFrame->Xmm4 = Context->Xmm4;
        TrapFrame->Xmm5 = Context->Xmm5;
        if (ExceptionFrame)
        {
            ExceptionFrame->Xmm6 = Context->Xmm6;
            ExceptionFrame->Xmm7 = Context->Xmm7;
            ExceptionFrame->Xmm8 = Context->Xmm8;
            ExceptionFrame->Xmm9 = Context->Xmm9;
            ExceptionFrame->Xmm10 = Context->Xmm10;
            ExceptionFrame->Xmm11 = Context->Xmm11;
            ExceptionFrame->Xmm12 = Context->Xmm12;
            ExceptionFrame->Xmm13 = Context->Xmm13;
            ExceptionFrame->Xmm14 = Context->Xmm14;
            ExceptionFrame->Xmm15 = Context->Xmm15;
        }
    }

    /* Handle control registers */
    if (ContextFlags & CONTEXT_CONTROL)
    {
        /* RIP, RSP, EFLAGS */
        TrapFrame->Rip = Context->Rip;
        TrapFrame->Rsp = Context->Rsp;
        TrapFrame->EFlags = Context->EFlags;

        if (PreviousMode == KernelMode)
        {
            /* Set valid selectors */
            TrapFrame->SegCs = KGDT64_R0_CODE;
            TrapFrame->SegSs = KGDT64_R0_DATA;

            /* Set valid EFLAGS */
            TrapFrame->EFlags &= (EFLAGS_USER_SANITIZE | EFLAGS_INTERRUPT_MASK);
        }
        else
        {
            /* Copy selectors */
            TrapFrame->SegCs = Context->SegCs;
            if (TrapFrame->SegCs != (KGDT64_R3_CODE | RPL_MASK))
            {
                TrapFrame->SegCs = (KGDT64_R3_CMCODE | RPL_MASK);
            }

            /* The stack selector is not user controllable */
            TrapFrame->SegSs = KGDT64_R3_DATA | RPL_MASK;

            /* Set valid EFLAGS */
            if (TrapFrame->SegCs == (KGDT64_R3_CODE | RPL_MASK))
                TrapFrame->EFlags &= EFLAGS_USER_LONG_SANITIZE;
            else
                TrapFrame->EFlags &= EFLAGS_USER_SANITIZE;
            TrapFrame->EFlags |= EFLAGS_INTERRUPT_MASK;
        }
    }

    /* Handle segment selectors */
    if (ContextFlags & CONTEXT_SEGMENTS)
    {
        /* Check if this was a Kernel Trap */
        if (PreviousMode == KernelMode)
        {
            /* Set valid selectors */
            TrapFrame->SegDs = KGDT64_R3_DATA | RPL_MASK;
            TrapFrame->SegEs = KGDT64_R3_DATA | RPL_MASK;
            TrapFrame->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
            TrapFrame->SegGs = KGDT64_R3_DATA | RPL_MASK;
        }
        else
        {
            /* The data segment selectors are not user controllable: a bogus
             * value from user mode would fault when they are reloaded on the
             * way back to user mode, with the kernel GS base already in use */
            TrapFrame->SegDs = KGDT64_R3_DATA | RPL_MASK;
            TrapFrame->SegEs = KGDT64_R3_DATA | RPL_MASK;
            TrapFrame->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
            TrapFrame->SegGs = KGDT64_R3_DATA | RPL_MASK;
        }
    }

    /* Handle debug registers */
    if (ContextFlags & CONTEXT_DEBUG_REGISTERS)
    {
        /* As Windows x64 (SANITIZE_DRADDR, SANITIZE_DR7; Windows 10 22H2 reads back the same):
         * a user context cannot place a breakpoint above the highest user address (the address
         * is cleared, the call succeeds), DR7 keeps only the local enables, LE/GE and the
         * conditions (DR7_LEGAL: no global enables, no general detect, nothing in bits 63:32),
         * and DR6 is status the processor sets. All of it is caller-controlled. */
        TrapFrame->Dr0 = KiSanitizeDrAddress(Context->Dr0, PreviousMode);
        TrapFrame->Dr1 = KiSanitizeDrAddress(Context->Dr1, PreviousMode);
        TrapFrame->Dr2 = KiSanitizeDrAddress(Context->Dr2, PreviousMode);
        TrapFrame->Dr3 = KiSanitizeDrAddress(Context->Dr3, PreviousMode);
        TrapFrame->Dr6 = 0;
        TrapFrame->Dr7 = Context->Dr7 & DR7_LEGAL;

        /* The frame is the current thread's (every user-mode request runs in the target thread).
         * Its breakpoints are loaded on the way to user mode only while one is enabled (trap
         * exit, trapamd64.inc); a thread that never enables one keeps the kernel's registers.
         * Kernel-mode callers (PreviousMode == KernelMode) store the sanitized values in the
         * frame but do not update DebugActive: they are trusted and do not arm user breakpoints. */
        if (PreviousMode != KernelMode)
        {
            PKTHREAD Thread = KeGetCurrentThread();

            if (TrapFrame->Dr7 & DR7_ACTIVE)
                Thread->Header.DebugActive |= DEBUG_ACTIVE_DR7;
            else
                Thread->Header.DebugActive &= ~DEBUG_ACTIVE_DR7;
        }
    }

    /* Restore IRQL */
    if (OldIrql < APC_LEVEL) KeLowerIrql(OldIrql);
}

VOID
NTAPI
KeTrapFrameToContext(IN PKTRAP_FRAME TrapFrame,
                     IN PKEXCEPTION_FRAME ExceptionFrame,
                     IN OUT PCONTEXT Context)
{
    ULONG ContextFlags;
    KIRQL OldIrql;

    /* Do this at APC_LEVEL */
    OldIrql = KeGetCurrentIrql();
    if (OldIrql < APC_LEVEL) KeRaiseIrql(APC_LEVEL, &OldIrql);

    /* Make sure we have an amd64 context, then remove the flag */
    ContextFlags = Context->ContextFlags;
    ASSERT(ContextFlags & CONTEXT_AMD64);
    ContextFlags &= ~CONTEXT_AMD64;

    /* Handle integer registers */
    if (ContextFlags & CONTEXT_INTEGER)
    {
        Context->Rax = TrapFrame->Rax;
        Context->Rcx = TrapFrame->Rcx;
        Context->Rdx = TrapFrame->Rdx;
        Context->Rbp = TrapFrame->Rbp;
        Context->R8 = TrapFrame->R8;
        Context->R9 = TrapFrame->R9;
        Context->R10 = TrapFrame->R10;
        Context->R11 = TrapFrame->R11;

        if (ExceptionFrame)
        {
            Context->Rbx = ExceptionFrame->Rbx;
            Context->Rsi = ExceptionFrame->Rsi;
            Context->Rdi = ExceptionFrame->Rdi;
            Context->R12 = ExceptionFrame->R12;
            Context->R13 = ExceptionFrame->R13;
            Context->R14 = ExceptionFrame->R14;
            Context->R15 = ExceptionFrame->R15;
        }
    }

    /* Handle floating point registers */
    if (ContextFlags & CONTEXT_FLOATING_POINT)
    {
        /* The legacy x87/SSE state of user code is not in the trap frame, but it is still in the
         * processor: the thread has not been switched out since it entered the kernel, and the kernel
         * does not touch the x87 registers. Every request runs in the target thread (APC or its own
         * exception), so this covers a 32-bit and a 64-bit thread alike. Without it FltSave stays zero,
         * and RtlRestoreContext of that context would load a zero control word and MXCSR. */
        if ((TrapFrame->SegCs & MODE_MASK) != KernelMode &&
            KeGetCurrentThread() && TrapFrame == KeGetTrapFrame(KeGetCurrentThread()))
        {
            DECLSPEC_ALIGN(16) XMM_SAVE_AREA32 Floating;
            _ReadWriteBarrier();
            _fxsave(&Floating);
            _ReadWriteBarrier();
            RtlCopyMemory(&Context->FltSave, &Floating,
                          FIELD_OFFSET(XMM_SAVE_AREA32, XmmRegisters));

            /* The state of the processor here is the kernel one, its MXCSR is
               not the one of the interrupted code (the 32-bit context is
               built from this area) */
            Context->FltSave.MxCsr = TrapFrame->MxCsr;
        }
        Context->MxCsr = TrapFrame->MxCsr;
        Context->Xmm0 = TrapFrame->Xmm0;
        Context->Xmm1 = TrapFrame->Xmm1;
        Context->Xmm2 = TrapFrame->Xmm2;
        Context->Xmm3 = TrapFrame->Xmm3;
        Context->Xmm4 = TrapFrame->Xmm4;
        Context->Xmm5 = TrapFrame->Xmm5;
        if (ExceptionFrame)
        {
            Context->Xmm6 = ExceptionFrame->Xmm6;
            Context->Xmm7 = ExceptionFrame->Xmm7;
            Context->Xmm8 = ExceptionFrame->Xmm8;
            Context->Xmm9 = ExceptionFrame->Xmm9;
            Context->Xmm10 = ExceptionFrame->Xmm10;
            Context->Xmm11 = ExceptionFrame->Xmm11;
            Context->Xmm12 = ExceptionFrame->Xmm12;
            Context->Xmm13 = ExceptionFrame->Xmm13;
            Context->Xmm14 = ExceptionFrame->Xmm14;
            Context->Xmm15 = ExceptionFrame->Xmm15;
        }
    }

    /* Handle control registers */
    if (ContextFlags & CONTEXT_CONTROL)
    {
        /* Check if this was a Kernel Trap */
        if ((TrapFrame->SegCs & MODE_MASK) == KernelMode)
        {
            /* Set valid selectors */
            Context->SegCs = KGDT64_R0_CODE;
            Context->SegSs = KGDT64_R0_DATA;
        }
        else
        {
            /* Copy selectors */
            Context->SegCs = TrapFrame->SegCs;
            Context->SegSs = TrapFrame->SegSs;
        }

        /* Copy RIP, RSP, EFLAGS */
        Context->Rip = TrapFrame->Rip;
        Context->Rsp = TrapFrame->Rsp;
        Context->EFlags = TrapFrame->EFlags;
    }

    /* Handle segment selectors */
    if (ContextFlags & CONTEXT_SEGMENTS)
    {
        /* Check if this was a Kernel Trap */
        if ((TrapFrame->SegCs & MODE_MASK) == KernelMode)
        {
            /* Set valid selectors */
            Context->SegDs = KGDT64_R3_DATA | RPL_MASK;
            Context->SegEs = KGDT64_R3_DATA | RPL_MASK;
            Context->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
            Context->SegGs = KGDT64_R3_DATA | RPL_MASK;
        }
        else
        {
            /* Copy selectors */
            Context->SegDs = TrapFrame->SegDs;
            Context->SegEs = TrapFrame->SegEs;
            Context->SegFs = TrapFrame->SegFs;
            Context->SegGs = TrapFrame->SegGs;

            /* DS and ES are not used in 64-bit mode and the processor does not
               save them on a trap, so whatever user mode loaded into them is
               not part of its context: Windows always reports the data selector */
            if (TrapFrame->SegCs == (KGDT64_R3_CODE | RPL_MASK))
            {
                Context->SegDs = KGDT64_R3_DATA | RPL_MASK;
                Context->SegEs = KGDT64_R3_DATA | RPL_MASK;
            }
        }
    }

    /* Handle debug registers */
    if (ContextFlags & CONTEXT_DEBUG_REGISTERS)
    {
        /* A user frame holds the thread's breakpoints only while one is enabled: the trap entry
         * saves them then and writes DR7 = 0 otherwise. Without one, the thread has no debug
         * state and reads zeros, as on Windows x64 */
        if ((TrapFrame->SegCs & MODE_MASK) == KernelMode || (TrapFrame->Dr7 & DR7_ACTIVE))
        {
            Context->Dr0 = TrapFrame->Dr0;
            Context->Dr1 = TrapFrame->Dr1;
            Context->Dr2 = TrapFrame->Dr2;
            Context->Dr3 = TrapFrame->Dr3;
            Context->Dr6 = TrapFrame->Dr6;
            Context->Dr7 = TrapFrame->Dr7;
        }
        else
        {
            Context->Dr0 = 0;
            Context->Dr1 = 0;
            Context->Dr2 = 0;
            Context->Dr3 = 0;
            Context->Dr6 = 0;
            Context->Dr7 = 0;
        }
    }

    /* Restore IRQL */
    if (OldIrql < APC_LEVEL) KeLowerIrql(OldIrql);
}

/* The walk up to the trap frame is used only if it ends at the trap frame's Rip and Rsp
   (sdk/lib/rtl/amd64/unwind.c); otherwise the non-volatile registers read as zero. The result: the walk reached the
   trap frame (RTL_UNWIND_CONTEXT_WALKED), and in bits 0-9 which of XMM6-XMM15 no frame on the way saved */
#define RTL_UNWIND_CONTEXT_WALKED 0x80000000
ULONG
RtlGetUnwindContext(
    _Out_ PCONTEXT Context,
    _In_ DWORD64 TargetFrame,
    _In_ DWORD64 TrapRip,
    _In_ DWORD64 TrapRsp);

/*
 * XMM6-XMM15 that no frame between here and the trap frame saved are the interrupted code's still, in the processor
 * (a function that changes one of them saves it first, and its unwind data says where): a request, which runs in the
 * thread, reads them there (Set FALSE) or loads them there (Set TRUE). Before, a read gave zero for them and a write
 * was dropped while the rest of the context was written. The x87 part and the other registers are put back as saved.
 */
static
VOID
KiLiveNonVolatileXmm(
    _In_ PKTRAP_FRAME TrapFrame,
    _Inout_ PCONTEXT Context,
    _In_ ULONG Walk,
    _In_ BOOLEAN Set)
{
    DECLSPEC_ALIGN(16) XMM_SAVE_AREA32 Floating;
    PM128A Values = &Context->Xmm6;
    ULONG i;

    if (!(Walk & RTL_UNWIND_CONTEXT_WALKED) || !(Walk & 0x3ff) ||
        !((Context->ContextFlags & ~CONTEXT_AMD64) & CONTEXT_FLOATING_POINT) ||
        (TrapFrame->SegCs & MODE_MASK) == KernelMode || !KeGetCurrentThread() ||
        TrapFrame != KeGetTrapFrame(KeGetCurrentThread()))
        return;
    _ReadWriteBarrier();
    _fxsave(&Floating);
    _ReadWriteBarrier();
    for (i = 0; i < 10; i++)
    {
        if (!(Walk & (1 << i)))
            continue;
        if (Set)
            Floating.XmmRegisters[6 + i] = Values[i];
        else
            Values[i] = Floating.XmmRegisters[6 + i];
    }
    if (Set)
    {
        _ReadWriteBarrier();
        _fxrstor(&Floating);
        _ReadWriteBarrier();
    }
}

VOID
KiGetTrapContextInternal(
    _In_ PKTRAP_FRAME TrapFrame,
    _Out_ PCONTEXT Context)
{
    ULONG64 TargetFrame;
    ULONG Walk;

    /* Get the volatile register context from the trap frame */
    KeTrapFrameToContext(TrapFrame, NULL, Context);

    /* The target frame is MAX_SYSCALL_PARAM_SIZE bytes before the trap frame */
    TargetFrame = (ULONG64)TrapFrame - MAX_SYSCALL_PARAM_SIZE;

    /* Get the nonvolatiles on the stack, and those still in the processor */
    Walk = RtlGetUnwindContext(Context, TargetFrame, TrapFrame->Rip, TrapFrame->Rsp);
    KiLiveNonVolatileXmm(TrapFrame, Context, Walk, FALSE);
}

/* As RtlGetUnwindContext: nothing is stored unless the walk ends at the trap frame */
ULONG
RtlSetUnwindContext(
    _In_ PCONTEXT Context,
    _In_ DWORD64 TargetFrame,
    _In_ DWORD64 TrapRip,
    _In_ DWORD64 TrapRsp);

VOID
KiSetTrapContextInternal(
    _Out_ PKTRAP_FRAME TrapFrame,
    _In_ PCONTEXT Context,
    _In_ KPROCESSOR_MODE RequestorMode)
{
    ULONG64 TargetFrame;
    ULONG Walk;

    /* Save the volatile register context in the trap frame */
    KeContextToTrapFrame(Context,
                         NULL,
                         TrapFrame,
                         Context->ContextFlags,
                         RequestorMode);

    /* The target frame is MAX_SYSCALL_PARAM_SIZE bytes before the trap frame */
    TargetFrame = (ULONG64)TrapFrame - MAX_SYSCALL_PARAM_SIZE ;

    /* Set the nonvolatiles on the stack, and those still in the processor */
    /* (the walk reads the trap frame's machine frame: Rip and Rsp as just set) */
    Walk = RtlSetUnwindContext(Context, TargetFrame, TrapFrame->Rip, TrapFrame->Rsp);
    KiLiveNonVolatileXmm(TrapFrame, Context, Walk, TRUE);
}
