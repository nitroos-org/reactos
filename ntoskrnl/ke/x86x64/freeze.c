/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Processor freeze support for x86 and x64
 * COPYRIGHT:   Copyright 2023-2024 Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/*

 IpiFrozen state graph (based on Windows behavior):

    +-----------------+     Freeze request      +-----------------+
    | RUNNING         |------------------------>| TARGET_FREEZE   |
    +-----------------+<---------               +-----------------+
            |^                  | Resume                |
     Freeze || Thaw        +-----------+ Thaw request   | Freeze IPI
            v|             | THAW      |<-----------\   v
    +-----------------+    +-----------+        +-----------------+
    | OWNER + ACTIVE  |         ^               | FROZEN          |
    +-----------------+         |               +-----------------+
            ^                   |                       ^
            | Kd proc switch    |                       | Kd proc switch
            v                   |                       v
    +-----------------+         |               +-----------------+
    | OWNER           |---------+               | FROZEN + ACTIVE |
    +-----------------+ Thaw request            +-----------------+

 */


PKPRCB KiFreezeOwner;
static KAFFINITY KiFreezeTargetSet;

/* Number of nested freezes by the owner, which has frozen the others once */
static ULONG KiFreezeDepth;

/* The frames of a processor that reports an unclaimed NMI, which runs the
   debugger from inside its NMI handler: no freeze NMI can interrupt it there.
   The HAL's NMI handler does not return (it halts the system after the report,
   "Hardware Malfunction", and the debugger session it opens ends in the halt
   too), so in practice the frames stay registered until the system stops: the
   processor keeps serving freeze requests from the spin loops. */
static struct
{
    PKTRAP_FRAME TrapFrame;
    PKEXCEPTION_FRAME ExceptionFrame;
} volatile KiNmiReport[MAXIMUM_PROCESSORS];

/*
 * An NMI that arrives while a processor is frozen is held until the processor
 * returns from its NMI handler, and is taken right after that, when the freeze
 * is over. It belongs to the freeze. A processor that leaves its freeze notes
 * the time up to which the NMI that follows is still dropped. The window is
 * about a millisecond of TSC ticks, from the processor's frequency.
 *
 * It is longer when an NMI is known to be on its way (see KiNmiOwed): a virtual
 * processor can lose the host for a while before it takes the NMI, and the
 * system would halt on it. The window ends there, too: an NMI that never comes
 * must not cost another one much later.
 */
#define KI_NMI_GRACE_US         1000ULL
#define KI_NMI_OWED_GRACE_US    100000ULL
#define KI_NMI_GRACE_FALLBACK_MHZ 1000ULL
static volatile ULONG64 KiNmiGraceEnd[MAXIMUM_PROCESSORS];

/* The window waits for an NMI that is known to be on its way */
static volatile BOOLEAN KiNmiGraceOwed[MAXIMUM_PROCESSORS];

/* Number of NMIs dropped after the freeze they belong to: reported separately,
   at the next thaw, which is the next place that can print */
static volatile LONG KiNmiGraceDropped;

/* Number of NMIs dropped because a freeze was in progress */
static volatile LONG KiNmiDropped;

/* The processor runs its NMI handler: the next NMI is held until it returns */
static volatile BOOLEAN KiNmiActive[MAXIMUM_PROCESSORS];

/* A processor that serves a freeze request without the NMI of that request, by
   polling, still gets that NMI: at once if it can take it, or else when its NMI
   handler has returned. However many requests it has served, one NMI is held.
   KiLeaveNmi turns the mark into a grace window. */
static volatile BOOLEAN KiNmiOwed[MAXIMUM_PROCESSORS];

/* FUNCTIONS *****************************************************************/

/* Tells whether the hardware reports a reason (parity error, IOCHK) for an NMI */
static
BOOLEAN
KiIsNmiReasonSet(
    VOID)
{
#if !defined(SARCH_PC98) && !defined(SARCH_XBOX)
    return (READ_PORT_UCHAR((PUCHAR)0x61) & 0xC0) != 0;
#else
    return FALSE;
#endif
}

/* The NMI that comes within the window is taken for one of a freeze */
static
VOID
KiOpenNmiGrace(
    _In_ PKPRCB Prcb,
    _In_ BOOLEAN Owed)
{
    ULONG64 Microseconds = Owed ? KI_NMI_OWED_GRACE_US : KI_NMI_GRACE_US;

#ifdef _M_IX86
    if (!(KeFeatureBits & KF_RDTSC))
        return;
#endif
    KiNmiGraceEnd[Prcb->Number] = __rdtsc() +
        Microseconds * (Prcb->MHz ? Prcb->MHz : KI_NMI_GRACE_FALLBACK_MHZ);
    KiNmiGraceOwed[Prcb->Number] = Owed;
}

/* Tells whether the window is open */
static
BOOLEAN
KiIsNmiGraceOpen(
    _In_ PKPRCB Prcb)
{
    ULONG64 End = KiNmiGraceEnd[Prcb->Number];

    return (End != 0) && (__rdtsc() < End);
}

/* Called first in the NMI handler; KiLeaveNmi gets the result */
BOOLEAN
KiEnterNmi(
    VOID)
{
    ULONG Number = KeGetCurrentPrcb()->Number;
    BOOLEAN Nested = KiNmiActive[Number];

    KiNmiActive[Number] = TRUE;
    return Nested;
}

/* Called last in the NMI handler: a held NMI comes right after the return */
VOID
KiLeaveNmi(
    _In_ BOOLEAN Nested)
{
    PKPRCB Prcb = KeGetCurrentPrcb();

    if (Nested)
        return;

    if (KiNmiOwed[Prcb->Number])
    {
        KiOpenNmiGrace(Prcb, TRUE);
        KiNmiOwed[Prcb->Number] = FALSE;
    }
    KiNmiActive[Prcb->Number] = FALSE;
}

/*
 * Takes and serves a freeze request. Without a trap frame, the processor freezes
 * itself in a call: the state of the caller is saved, and the call returns to it
 * after the thaw. A debugger that switches to such a processor sees the loop that
 * waits, and changes that it makes to the registers are not carried back.
 */
static
BOOLEAN
KiServeFreezeRequest(
    _In_opt_ PKTRAP_FRAME TrapFrame,
    _In_opt_ PKEXCEPTION_FRAME ExceptionFrame)
{
    PKPRCB CurrentPrcb = KeGetCurrentPrcb();

    /* Make sure this is a freeze request, and take it: we are frozen then. An
       NMI can interrupt a processor that freezes itself right here, and serve
       the request first */
    if (InterlockedCompareExchange((PLONG)&CurrentPrcb->IpiFrozen,
                                   IPI_FROZEN_STATE_FROZEN,
                                   IPI_FROZEN_STATE_TARGET_FREEZE) != IPI_FROZEN_STATE_TARGET_FREEZE)
    {
        /* Not a freeze request, return FALSE to signal it is unhandled */
        return FALSE;
    }

    /* Save the processor state */
    if (TrapFrame != NULL)
    {
        KiSaveProcessorState(TrapFrame, ExceptionFrame);
    }
    else
    {
        RtlCaptureContext(&CurrentPrcb->ProcessorState.ContextFrame);
        KiSaveProcessorControlState(&CurrentPrcb->ProcessorState);
    }

    /* Wait for the freeze owner to release us */
    while (CurrentPrcb->IpiFrozen != IPI_FROZEN_STATE_THAW)
    {
        /* Check for Kd processor switch */
        if (CurrentPrcb->IpiFrozen & IPI_FROZEN_FLAG_ACTIVE)
        {
            KCONTINUE_STATUS ContinueStatus;

            /* Enter the debugger */
            ContinueStatus = KdReportProcessorChange();

            /* Set the state back to frozen */
            CurrentPrcb->IpiFrozen = IPI_FROZEN_STATE_FROZEN;

            /* If the status is ContinueSuccess, we need to release the freeze owner */
            if (ContinueStatus == ContinueSuccess)
            {
                /* Release the freeze owner */
                KiFreezeOwner->IpiFrozen = IPI_FROZEN_STATE_THAW;
            }
        }

        YieldProcessor();
        KeMemoryBarrier();
    }

    /* Restore the processor state */
    if (TrapFrame != NULL)
        KiRestoreProcessorState(TrapFrame, ExceptionFrame);
    else
        KiRestoreProcessorControlState(&CurrentPrcb->ProcessorState);

    /* Flush the TLB on this processor */
    KxFlushEntireCurrentTb();

#ifndef _M_IX86
    /* We are running again now (i386: the caller says so) */
    CurrentPrcb->IpiFrozen = IPI_FROZEN_STATE_RUNNING;
#endif

    /* An NMI that was held meanwhile comes right after the return */
    KiOpenNmiGrace(CurrentPrcb, FALSE);

    /* Return TRUE to signal that we handled the freeze */
    return TRUE;
}

/* Called once for each NMI that arrives, before anything else looks at it */
BOOLEAN
KiProcessorFreezeHandler(
    _In_ PKTRAP_FRAME TrapFrame,
    _In_opt_ PKEXCEPTION_FRAME ExceptionFrame)
{
    PKPRCB Prcb = KeGetCurrentPrcb();
    BOOLEAN Expected = KiNmiOwed[Prcb->Number] ||
                       (KiNmiGraceOwed[Prcb->Number] && KiIsNmiGraceOpen(Prcb));

    if (!KiServeFreezeRequest(TrapFrame, ExceptionFrame))
        return FALSE;

    /* This can have been the late NMI of an earlier request: the one of this
       request is still to come then */
    if (Expected)
    {
        if (KiNmiActive[Prcb->Number])
            KiNmiOwed[Prcb->Number] = TRUE;
        else
            KiOpenNmiGrace(Prcb, TRUE);
    }

    return TRUE;
}

/* Serves a pending freeze request whose NMI has not arrived */
BOOLEAN
KiPollFreezeRequest(
    _In_opt_ PKTRAP_FRAME TrapFrame,
    _In_opt_ PKEXCEPTION_FRAME ExceptionFrame)
{
    PKPRCB Prcb = KeGetCurrentPrcb();
    BOOLEAN WasOwed;

    if (Prcb->IpiFrozen != IPI_FROZEN_STATE_TARGET_FREEZE)
        return FALSE;

    /* The NMI can come from now on */
    WasOwed = KiNmiOwed[Prcb->Number];
    KiNmiOwed[Prcb->Number] = TRUE;
    if (!KiServeFreezeRequest(TrapFrame, ExceptionFrame))
    {
        /* It came just now and served the request */
        KiNmiOwed[Prcb->Number] = WasOwed;
        return FALSE;
    }

    /* Outside of the NMI handler it has come by now, or comes soon */
    if (!KiNmiActive[Prcb->Number] && KiNmiOwed[Prcb->Number])
    {
        KiOpenNmiGrace(Prcb, TRUE);
        KiNmiOwed[Prcb->Number] = FALSE;
    }

    return TRUE;
}

BOOLEAN
KiHandleNmiDuringFreeze(
    _In_ PKTRAP_FRAME TrapFrame,
    _In_ PKEXCEPTION_FRAME ExceptionFrame,
    _Out_ PBOOLEAN Frozen)
{
    PKPRCB CurrentPrcb = KeGetCurrentPrcb();

    *Frozen = FALSE;

    /*
     * A kernel without a second processor keeps no IpiFrozen state: the freeze
     * flag tells that the debugger runs on this one, and an NMI that reaches
     * it there must not enter the debugger again from inside the session.
     */
    if (KeNumberProcessors == 1 && KiFreezeFlag != 0)
    {
        InterlockedIncrement(&KiNmiDropped);
        return TRUE;
    }

    /* The NMI of a freeze request that this processor served without it */
    if (KiNmiOwed[CurrentPrcb->Number])
    {
        KiNmiOwed[CurrentPrcb->Number] = FALSE;
        if (!KiIsNmiReasonSet())
        {
            /* Outside a freeze it could be another NMI: count it, the next
               thaw reports it */
            if (CurrentPrcb->IpiFrozen == IPI_FROZEN_STATE_RUNNING)
                InterlockedIncrement(&KiNmiGraceDropped);
            return TRUE;
        }
    }

    /* The NMI that was held while this processor was frozen, unless the
       hardware reports a reason for it */
    if (KiNmiGraceEnd[CurrentPrcb->Number] != 0)
    {
        BOOLEAN Grace = KiIsNmiGraceOpen(CurrentPrcb);

        KiNmiGraceEnd[CurrentPrcb->Number] = 0;
        if (Grace && !KiIsNmiReasonSet())
        {
            /* Not part of the freeze count: it came after the thaw */
            InterlockedIncrement(&KiNmiGraceDropped);
            return TRUE;
        }
    }

    /*
     * An NMI that is not a freeze request reaches a processor that already is
     * part of a freeze: a repeated NMI (or one that hit all processors at
     * once, like QEMU's inject-nmi) while the debugger runs. The freeze owner,
     * a frozen processor and one that is thawing already stand where the NMI
     * would take them; reporting it would enter the debugger a second time,
     * from inside the freeze, and its thaw would then find processors in the
     * wrong state. Drop the NMI.
     */
    if (CurrentPrcb->IpiFrozen != IPI_FROZEN_STATE_RUNNING)
    {
        /* A real NMI (parity, IOCHK) must not be lost: see KiCheckDroppedNmi.
           Nothing is printed here: that enters the debugger, which a frozen
           processor must not do while the owner waits for it */
        InterlockedIncrement(&KiNmiDropped);
        return TRUE;
    }

    /*
     * The debugger runs on another processor, which freezes this one next
     * (or has just done so). This NMI cannot be reported to the HAL while the
     * owner waits for this processor, and the freeze NMI cannot interrupt the
     * handler that already runs: serve the freeze request from here, then
     * drop the NMI.
     */
    if (KiFreezeOwner != NULL && KiFreezeOwner != CurrentPrcb)
    {
        while (KiFreezeOwner != NULL)
        {
            if (KiPollFreezeRequest(TrapFrame, ExceptionFrame))
            {
                *Frozen = TRUE;
                break;
            }

            YieldProcessor();
            KeMemoryBarrier();
        }

        return TRUE;
    }

    return FALSE;
}

ULONG
KiCheckDroppedNmi(
    VOID)
{
    ULONG Count;

    /* Called by the processor that ended a freeze. NMIs that arrived during it
       were dropped; one that the hardware reports (parity error, IOCHK) is
       still pending in the system control port and gets its normal handling.
       NMIs from QEMU and IPIs set no reason bit and are done. */
    Count = InterlockedExchange(&KiNmiDropped, 0);
    if (Count == 0)
        return 0;

    if (KiIsNmiReasonSet() && !KiHandleNmi())
        HalHandleNMI(NULL);

    return Count;
}

ULONG
KiCheckGraceDroppedNmi(
    VOID)
{
    return InterlockedExchange(&KiNmiGraceDropped, 0);
}

VOID
KiBeginNmiReport(
    _In_ PKTRAP_FRAME TrapFrame,
    _In_ PKEXCEPTION_FRAME ExceptionFrame)
{
    ULONG Number = KeGetCurrentPrcb()->Number;

    KiNmiReport[Number].ExceptionFrame = ExceptionFrame;
    KiNmiReport[Number].TrapFrame = TrapFrame;
}

VOID
KiEndNmiReport(
    VOID)
{
    /* Only reached if the HAL's NMI handler returns, which the x86 HAL does not */
    KiNmiReport[KeGetCurrentPrcb()->Number].TrapFrame = NULL;
}

VOID
KiHandleLostNmi(
    VOID)
{
    KIRQL OldIrql;

    /* An NMI that could not run its handler (see the i386 NMI TSS fault): count
       it and check, as at the end of a freeze, whether the hardware reports it */
    InterlockedIncrement(&KiNmiDropped);
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    KiCheckDroppedNmi();
    KeLowerIrql(OldIrql);
}

/*
 * Serves a pending freeze request of the current processor, which spins until
 * the debugger is free on another one. The NMI that carries the request may
 * not get through: it is blocked inside an NMI handler, and a hypervisor can
 * deliver it as another exception, whose report leads here. The owner waits for
 * this processor either way.
 */
static
VOID
KiFreezeSelf(
    _In_ PKPRCB Prcb)
{
    PKTRAP_FRAME TrapFrame = KiNmiReport[Prcb->Number].TrapFrame;
    PKEXCEPTION_FRAME ExceptionFrame = (TrapFrame != NULL) ? KiNmiReport[Prcb->Number].ExceptionFrame : NULL;

    if (!KiPollFreezeRequest(TrapFrame, ExceptionFrame))
        return;

#ifdef _M_IX86
    /* On amd64 the handler did this; a second write there could wipe out the
       request of the next owner */
    Prcb->IpiFrozen = IPI_FROZEN_STATE_RUNNING;
#endif
}

BOOLEAN
NTAPI
KxFreezeExecution(
    VOID)
{
    PKPRCB CurrentPrcb = KeGetCurrentPrcb();

    /* Avoid blocking on recursive debug action */
    if (KiFreezeOwner == CurrentPrcb)
    {
        /* The matching KxThawExecution must not thaw the others yet */
        KiFreezeDepth++;
        return FALSE;
    }

    /* Try to acquire the freeze owner */
    while (InterlockedCompareExchangePointer((PVOID*)&KiFreezeOwner, CurrentPrcb, NULL))
    {
        /* Someone else was faster, and asks this processor to freeze any time.
           Spin here until the freeze owner is available, and serve the
           request without waiting for its NMI. */
        while (KiFreezeOwner != NULL)
        {
            KiFreezeSelf(CurrentPrcb);

            YieldProcessor();
            KeMemoryBarrier();
        }
    }

    /* We are the owner now and active */
    KiFreezeDepth = 0;
    CurrentPrcb->IpiFrozen = IPI_FROZEN_STATE_OWNER | IPI_FROZEN_FLAG_ACTIVE;

    /* A starting processor joins KeActiveProcessors at any time; request,
       signal and thaw exactly the processors of this snapshot */
    KiFreezeTargetSet = KeActiveProcessors & ~CurrentPrcb->SetMember;

    /* Loop all target processors */
    for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++)
    {
        if (KiFreezeTargetSet & AFFINITY_MASK(i))
        {
            PKPRCB TargetPrcb = KiProcessorBlock[i];

            /* Only the active processor is allowed to change IpiFrozen */
            ASSERT(TargetPrcb->IpiFrozen == IPI_FROZEN_STATE_RUNNING);

            /* Request target to freeze */
            TargetPrcb->IpiFrozen = IPI_FROZEN_STATE_TARGET_FREEZE;
        }
    }

    /* Send the freeze IPI */
    if (KiFreezeTargetSet) KiIpiSend(KiFreezeTargetSet, IPI_FREEZE);

    /* Wait for all targets to be frozen */
    for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++)
    {
        if (KiFreezeTargetSet & AFFINITY_MASK(i))
        {
            PKPRCB TargetPrcb = KiProcessorBlock[i];

            /* Wait for the target to be frozen */
            while (TargetPrcb->IpiFrozen != IPI_FROZEN_STATE_FROZEN)
            {
                YieldProcessor();
                KeMemoryBarrier();
            }
        }
    }

    /* All targets are frozen, we can continue */
    return TRUE;
}

BOOLEAN
NTAPI
KxThawExecution(
    VOID)
{
    PKPRCB CurrentPrcb = KeGetCurrentPrcb();
    KAFFINITY ThawSet = 0;
    ASSERT(CurrentPrcb->IpiFrozen & IPI_FROZEN_FLAG_ACTIVE);

    /* A nested freeze of the owner leaves the others frozen for the outer one */
    if (KiFreezeDepth != 0)
    {
        KiFreezeDepth--;
        return FALSE;
    }

    /* Loop all frozen processors */
    for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++)
    {
        if (KiFreezeTargetSet & AFFINITY_MASK(i))
        {
            PKPRCB TargetPrcb = KiProcessorBlock[i];

            /* A processor that already runs has nothing to wait for. Any
               other state is not expected here, but must still be woken */
            if (TargetPrcb->IpiFrozen == IPI_FROZEN_STATE_RUNNING)
                continue;

            /* Make sure they are still frozen */
            ASSERT(TargetPrcb->IpiFrozen == IPI_FROZEN_STATE_FROZEN);

            /* Request target to thaw */
            ThawSet |= AFFINITY_MASK(i);
            TargetPrcb->IpiFrozen = IPI_FROZEN_STATE_THAW;
        }
    }

    /* Wait for all targets to be running */
    for (ULONG i = 0; i < MAXIMUM_PROCESSORS; i++)
    {
        if (ThawSet & AFFINITY_MASK(i))
        {
            PKPRCB TargetPrcb = KiProcessorBlock[i];

            /* Wait for the target to be running again */
            while (TargetPrcb->IpiFrozen != IPI_FROZEN_STATE_RUNNING)
            {
                YieldProcessor();
                KeMemoryBarrier();
            }
        }
    }

    /* We are running again now */
    CurrentPrcb->IpiFrozen = IPI_FROZEN_STATE_RUNNING;

    /* Release the freeze owner */
    InterlockedExchangePointer((PVOID*)&KiFreezeOwner, NULL);
    return TRUE;
}

KCONTINUE_STATUS
NTAPI
KxSwitchKdProcessor(
    _In_ ULONG ProcessorIndex)
{
    PKPRCB CurrentPrcb = KeGetCurrentPrcb();
    PKPRCB TargetPrcb;

    /* Make sure that the processor index is valid */
    ASSERT(ProcessorIndex < KeNumberProcessors);

    /* We are no longer active */
    ASSERT(CurrentPrcb->IpiFrozen & IPI_FROZEN_FLAG_ACTIVE);
    CurrentPrcb->IpiFrozen &= ~IPI_FROZEN_FLAG_ACTIVE;

    /* Inform the target processor that it's his turn now */
    TargetPrcb = KiProcessorBlock[ProcessorIndex];
    TargetPrcb->IpiFrozen |= IPI_FROZEN_FLAG_ACTIVE;

    /* If we are not the freeze owner, we return back to the freeze loop */
    if (KiFreezeOwner != CurrentPrcb)
    {
        return ContinueNextProcessor;
    }

    /* Loop until it's our turn again */
    while (CurrentPrcb->IpiFrozen == IPI_FROZEN_STATE_OWNER)
    {
        YieldProcessor();
        KeMemoryBarrier();
    }

    /* Check if we have been thawed */
    if (CurrentPrcb->IpiFrozen == IPI_FROZEN_STATE_THAW)
    {
        /* Another CPU has completed, we can leave the debugger now */
        KdpDprintf("[%u] KxSwitchKdProcessor: ContinueSuccess\n", KeGetCurrentProcessorNumber());
        CurrentPrcb->IpiFrozen = IPI_FROZEN_STATE_OWNER | IPI_FROZEN_FLAG_ACTIVE;
        return ContinueSuccess;
    }

    /* We have been reselected, return to Kd to continue in the debugger */
    ASSERT(CurrentPrcb->IpiFrozen == (IPI_FROZEN_STATE_OWNER | IPI_FROZEN_FLAG_ACTIVE));

    return ContinueProcessorReselected;
}
