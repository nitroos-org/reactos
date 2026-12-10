/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The stack of a thread ended by TerminateThread is released
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10, 32-bit and 64-bit processes: the stack of a thread ended by TerminateThread is MEM_FREE as soon as
 * the thread object is signaled. A thread that ran on another stack (fiber) or replaced the stack its TEB names is recorded
 * only (what Windows releases then is not measured).
 */

#include "precomp.h"

static HANDLE g_Started;
static PVOID g_Address;

static
DWORD
WINAPI
SleepingThread(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;

    g_Address = (PVOID)&Local;
    SetEvent(g_Started);
    Sleep(INFINITE);
    return 0;
}

static
DWORD
WINAPI
ReplacingThread(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;
    PVOID Other = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

    g_Address = (PVOID)&Local;
    *(PVOID *)Context = Other;
    /* The TEB names another allocation than the one the thread was created with */
    NtCurrentTeb()->DeallocationStack = Other;
    SetEvent(g_Started);
    Sleep(INFINITE);
    return 0;
}

static
VOID
WINAPI
FiberRoutine(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;

    *(PVOID *)Context = (PVOID)&Local;
    SetEvent(g_Started);
    Sleep(INFINITE);
}

static
DWORD
WINAPI
FiberThread(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;
    PVOID Fiber;

    g_Address = (PVOID)&Local;
    if (!ConvertThreadToFiber(NULL))
        return 1;
    Fiber = CreateFiber(0x10000, FiberRoutine, Context);
    if (!Fiber)
        return 2;
    SwitchToFiber(Fiber);
    return 0;
}

static
DWORD
StateOf(PVOID Address)
{
    MEMORY_BASIC_INFORMATION Info;

    if (!VirtualQuery(Address, &Info, sizeof(Info)))
        return 0;
    return Info.State;
}

/* Allocations of the process (regions that start an allocation) */
static
ULONG
CountAllocations(void)
{
    MEMORY_BASIC_INFORMATION Info;
    ULONG_PTR Address = 0;
    ULONG Count = 0;

    while (VirtualQuery((PVOID)Address, &Info, sizeof(Info)))
    {
        if (Info.State != MEM_FREE && Info.AllocationBase == Info.BaseAddress)
            Count++;
        if ((ULONG_PTR)Info.BaseAddress + Info.RegionSize <= Address)
            break;
        Address = (ULONG_PTR)Info.BaseAddress + Info.RegionSize;
    }
    return Count;
}

/* Starts Routine, waits until it reported that it runs, ends it with TerminateThread */
static
BOOL
StartAndTerminate(LPTHREAD_START_ROUTINE Routine, PVOID Context)
{
    HANDLE Thread;
    BOOL Ok;

    g_Address = NULL;
    Thread = CreateThread(NULL, 0, Routine, Context, 0, NULL);
    if (!Thread)
        return FALSE;
    Ok = (WaitForSingleObject(g_Started, 10000) == WAIT_OBJECT_0) && TerminateThread(Thread, 1) &&
         (WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0);
    CloseHandle(Thread);
    return Ok;
}

START_TEST(TerminateThreadStack)
{
    PVOID Other = NULL, FiberLocal = NULL, CreationLocal;
    ULONG Before, After, i;

    g_Started = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(g_Started != NULL, "CreateEventW failed with %lu\n", GetLastError());
    if (!g_Started)
        return;

    /* A thread ended in a wait */
    ok(StartAndTerminate(SleepingThread, NULL), "the thread did not start or end\n");
    ok(StateOf(g_Address) == MEM_FREE, "the stack of the ended thread is %#lx, expected MEM_FREE\n", StateOf(g_Address));

    /* Many of them: the allocations of the process stay the same */
    StartAndTerminate(SleepingThread, NULL);
    Before = CountAllocations();
    for (i = 0; i < 1000; i++)
    {
        if (!StartAndTerminate(SleepingThread, NULL))
            break;
    }
    After = CountAllocations();
    ok(i == 1000, "only %lu threads were started and ended\n", i);
    ok(After <= Before + 4, "%lu allocations before 1000 ended threads, %lu after\n", Before, After);

    /* Recorded only: a thread whose TEB names another allocation, and a thread that ran a fiber */
    if (StartAndTerminate(ReplacingThread, &Other))
    {
        trace("replaced stack: creation stack %#lx, the allocation the TEB named %#lx\n", StateOf(g_Address), StateOf(Other));
        if (StateOf(Other) != MEM_FREE)
            VirtualFree(Other, 0, MEM_RELEASE);
    }
    if (StartAndTerminate(FiberThread, &FiberLocal))
    {
        CreationLocal = g_Address;
        trace("fiber: creation stack %#lx, fiber stack %#lx\n", StateOf(CreationLocal), StateOf(FiberLocal));
    }

    CloseHandle(g_Started);
}
