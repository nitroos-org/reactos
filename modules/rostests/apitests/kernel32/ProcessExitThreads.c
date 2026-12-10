/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Processes with many threads that end with ExitProcess: they end in time and leave nothing in their parent
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * ExitProcess first ends every other thread of the process (NtTerminateProcess without a handle), then tells the DLLs and
 * ends. Each child here starts a number of threads that wait (on an event, a condition variable or in a sleep) and exits;
 * the parent checks that every child ends in time with its exit code and that its own handle count and number of
 * allocations do not grow with the number of children. The default is small; PROCESS_EXIT_THREADS=<processes>x<threads>
 * in the environment sets a larger run.
 */

#include "precomp.h"

static HANDLE g_Event;
static RTL_CONDITION_VARIABLE g_Cv = RTL_CONDITION_VARIABLE_INIT;
static CRITICAL_SECTION g_Cs;

static
DWORD
WINAPI
Waiter(LPVOID Context)
{
    switch ((ULONG_PTR)Context % 3)
    {
        case 0:
            WaitForSingleObject(g_Event, INFINITE);
            break;
        case 1:
            EnterCriticalSection(&g_Cs);
            RtlSleepConditionVariableCS(&g_Cv, (PRTL_CRITICAL_SECTION)&g_Cs, NULL);
            LeaveCriticalSection(&g_Cs);
            break;
        default:
            Sleep(INFINITE);
            break;
    }
    return 0;
}

/* Child: Threads waiting threads, then the process exits with 0x5A */
static
void
Child(ULONG Threads)
{
    ULONG i;
    HANDLE Thread;

    g_Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeCriticalSection(&g_Cs);
    for (i = 0; i < Threads; i++)
    {
        Thread = CreateThread(NULL, 0, Waiter, (LPVOID)(ULONG_PTR)i, 0, NULL);
        if (!Thread)
            ExitProcess(0x60);
        CloseHandle(Thread);
    }
    Sleep(100);
    ExitProcess(0x5A);
}

/* Allocations of this process (regions that start an allocation) */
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

START_TEST(ProcessExitThreads)
{
    char **Argv, Exe[MAX_PATH], CommandLine[MAX_PATH + 64], Scale[32];
    STARTUPINFOA StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION Process;
    ULONG Processes = 10, Threads = 50, i, Failed = 0, Hung = 0;
    DWORD HandlesBefore = 0, HandlesAfter = 0, ExitCode = 0, StartTick;
    ULONG AllocationsBefore, AllocationsAfter;
    int Argc;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 4 && !strcmp(Argv[2], "child"))
    {
        Child(strtoul(Argv[3], NULL, 10));
        return;
    }
    if (GetEnvironmentVariableA("PROCESS_EXIT_THREADS", Scale, sizeof(Scale)) &&
        sscanf(Scale, "%lux%lu", &Processes, &Threads) != 2)
    {
        Processes = 10;
        Threads = 50;
    }

    GetModuleFileNameA(NULL, Exe, MAX_PATH);
    StringCchPrintfA(CommandLine, ARRAYSIZE(CommandLine), "\"%s\" ProcessExitThreads child %lu", Exe, Threads);

    /* one child first, so that what the first CreateProcess loads stays out of the counts */
    if (CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &Process))
    {
        WaitForSingleObject(Process.hProcess, 60000);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    GetProcessHandleCount(GetCurrentProcess(), &HandlesBefore);
    AllocationsBefore = CountAllocations();
    StartTick = GetTickCount();

    for (i = 0; i < Processes; i++)
    {
        if (!CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &Process))
        {
            ok(0, "child %lu: CreateProcess failed with %lu\n", i, GetLastError());
            break;
        }
        if (WaitForSingleObject(Process.hProcess, 60000) != WAIT_OBJECT_0)
        {
            Hung++;
            TerminateProcess(Process.hProcess, 1);
            WaitForSingleObject(Process.hProcess, 10000);
        }
        else if (!GetExitCodeProcess(Process.hProcess, &ExitCode) || ExitCode != 0x5A)
        {
            if (Failed++ < 5)
                ok(0, "child %lu: exit code 0x%lx\n", i, ExitCode);
        }
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }

    GetProcessHandleCount(GetCurrentProcess(), &HandlesAfter);
    AllocationsAfter = CountAllocations();
    ok(Hung == 0, "%lu of %lu children with %lu threads did not end within 60 s\n", Hung, Processes, Threads);
    ok(Failed == 0, "%lu of %lu children ended with another exit code\n", Failed, Processes);
    ok(HandlesAfter <= HandlesBefore + 4, "handles of this process: %lu before, %lu after %lu children\n",
       HandlesBefore, HandlesAfter, Processes);
    ok(AllocationsAfter <= AllocationsBefore + 4, "allocations of this process: %lu before, %lu after %lu children\n",
       AllocationsBefore, AllocationsAfter, Processes);
    trace("%lu children x %lu threads in %lu ms; handles %lu -> %lu, allocations %lu -> %lu\n", Processes, Threads,
          GetTickCount() - StartTick, HandlesBefore, HandlesAfter, AllocationsBefore, AllocationsAfter);
}
