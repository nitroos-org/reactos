/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeUnstackDetachProcess under load: special kernel APCs from other processors, I/O completion and
 *              suspension while a thread attaches and detaches in a critical region
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Mode 0 (the stress): the calling thread, on processor 0, attaches to the system process, enters a critical region,
 * then either spins, reads a page of ntoskrnl.exe without the cache (its completion is a special kernel APC in the
 * attached environment) and waits for it, or waits for nothing, and detaches. Threads on the other processors queue
 * special kernel APCs to it meanwhile; the user-mode part suspends and resumes it. The APCs are queued with
 * InsertApcEnvironment, so each one goes to the environment the thread is in when it is queued and must run: at the
 * end every queued APC has run. The system must not stop.
 *
 * Modes 1-4 make one detach meet an APC that the detach cannot deliver (see KeDetachStress.h). They are rows for a
 * reviewer and stop or hang the system by design; they print what happened first on the debug output.
 */

#include <kmt_test.h>
#include "KeDetachStress.h"

#define TAG_TEST 'sDeK'
#define MAX_QUEUERS 7
/* At most this many APCs queued and not yet run: more queuers than the target can serve would keep it delivering APCs */
#define MAX_OUTSTANDING 4

static volatile LONG Stop;
static volatile LONG Queued;
static volatile LONG Delivered;
static volatile LONG DeliveredAttached;
static PKTHREAD Target;

static
VOID
NTAPI
SpecialRoutine(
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

static
VOID
NTAPI
NormalKernelRoutine(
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
    ExFreePoolWithTag(Apc, TAG_TEST);
}

static
VOID
NTAPI
NormalNormalRoutine(
    _In_opt_ PVOID NormalContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
}

static
ULONG
Next(
    _Inout_ PULONG Seed)
{
    *Seed = *Seed * 1103515245 + 12345;
    return *Seed >> 16;
}

static
BOOLEAN
QueueSpecial(
    _In_ PKTHREAD Thread)
{
    PKAPC Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), TAG_TEST);

    if (!Apc)
        return FALSE;
    KeInitializeApc(Apc, Thread, InsertApcEnvironment, SpecialRoutine, NULL, NULL, KernelMode, NULL);
    if (!KeInsertQueueApc(Apc, NULL, NULL, IO_NO_INCREMENT))
    {
        ExFreePoolWithTag(Apc, TAG_TEST);
        return FALSE;
    }
    return TRUE;
}

/* The other processors: queue special kernel APCs to the target at random moments */
static
VOID
NTAPI
Queuer(
    _In_ PVOID Context)
{
    ULONG Seed = (ULONG)(ULONG_PTR)Context * 7919 + 1;
    ULONG Spin;

    KeSetSystemAffinityThread(KeQueryActiveProcessors() & ~(KAFFINITY)1);
    while (!Stop)
    {
        for (Spin = Next(&Seed) % 2048; Spin && !Stop; Spin--)
            YieldProcessor();
        if (Queued - Delivered >= MAX_OUTSTANDING)
            continue;
        if (QueueSpecial(Target))
            InterlockedIncrement(&Queued);
    }
    KeRevertToUserAffinityThread();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
Stress(
    _In_ ULONG Seconds)
{
    HANDLE Threads[MAX_QUEUERS], File = NULL, Event = NULL;
    PVOID ThreadObjects[MAX_QUEUERS];
    ULONG NumberOfQueuers, i, Seed = 1, Spin, Rounds = 0, Reads = 0, ReadErrors = 0;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\ntoskrnl.exe");
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Offset, Short, End;
    KAPC_STATE ApcState;
    NTSTATUS Status;
    PVOID Buffer;

    if (skip(KeNumberProcessors >= 2, "needs two processors, have %lu\n", (ULONG)KeNumberProcessors))
        return;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, TAG_TEST);
    ok(Buffer != NULL, "no buffer\n");
    if (!Buffer)
        return;
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_READ, &ObjectAttributes, &IoStatus, NULL, 0, FILE_SHARE_READ,
                          FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_NO_INTERMEDIATE_BUFFERING, NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateEvent(&Event, EVENT_ALL_ACCESS, &ObjectAttributes, NotificationEvent, FALSE);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Target = KeGetCurrentThread();
    Stop = 0;
    Queued = 0;
    Delivered = 0;
    DeliveredAttached = 0;
    KeSetSystemAffinityThread((KAFFINITY)1);

    NumberOfQueuers = min(KeNumberProcessors - 1, MAX_QUEUERS);
    for (i = 0; i < NumberOfQueuers; i++)
    {
        ThreadObjects[i] = NULL;
        Status = PsCreateSystemThread(&Threads[i], THREAD_ALL_ACCESS, NULL, NULL, NULL, Queuer, (PVOID)(ULONG_PTR)i);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ObReferenceObjectByHandle(Threads[i], SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObjects[i], NULL);
            ZwClose(Threads[i]);
        }
    }

    KeQuerySystemTime(&End);
    End.QuadPart += (LONGLONG)Seconds * 10000000;
    for (;;)
    {
        LARGE_INTEGER Now;

        KeQuerySystemTime(&Now);
        if (Now.QuadPart >= End.QuadPart)
            break;
        Rounds++;

        KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);
        KeEnterCriticalRegion();
        switch (Next(&Seed) % 4)
        {
            case 0:
                for (Spin = Next(&Seed) % 4096; Spin; Spin--)
                    YieldProcessor();
                break;
            case 1:
                if (File && Event)
                {
                    /* Not cached: the request goes to the disk and its completion is a special kernel APC queued
                     * to the environment it was issued in, this attached one */
                    Offset.QuadPart = (LONGLONG)(Next(&Seed) % 256) * PAGE_SIZE;
                    ZwClearEvent(Event);
                    Status = ZwReadFile(File, Event, NULL, NULL, &IoStatus, Buffer, PAGE_SIZE, &Offset, NULL);
                    if (Status == STATUS_PENDING)
                    {
                        ZwWaitForSingleObject(Event, FALSE, NULL);
                        Status = IoStatus.Status;
                    }
                    Reads++;
                    if (!NT_SUCCESS(Status) && Status != STATUS_END_OF_FILE)
                        ReadErrors++;
                }
                break;
            case 2:
                Short.QuadPart = 0;
                KeDelayExecutionThread(KernelMode, FALSE, &Short);
                break;
            default:
                break;
        }
        KeUnstackDetachProcess(&ApcState);
        KeLeaveCriticalRegion();
    }

    Stop = 1;
    for (i = 0; i < NumberOfQueuers; i++)
    {
        if (ThreadObjects[i])
        {
            KeWaitForSingleObject(ThreadObjects[i], Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject(ThreadObjects[i]);
        }
    }
    KeRevertToUserAffinityThread();

    /* Every APC went to the environment the thread was in when it was queued, so every one of them runs */
    Short.QuadPart = -10 * 1000 * 10;
    for (i = 0; i < 100 && Delivered != Queued; i++)
        KeDelayExecutionThread(KernelMode, FALSE, &Short);
    ok(Queued > 0, "no APC was queued\n");
    ok(Delivered == Queued, "%ld delivered, %ld queued\n", Delivered, Queued);
    ok(Reads == 0 || ReadErrors == 0, "%lu of %lu reads failed\n", ReadErrors, Reads);
    trace("%lu s, %lu rounds, %lu reads, %ld APCs queued, %ld delivered (%ld of them while attached)\n",
          Seconds, Rounds, Reads, Queued, Delivered, DeliveredAttached);

    if (Event)
        ZwClose(Event);
    if (File)
        ZwClose(File);
    ExFreePoolWithTag(Buffer, TAG_TEST);
}

/* One detach that meets an APC it cannot deliver: stops the system or hangs, by design */
static
VOID
OneDetach(
    _In_ ULONG Mode)
{
    KAPC_STATE ApcState;
    KIRQL OldIrql = PASSIVE_LEVEL;
    PKAPC Apc;

    Apc = ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), TAG_TEST);
    ok(Apc != NULL, "no APC\n");
    if (!Apc)
        return;

    KeStackAttachProcess((PKPROCESS)PsInitialSystemProcess, &ApcState);
    if (Mode == 1 || Mode == 3)
        KeEnterCriticalRegion();
    if (Mode == 2)
        KeEnterGuardedRegion();
    if (Mode == 1 || Mode == 4)
        KeRaiseIrql(APC_LEVEL, &OldIrql);

    if (Mode == 3)
        KeInitializeApc(Apc, KeGetCurrentThread(), InsertApcEnvironment, NormalKernelRoutine, NULL,
                        NormalNormalRoutine, KernelMode, NULL);
    else
        KeInitializeApc(Apc, KeGetCurrentThread(), InsertApcEnvironment, SpecialRoutine, NULL, NULL, KernelMode,
                        NULL);
    Delivered = 0;
    KeInsertQueueApc(Apc, NULL, NULL, IO_NO_INCREMENT);

    DbgPrint("KEDETACHSTRESS: mode %lu: detaching with the APC pending (delivered %ld)\n", Mode, Delivered);
    KeUnstackDetachProcess(&ApcState);
    DbgPrint("KEDETACHSTRESS: mode %lu: detach returned (delivered %ld)\n", Mode, Delivered);

    if (Mode == 1 || Mode == 4)
        KeLowerIrql(OldIrql);
    if (Mode == 2)
        KeLeaveGuardedRegion();
    if (Mode == 1 || Mode == 3)
        KeLeaveCriticalRegion();
    trace("mode %lu: the detach returned, %ld delivered\n", Mode, Delivered);
}

START_TEST(KeDetachStress)
{
    Stress(10);
}

VOID
Test_KeDetachStressWithData(
    _In_reads_bytes_(DataLength) PVOID Data,
    _In_ SIZE_T DataLength)
{
    PKE_DETACH_STRESS_DATA StressData = Data;

    ok(DataLength == sizeof(*StressData), "data length %Iu\n", DataLength);
    if (DataLength != sizeof(*StressData))
        return;
    if (StressData->Mode == 0)
        Stress(StressData->Seconds ? StressData->Seconds : 10);
    else
        OneDetach(StressData->Mode);
}
