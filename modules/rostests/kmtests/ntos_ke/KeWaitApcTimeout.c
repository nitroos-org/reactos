/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A relative timeout of a wait is counted from the call, also when kernel APCs keep arriving
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread on another processor queues special kernel APCs to the waiting thread one after the other (the next one
 * as soon as the previous one ran), each taking half a millisecond. Some arrive while the waiter is blocked, some
 * while it is on its way into the wait (after the last APC, before it blocks). The documented contract of a relative
 * timeout is an interval from the call: the time the APCs take is part of it, so the wait ends close to the interval
 * however long the APCs keep coming.
 */

#include <kmt_test.h>

#define NDEBUG
#include <debug.h>

/* The timer expires with a clock interrupt (15.6 ms) at or after the due time, and the last APCs run before the
   wait ends: allow 200 ms (a wait that starts its interval again after the APCs overshoots by far more) */
#define TIMEOUT_MS      2000
#define SLACK_MS        200
#define STORM_MAX_MS    8000
#define APC_STALL_US    500

typedef struct _STORM
{
    PKTHREAD Target;
    volatile LONG Stop;
    volatile LONG Delivered;
    volatile LONG Count;
    KAPC Apc[2];
} STORM, *PSTORM;

static
VOID
NTAPI
StormKernelRoutine(
    _In_ PKAPC Apc,
    _Inout_ PKNORMAL_ROUTINE *NormalRoutine,
    _Inout_ PVOID *NormalContext,
    _Inout_ PVOID *SystemArgument1,
    _Inout_ PVOID *SystemArgument2)
{
    PSTORM Storm = *SystemArgument1;

    KeStallExecutionProcessor(APC_STALL_US);
    InterlockedIncrement(&Storm->Count);
    InterlockedExchange(&Storm->Delivered, 1);
}

static
VOID
NTAPI
StormThread(
    _In_ PVOID Context)
{
    PSTORM Storm = Context;
    ULONGLONG Start = KeQueryInterruptTime();
    ULONG Index = 0;

    KeSetSystemAffinityThread((KAFFINITY)1 << 1);

    while (!Storm->Stop && KeQueryInterruptTime() - Start < (ULONGLONG)STORM_MAX_MS * 10000)
    {
        PKAPC Apc = &Storm->Apc[Index++ & 1];

        KeInitializeApc(Apc, Storm->Target, OriginalApcEnvironment, StormKernelRoutine, NULL, NULL, KernelMode, NULL);
        InterlockedExchange(&Storm->Delivered, 0);
        if (!KeInsertQueueApc(Apc, Storm, NULL, IO_NO_INCREMENT))
            break;

        /* An APC that was queued always runs before this thread ends: the waiter is never kept from it */
        while (!Storm->Delivered)
            YieldProcessor();
    }

    KeRevertToUserAffinityThread();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

typedef enum _WAIT_KIND
{
    WaitDelay,
    WaitSingle,
    WaitMultiple,
    WaitQueue
} WAIT_KIND;

static
VOID
TestWait(
    _In_ WAIT_KIND Kind,
    _In_ PCSTR Name)
{
    static STORM Storm;
    KEVENT Events[2];
    PVOID Objects[2] = { &Events[0], &Events[1] };
    KWAIT_BLOCK WaitBlocks[2];
    KQUEUE Queue;
    LARGE_INTEGER Timeout;
    HANDLE Handle;
    PKTHREAD Thread;
    NTSTATUS Status;
    PLIST_ENTRY Entry;
    LARGE_INTEGER Start, End, Frequency;
    ULONGLONG ElapsedMs;

    KeInitializeEvent(&Events[0], NotificationEvent, FALSE);
    KeInitializeEvent(&Events[1], NotificationEvent, FALSE);
    KeInitializeQueue(&Queue, 1);

    RtlZeroMemory(&Storm, sizeof(Storm));
    Storm.Target = KeGetCurrentThread();

    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, StormThread, &Storm);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = ObReferenceObjectByHandle(Handle, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Thread, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ZwClose(Handle);
    if (!NT_SUCCESS(Status))
    {
        Storm.Stop = TRUE;
        return;
    }

    /* Let the storm start */
    while (Storm.Count < 10)
        YieldProcessor();

    Timeout.QuadPart = -(LONGLONG)TIMEOUT_MS * 10000;
    Start = KeQueryPerformanceCounter(&Frequency);
    switch (Kind)
    {
        case WaitDelay:
            Status = KeDelayExecutionThread(KernelMode, FALSE, &Timeout);
            ok_eq_hex(Status, STATUS_SUCCESS);
            break;
        case WaitSingle:
            Status = KeWaitForSingleObject(&Events[0], Executive, KernelMode, FALSE, &Timeout);
            ok_eq_hex(Status, STATUS_TIMEOUT);
            break;
        case WaitMultiple:
            Status = KeWaitForMultipleObjects(2, Objects, WaitAny, Executive, KernelMode, FALSE, &Timeout, WaitBlocks);
            ok_eq_hex(Status, STATUS_TIMEOUT);
            break;
        case WaitQueue:
            Entry = KeRemoveQueue(&Queue, KernelMode, &Timeout);
            ok(Entry == (PLIST_ENTRY)(ULONG_PTR)STATUS_TIMEOUT, "%s: entry %p\n", Name, Entry);
            break;
    }
    End = KeQueryPerformanceCounter(NULL);
    ElapsedMs = (ULONGLONG)(End.QuadPart - Start.QuadPart) * 1000 / (ULONGLONG)Frequency.QuadPart;

    Storm.Stop = TRUE;
    KeWaitForSingleObject(Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Thread);
    if (Kind == WaitQueue)
        KeRundownQueue(&Queue);

    trace("%s: %I64u ms for a timeout of %u ms, %ld APCs in all\n", Name, ElapsedMs, TIMEOUT_MS, Storm.Count);
    ok(ElapsedMs >= TIMEOUT_MS - 20, "%s: the wait ended after %I64u ms, before the timeout of %u ms\n",
       Name, ElapsedMs, TIMEOUT_MS);
    ok(ElapsedMs < TIMEOUT_MS + SLACK_MS, "%s: the wait took %I64u ms for a timeout of %u ms\n",
       Name, ElapsedMs, TIMEOUT_MS);
}

START_TEST(KeWaitApcTimeout)
{
    if (skip(KeNumberProcessors >= 2, "Needs two processors, have %lu\n", (ULONG)KeNumberProcessors))
        return;

    KeSetSystemAffinityThread((KAFFINITY)1);
    TestWait(WaitDelay, "KeDelayExecutionThread");
    TestWait(WaitSingle, "KeWaitForSingleObject");
    TestWait(WaitMultiple, "KeWaitForMultipleObjects");
    TestWait(WaitQueue, "KeRemoveQueue");
    KeRevertToUserAffinityThread();
}
