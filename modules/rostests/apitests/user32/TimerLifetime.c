/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lifetime of window timers: creation while the timers run, timers of a window that is gone, timers
 *              set on the windows of a thread that is ending
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not measured on Windows: these are robustness tests of win32k (the system must keep running) plus one observable
 * (no WM_SYSTIMER names a window after it is destroyed). Verify on the reference before relying on more.
 *
 * TIMERLIFETIME_SECONDS (environment) sets the duration of each stress part (default 2).
 */

#include "precomp.h"

static DWORD g_Seconds = 2;
static volatile LONG g_Stop;

static HWND CreateTestWindow(VOID)
{
    return CreateWindowExW(0, L"STATIC", L"TimerLifetime", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static VOID Spin(DWORD Ms)
{
    DWORD Start = GetTickCount();
    while (GetTickCount() - Start < Ms)
        YieldProcessor();
}

/* Keeps the processor of the timer thread busy at a higher priority in bursts, so that the thread is preempted at
   random points of SetTimer/KillTimer while the raw input thread walks the timer list every 10 ms */
static DWORD WINAPI Preemptor(LPVOID Param)
{
    DWORD n = 0;

    while (!g_Stop)
    {
        Sleep(1);
        Spin(n++ % 25);
    }
    return 0;
}

/* Part 1: timers are created and killed in a tight loop under preemption (a timer must never be seen by the timer
   walk before it is complete) */
static DWORD WINAPI PublishWorker(LPVOID Param)
{
    HWND Window = CreateTestWindow();
    LONG_PTR Loops = 0;
    UINT_PTR Id;

    if (!Window)
        return 0;
    while (!g_Stop)
    {
        SetTimer(Window, 1 + (Loops & 7), 10, NULL);
        Id = SetTimer(NULL, 0, 10, NULL);
        KillTimer(Window, 1 + (Loops & 7));
        if (Id)
            KillTimer(NULL, Id);
        Loops++;
    }
    DestroyWindow(Window);
    return (DWORD)Loops;
}

static VOID TestPublish(VOID)
{
    HANDLE Threads[2];
    DWORD Loops = 0;

    g_Stop = 0;
    Threads[0] = CreateThread(NULL, 0, PublishWorker, NULL, CREATE_SUSPENDED, NULL);
    Threads[1] = CreateThread(NULL, 0, Preemptor, NULL, CREATE_SUSPENDED, NULL);
    ok(Threads[0] != NULL && Threads[1] != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Threads[0] || !Threads[1])
        return;
    /* Both on one processor, the preemptor above the worker */
    SetThreadAffinityMask(Threads[0], 1);
    SetThreadAffinityMask(Threads[1], 1);
    SetThreadPriority(Threads[1], THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread(Threads[0]);
    ResumeThread(Threads[1]);
    WaitForSingleObject(Threads[0], g_Seconds * 1000);
    g_Stop = 1;
    ok(WaitForMultipleObjects(2, Threads, TRUE, 30000) == WAIT_OBJECT_0, "threads did not end\n");
    GetExitCodeThread(Threads[0], &Loops);
    ok(Loops > 0, "no SetTimer/KillTimer loop ran\n");
    trace("publish: %lu loops in %lu s\n", Loops, g_Seconds);
    CloseHandle(Threads[0]);
    CloseHandle(Threads[1]);
}

/* Part 2: a flash timer this thread set on a window of another thread must go with the window */
static HWND g_FlashWindow;
static HANDLE g_FlashCreated, g_FlashDestroy;

static DWORD WINAPI FlashOwner(LPVOID Param)
{
    MSG Msg;

    g_FlashWindow = CreateTestWindow();
    SetEvent(g_FlashCreated);
    while (MsgWaitForMultipleObjects(1, &g_FlashDestroy, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    DestroyWindow(g_FlashWindow);
    return 0;
}

/* Counts (and removes without dispatching) WM_SYSTIMER messages for Window during Ms milliseconds */
static LONG CountSysTimers(HWND Window, DWORD Ms)
{
    DWORD Start = GetTickCount();
    LONG Count = 0;
    MSG Msg;

    while (GetTickCount() - Start < Ms)
    {
        /* Any handle: a timer that outlived its window posts what the freed window memory holds */
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_SYSTIMER && (Msg.hwnd == Window || !IsWindow(Msg.hwnd)))
                Count++;
        }
        Sleep(5);
    }
    return Count;
}

static VOID TestFlashTimerOfDestroyedWindow(VOID)
{
    FLASHWINFO Info = { sizeof(Info) };
    HANDLE Thread;
    LONG Before, After;
    MSG Msg;

    g_FlashCreated = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_FlashDestroy = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, FlashOwner, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;
    WaitForSingleObject(g_FlashCreated, INFINITE);
    ok(g_FlashWindow != NULL, "no window\n");

    PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE); /* this thread's queue */
    Info.hwnd = g_FlashWindow;
    Info.dwFlags = FLASHW_ALL | FLASHW_TIMER;
    Info.uCount = 0;
    Info.dwTimeout = 10;
    FlashWindowEx(&Info);

    Before = CountSysTimers(g_FlashWindow, 300);
    SetEvent(g_FlashDestroy);
    WaitForSingleObject(Thread, INFINITE);
    ok(!IsWindow(g_FlashWindow), "window still there\n");
    CountSysTimers(g_FlashWindow, 50); /* posted before the destroy */
    After = CountSysTimers(g_FlashWindow, 300);
    trace("flash: %ld WM_SYSTIMER before the destroy, %ld after\n", Before, After);
    if (Before == 0)
        skip("the flash timer did not run on this thread\n");
    ok(After == 0, "%ld WM_SYSTIMER for the destroyed window %p\n", After, g_FlashWindow);
    CloseHandle(Thread);
    CloseHandle(g_FlashCreated);
    CloseHandle(g_FlashDestroy);
}

/* Part 3: timers set on the window of a thread while that thread ends without destroying it */
static volatile HWND g_ExitWindow;

static DWORD WINAPI ExitOwner(LPVOID Param)
{
    MSG Msg;

    g_ExitWindow = CreateTestWindow();
    PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE);
    Spin((DWORD)(ULONG_PTR)Param);
    return 0; /* the window goes with the thread */
}

static DWORD WINAPI ExitSetter(LPVOID Param)
{
    LONG Rounds = (LONG)(ULONG_PTR)Param, i;
    HANDLE Thread;
    HWND Window;

    for (i = 0; i < Rounds && !g_Stop; i++)
    {
        g_ExitWindow = NULL;
        Thread = CreateThread(NULL, 0, ExitOwner, (LPVOID)(ULONG_PTR)(i % 3), 0, NULL);
        if (!Thread)
            break;
        while (!(Window = g_ExitWindow) && WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT)
            YieldProcessor();
        /* SetTimer with a handle that is no longer valid makes a window-less timer here (not measured on
           Windows): stop at the first sign of that, or this thread collects window-less timers */
        while (Window && WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT && IsWindow(Window))
        {
            SetTimer(Window, 1, 10, NULL);
            SetTimer(Window, 2, 10, NULL);
            SwitchToThread();
        }
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
    }
    return (DWORD)i;
}

static VOID TestTimersOfEndingThread(VOID)
{
    HANDLE Threads[2];
    DWORD Rounds = 0, Start;

    g_Stop = 0;
    Threads[0] = CreateThread(NULL, 0, ExitSetter, (LPVOID)(ULONG_PTR)100000, CREATE_SUSPENDED, NULL);
    Threads[1] = CreateThread(NULL, 0, Preemptor, NULL, CREATE_SUSPENDED, NULL);
    if (!Threads[0] || !Threads[1])
    {
        ok(0, "CreateThread failed: %lu\n", GetLastError());
        return;
    }
    SetThreadAffinityMask(Threads[1], 1);
    SetThreadPriority(Threads[1], THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread(Threads[0]);
    ResumeThread(Threads[1]);
    Start = GetTickCount();
    while (GetTickCount() - Start < g_Seconds * 1000 && WaitForSingleObject(Threads[0], 100) == WAIT_TIMEOUT);
    g_Stop = 1;
    ok(WaitForMultipleObjects(2, Threads, TRUE, 30000) == WAIT_OBJECT_0, "threads did not end\n");
    GetExitCodeThread(Threads[0], &Rounds);
    ok(Rounds > 0, "no round ran\n");
    trace("ending thread: %lu rounds\n", Rounds);
    CloseHandle(Threads[0]);
    CloseHandle(Threads[1]);
}

START_TEST(TimerLifetime)
{
    WCHAR Value[16];

    if (GetEnvironmentVariableW(L"TIMERLIFETIME_SECONDS", Value, _countof(Value)))
        g_Seconds = max(1, wcstoul(Value, NULL, 10));

    TestFlashTimerOfDestroyedWindow();
    TestTimersOfEndingThread();
    TestPublish();
}
