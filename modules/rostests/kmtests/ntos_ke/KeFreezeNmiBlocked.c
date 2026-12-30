/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for a debugger freeze of a processor that gets no NMI
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The processor that enters the debugger freezes the others with an NMI and
 * waits for them. Here another processor enters the debugger at the same time
 * from an NMI callback, where the processor blocks further NMIs: it has to
 * answer the freeze request without the NMI. The NMI is delivered when the
 * callback has returned, long after the freeze, and must not be reported as a
 * hardware failure. A system that does either of this wrong hangs or halts:
 * never run this test on a kernel that cannot freeze without the NMI.
 */

#include <kmt_test.h>

NTHALAPI
VOID
NTAPI
HalSendNMI(
    _In_ KAFFINITY TargetSet);

#define ROUNDS 5

/* All waits are bounded, in milliseconds */
#define WAIT_MS 10000

static volatile LONG Spinning;  /* The target spins with interrupts disabled */
static volatile LONG InNmi;     /* The target is in its NMI callback */
static volatile LONG Entering;  /* The other processor enters the debugger */
static volatile LONG Left;      /* The target has left the debugger */
static volatile LONG Release;   /* The target may go on */
static volatile LONG Done;      /* The target runs normally again */
static volatile LONG Expected;  /* The next NMI on the target belongs to the test */
static ULONG TargetNumber;
static KDPC TargetDpc;

static
BOOLEAN
WaitFor(
    _In_ volatile LONG *Flag,
    _In_ ULONG Milliseconds)
{
    ULONG Waited;

    for (Waited = 0; !*Flag && Waited < Milliseconds * 100; Waited++)
        KeStallExecutionProcessor(10);
    return *Flag != 0;
}

static
BOOLEAN
NTAPI
NmiCallback(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN Handled)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Handled);

    if (KeGetCurrentProcessorNumber() != TargetNumber ||
        !InterlockedExchange(&Expected, FALSE))
    {
        return FALSE;
    }

    InterlockedExchange(&InNmi, TRUE);
    if (WaitFor(&Entering, WAIT_MS))
    {
        /* Let the other processor become the owner of the freeze. This call
           enters the debugger without an exception, whose return would
           unblock the NMIs. */
        KeStallExecutionProcessor(5000);
        KdRefreshDebuggerNotPresent();
    }
    InterlockedExchange(&Left, TRUE);
    return TRUE;
}

static KDEFERRED_ROUTINE TargetDpcRoutine;

static
VOID
NTAPI
TargetDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(DeferredContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    /* The NMI interrupts this loop only, which holds no lock */
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    InterlockedExchange(&Spinning, TRUE);
    WaitFor(&Release, WAIT_MS);
    KeLowerIrql(OldIrql);
    InterlockedExchange(&Done, TRUE);
}

START_TEST(KeFreezeNmiBlocked)
{
    PVOID Handle;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG Round, Attempt;
    BOOLEAN IsSpinning, WasInNmi, HasLeft, IsDone;

    if (skip(KeNumberProcessors >= 2, "Needs two processors, have %lu\n", (ULONG)KeNumberProcessors))
        return;
    if (skip(SharedUserData->KdDebuggerEnabled, "Needs a system started with the kernel debugger\n"))
        return;

    Handle = KeRegisterNmiCallback(NmiCallback, NULL);
    ok(Handle != NULL, "KeRegisterNmiCallback failed\n");
    if (Handle == NULL)
        return;

    for (Round = 0; Round < ROUNDS; Round++)
    {
        Spinning = InNmi = Entering = Left = Release = Done = Expected = FALSE;
        WasInNmi = HasLeft = FALSE;

        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        TargetNumber = (KeGetCurrentProcessorNumber() + 1) % KeNumberProcessors;
        KeInitializeDpc(&TargetDpc, TargetDpcRoutine, NULL);
        KeSetImportanceDpc(&TargetDpc, HighImportance);
        KeSetTargetProcessorDpc(&TargetDpc, (CCHAR)TargetNumber);
        KeInsertQueueDpc(&TargetDpc, NULL, NULL);

        IsSpinning = WaitFor(&Spinning, WAIT_MS);
        if (IsSpinning)
        {
            /* An NMI that comes within a millisecond after a freeze is taken
               for a part of that freeze */
            KeStallExecutionProcessor(5000);
            InterlockedExchange(&Expected, TRUE);

            /* On x86 a hypervisor can lose the NMI of an earlier freeze in the
               running NMI task; an NMI that follows shortly is then dropped in
               its place */
            for (Attempt = 0; Attempt < 2 && !WasInNmi; Attempt++)
            {
                HalSendNMI((KAFFINITY)1 << TargetNumber);
                WasInNmi = WaitFor(&InNmi, 1000);
            }
        }
        if (WasInNmi)
        {
            InterlockedExchange(&Entering, TRUE);
            KdRefreshDebuggerNotPresent();
            HasLeft = WaitFor(&Left, WAIT_MS);
        }

        InterlockedExchange(&Release, TRUE);
        IsDone = WaitFor(&Done, WAIT_MS);
        KeLowerIrql(OldIrql);

        ok(IsSpinning, "Round %lu: the DPC did not run\n", Round);
        ok(WasInNmi, "Round %lu: the NMI did not arrive\n", Round);
        ok(HasLeft, "Round %lu: the NMI callback did not come back from the debugger\n", Round);
        ok(IsDone, "Round %lu: the processor did not come back from the NMI\n", Round);
        /* Each wait that times out takes seconds: one failed round is enough */
        if (!IsSpinning || !WasInNmi || !HasLeft || !IsDone)
            break;
    }

    Status = KeDeregisterNmiCallback(Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
}
