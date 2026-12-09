/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ps/amd64/psctx.c
 * PURPOSE:         Process Manager: Set/Get Context for i386
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* FUNCTIONS ******************************************************************/


_IRQL_requires_(APC_LEVEL)
VOID
NTAPI
PspGetOrSetContextKernelRoutine(
    _In_ PKAPC Apc,
    _Inout_ PKNORMAL_ROUTINE* NormalRoutine,
    _Inout_ PVOID* NormalContext,
    _Inout_ PVOID* SystemArgument1,
    _Inout_ PVOID* SystemArgument2)
{
    PGET_SET_CTX_CONTEXT GetSetContext;
    PKTHREAD Thread;
    PKTRAP_FRAME TrapFrame = NULL;
    ULONG Flags, Active = 0;

    PAGED_CODE();

    /* Get the Context Structure */
    GetSetContext = CONTAINING_RECORD(Apc, GET_SET_CTX_CONTEXT, Apc);
    Thread = Apc->SystemArgument2;
    NT_ASSERT(KeGetCurrentThread() == Thread);

    /* If this is a kernel-mode request, grab the saved trap frame */
    if (GetSetContext->Mode == KernelMode)
    {
        TrapFrame = Thread->TrapFrame;
    }

    /* If we don't have one, grab it from the stack */
    if (TrapFrame == NULL)
    {
        /* Get the thread's base trap frame */
        TrapFrame = KeGetTrapFrame(KeGetCurrentThread());
    }

    /* The exception reporting bits are not register groups: strip them for the conversion */
    Flags = GetSetContext->Context.ContextFlags;
    GetSetContext->Context.ContextFlags = Flags & ~PS_CONTEXT_EXCEPTION_FLAGS;

    /* Which kind of kernel entry is the thread in (system call or exception) */
    if (TrapFrame->ExceptionActive == 1)
        Active = PS_CONTEXT_SERVICE_ACTIVE;
    else if (TrapFrame->ExceptionActive == 2)
        Active = PS_CONTEXT_EXCEPTION_ACTIVE;

    /* Check if it's a set or get */
    if (Apc->SystemArgument1 != 0)
    {
        /* Set the nonvolatiles on the stack, target frame is the trap frame */
        KiSetTrapContext(TrapFrame, &GetSetContext->Context, GetSetContext->Mode);

        /* The extended registers are live: this runs in the target thread */
        if (GetSetContext->XState)
            KiSetXStateContext(GetSetContext->XState);
    }
    else
    {
        /* Get the nonvolatiles from the stack */
        KiGetTrapContext(TrapFrame, &GetSetContext->Context);

        /* Report the entry kind to a caller that asked for it */
        GetSetContext->Context.ContextFlags = PS_CONTEXT_FLAGS_REPORT(Flags, Active);

        if (GetSetContext->XState)
            KiGetXStateContext(GetSetContext->XState);
    }

    /* Notify the Native API that we are done */
    KeSetEvent(&GetSetContext->Event, IO_NO_INCREMENT, FALSE);
}

/* EOF */

#ifdef BUILD_WOW64_ENABLED
#include <reactos/wow64context.h>

typedef struct
{
    KAPC Apc;
    KEVENT Event;
    NTSTATUS Status;
    BOOLEAN Set;
    BOOLEAN Report;     /* the caller passed CONTEXT_EXCEPTION_REQUEST */
    BOOLEAN Stopped;    /* refused (STATUS_RETRY) while the thread was suspended or frozen: it cannot move on */
    WOW64_CONTEXT Context, Original;
    CONTEXT Native;
} WOW64_CONTEXT_REQUEST;

/* How long a request waits, retrying, for a thread that runs to leave a transition of the layer (it is busy there for
 * microseconds); a thread that is suspended or frozen in one cannot leave it and is refused at once */
#define PSP_WOW64_RETRY_LIMIT_MS    100
#define PSP_WOW64_RETRY_YIELDS      16

static VOID NTAPI
PspWow64ContextRundown(PKAPC Apc)
{
    WOW64_CONTEXT_REQUEST *Request = CONTAINING_RECORD(Apc, WOW64_CONTEXT_REQUEST, Apc);
    Request->Status = STATUS_THREAD_IS_TERMINATING;
    KeSetEvent(&Request->Event, IO_NO_INCREMENT, FALSE);
}

/* While InTransition is set, a thread in 64-bit mode is between the guest and its saved state
 * only inside the WoW64 layer's own code (wow64.h, WOW64_LAYER_CODE). A guest that entered
 * other 64-bit code with a far transfer is not: its saved state is the 32-bit context, as on
 * Windows. A thread without the table is treated as in transition. Known gap: a guest whose
 * 64-bit code calls native ntdll (inside the table) still gets STATUS_RETRY there, where
 * Windows reports the stale 32-bit context. */
static BOOLEAN
PspWow64InLayerCode(const WOW64_CPU_STATE *Cpu, ULONG64 Rip)
{
    const WOW64_LAYER_CODE *Layer = Cpu->LayerCode;
    ULONG i;
    if (!Layer) return TRUE;
    ProbeForRead(Layer, sizeof(*Layer), sizeof(ULONG64));
    for (i = 0; i < WOW64_LAYER_RANGES; ++i)
    {
        if (Rip >= Layer->Range[i].Start && Rip < Layer->Range[i].End) return TRUE;
    }
    return FALSE;
}

/* Where a thread interrupted in 64-bit mode is in the sequences of wow64cpu that a context request
 * completes or restarts instead of refusing (wow64.h, WOW64_CPU_SEQUENCES) */
#define PSP_WOW64_ELSEWHERE         0
#define PSP_WOW64_ENTRY             1   /* gate or entry: about to run the gate */
#define PSP_WOW64_SERVICE_RESULT    2   /* service return, the result not stored yet */
#define PSP_WOW64_SERVICE_RETURN    3   /* service return, loading the CPU area */
#define PSP_WOW64_RETURN            4   /* general return, loading the CPU area */
#define PSP_WOW64_SAVE_FP           5   /* the FXSAVE of a service */

/* The kernel's copy of the sequences (wow64seq.S, from wow64cpuseq.inc), as data */
extern const UCHAR PspWow64SeqEntry[], PspWow64SeqServiceResult[], PspWow64SeqServiceCommit[];
extern const UCHAR PspWow64SeqReturn[], PspWow64SeqSaveFp[], PspWow64SeqSaveFpEnd[], PspWow64SeqEnd[];

/* Where the parts of a matched sequence are in the thread's process. Every address here is the
 * process's, checked to be a user address and to hold the kernel's copy of the code. */
typedef struct
{
    ULONG64 Gate, Gate64, Gate64End, Entry, EntryCommit;
    ULONG64 ServiceReturn, ServiceCommit, ServiceReturnEnd, Return, ReturnEnd, SaveFp, SaveFpEnd;
} PSP_WOW64_PARTS;

/* Whether the process's code at Address is Length bytes equal to Code (Address a user address: the
 * caller's SEH covers a fault) */
static BOOLEAN
PspWow64CodeIs(ULONG64 Address, const UCHAR *Code, SIZE_T Length)
{
    if (Address > (ULONG_PTR)MmHighestUserAddress - Length) return FALSE;
    ProbeForRead((PVOID)(ULONG_PTR)Address, Length, 1);
    return RtlCompareMemory((PVOID)(ULONG_PTR)Address, Code, Length) == Length;
}

/* The gate page (Wow64CpuInitialize): 32-bit code "jmp far [Gate + 32]" with the far pointer
 * Gate + 16:0x33 there, then the 64-bit "mov r11, Entry; jmp r11" at Gate + 16 */
static BOOLEAN
PspWow64GateIs(ULONG64 Gate, ULONG64 Entry)
{
    UCHAR Code[38];
    ULONG Far;
    ULONG64 Target;

    if (Gate > MAXULONG - sizeof(Code)) return FALSE;
    ProbeForRead((PVOID)(ULONG_PTR)Gate, sizeof(Code), 1);
    RtlCopyMemory(Code, (PVOID)(ULONG_PTR)Gate, sizeof(Code));
    RtlCopyMemory(&Far, Code + 2, sizeof(Far));
    if (Code[0] != 0xff || Code[1] != 0x2d || Far != Gate + 32) return FALSE;
    RtlCopyMemory(&Far, Code + 32, sizeof(Far));
    if (Far != Gate + 16 || Code[36] != 0x33 || Code[37] != 0) return FALSE;
    RtlCopyMemory(&Target, Code + 18, sizeof(Target));
    return Code[16] == 0x49 && Code[17] == 0xbb && Target == Entry &&
           Code[26] == 0x41 && Code[27] == 0xff && Code[28] == 0xe3;
}

/* Which part, if any, of the published sequences the thread is in. The table is the process's data,
 * which its other threads can change at any time: until one table has checked out it is read once per
 * request into a copy on this kernel stack; the first table whose code all equals the kernel's copy is
 * copied into the process's WOW64_PROCESS (kernel memory) and used from then on, whatever the process
 * writes to its table later. A part counts only when the code at its addresses is the kernel's copy, at
 * each request (for the entry also a gate that jumps to it, which a write moves the thread back to).
 * Anything else is PSP_WOW64_ELSEWHERE, which keeps the STATUS_RETRY of before. The code is the
 * process's own and other threads can change it after the check: then the thread runs what they wrote,
 * as it would anyway; a request moves it only to an address checked here, a user address of its
 * process. */
static ULONG
PspWow64SequenceUnsafe(const WOW64_CPU_STATE *Cpu, PKTRAP_FRAME Trap, PSP_WOW64_PARTS *Parts)
{
    const WOW64_LAYER_CODE *Layer;
    WOW64_CPU_SEQUENCES Table;
    const ULONG64 Rip = Trap->Rip;
    const SIZE_T Entry = PspWow64SeqServiceResult - PspWow64SeqEntry;
    const SIZE_T Result = PspWow64SeqServiceCommit - PspWow64SeqServiceResult;
    const SIZE_T Commit = PspWow64SeqReturn - PspWow64SeqServiceCommit;
    const SIZE_T Return = PspWow64SeqSaveFp - PspWow64SeqReturn;
    const SIZE_T SaveFp = PspWow64SeqEnd - PspWow64SeqSaveFp; /* with its end and the RET */
    const SIZE_T SaveFpEnd = PspWow64SeqSaveFpEnd - PspWow64SeqSaveFp;

    PWOW64_PROCESS Wow64 = PsGetCurrentProcess()->Wow64Process;
    BOOLEAN Known = FALSE;

    C_ASSERT(sizeof(Table) == sizeof(Wow64->Sequences));
    /* Only an interrupt stops the thread between two of those instructions; an exception there
     * is being dispatched with the frame as it is (and a system call cannot come from there) */
    if (Trap->ExceptionActive != 0 || !Wow64) return PSP_WOW64_ELSEWHERE;
    if (InterlockedCompareExchange(&Wow64->SequencesState, 2, 2) == 2)
    {
        /* Taken from the process's table before, when all of it checked out */
        RtlCopyMemory(&Table, Wow64->Sequences, sizeof(Table));
        Known = TRUE;
    }
    else
    {
        Layer = *(const WOW64_LAYER_CODE * volatile *)&Cpu->LayerCode;
        if (!Layer) return PSP_WOW64_ELSEWHERE;
        ProbeForRead(Layer, sizeof(*Layer), sizeof(ULONG64));
        RtlCopyMemory(&Table, (const VOID *)&Layer->Sequences, sizeof(Table));
    }
    /* Sizes from the kernel's copy, each part a user range (no wrap) */
    if (Table.Entry > (ULONG_PTR)MmHighestUserAddress - Entry ||
        Table.ServiceReturn > (ULONG_PTR)MmHighestUserAddress - (Result + Commit) ||
        Table.Return > (ULONG_PTR)MmHighestUserAddress - Return ||
        Table.SaveFp > (ULONG_PTR)MmHighestUserAddress - SaveFp ||
        Table.Gate > MAXULONG - 64)
        return PSP_WOW64_ELSEWHERE;
    Parts->Gate = Table.Gate;
    Parts->Gate64 = Table.Gate + 16;
    Parts->Gate64End = Table.Gate + 29;
    Parts->Entry = Table.Entry;
    Parts->EntryCommit = Table.Entry + Entry;
    Parts->ServiceReturn = Table.ServiceReturn;
    Parts->ServiceCommit = Table.ServiceReturn + Result;
    Parts->ServiceReturnEnd = Parts->ServiceCommit + Commit;
    Parts->Return = Table.Return;
    Parts->ReturnEnd = Table.Return + Return;
    Parts->SaveFp = Table.SaveFp;
    Parts->SaveFpEnd = Table.SaveFp + SaveFpEnd;

    /* The first table whose code all checks out is the process's from then on */
    if (!Known &&
        PspWow64GateIs(Parts->Gate, Parts->Entry) &&
        PspWow64CodeIs(Parts->Entry, PspWow64SeqEntry, Entry) &&
        PspWow64CodeIs(Parts->ServiceReturn, PspWow64SeqServiceResult, Result + Commit) &&
        PspWow64CodeIs(Parts->Return, PspWow64SeqReturn, Return) &&
        PspWow64CodeIs(Parts->SaveFp, PspWow64SeqSaveFp, SaveFp) &&
        InterlockedCompareExchange(&Wow64->SequencesState, 1, 0) == 0)
    {
        RtlCopyMemory(Wow64->Sequences, &Table, sizeof(Table));
        InterlockedExchange(&Wow64->SequencesState, 2);
    }

    if ((Rip >= Parts->Gate64 && Rip < Parts->Gate64End) || (Rip >= Parts->Entry && Rip < Parts->EntryCommit))
    {
        if (PspWow64GateIs(Parts->Gate, Parts->Entry) && PspWow64CodeIs(Parts->Entry, PspWow64SeqEntry, Entry))
            return PSP_WOW64_ENTRY;
    }
    else if (Rip >= Parts->ServiceReturn && Rip < Parts->ServiceReturnEnd)
    {
        if (PspWow64CodeIs(Parts->ServiceReturn, PspWow64SeqServiceResult, Result + Commit))
            return (Rip < Parts->ServiceCommit) ? PSP_WOW64_SERVICE_RESULT : PSP_WOW64_SERVICE_RETURN;
    }
    else if (Rip >= Parts->Return && Rip < Parts->ReturnEnd)
    {
        if (PspWow64CodeIs(Parts->Return, PspWow64SeqReturn, Return)) return PSP_WOW64_RETURN;
    }
    else if (Rip >= Parts->SaveFp && Rip < Parts->SaveFp + SaveFp - 1)
    {
        /* Up to the RET: at the end the save is complete and InTransition is still set */
        if (PspWow64CodeIs(Parts->SaveFp, PspWow64SeqSaveFp, SaveFp)) return PSP_WOW64_SAVE_FP;
    }
    return PSP_WOW64_ELSEWHERE;
}

/* A table or code the kernel cannot read is no match either */
static ULONG
PspWow64Sequence(const WOW64_CPU_STATE *Cpu, PKTRAP_FRAME Trap, PSP_WOW64_PARTS *Parts)
{
    ULONG Part;

    _SEH2_TRY
    {
        Part = PspWow64SequenceUnsafe(Cpu, Trap, Parts);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Part = PSP_WOW64_ELSEWHERE;
    }
    _SEH2_END;
    return Part;
}

/* How far below the frame of an exception the native dispatcher and the layer's delivery of the exception use the
 * guest stack (WOW64_DISPATCH_RESERVE_XSTATE in dll/wow64/exception.c is under 16 KB) */
#define PSP_WOW64_EXCEPTION_DELIVERY_STACK  0x10000

/* Whether the current thread, inside a transition (Trap in 64-bit code), is delivering the exception of its 32-bit code
 * whose frame the kernel built (Wow64ExceptionFrame): then its 32-bit context is still the one of the exception, which
 * the frame holds (nothing of the guest has run since the exception; the layer only reads that context and writes the
 * guest's frame below the guest's ESP, then continues to the 32-bit dispatcher, which makes the thread 32-bit again).
 * The delivery runs on the guest stack below the frame; other 64-bit code of the layer runs on the native stack. All
 * of it is the thread's own memory: the context is probed and copied once, and a frame that does not hold a 32-bit
 * context is no match. A process that changes the frame or the TEB changes only what is read of its own thread. */
static BOOLEAN
PspWow64ExceptionContext(PKTRAP_FRAME Trap, PTEB Teb, WOW64_CONTEXT *Out)
{
    ULONG_PTR Frame = ((PETHREAD)KeGetCurrentThread())->Wow64ExceptionFrame;
    const TEB32 *Teb32;
    ULONG StackBase, Deallocation;
    CONTEXT Native;

    if (!Frame || Trap->Rsp > Frame || Frame - Trap->Rsp > PSP_WOW64_EXCEPTION_DELIVERY_STACK) return FALSE;
    /* Inside the guest stack (the native stack is not) */
    Teb32 = WOW64_TEB32(Teb);
    ProbeForRead(Teb32, sizeof(*Teb32), sizeof(ULONG));
    StackBase = *(volatile ULONG *)&Teb32->NtTib.StackBase;
    Deallocation = *(volatile ULONG *)&Teb32->DeallocationStack;
    if (Trap->Rsp < Deallocation || Frame + sizeof(KUSER_EXCEPTION_STACK) > StackBase) return FALSE;
    ProbeForRead((PVOID)Frame, sizeof(KUSER_EXCEPTION_STACK), 16);
    RtlCopyMemory(&Native, &((PKUSER_EXCEPTION_STACK)Frame)->Context, sizeof(Native));
    if (Native.SegCs != (KGDT64_R3_CMCODE | RPL_MASK)) return FALSE;
    Native.ContextFlags = CONTEXT_ALL;
    Wow64NativeToContext(Out, &Native);
    /* As the kernel built it; the frame is the process's memory */
    Out->EFlags = (Out->EFlags & WOW64_EFLAGS_USER_SANITIZE) | 0x202;
    return TRUE;
}

/*
 * NtContinue of a thread of a WoW64 process, its new context loaded: the layer kept the thread's CPU area marked as
 * holding the guest's context (WOW64_TRANSITION_SAVED) up to the system call (Wow64Continue); from here on it does not,
 * the thread is in a transition again (1) until its next system call entry. The area is the thread's own memory, found
 * through its TEB: a pointer the process may have changed, so only probed user memory is touched, under SEH, and only
 * a SAVED mark is changed.
 */
VOID
NTAPI
PspWow64ContinueEndsSaved(VOID)
{
    PTEB Teb = KeGetCurrentThread()->Teb;
    WOW64_CPU_STATE *Cpu;

    if (!PsGetCurrentProcess()->Wow64Process || !Teb || PsGetCurrentThread()->SystemThread)
        return;
    _SEH2_TRY
    {
        ProbeForRead(Teb, sizeof(*Teb), sizeof(PVOID));
        Cpu = *(WOW64_CPU_STATE * volatile *)&Teb->TlsSlots[WOW64_TLS_CPU];
        if (Cpu)
        {
            ProbeForWrite((PVOID)&Cpu->InTransition, sizeof(LONG), sizeof(LONG));
            InterlockedCompareExchange((PLONG)&Cpu->InTransition, 1, WOW64_TRANSITION_SAVED);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Nothing to change */
    }
    _SEH2_END;
}

/*
 * A write of the 32-bit context of the current thread, stopped where the kernel has just sent the exception of its
 * 32-bit code to the native dispatcher (Rip at its first instruction: nothing of the layer has run yet). The layer
 * takes the 32-bit context from the frame the kernel built (Wow64ExceptionFrame), so the write goes there, as if the
 * thread had had those registers when the exception was raised; the delivery then gives them to the 32-bit handlers.
 * The frame is checked as for a read (PspWow64ExceptionContext) and is the thread's own memory. FALSE if the thread is
 * not there or the frame is not the one of such an exception.
 */
static BOOLEAN
PspWow64WriteExceptionFrame(PKTRAP_FRAME Trap, PTEB Teb, const WOW64_CONTEXT *Context)
{
    ULONG_PTR Frame = ((PETHREAD)KeGetCurrentThread())->Wow64ExceptionFrame;
    PCONTEXT Target;
    CONTEXT Native;
    WOW64_CONTEXT Check;
    ULONG Flags;

    if (Trap->Rip != (ULONG64)(ULONG_PTR)KeUserExceptionDispatcher || Trap->Rsp != Frame ||
        !PspWow64ExceptionContext(Trap, Teb, &Check))
        return FALSE;
    Target = &((PKUSER_EXCEPTION_STACK)Frame)->Context;
    ProbeForWrite(Target, sizeof(*Target), 16);
    RtlCopyMemory(&Native, Target, sizeof(Native));
    Flags = Native.ContextFlags;
    Wow64ContextToNative(&Native, Context);
    /* Still the 32-bit code's frame as the kernel built it (its flags say what follows it), with the flags a thread may
     * have (NtContinue checks them again) */
    Native.ContextFlags = Flags;
    Native.SegCs = KGDT64_R3_CMCODE | RPL_MASK;
    Native.EFlags = (Native.EFlags & WOW64_EFLAGS_USER_SANITIZE) | 0x202;
    RtlCopyMemory(Target, &Native, FIELD_OFFSET(CONTEXT, VectorRegister));
    return TRUE;
}

static VOID NTAPI
PspWow64ContextApc(PKAPC Apc, PKNORMAL_ROUTINE *Routine, PVOID *NormalContext,
                   PVOID *Argument1, PVOID *Argument2)
{
    WOW64_CONTEXT_REQUEST *Request = CONTAINING_RECORD(Apc, WOW64_CONTEXT_REQUEST, Apc);
    PKTRAP_FRAME Trap = KeGetTrapFrame(KeGetCurrentThread());
    PCONTEXT Native = &Request->Native;
    WOW64_CONTEXT *Original = &Request->Original;
    WOW64_CPU_STATE *Cpu;
    PSP_WOW64_PARTS Sequences;
    PTEB Teb = PsGetCurrentThread()->Tcb.Teb;
    ULONG Flags = Request->Context.ContextFlags, Active = 0, Part = PSP_WOW64_ELSEWHERE;

    *Original = Request->Context;
    RtlZeroMemory(&Sequences, sizeof(Sequences));
    UNREFERENCED_PARAMETER(Routine);
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    /* An exiting thread frees its stacks, where its CPU area is, and its TEB (PspExitThread)
     * before it stops taking APCs: once it is terminating, it has no 32-bit context to give */
    if (PsGetCurrentThread()->Terminated)
    {
        Request->Status = STATUS_THREAD_IS_TERMINATING;
        KeSetEvent(&Request->Event, IO_NO_INCREMENT, FALSE);
        return;
    }
    Request->Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        ProbeForRead(Teb, sizeof(*Teb), sizeof(PVOID));
        Cpu = Teb->TlsSlots[WOW64_TLS_CPU];
        RtlZeroMemory(Native, sizeof(*Native));
        Native->ContextFlags = CONTEXT_ALL;
        KiGetTrapContext(Trap, Native);
        /* The state of the entry decides. Only the thread's 32-bit code, interrupted, is "no kernel entry":
         * the service thunk, the 64-bit code of the process and a thread that has not run yet are not. */
        if (Trap->ExceptionActive == 1)
            Active = PS_CONTEXT_SERVICE_ACTIVE;
        else if (Trap->ExceptionActive == 2 || Trap->SegCs != (KGDT64_R3_CMCODE | RPL_MASK))
            Active = PS_CONTEXT_EXCEPTION_ACTIVE;
        if (Trap->SegCs != (KGDT64_R3_CMCODE | RPL_MASK) && Cpu)
        {
            ProbeForRead(Cpu, sizeof(*Cpu), 16);
            Part = PspWow64Sequence(Cpu, Trap, &Sequences);
        }
        if (Trap->SegCs == (KGDT64_R3_CMCODE | RPL_MASK))
        {
            if (Request->Set)
            {
                Wow64ContextToNative(Native, &Request->Context);
                KiSetTrapContext(Trap, Native, UserMode);
            }
            else Wow64NativeToContext(&Request->Context, Native);
        }
        else if (Cpu && Part == PSP_WOW64_ENTRY)
        {
            /* In the gate or the entry nothing the guest can see has changed: the thread is about to run
             * the gate, in 32-bit code, with its live registers and its ESP (in R10 after the entry's first
             * instruction). A write moves it back there, so it runs the system call with what was set. */
            if (Trap->Rip != Sequences.Entry &&
                !(Trap->Rip >= Sequences.Gate64 && Trap->Rip < Sequences.Gate64End))
                Native->Rsp = Native->R10;
            Native->Rsp &= MAXULONG;
            Native->Rip = Sequences.Gate;
            Native->SegCs = KGDT64_R3_CMCODE | RPL_MASK;
            Native->SegSs = KGDT64_R3_DATA | RPL_MASK;
            /* The data selectors the guest runs with (Wow64CpuToContext) */
            Native->SegDs = Native->SegEs = Native->SegGs = KGDT64_R3_DATA | RPL_MASK;
            Native->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
            /* (Only an interrupt stops it there: no kernel entry to report) */
            Active = 0;
            if (Request->Set)
            {
                Wow64ContextToNative(Native, &Request->Context);
                Native->ContextFlags |= CONTEXT_CONTROL;
                KiSetTrapContext(Trap, Native, UserMode);
            }
            else Wow64NativeToContext(&Request->Context, Native);
        }
        else if (Cpu)
        {
            BOOLEAN FpSaved, EaxChanged, KeepResult = FALSE, FromException = FALSE;
            ULONG OldEax = 0, Result = 0;
            /* Read once: the area is the process's memory */
            LONG Transition = *(volatile LONG *)&Cpu->InTransition;
            /* Read once: the general return loads the whole area, whatever FpSaved says */
            FpSaved = *(volatile BOOLEAN *)&Cpu->FpSaved || Part == PSP_WOW64_RETURN;
            EaxChanged = *(volatile BOOLEAN *)&Cpu->ContextEaxChanged;
            /* The target cannot progress while its special APC runs. A
             * suspended caller must resume and retry to leave the gate. A read while
             * it delivers the exception of its 32-bit code gives the context of the
             * exception, which nothing has changed yet; a write goes into the frame of
             * the exception while the thread has not left the native dispatcher's first
             * instruction (nothing has read the frame yet) and is refused after that.
             * Where the layer marked the area as holding the guest's whole context
             * (WOW64_TRANSITION_SAVED, with the x87/SSE registers in it), a read takes
             * it as in a service; a write is refused (the layer is replacing it). */
            if (Part == PSP_WOW64_ELSEWHERE && Transition && PspWow64InLayerCode(Cpu, Trap->Rip))
            {
                if (!Request->Set && PspWow64ExceptionContext(Trap, Teb, &Request->Context))
                {
                    FromException = TRUE;
                    Active = PS_CONTEXT_EXCEPTION_ACTIVE;
                }
                else if (Request->Set && PspWow64WriteExceptionFrame(Trap, Teb, &Request->Context))
                {
                    FromException = TRUE;
                    /* Hardware debug state also governs the delivery and what follows it */
                    if (Flags & (WOW64_CONTEXT_DEBUG_REGISTERS & ~WOW64_CONTEXT_i386))
                    {
                        Original->ContextFlags = WOW64_CONTEXT_DEBUG_REGISTERS;
                        Wow64ContextToNative(Native, Original);
                        KiSetTrapContext(Trap, Native, UserMode);
                    }
                }
                else if (Request->Set || Transition != WOW64_TRANSITION_SAVED || !FpSaved)
                {
                    PKTHREAD Thread = KeGetCurrentThread();
                    Request->Stopped = (Thread->SuspendCount != 0) || (Thread->FreezeCount != 0);
                    ExRaiseStatus(STATUS_RETRY);
                }
            }
            if (FromException)
            {
                /* (read, or written to the exception's frame, above) */
            }
            else if (Request->Set)
            {
                ProbeForWrite(Cpu, sizeof(*Cpu), 16);
                /* What the thread would have done before this point of its sequence: store the
                 * service's result, or save the x87/SSE registers */
                OldEax = Cpu->Eax;
                if (Part == PSP_WOW64_SERVICE_RESULT && !EaxChanged) Cpu->Eax = (ULONG)Native->Rax;
                if (Part == PSP_WOW64_SAVE_FP && !FpSaved)
                {
                    RtlCopyMemory(Cpu->ExtendedRegisters, &Native->FltSave, 512);
                    Cpu->FpSaved = FpSaved = TRUE;
                }
                /* A get/set round trip must not replace the eventual service
                 * result with its entry service number. Keep explicit edits
                 * sticky across later round trips in this same service. Before the
                 * result is stored, a read could also have shown the entry's Eax:
                 * written back, it keeps the result stored above. */
                KeepResult = (Part == PSP_WOW64_SERVICE_RESULT && !EaxChanged && Request->Context.Eax == OldEax);
                Result = Cpu->Eax;
                if ((Flags & (WOW64_CONTEXT_INTEGER & ~WOW64_CONTEXT_i386)) &&
                    Request->Context.Eax != Cpu->Eax && !KeepResult)
                    Cpu->ContextEaxChanged = TRUE;
                /* A write of the x87/SSE registers lands in the area, which the return then loads whole. In a
                 * plain service the area holds only XMM0-XMM5: bring the rest of it to the thread's current state
                 * first, or a write of the x87 registers alone would load stale XMM6-XMM15. */
                if (!FpSaved && (Flags & ((WOW64_CONTEXT_FLOATING_POINT | WOW64_CONTEXT_EXTENDED_REGISTERS) &
                                          ~WOW64_CONTEXT_i386)))
                {
                    UCHAR Xmm[6 * 16];
                    RtlCopyMemory(Xmm, Cpu->ExtendedRegisters + 160, sizeof(Xmm));
                    RtlCopyMemory(Cpu->ExtendedRegisters, &Native->FltSave, 512);
                    RtlCopyMemory(Cpu->ExtendedRegisters + 160, Xmm, sizeof(Xmm));
                }
                Wow64ContextToCpu(Cpu, &Request->Context);
                if (KeepResult) Cpu->Eax = Result;
                /* Hardware debug state also governs the next guest return. */
                if (Flags & (WOW64_CONTEXT_DEBUG_REGISTERS & ~WOW64_CONTEXT_i386))
                {
                    Original->ContextFlags = WOW64_CONTEXT_DEBUG_REGISTERS;
                    Wow64ContextToNative(Native, Original);
                    KiSetTrapContext(Trap, Native, UserMode);
                }
                /* A return has loaded part of the area already: it starts again with R11 the area (and
                 * InTransition set, which the part skipped may not have done yet). The save is complete:
                 * the thread goes on at its end, with RCX the area. */
                if (Part == PSP_WOW64_SERVICE_RESULT || Part == PSP_WOW64_SERVICE_RETURN)
                {
                    Cpu->InTransition = 1;
                    Trap->Rip = Sequences.ServiceCommit;
                    Trap->R11 = (ULONG_PTR)Cpu;
                }
                else if (Part == PSP_WOW64_RETURN)
                {
                    Trap->Rip = Sequences.Return;
                    Trap->R11 = (ULONG_PTR)Cpu;
                }
                else if (Part == PSP_WOW64_SAVE_FP)
                {
                    Trap->Rip = Sequences.SaveFpEnd;
                    Trap->Rcx = (ULONG_PTR)Cpu;
                }
            }
            else
            {
                Wow64CpuToContext(&Request->Context, Cpu);
                /* The result the return is about to store */
                if (Part == PSP_WOW64_SERVICE_RESULT && !EaxChanged) Request->Context.Eax = (ULONG)Native->Rax;
                /* A plain service keeps the guest's x87/SSE registers where they are: the thread's
                 * current state, captured above, is the guest's */
                if (!FpSaved)
                {
                    /* (XMM0-XMM5 the service entry saved: the native code may have used them since) */
                    RtlCopyMemory(Request->Context.ExtendedRegisters, &Native->FltSave, 512);
                    RtlCopyMemory(Request->Context.ExtendedRegisters + 160, Cpu->ExtendedRegisters + 160, 6 * 16);
                    Wow64FloatToLegacy(&Request->Context);
                }
                Request->Context.Dr0 = Native->Dr0; Request->Context.Dr1 = Native->Dr1;
                Request->Context.Dr2 = Native->Dr2; Request->Context.Dr3 = Native->Dr3;
                Request->Context.Dr6 = Native->Dr6; Request->Context.Dr7 = Native->Dr7;
            }
        }
        else
        {
            /* Before first resume the native startup argument points to the
             * context captured by the creator in the new native stack. */
            WOW64_CONTEXT *Initial = (PVOID)(ULONG_PTR)Native->Rcx;
            if (Native->Rdx != WOW64_THREAD_START_MARKER) ExRaiseStatus(STATUS_INVALID_PARAMETER);
            ProbeForRead(Initial, sizeof(*Initial), sizeof(ULONG));
            if (Request->Set)
            {
                ProbeForWrite(Initial, sizeof(*Initial), sizeof(ULONG));
                Wow64CopyContext(Initial, &Request->Context, Flags);
                /* The start context is loaded by the thread's first NtContinue, which takes only the groups
                 * its flags name: the creator's flags do not name the debug registers, so name them here
                 * or the registers set before the thread starts never reach the hardware */
                if (Flags & (WOW64_CONTEXT_DEBUG_REGISTERS & ~WOW64_CONTEXT_i386))
                    Initial->ContextFlags |= WOW64_CONTEXT_DEBUG_REGISTERS;
                /* Windows reads the sanitized flags back: no NT, no IOPL */
                if (Flags & (WOW64_CONTEXT_CONTROL & ~WOW64_CONTEXT_i386))
                    Initial->EFlags = (Initial->EFlags & WOW64_EFLAGS_USER_SANITIZE) | 0x202;
            }
            else Request->Context = *Initial;
        }
        if (!Request->Set)
        {
            Wow64CopyContext(Original, &Request->Context, Flags);
            Request->Context = *Original;
        }
        Request->Context.ContextFlags = Flags;
        if (!Request->Set && Request->Report)
            Request->Context.ContextFlags |= PS_CONTEXT_EXCEPTION_REQUEST | PS_CONTEXT_EXCEPTION_REPORTING | Active;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Request->Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    KeSetEvent(&Request->Event, IO_NO_INCREMENT, FALSE);
}

NTSTATUS
NTAPI
PspWow64ContextThread(HANDLE Handle, PVOID Buffer, ULONG Length, BOOLEAN Set,
                      KPROCESSOR_MODE Mode)
{
    WOW64_CONTEXT_REQUEST Request;
    PETHREAD Thread;
    NTSTATUS Status;
    ULONG Flags;
    if (Length != sizeof(Request.Context)) return STATUS_INFO_LENGTH_MISMATCH;
    _SEH2_TRY
    {
        if (Mode != KernelMode)
        {
            ProbeForRead(Buffer, Length, sizeof(ULONG));
            if (!Set) ProbeForWrite(Buffer, Length, sizeof(ULONG));
        }
        Request.Context = *(WOW64_CONTEXT *)Buffer;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    /* CONTEXT_EXCEPTION_REQUEST and friends are reporting bits, not register groups */
    Request.Report = (Request.Context.ContextFlags & PS_CONTEXT_EXCEPTION_REQUEST) != 0;
    Flags = Request.Context.ContextFlags & ~PS_CONTEXT_EXCEPTION_FLAGS;
    Request.Context.ContextFlags = Flags;
    if (!(Flags & WOW64_CONTEXT_i386) || (Flags & ~WOW64_CONTEXT_ALL))
        return STATUS_INVALID_PARAMETER;
    Status = ObReferenceObjectByHandle(Handle, Set ? THREAD_SET_CONTEXT : THREAD_GET_CONTEXT,
                                       PsThreadType, Mode, (PVOID *)&Thread, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Thread->ThreadsProcess->Wow64Process || Thread->SystemThread)
    {
        ObDereferenceObject(Thread);
        return STATUS_INVALID_PARAMETER;
    }
    Request.Set = Set;
    if (Thread == PsGetCurrentThread())
    {
        Request.Stopped = FALSE;
        KeInitializeEvent(&Request.Event, NotificationEvent, FALSE);
        KeInitializeApc(&Request.Apc, &Thread->Tcb, OriginalApcEnvironment,
                        PspWow64ContextApc, PspWow64ContextRundown, NULL, KernelMode, NULL);
        KeEnterGuardedRegion();
        PspWow64ContextApc(&Request.Apc, NULL, NULL, NULL, NULL);
        KeLeaveGuardedRegion();
        Status = Request.Status;
    }
    else
    {
        /*
         * A thread that runs is refused only while it is inside a transition of the layer, which it leaves within
         * microseconds: ask again (yielding, then in steps of a millisecond) for a bounded time, instead of handing
         * the refusal to a caller that does not expect it (Windows does not refuse). The thread is never made to run
         * for this: one that was suspended or frozen when it was refused is refused at once, as before.
         */
        WOW64_CONTEXT Asked = Request.Context;
        ULONGLONG Start = KeQueryInterruptTime();
        ULONG Attempt;

        for (Attempt = 0; ; ++Attempt)
        {
            LARGE_INTEGER Delay;

            Request.Context = Asked;
            Request.Stopped = FALSE;
            KeInitializeEvent(&Request.Event, NotificationEvent, FALSE);
            KeInitializeApc(&Request.Apc, &Thread->Tcb, OriginalApcEnvironment,
                            PspWow64ContextApc, PspWow64ContextRundown, NULL, KernelMode, NULL);
            if (!KeInsertQueueApc(&Request.Apc, NULL, NULL, 2))
            {
                Status = STATUS_THREAD_IS_TERMINATING;
                break;
            }
            KeWaitForSingleObject(&Request.Event, Executive, KernelMode, FALSE, NULL);
            Status = Request.Status;
            if (Status != STATUS_RETRY || Request.Stopped ||
                KeQueryInterruptTime() - Start >= PSP_WOW64_RETRY_LIMIT_MS * 10000ULL)
                break;
            if (Attempt < PSP_WOW64_RETRY_YIELDS)
            {
                NtYieldExecution();
            }
            else
            {
                Delay.QuadPart = -10000LL;
                KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            }
        }
    }
    ObDereferenceObject(Thread);
    if (NT_SUCCESS(Status) && !Set)
    {
        _SEH2_TRY { *(WOW64_CONTEXT *)Buffer = Request.Context; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
    }
    return Status;
}

/*
 * A WoW64 process's main thread has its 32-bit state from creation, as on Windows: the guest
 * stack in TEB32 and, in the CPU area at the top of the native stack (TlsSlots[WOW64_TLS_CPU],
 * the new native stack base), the start context. That context enters ntdll32!RtlUserThreadStart
 * once the guest loader has run, with the image's entry in EAX and the PEB32 in EBX, the values
 * Windows 10 reports (oracle probe); Get/SetThreadContext read and change it until wow64.dll takes it over
 * (init.c, Wow64LdrpInitialize). The thread stages it itself, in PspUserThreadStartup before
 * any APC reaches it, so a context request or a suspension never sees it half done. Nothing
 * is staged when the process has no i386 ntdll view: wow64.dll then builds the state itself.
 */
/*
 * The image's entry in the process's own view, as on Windows (also when the view was placed
 * away from the preferred base, where the loader relocates the image later): the entry the
 * section records at its preferred base (TransferAddress) moved by where the view was mapped
 * (SectionBaseAddress). Both and the preferred base (the section's BasedAddress) are kernel-owned:
 * no user memory is read, so neither the PEB (its creator can write it before the thread runs)
 * nor the view's headers (copy-on-write, user-writable) change the result, which is a 32-bit
 * user address inside the view or 0 and is never dereferenced here.
 */
static ULONG_PTR
PspWow64ImageEntry(PEPROCESS Process, const SECTION_IMAGE_INFORMATION *Image)
{
    PSECTION Section = Process->SectionObject;
    PMM_IMAGE_SECTION_OBJECT ImageSection;
    ULONG_PTR Base = (ULONG_PTR)Process->SectionBaseAddress;
    ULONG_PTR Preferred, Transfer = (ULONG_PTR)Image->TransferAddress, Entry;

    if (!Section || !Section->u.Flags.Image || !Base || !Transfer) return 0;
    ImageSection = (PMM_IMAGE_SECTION_OBJECT)Section->Segment;
    Preferred = (ULONG_PTR)ImageSection->BasedAddress;
    /* An entry RVA of 0 (or an entry outside the image) is no entry */
    if (Transfer <= Preferred || Transfer - Preferred >= ImageSection->SizeOfImage) return 0;
    Entry = Base + (Transfer - Preferred);
    if (Entry > MAXULONG || Entry > (ULONG_PTR)MmHighestUserAddress) return 0;
    return Entry;
}

VOID
NTAPI
PspWow64StageMainThread(VOID)
{
    PETHREAD Thread = PsGetCurrentThread();
    PEPROCESS Process = PsGetCurrentProcess();
    PKTRAP_FRAME Trap = KeGetTrapFrame(&Thread->Tcb);
    PTEB Teb = Thread->Tcb.Teb;
    TEB32 *Teb32;
    SECTION_IMAGE_INFORMATION Image;
    SIZE_T Reserve, Commit, MinimumCommit, Size = 0;
    PVOID Base = NULL, Limit, Page, Start;
    ULONG_PTR ZeroBits, Entry = 0, StackBase;
    ULONG OldProtect;
    WOW64_CPU_STATE *Cpu;
    BOOLEAN First, Guard = FALSE;
    NTSTATUS Status;

    PAGED_CODE();
    if (!Process->Wow64Process || !Teb) return;
    /* The first thread only; wow64.dll gives the guest threads it creates their own state */
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&Process->ProcessLock);
    First = (Process->ThreadListHead.Flink == &Thread->ThreadListEntry);
    ExReleasePushLockShared(&Process->ProcessLock);
    KeLeaveCriticalRegion();
    if (!First || Trap->Rdx == WOW64_THREAD_START_MARKER) return;
    Start = PspGetWow64ProcessStart(Process);
    if (!Start) return;

    /* The stack a native i386 process gets for its first thread, as wow64.dll's CreateGuestStack */
    Status = ZwQueryInformationProcess(NtCurrentProcess(), ProcessImageInformation,
                                       &Image, sizeof(Image), NULL);
    if (!NT_SUCCESS(Status)) return;
    ZeroBits = (Image.ImageCharacteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) ? 0xfffeffff : 0x7ffeffff;
    Reserve = max(256 * 1024, (ULONG)Image.MaximumStackSize);
    Commit = ROUND_TO_PAGES((ULONG)Image.CommittedStackSize);
    /* MinimumStackCommit is in the PEB, which the process (or its parent) can write: read it once
     * and let it raise the commit only up to the reserve the image asks for */
    _SEH2_TRY
    {
        ProbeForRead(Process->Peb, sizeof(PEB), sizeof(ULONG_PTR));
        MinimumCommit = *(volatile SIZE_T *)&Process->Peb->MinimumStackCommit;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return);
    }
    _SEH2_END;
    if (MinimumCommit > Reserve) MinimumCommit = Reserve;
    if (Commit < MinimumCommit) Commit = ROUND_TO_PAGES(MinimumCommit);
    /* The entry, which the guest loader replaces for an IL-only .NET image */
    Entry = PspWow64ImageEntry(Process, &Image);
    Reserve = ALIGN_UP_BY(Reserve, 64 * 1024);
    if (Commit >= Reserve) Reserve = ALIGN_UP_BY(Commit, 1024 * 1024);
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(), &Base, ZeroBits, &Reserve,
                                     MEM_RESERVE, PAGE_READWRITE);
    if (!NT_SUCCESS(Status)) return;
    Limit = (PUCHAR)Base + Reserve - Commit;
    if (Reserve >= Commit + PAGE_SIZE)
    {
        Limit = (PUCHAR)Limit - PAGE_SIZE;
        Commit += PAGE_SIZE;
        Guard = TRUE;
    }
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(), &Limit, 0, &Commit,
                                     MEM_COMMIT, PAGE_READWRITE);
    if (NT_SUCCESS(Status) && Guard)
    {
        SIZE_T PageSize = PAGE_SIZE;
        Page = Limit;
        Status = ZwProtectVirtualMemory(NtCurrentProcess(), &Page, &PageSize,
                                        PAGE_READWRITE | PAGE_GUARD, &OldProtect);
        Limit = (PUCHAR)Limit + PAGE_SIZE;
    }
    if (!NT_SUCCESS(Status)) goto Fail;
    StackBase = (ULONG_PTR)Base + Reserve;

    _SEH2_TRY
    {
        Teb32 = WOW64_TEB32(Teb);
        Teb32->NtTib.StackBase = (ULONG)StackBase;
        Teb32->NtTib.StackLimit = PtrToUlong(Limit);
        Teb32->DeallocationStack = PtrToUlong(Base);

        /* The CPU area tops the native stack, which the thread's native code runs below */
        Cpu = (WOW64_CPU_STATE *)(((ULONG_PTR)Teb->NtTib.StackBase - sizeof(*Cpu)) & ~(ULONG_PTR)63);
        ProbeForWrite(Cpu, sizeof(*Cpu), 16);
        RtlZeroMemory(Cpu, sizeof(*Cpu));
        Cpu->Eip = PtrToUlong(Start);
        Cpu->Eax = (ULONG)Entry;
        Cpu->Ebx = PtrToUlong(Process->Wow64Process->Peb);
        /* Windows 10 starts it 0x2c4 below the guest stack base (oracle probe); code that runs
         * the stack down to its guard page (StackOverflow apitest) depends on the depth */
        Cpu->Esp = (ULONG)StackBase - 0x2c4;
        Cpu->EFlags = 0x202;
        *(USHORT *)Cpu->ExtendedRegisters = 0x27f;
        *(ULONG *)(Cpu->ExtendedRegisters + 24) = 0x1f80;
        /* The registers of a thread that has not run are the area's, which the first return loads */
        Cpu->FpSaved = TRUE;
        Teb->NtTib.StackBase = Cpu;
        if (Trap->Rsp > ((ULONG_PTR)Cpu & ~(ULONG_PTR)15) - 0x28)
            Trap->Rsp = ((ULONG_PTR)Cpu & ~(ULONG_PTR)15) - 0x28;
        /* Published last: a request that finds it finds it complete */
        Teb->TlsSlots[WOW64_TLS_CPU] = Cpu;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (NT_SUCCESS(Status)) return;

Fail:
    DPRINT1("WoW64: main thread state not staged: %08lx\n", Status);
    _SEH2_TRY
    {
        Teb32 = WOW64_TEB32(Teb);
        Teb32->NtTib.StackBase = Teb32->NtTib.StackLimit = Teb32->DeallocationStack = 0;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;
    ZwFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
}
#endif
