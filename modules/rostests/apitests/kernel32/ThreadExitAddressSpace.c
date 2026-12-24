/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A thread that ends gives its stack and its TEB back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define THREADS 1000

static
DWORD
WINAPI
ThreadRoutine(LPVOID Context)
{
    return 42;
}

/* The address space in use, committed or reserved */
static
SIZE_T
UsedAddressSpace(VOID)
{
    MEMORY_BASIC_INFORMATION Info;
    PUCHAR Address = NULL;
    SIZE_T Used = 0;

    while (VirtualQuery(Address, &Info, sizeof(Info)))
    {
        if (Info.State != MEM_FREE)
            Used += Info.RegionSize;
        if ((ULONG_PTR)Info.BaseAddress + Info.RegionSize <= (ULONG_PTR)Address)
            break;
        Address = (PUCHAR)Info.BaseAddress + Info.RegionSize;
    }
    return Used;
}

static
BOOL
RunThreads(ULONG Count)
{
    HANDLE Thread;
    DWORD ExitCode;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        /* 1 MB of address space for each stack */
        Thread = CreateThread(NULL, 0x100000, ThreadRoutine, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        ok(Thread != NULL, "Thread %lu: CreateThread failed, error %lu\n", i, GetLastError());
        if (!Thread)
            return FALSE;
        ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "Thread %lu does not end\n", i);
        ExitCode = 0;
        ok(GetExitCodeThread(Thread, &ExitCode) && ExitCode == 42, "Thread %lu: exit code %lu\n", i, ExitCode);
        CloseHandle(Thread);
    }
    return TRUE;
}

START_TEST(ThreadExitAddressSpace)
{
    SIZE_T Before, After;

    /* What the first threads leave behind for good (heaps, caches) is not counted */
    if (!RunThreads(20))
        return;

    Before = UsedAddressSpace();
    if (!RunThreads(THREADS))
        return;
    After = UsedAddressSpace();

    /* A kept stack would be THREADS megabytes */
    ok(After <= Before + 0x800000, "%u threads used %Iu KB of address space\n", THREADS, (After - Before) / 1024);
}
