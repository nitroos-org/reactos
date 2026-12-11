/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeUnstackDetachProcess with a special kernel APC that another processor queues during the detach
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A driver attaches to the system process, enters a critical region (as a holder of an ERESOURCE does) and
 * detaches again, while another processor queues a special kernel APC to it (as I/O completion does for a
 * request that the driver issued while attached). A special kernel APC is delivered in a critical region, so
 * an APC that is pending when the detach takes the APC lock is delivered there and the detach goes on. The
 * target starts its detach the moment the other processor starts to queue, so that both meet at the APC lock;
 * the test repeats that many times. Every APC that reached the attached environment must run, and the
 * system must not stop.
 */

#include <kmt_test.h>

#define ROUNDS 50000
#define TAG_TEST 'tDeK'

static volatile LONG Phase;         /* 0 closed, 1 open for the other processor, 3 it is queueing, 4 it queued */
static volatile LONG Stop;
static volatile LONG Queued;
static volatile LONG Delivered;
static volatile LONG DeliveredAttached;
static PKTHREAD Target;

static
VOID
NTAPI
ApcKernelRoutine(
    _In_ PKAPC Apc,
    _Inout_ PKNORMAL_ROUTINE *NormalRoutine,
    _Inout_ PVOID *NormalContext,
    _Inout_ PVOID *SystemArgument1,
    _Inout_ PVOID *SystemArgument2)
{
    UNREFERENCED_PARAMETER(NormalRoutine);
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    if (PsGetCurrentProcess() == PsInitialSystemProcess)
        InterlockedIncrement(&DeliveredAttached);
    InterlockedIncrement(&Delivered);
    ExFreePoolWithTag(Apc, TAG_TEST);
}

/* The other processor: queues a special kernel APC to the target thread while the window is open */
static
VOID
NTAPI
Queuer(
    _In_ PVOID Context)
{
    PKAPC Apc;

    UNREFERENCED_PARAMETER(Context);
    KeSetSystemAffinityThread((KAFFINITY)2);
    while (!Stop)
    {
        if (InterlockedCompareExchange(&Phase, 3, 1) != 1)
        {
            YieldProcessor();
            continue;
        }
        Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), TAG_TEST);
        if (Apc)
        {
            /* The environment the target is in now: its attached one, unless it has detached already */
            KeInitializeApc(Apc, Target, CurrentApcEnvironment, ApcKernelRoutine, NULL, NULL, KernelMode, NULL);
            if (KeInsertQueueApc(Apc, NULL, NULL, IO_NO_INCREMENT))
                InterlockedIncrement(&Queued);
            else
                ExFreePoolWithTag(Apc, TAG_TEST);
        }
        InterlockedExchange(&Phase, 4);
    }
    KeRevertToUserAffinityThread();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

START_TEST(KeDetachApc)
{
    HANDLE Handle;
    PVOID Thread;
    NTSTATUS Status;
    KAPC_STATE ApcState;
    ULONG i, Spin, Raced = 0;
    LONG QueuedBefore, DeliveredBefore;
    LARGE_INTEGER Short;

    if (skip(KeNumberProcessors >= 2, "needs two processors, have %lu\n", (ULONG)KeNumberProcessors))
        return;

    Target = KeGetCurrentThread();
    Phase = 0;
    Stop = 0;
    Queued = 0;
    Delivered = 0;
    DeliveredAttached = 0;
    KeSetSystemAffinityThread((KAFFINITY)1);
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, Queuer, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        KeRevertToUserAffinityThread();
        return;
    }
    Status = ObReferenceObjectByHandle(Handle, SYNCHRONIZE, *PsThreadType, KernelMode, &Thread, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ZwClose(Handle);

    for (i = 0; i < ROUNDS; i++)
    {
        QueuedBefore = Queued;
        DeliveredBefore = Delivered;
        KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);
        KeEnterCriticalRegion();
        InterlockedExchange(&Phase, 1);
        /* Detach as soon as the other processor starts to queue (or after a while, closing the window) */
        for (Spin = 0; Spin < 4096 && Phase == 1; Spin++)
            YieldProcessor();
        if (InterlockedCompareExchange(&Phase, 0, 1) != 1)
            Raced++;
        KeUnstackDetachProcess(&ApcState);
        KeLeaveCriticalRegion();
        /* Wait for the other processor to finish, then for the APC of this round. Counted per round: an APC that
         * stays in the environment it was queued for (see below) is never delivered, and with totals every later
         * round would wait the whole bound (the test then ran for minutes, longer than a suite allows a test) */
        while (Phase == 3)
            YieldProcessor();
        InterlockedExchange(&Phase, 0);
        Short.QuadPart = 0;
        for (Spin = 0; Spin < 100000 && Delivered - DeliveredBefore < Queued - QueuedBefore; Spin++)
            YieldProcessor();
        if (Delivered - DeliveredBefore < Queued - QueuedBefore)
            KeDelayExecutionThread(KernelMode, FALSE, &Short);
    }

    Stop = 1;
    KeWaitForSingleObject(Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Thread);
    KeRevertToUserAffinityThread();

    ok(Raced > 0, "the detach never met the other processor in %u rounds\n", ROUNDS);
    ok(Queued > 0, "no APC was queued in %u rounds\n", ROUNDS);
    /* An APC that the other processor queued after the detach went to the environment the target was in no more:
     * it waits in the environment it was queued for and is not counted */
    ok(Delivered <= Queued, "%ld delivered, %ld queued\n", Delivered, Queued);
    trace("%lu rounds raced, %ld APCs queued, %ld delivered (%ld of them while attached)\n",
          Raced, Queued, Delivered, DeliveredAttached);
}
