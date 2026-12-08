/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The context GetThreadContext reports for a 32-bit thread under WoW64 that was created
 *              suspended and has not run yet: the selectors of the 32-bit environment (CS 0x23,
 *              DS, ES, GS and SS 0x2b, FS 0x53) and EFlags 0x202 (measured on Windows 10). A thread that
 *              ran and was suspended reads the same selectors.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#ifndef _WIN64

#define WOW64_CS 0x23
#define WOW64_DS 0x2B
#define WOW64_FS 0x53

static volatile LONG gReady, gStop;

static DWORD WINAPI Idle(LPVOID Param)
{
    return 0;
}

static DWORD WINAPI Spinner(LPVOID Param)
{
    InterlockedExchange(&gReady, 1);
    while (!gStop)
        YieldProcessor();
    return 0;
}

static void CheckSegments(const CONTEXT *Context, const char *What)
{
    ok(Context->SegCs == WOW64_CS, "%s: CS is 0x%lx\n", What, Context->SegCs);
    ok(Context->SegDs == WOW64_DS, "%s: DS is 0x%lx\n", What, Context->SegDs);
    ok(Context->SegEs == WOW64_DS, "%s: ES is 0x%lx\n", What, Context->SegEs);
    ok(Context->SegFs == WOW64_FS, "%s: FS is 0x%lx\n", What, Context->SegFs);
    ok(Context->SegGs == WOW64_DS, "%s: GS is 0x%lx\n", What, Context->SegGs);
    ok(Context->SegSs == WOW64_DS, "%s: SS is 0x%lx\n", What, Context->SegSs);
}

START_TEST(Wow64ThreadInitialContext)
{
    BOOL IsWow64 = FALSE;
    CONTEXT Context;
    HANDLE hThread;
    DWORD Id;
    int i;

    if (!IsWow64Process(GetCurrentProcess(), &IsWow64) || !IsWow64)
    {
        skip("The selectors checked here are those of a WoW64 process\n");
        return;
    }

    /* A thread that has not run yet */
    hThread = CreateThread(NULL, 0, Idle, NULL, CREATE_SUSPENDED, &Id);
    ok(hThread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (hThread)
    {
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS;
        ok(GetThreadContext(hThread, &Context), "GetThreadContext failed %lu\n", GetLastError());
        CheckSegments(&Context, "not started");
        ok(Context.EFlags == 0x202, "not started: EFlags is 0x%lx\n", Context.EFlags);

        ResumeThread(hThread);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }

    /* A thread that ran, then suspended */
    hThread = CreateThread(NULL, 0, Spinner, NULL, 0, &Id);
    ok(hThread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (hThread)
    {
        for (i = 0; i < 500 && !gReady; i++)
            Sleep(10);
        ok(gReady, "the thread did not start\n");
        ok(SuspendThread(hThread) == 0, "SuspendThread failed %lu\n", GetLastError());
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS;
        ok(GetThreadContext(hThread, &Context), "GetThreadContext failed %lu\n", GetLastError());
        CheckSegments(&Context, "started, then suspended");
        gStop = 1;
        ResumeThread(hThread);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
}

#else

START_TEST(Wow64ThreadInitialContext)
{
    skip("32-bit program under WoW64 only\n");
}

#endif
