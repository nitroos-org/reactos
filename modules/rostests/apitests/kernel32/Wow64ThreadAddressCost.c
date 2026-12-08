/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The address space that a thread of a 32-bit program takes beyond its own stack. Under
 *              WoW64 the native stack of the thread lies in the same 2 or 4 GiB, so a native stack of
 *              a megabyte per thread shortens the thread count of a program that makes many threads.
 */

#include "precomp.h"

#define THREAD_COUNT    32
#define STACK_RESERVE   (256 * 1024)
/* The TEBs, the guard pages and a native stack of 384 KiB fit in this; a native stack of 1 MiB does not */
#define EXTRA_LIMIT     (512 * 1024)

static HANDLE StopEvent;
static LONG ThreadsRunning;

static DWORD WINAPI Worker(void *Parameter)
{
    InterlockedIncrement(&ThreadsRunning);
    WaitForSingleObject(StopEvent, 30000);
    return 0;
}

/* The bytes of the low 4 GiB that are not free */
static SIZE_T UsedBytes(void)
{
    MEMORY_BASIC_INFORMATION Info;
    ULONG_PTR Address = 0;
    SIZE_T Used = 0;

    while (Address < 0xFFFF0000 && VirtualQuery((PVOID)Address, &Info, sizeof(Info)))
    {
        if (Info.State != MEM_FREE) Used += Info.RegionSize;
        if ((ULONG_PTR)Info.BaseAddress + Info.RegionSize <= Address) break;
        Address = (ULONG_PTR)Info.BaseAddress + Info.RegionSize;
    }
    return Used;
}

START_TEST(Wow64ThreadAddressCost)
{
    HANDLE Threads[THREAD_COUNT];
    SIZE_T Before, After, PerThread;
    ULONG Count, i;

    /* Only a 32-bit program has its threads limited by the address space */
    if (sizeof(PVOID) != 4)
    {
        skip("64-bit program\n");
        return;
    }

    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(StopEvent != NULL, "CreateEvent failed: %lu\n", GetLastError());
    if (!StopEvent) return;

    ThreadsRunning = 0;
    Before = UsedBytes();
    for (Count = 0; Count < THREAD_COUNT; ++Count)
    {
        Threads[Count] = CreateThread(NULL, STACK_RESERVE, Worker, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!Threads[Count]) break;
    }
    ok(Count == THREAD_COUNT, "created %lu threads: %lu\n", Count, GetLastError());
    for (i = 0; i < 200 && ThreadsRunning < (LONG)Count; ++i) Sleep(25);
    ok(ThreadsRunning == (LONG)Count, "%ld of %lu threads running\n", ThreadsRunning, Count);
    After = UsedBytes();

    if (Count)
    {
        PerThread = (After - Before) / Count;
        ok(After > Before, "no address space taken: %lu -> %lu\n", (ULONG)Before, (ULONG)After);
        ok(PerThread <= STACK_RESERVE + EXTRA_LIMIT,
           "a thread takes %lu KiB of address space with a stack of %u KiB\n",
           (ULONG)(PerThread / 1024), STACK_RESERVE / 1024);
        trace("a thread with a stack of %u KiB takes %lu KiB\n", STACK_RESERVE / 1024, (ULONG)(PerThread / 1024));
    }

    SetEvent(StopEvent);
    for (i = 0; i < Count; ++i)
    {
        WaitForSingleObject(Threads[i], 10000);
        CloseHandle(Threads[i]);
    }
    CloseHandle(StopEvent);
}
