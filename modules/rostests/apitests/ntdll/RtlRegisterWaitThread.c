/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registered waits for the same handle, one after the other, run their
 *              WT_EXECUTEINWAITTHREAD callbacks on the same wait thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A wait that was just cancelled may still be on its wait thread when the next wait for the same
 * handle is registered. The wait threads of a process are shared (up to 63 waits to a thread), so
 * both registrations must end on the same thread. The ntdll_winetest threadpool test expects this
 * too ("unexpected different wait thread id").
 */

#include "precomp.h"

#define ROUNDS 200

static HANDLE g_Semaphore;
static HANDLE g_CallbackDone;
static volatile DWORD g_CallbackThread;

static
VOID
NTAPI
WaitCallback(
    _In_ PVOID Context,
    _In_ BOOLEAN TimerOrWaitFired)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TimerOrWaitFired);

    g_CallbackThread = GetCurrentThreadId();
    SetEvent(g_CallbackDone);
}

/* Registers an inline wait for the semaphore, signals it and returns the thread that ran the callback;
   0 if no callback ran */
static
DWORD
RunInlineWait(VOID)
{
    HANDLE hWait = NULL;
    NTSTATUS Status;
    DWORD Result, ThreadId = 0;

    g_CallbackThread = 0;
    Status = RtlRegisterWait(&hWait, g_Semaphore, WaitCallback, NULL, INFINITE,
                             WT_EXECUTEINWAITTHREAD | WT_EXECUTEONLYONCE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return 0;

    ok(ReleaseSemaphore(g_Semaphore, 1, NULL), "ReleaseSemaphore failed with %lu\n", GetLastError());
    Result = WaitForSingleObject(g_CallbackDone, 5000);
    if (Result == WAIT_OBJECT_0)
        ThreadId = g_CallbackThread;

    /* The callback may not have returned yet: STATUS_PENDING then */
    Status = RtlDeregisterWait(hWait);
    ok(NT_SUCCESS(Status), "RtlDeregisterWait returned 0x%lx\n", Status);
    return ThreadId;
}

START_TEST(RtlRegisterWaitThread)
{
    ULONG i, Different = 0, NoCallback = 0;
    DWORD First, Second;

    g_Semaphore = CreateSemaphoreW(NULL, 0, 1000, NULL);
    g_CallbackDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g_Semaphore || !g_CallbackDone)
    {
        skip("Cannot create the objects: %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < ROUNDS; i++)
    {
        HANDLE hFirst = NULL;
        NTSTATUS Status;

        /* A wait for the handle that is cancelled at once: it may still be on its wait thread. It
           never fires: the semaphore is not signalled before it is cancelled */
        Status = RtlRegisterWait(&hFirst, g_Semaphore, WaitCallback, NULL, INFINITE, WT_EXECUTEDEFAULT);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            break;
        Status = RtlDeregisterWait(hFirst);
        ok_ntstatus(Status, STATUS_SUCCESS);

        /* Two inline waits for the same handle, one after the other */
        First = RunInlineWait();
        Second = RunInlineWait();
        if (!First || !Second)
        {
            NoCallback++;
            break;
        }
        if (First != Second)
            Different++;
    }

    ok(NoCallback == 0, "a wait whose callback did not run in round %lu\n", i);
    ok(Different == 0, "%lu of %lu rounds ran the two callbacks on different wait threads\n", Different, i);

    CloseHandle(g_CallbackDone);
    CloseHandle(g_Semaphore);
}
