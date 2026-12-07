/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel-Mode Test Suite: an event on the waiter's stack may be gone as soon as its wait returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The usual way to wait for another thread is an event on the waiter's stack: the waiter returns from the
 * function that owns it as soon as KeWaitForSingleObject returns, and the setter must not touch the event
 * after the wait was satisfied. A wait that takes a signaled event without the dispatcher lock returns while
 * KeSetEvent is still looking at the wait list, so the waiter's frame can already be reused. Each pair here
 * has a waiter that clears its event as soon as the wait returns and a setter on another processor that sets
 * it; a setter that still reads the event after it published the signal state finds the cleared event.
 */

#include <kmt_test.h>

#define TEST_SECONDS 15
#define MAX_PAIRS 2

typedef struct _PAIR
{
    KAFFINITY WaiterAffinity;
    KAFFINITY SetterAffinity;
    PKEVENT volatile Event;
    volatile LONG Armed;
    volatile LONG Entered;
    volatile LONG Done;
    volatile LONG Rounds;
} PAIR, *PPAIR;

static volatile LONG StopWaiters;
static volatile LONG StopSetters;
static PAIR Pairs[MAX_PAIRS];

/*
 * The setter can only be caught between its write of the signal state and its next read of the event
 * when something stops it there for the time the waiter needs to clear the event: an interrupt of its
 * processor does. A thread that sends every processor an interprocessor interrupt over and over makes that
 * likely within seconds.
 */
static
ULONG_PTR
NTAPI
IpiWorker(
    _In_ ULONG_PTR Argument)
{
    UNREFERENCED_PARAMETER(Argument);
    return 0;
}

static KSTART_ROUTINE IpiThread;
static
VOID
NTAPI
IpiThread(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    while (!StopWaiters)
        KeIpiGenericCall(IpiWorker, 0);
}

static KSTART_ROUTINE SetterThread;
static
VOID
NTAPI
SetterThread(
    _In_ PVOID Context)
{
    PPAIR Pair = Context;
    LONG Round;

    KeSetSystemAffinityThread(Pair->SetterAffinity);
    for (Round = 1; ; Round++)
    {
        PKEVENT Event;

        while (Pair->Armed != Round)
        {
            if (StopSetters)
                return;
            YieldProcessor();
        }
        Event = Pair->Event;
        InterlockedExchange(&Pair->Entered, Round);
        KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
        /* the event may be gone now: nothing of it is used below */
        InterlockedExchange(&Pair->Done, Round);
    }
}

static KSTART_ROUTINE WaiterThread;
static
VOID
NTAPI
WaiterThread(
    _In_ PVOID Context)
{
    PPAIR Pair = Context;
    LONG Round;

    KeSetSystemAffinityThread(Pair->WaiterAffinity);
    for (Round = 1; !StopWaiters; Round++)
    {
        KEVENT Event;
        volatile UCHAR *Bytes = (volatile UCHAR *)&Event;
        ULONG i;

        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Pair->Event = &Event;
        InterlockedExchange(&Pair->Armed, Round);
        while (Pair->Entered != Round)
            YieldProcessor();
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        /* the owner is done with the event: what the frame holds next is not an event */
        for (i = 0; i < sizeof(Event); i++)
            Bytes[i] = 0;
        while (Pair->Done != Round)
            YieldProcessor();
        Pair->Rounds = Round;
    }
}

/*
 * The late owner: a helper thread waits on the owner's event (it is in the wait list), the setter sets
 * (odd rounds) or pulses (even rounds) it, and the owner itself arrives late: it reads the signal state
 * without the dispatcher lock, as a lock-free wait does, and when it finds the event signaled it is done
 * with it and fills it with a pattern. The signaller must not touch the event after a thread could see it
 * signaled, so the pattern must stay intact, and the helper must be released by the set or the pulse.
 */
#define LATE_SECONDS 10
#define LATE_PATTERN 0xA5

typedef struct _LATE_STATE
{
    PKEVENT volatile Event;
    volatile LONG Armed;
    volatile LONG Go;
    volatile LONG SetterDone;
    volatile LONG HelperDone;
    volatile LONG Rounds;
    volatile LONG SeenOnSet;
    volatile LONG SeenOnPulse;
    volatile LONG Corrupted;
    volatile LONG Lost;
    /* the owner stops first, at the start of a round; the helper and the setter only once it has stopped */
    volatile LONG Stop;
    volatile LONG StopHelpers;
} LATE_STATE;

static LATE_STATE Late;

static KSTART_ROUTINE LateIpiThread;
static
VOID
NTAPI
LateIpiThread(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    while (!Late.Stop)
        KeIpiGenericCall(IpiWorker, 0);
}

static KSTART_ROUTINE LateHelperThread;
static
VOID
NTAPI
LateHelperThread(
    _In_ PVOID Context)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    LONG Round;

    UNREFERENCED_PARAMETER(Context);
    Timeout.QuadPart = -5LL * 10 * 1000 * 1000;
    for (Round = 1; ; Round++)
    {
        while (Late.Armed != Round)
        {
            if (Late.StopHelpers)
                return;
            YieldProcessor();
        }
        Status = KeWaitForSingleObject(Late.Event, Executive, KernelMode, FALSE, &Timeout);
        if (Status != STATUS_WAIT_0)
            InterlockedIncrement(&Late.Lost);
        InterlockedExchange(&Late.HelperDone, Round);
    }
}

static KSTART_ROUTINE LateSetterThread;
static
VOID
NTAPI
LateSetterThread(
    _In_ PVOID Context)
{
    LONG Round;

    KeSetSystemAffinityThread((KAFFINITY)(ULONG_PTR)Context);
    for (Round = 1; ; Round++)
    {
        PKEVENT Event;

        while (Late.Go != Round)
        {
            if (Late.StopHelpers)
                return;
            YieldProcessor();
        }
        Event = Late.Event;
        if (Round & 1)
            KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
        else
            KePulseEvent(Event, IO_NO_INCREMENT, FALSE);
        InterlockedExchange(&Late.SetterDone, Round);
    }
}

static KSTART_ROUTINE LateOwnerThread;
static
VOID
NTAPI
LateOwnerThread(
    _In_ PVOID Context)
{
    LONG Round;

    KeSetSystemAffinityThread((KAFFINITY)(ULONG_PTR)Context);
    for (Round = 1; !Late.Stop; Round++)
    {
        KEVENT Event;
        volatile UCHAR *Bytes = (volatile UCHAR *)&Event;
        volatile LONG *State = &Event.Header.SignalState;
        PLIST_ENTRY volatile *Head = &Event.Header.WaitListHead.Flink;
        BOOLEAN Seen = FALSE;
        ULONG i;

        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Late.Event = &Event;
        InterlockedExchange(&Late.Armed, Round);
        /* the helper is in the wait list */
        while (*Head == &Event.Header.WaitListHead)
            YieldProcessor();
        InterlockedExchange(&Late.Go, Round);
        while (Late.SetterDone != Round)
        {
            if (*State != 0)
            {
                Seen = TRUE;
                break;
            }
        }
        if (Seen)
        {
            /* taken: the owner is done with the event, what the frame holds next is not an event */
            for (i = 0; i < sizeof(Event); i++)
                Bytes[i] = LATE_PATTERN;
            InterlockedIncrement((Round & 1) ? &Late.SeenOnSet : &Late.SeenOnPulse);
        }
        while (Late.SetterDone != Round)
            YieldProcessor();
        while (Late.HelperDone != Round)
            YieldProcessor();
        if (Seen)
        {
            for (i = 0; i < sizeof(Event); i++)
            {
                if (Bytes[i] != LATE_PATTERN)
                {
                    InterlockedIncrement(&Late.Corrupted);
                    break;
                }
            }
        }
        Late.Rounds = Round;
    }
}

static
VOID
TestLateOwner(VOID)
{
    PKTHREAD Owner, Setter, Helper, Ipi;
    LARGE_INTEGER Timeout;

    RtlZeroMemory((PVOID)&Late, sizeof(Late));
    Setter = KmtStartThread(LateSetterThread, (PVOID)(ULONG_PTR)2);
    Helper = KmtStartThread(LateHelperThread, NULL);
    Owner = KmtStartThread(LateOwnerThread, (PVOID)(ULONG_PTR)1);
    Ipi = KmtStartThread(LateIpiThread, NULL);

    Timeout.QuadPart = -(LONGLONG)LATE_SECONDS * 10 * 1000 * 1000;
    KeDelayExecutionThread(KernelMode, FALSE, &Timeout);

    InterlockedExchange(&Late.Stop, 1);
    KmtFinishThread(Owner, NULL);
    KmtFinishThread(Ipi, NULL);
    InterlockedExchange(&Late.StopHelpers, 1);
    KmtFinishThread(Helper, NULL);
    KmtFinishThread(Setter, NULL);

    trace("late owner: %ld rounds, signaled state seen in %ld sets and %ld pulses\n",
          Late.Rounds, Late.SeenOnSet, Late.SeenOnPulse);
    ok(Late.Rounds > 0, "No round ran\n");
    ok(Late.Corrupted == 0, "The signaller wrote the event after it was seen signaled (%ld rounds)\n", Late.Corrupted);
    ok(Late.Lost == 0, "The helper was not released by the set or the pulse (%ld rounds)\n", Late.Lost);
}

START_TEST(KeEventStackLifetime)
{
    PKTHREAD Waiters[MAX_PAIRS] = { NULL };
    PKTHREAD Setters[MAX_PAIRS] = { NULL };
    PKTHREAD Ipi;
    LARGE_INTEGER Timeout;
    ULONG PairCount, i;
    LONG Total = 0;

    PairCount = KeNumberProcessors / 2;
    if (PairCount > MAX_PAIRS)
        PairCount = MAX_PAIRS;
    if (skip(PairCount != 0, "Needs at least two processors\n"))
        return;

    StopWaiters = 0;
    StopSetters = 0;
    RtlZeroMemory(Pairs, sizeof(Pairs));
    for (i = 0; i < PairCount; i++)
    {
        Pairs[i].WaiterAffinity = (KAFFINITY)1 << (2 * i);
        Pairs[i].SetterAffinity = (KAFFINITY)1 << (2 * i + 1);
        Setters[i] = KmtStartThread(SetterThread, &Pairs[i]);
        Waiters[i] = KmtStartThread(WaiterThread, &Pairs[i]);
    }
    Ipi = KmtStartThread(IpiThread, NULL);

    Timeout.QuadPart = -(LONGLONG)TEST_SECONDS * 10 * 1000 * 1000;
    KeDelayExecutionThread(KernelMode, FALSE, &Timeout);

    InterlockedExchange(&StopWaiters, 1);
    KmtFinishThread(Ipi, NULL);
    for (i = 0; i < PairCount; i++)
        KmtFinishThread(Waiters[i], NULL);
    InterlockedExchange(&StopSetters, 1);
    for (i = 0; i < PairCount; i++)
    {
        KmtFinishThread(Setters[i], NULL);
        Total += Pairs[i].Rounds;
    }

    trace("%lu pairs, %ld rounds\n", PairCount, Total);
    ok(Total > 0, "No round ran\n");

    TestLateOwner();
    ok_irql(PASSIVE_LEVEL);
}
