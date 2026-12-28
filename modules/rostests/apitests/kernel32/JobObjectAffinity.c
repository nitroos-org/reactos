/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The processor mask of a process in a job that has an affinity limit
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 (19045, 4 processors): a process put in a job with an affinity limit has the limit as its mask; with
 * limits in several jobs of a chain it has the part all of them allow. SetProcessAffinityMask on such a process
 * succeeds and changes nothing, even for a mask inside the limit. In a job without a limit the mask follows the
 * request. SetThreadAffinityMask takes a mask inside the process's mask and fails with ERROR_INVALID_PARAMETER for
 * one that has other processors.
 */

#include "precomp.h"

static HANDLE StartChild(PROCESS_INFORMATION *Info)
{
    STARTUPINFOW Startup = { sizeof(Startup) };
    WCHAR Command[MAX_PATH];

    GetSystemDirectoryW(Command, _countof(Command));
    StringCchCatW(Command, _countof(Command), L"\\cmd.exe /c exit 0");
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &Startup, Info))
        return NULL;
    return Info->hProcess;
}

static HANDLE MakeJob(KAFFINITY Limit)
{
    HANDLE Job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_BASIC_LIMIT_INFORMATION Info = { 0 };

    if (Job && Limit)
    {
        Info.LimitFlags = JOB_OBJECT_LIMIT_AFFINITY;
        Info.Affinity = Limit;
        if (!SetInformationJobObject(Job, JobObjectBasicLimitInformation, &Info, sizeof(Info)))
        {
            CloseHandle(Job);
            return NULL;
        }
    }
    return Job;
}

static KAFFINITY MaskOf(HANDLE Process)
{
    DWORD_PTR Mask = 0, System = 0;

    GetProcessAffinityMask(Process, &Mask, &System);
    return Mask;
}

/* Jobs of the chain, outer first, with their limits (0 for none); the child is put in each in turn. Expected: the mask
   after assignment; the masks tried and the mask after trying each. */
static void RunShape(const char *Name, const KAFFINITY *Limits, int Count, KAFFINITY Expected, BOOL Held, KAFFINITY P0, KAFFINITY P1, KAFFINITY System)
{
    PROCESS_INFORMATION Info;
    HANDLE Jobs[3] = { NULL, NULL, NULL }, Child;
    KAFFINITY Tries[4], After;
    int i, t;
    BOOL Ok = TRUE;

    Tries[0] = P0;
    Tries[1] = P1;
    Tries[2] = P0 | P1;
    Tries[3] = System;

    for (i = 0; i < Count; i++)
    {
        Jobs[i] = MakeJob(Limits[i]);
        if (!Jobs[i])
            Ok = FALSE;
    }
    Child = Ok ? StartChild(&Info) : NULL;
    if (!Child)
    {
        skip("%s: the jobs or the process cannot be made: %lu\n", Name, GetLastError());
        goto Done;
    }
    for (i = 0; i < Count; i++)
        ok(AssignProcessToJobObject(Jobs[i], Child), "%s: assigning to job %d failed: %lu\n", Name, i, GetLastError());
    ok(MaskOf(Child) == Expected, "%s: the mask after the assignment is %Ix, expected %Ix\n", Name, MaskOf(Child), Expected);
    for (t = 0; t < 4; t++)
    {
        SetLastError(0xdeadbeef);
        ok(SetProcessAffinityMask(Child, Tries[t]), "%s: SetProcessAffinityMask(%Ix) failed: %lu\n", Name, Tries[t], GetLastError());
        After = MaskOf(Child);
        if (Held)
            ok(After == Expected, "%s: after SetProcessAffinityMask(%Ix) the mask is %Ix, expected %Ix\n", Name, Tries[t], After, Expected);
        else
            ok(After == Tries[t], "%s: after SetProcessAffinityMask(%Ix) the mask is %Ix\n", Name, Tries[t], After);
    }
    TerminateProcess(Child, 0);
    CloseHandle(Info.hThread);
    CloseHandle(Child);
Done:
    for (i = 0; i < Count; i++)
        if (Jobs[i])
            CloseHandle(Jobs[i]);
}

START_TEST(JobObjectAffinity)
{
    DWORD_PTR Process = 0, System = 0, P0, P1;
    KAFFINITY Limits[2];

    GetProcessAffinityMask(GetCurrentProcess(), &Process, &System);
    P0 = System & (~System + 1);
    P1 = (System & ~P0) & (~(System & ~P0) + 1);
    if (!P1)
    {
        skip("Two processors are needed\n");
        return;
    }

    Limits[0] = 0;
    RunShape("job without a limit", Limits, 1, System, FALSE, P0, P1, System);
    Limits[0] = P0;
    RunShape("limit of one processor", Limits, 1, P0, TRUE, P0, P1, System);
    Limits[0] = P0 | P1;
    RunShape("limit of two processors", Limits, 1, P0 | P1, TRUE, P0, P1, System);
    Limits[0] = P0 | P1;
    Limits[1] = P0;
    RunShape("outer two processors, inner one", Limits, 2, P0, TRUE, P0, P1, System);
    Limits[0] = P0;
    Limits[1] = 0;
    RunShape("outer one processor, inner no limit", Limits, 2, P0, TRUE, P0, P1, System);
    Limits[0] = 0;
    Limits[1] = P0;
    RunShape("outer no limit, inner one processor", Limits, 2, P0, TRUE, P0, P1, System);
}
