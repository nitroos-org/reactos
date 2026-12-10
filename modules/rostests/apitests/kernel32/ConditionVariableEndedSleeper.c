/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Waking a condition variable whose sleeper has ended returns, and still wakes the others
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread that sleeps on a condition variable can end without waking up: TerminateThread, or the end of a
 * process, whose threads end before its DLLs are told (and those may then wake the condition variables they
 * own). WakeConditionVariable and WakeAllConditionVariable must return all the same, and wake the sleepers
 * that are still there. The wake runs in a thread of its own here, so that a wake that never returns is a
 * failure and not a hang of the test.
 */

#include "precomp.h"

#if DLL_EXPORT_VERSION >= 0x600 /* uses NT6 exports */

#define SETTLE_MS   300
#define WAKE_WAIT   10000

static CRITICAL_SECTION g_Cs;
/* The Rtl functions, which the kernel32 functions of the same names are */
static RTL_SRWLOCK g_Srw = RTL_SRWLOCK_INIT;
static RTL_CONDITION_VARIABLE g_Cv = RTL_CONDITION_VARIABLE_INIT;
static volatile LONG g_Woken;
static BOOL g_UseSrw;

static
DWORD
WINAPI
Sleeper(LPVOID Context)
{
    NTSTATUS Status;

    if (g_UseSrw)
    {
        RtlAcquireSRWLockExclusive(&g_Srw);
        Status = RtlSleepConditionVariableSRW(&g_Cv, &g_Srw, NULL, 0);
        RtlReleaseSRWLockExclusive(&g_Srw);
    }
    else
    {
        EnterCriticalSection(&g_Cs);
        Status = RtlSleepConditionVariableCS(&g_Cv, (PRTL_CRITICAL_SECTION)&g_Cs, NULL);
        LeaveCriticalSection(&g_Cs);
    }
    if (Status == STATUS_SUCCESS)
        InterlockedIncrement(&g_Woken);
    return 0;
}

static
DWORD
WINAPI
WakeOne(LPVOID Context)
{
    RtlWakeConditionVariable(&g_Cv);
    return 0;
}

static
DWORD
WINAPI
WakeAll(LPVOID Context)
{
    RtlWakeAllConditionVariable(&g_Cv);
    return 0;
}

/* Starts a sleeper and lets it reach its wait */
static
HANDLE
StartSleeper(void)
{
    HANDLE Thread = CreateThread(NULL, 0, Sleeper, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    Sleep(SETTLE_MS);
    return Thread;
}

/* Runs a wake in its own thread; TRUE when it returned in time */
static
BOOL
RunWake(LPTHREAD_START_ROUTINE Wake)
{
    HANDLE Thread = CreateThread(NULL, 0, Wake, NULL, 0, NULL);
    DWORD Result;

    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Thread)
        return FALSE;
    Result = WaitForSingleObject(Thread, WAKE_WAIT);
    /* a wake that does not return keeps its thread; the test goes on without it */
    CloseHandle(Thread);
    return (Result == WAIT_OBJECT_0);
}

static
void
EndSleeper(HANDLE Thread)
{
    ok(TerminateThread(Thread, 1), "TerminateThread failed with %lu\n", GetLastError());
    ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "the sleeper did not end\n");
}

static
void
TestEndedSleeper(BOOL UseSrw)
{
    HANDLE Ended, Live1, Live2;
    const char *Kind = UseSrw ? "SRW" : "CS";

    g_UseSrw = UseSrw;
    g_Woken = 0;

    /* WakeAll: the ended sleeper is first in line, two live ones follow it */
    Ended = StartSleeper();
    Live1 = StartSleeper();
    Live2 = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return with an ended sleeper first\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: the first live sleeper was not woken\n", Kind);
    ok(WaitForSingleObject(Live2, 5000) == WAIT_OBJECT_0, "%s: the second live sleeper was not woken\n", Kind);
    ok(g_Woken == 2, "%s: %ld sleepers woken, expected 2\n", Kind, g_Woken);
    CloseHandle(Ended);
    CloseHandle(Live1);
    CloseHandle(Live2);

    /* WakeAll with only an ended sleeper */
    g_Woken = 0;
    Ended = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return with only an ended sleeper\n", Kind);
    CloseHandle(Ended);

    /* Wake (one): the ended sleeper first; the wake returns and goes on to the live one */
    g_Woken = 0;
    Ended = StartSleeper();
    Live1 = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeOne), "%s: WakeConditionVariable did not return with an ended sleeper first\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0,
       "%s: the one wake was used up on the ended sleeper, the live one behind it was not woken\n", Kind);
    /* a live sleeper left asleep would disturb the next cases */
    if (WaitForSingleObject(Live1, 0) != WAIT_OBJECT_0)
        RunWake(WakeOne);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: the live sleeper was not woken\n", Kind);
    ok(g_Woken == 1, "%s: %ld sleepers woken, expected 1\n", Kind, g_Woken);
    CloseHandle(Ended);
    CloseHandle(Live1);

    /* Live sleepers alone are woken as before */
    g_Woken = 0;
    Live1 = StartSleeper();
    Live2 = StartSleeper();
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: live sleeper 1 was not woken\n", Kind);
    ok(WaitForSingleObject(Live2, 5000) == WAIT_OBJECT_0, "%s: live sleeper 2 was not woken\n", Kind);
    ok(g_Woken == 2, "%s: %ld sleepers woken, expected 2\n", Kind, g_Woken);
    CloseHandle(Live1);
    CloseHandle(Live2);
}

/* The ID of an ended sleeper is handed out again, to the thread that then wakes the variable */
static
void
TestReusedId(void)
{
    HANDLE Ended, Live, Waker = NULL;
    DWORD EndedId = 0, WakerId = 0, Result;
    int Attempt;

    g_UseSrw = FALSE;
    g_Woken = 0;
    Ended = CreateThread(NULL, 0, Sleeper, NULL, 0, &EndedId);
    ok(Ended != NULL, "CreateThread failed with %lu\n", GetLastError());
    Sleep(SETTLE_MS);
    Live = StartSleeper();
    EndSleeper(Ended);
    /* Nothing refers to the ended thread any more: its ID is free */
    CloseHandle(Ended);

    for (Attempt = 0; Attempt < 5000; Attempt++)
    {
        Waker = CreateThread(NULL, 0, WakeAll, NULL, CREATE_SUSPENDED, &WakerId);
        ok(Waker != NULL, "CreateThread failed with %lu\n", GetLastError());
        if (!Waker || WakerId == EndedId)
            break;
        TerminateThread(Waker, 0);
        WaitForSingleObject(Waker, 5000);
        CloseHandle(Waker);
        Waker = NULL;
    }
    if (!Waker)
    {
        skip("The ID %lu of the ended sleeper was not handed out again\n", EndedId);
        RunWake(WakeAll);
    }
    else
    {
        ResumeThread(Waker);
        Result = WaitForSingleObject(Waker, WAKE_WAIT);
        ok(Result == WAIT_OBJECT_0, "WakeAllConditionVariable in the thread %lu, the ID of the ended sleeper, did not return\n",
           WakerId);
        CloseHandle(Waker);
    }
    ok(WaitForSingleObject(Live, 5000) == WAIT_OBJECT_0, "the live sleeper was not woken\n");
    ok(g_Woken == 1, "%ld sleepers woken, expected 1\n", g_Woken);
    CloseHandle(Live);
}

START_TEST(ConditionVariableEndedSleeper)
{
    InitializeCriticalSection(&g_Cs);
    TestEndedSleeper(FALSE);
    TestEndedSleeper(TRUE);
    TestReusedId();
}

#else

START_TEST(ConditionVariableEndedSleeper)
{
    skip("Test needs NT6 exports\n");
}

#endif
