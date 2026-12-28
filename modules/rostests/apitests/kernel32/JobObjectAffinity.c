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
 *
 * The limit takes the process whatever mask it had (a disjoint or partly overlapping mask is replaced, not
 * intersected), and every thread of the process with it, also a thread that was narrower. A limit that is set or
 * changed on a job that already holds the process (or on a job above it) applies at once, a limit that is cleared
 * leaves the masks as they are, and a limit of 0 is refused with ERROR_INVALID_PARAMETER.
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

static BOOL SetLimit(HANDLE Job, KAFFINITY Limit, BOOL On)
{
    JOBOBJECT_BASIC_LIMIT_INFORMATION Info = { 0 };

    Info.LimitFlags = On ? JOB_OBJECT_LIMIT_AFFINITY : 0;
    Info.Affinity = Limit;
    return SetInformationJobObject(Job, JobObjectBasicLimitInformation, &Info, sizeof(Info));
}

/* The mask of the thread: the old mask that SetThreadAffinityMask returns when the mask of the process is set again */
static KAFFINITY ThreadMaskOf(HANDLE Thread, KAFFINITY ProcessMask)
{
    return SetThreadAffinityMask(Thread, ProcessMask);
}

static void RunLimitSetLater(KAFFINITY P0, KAFFINITY P1, KAFFINITY System)
{
    PROCESS_INFORMATION Info;
    HANDLE Outer = MakeJob(0), Inner = MakeJob(0), Child;
    BOOL Ok;

    Child = (Outer && Inner) ? StartChild(&Info) : NULL;
    if (!Child)
    {
        skip("limit set later: the jobs or the process cannot be made: %lu\n", GetLastError());
        goto Done;
    }
    ok(AssignProcessToJobObject(Outer, Child), "assigning to the outer job failed: %lu\n", GetLastError());
    ok(AssignProcessToJobObject(Inner, Child), "assigning to the inner job failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == System, "the mask without a limit is %Ix, expected %Ix\n", MaskOf(Child), System);

    /* a limit on the job of the process changes the process and its thread at once */
    ok(SetLimit(Inner, P0, TRUE), "the limit on the inner job failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == P0, "the mask after the limit is %Ix, expected %Ix\n", MaskOf(Child), P0);
    ok(ThreadMaskOf(Info.hThread, P0) == P0, "the thread mask after the limit is not the limit\n");

    /* a wider limit and a narrower limit apply at once */
    ok(SetLimit(Inner, P0 | P1, TRUE), "the wider limit failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == (P0 | P1), "the mask after the wider limit is %Ix, expected %Ix\n", MaskOf(Child), P0 | P1);
    ok(SetLimit(Inner, P0, TRUE), "the narrower limit failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == P0, "the mask after the narrower limit is %Ix, expected %Ix\n", MaskOf(Child), P0);

    /* a request inside the limit succeeds and keeps the limit; a mask outside the limit for a thread fails */
    SetLastError(0xdeadbeef);
    ok(SetProcessAffinityMask(Child, P1), "SetProcessAffinityMask under a limit failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == P0, "the mask after the request is %Ix, expected %Ix\n", MaskOf(Child), P0);
    SetLastError(0xdeadbeef);
    Ok = SetThreadAffinityMask(Info.hThread, P1) != 0;
    ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "SetThreadAffinityMask outside the limit: %d, error %lu\n", Ok, GetLastError());

    /* a limit on the outer job applies to the process in the inner job */
    ok(SetLimit(Inner, 0, FALSE), "clearing the inner limit failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == P0, "the mask after clearing the limit is %Ix, expected %Ix (not restored)\n", MaskOf(Child), P0);
    ok(SetProcessAffinityMask(Child, System), "SetProcessAffinityMask after clearing failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == System, "the mask after clearing the limit and setting is %Ix, expected %Ix\n", MaskOf(Child), System);
    ok(SetLimit(Outer, P1, TRUE), "the limit on the outer job failed: %lu\n", GetLastError());
    ok(MaskOf(Child) == P1, "the mask after the outer limit is %Ix, expected %Ix\n", MaskOf(Child), P1);

    /* a limit of 0 is refused, on a job with a process too */
    SetLastError(0xdeadbeef);
    Ok = SetLimit(Outer, 0, TRUE);
    ok(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "a limit of 0: %d, error %lu\n", Ok, GetLastError());
    ok(MaskOf(Child) == P1, "the mask after the refused limit is %Ix, expected %Ix\n", MaskOf(Child), P1);

    TerminateProcess(Child, 0);
    WaitForSingleObject(Child, 10000);
    CloseHandle(Info.hThread);
    CloseHandle(Child);
Done:
    if (Outer) CloseHandle(Outer);
    if (Inner) CloseHandle(Inner);
}

/* The mask the process had before it was put in the job is replaced by the limit; a narrower thread follows it */
static void RunMaskBeforeAssignment(const char *Name, KAFFINITY ProcessMask, KAFFINITY ThreadMask, KAFFINITY Limit,
                                    KAFFINITY System)
{
    PROCESS_INFORMATION Info;
    HANDLE Job = MakeJob(Limit), Child;

    Child = Job ? StartChild(&Info) : NULL;
    if (!Child)
    {
        skip("%s: the job or the process cannot be made: %lu\n", Name, GetLastError());
        goto Done;
    }
    ok(SetProcessAffinityMask(Child, ProcessMask), "%s: setting the mask %Ix failed: %lu\n", Name, ProcessMask, GetLastError());
    if (ThreadMask)
        ok(SetThreadAffinityMask(Info.hThread, ThreadMask) != 0, "%s: setting the thread mask %Ix failed: %lu\n", Name, ThreadMask, GetLastError());
    ok(AssignProcessToJobObject(Job, Child), "%s: assigning failed: %lu\n", Name, GetLastError());
    ok(MaskOf(Child) == Limit, "%s: the mask after the assignment is %Ix, expected %Ix\n", Name, MaskOf(Child), Limit);
    ok(ThreadMaskOf(Info.hThread, Limit) == Limit, "%s: the thread mask after the assignment is not %Ix\n", Name, Limit);
    TerminateProcess(Child, 0);
    WaitForSingleObject(Child, 10000);
    CloseHandle(Info.hThread);
    CloseHandle(Child);
Done:
    if (Job) CloseHandle(Job);
    (void)System;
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

    if (Process != System)
    {
        skip("The test process has not all processors (mask %Ix, system %Ix): it is pinned or in a job with a limit\n", Process, System);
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

    RunLimitSetLater(P0, P1, System);
    RunMaskBeforeAssignment("mask disjoint from the limit", P1, 0, P0, System);
    RunMaskBeforeAssignment("thread outside the limit", System, P1, P0, System);
    if ((System & ~(P0 | P1)) != 0)
    {
        KAFFINITY P2 = (System & ~(P0 | P1)) & (~(System & ~(P0 | P1)) + 1);

        RunMaskBeforeAssignment("mask partly inside the limit", P1 | P2, 0, P0 | P1, System);
        RunMaskBeforeAssignment("thread inside the limit", System, P0, P0 | P1, System);
    }
}
