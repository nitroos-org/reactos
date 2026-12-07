/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Timers created while the system's timer pass runs often in between (SetTimer/KillTimer under preemption)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The system's timer pass (raw input thread, every 10 ms) walks the timer list without the window manager's lock.
 * A thread that creates timers in a loop is preempted again and again by a time-critical thread that spins for
 * 25 ms each time it wakes up (all on one processor), so the timer pass runs at least twice while the creating
 * thread waits wherever it was stopped, also inside SetTimer. Then the timers must still work: the window timer
 * and a window-less timer with a procedure fire, and KillTimer removes what SetTimer made.
 */

#include "precomp.h"

#define RUN_MS   20000
#define SPIN_MS  25

static volatile LONG g_Stop;
static LONG g_Spins;
static LONG g_Ticks;

static VOID CALLBACK TickProc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    InterlockedIncrement(&g_Ticks);
}

static DWORD WINAPI Spinner(PVOID Param)
{
    DWORD Start;

    SetThreadAffinityMask(GetCurrentThread(), 1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    while (!g_Stop)
    {
        Sleep(1);
        Start = GetTickCount();
        while (GetTickCount() - Start < SPIN_MS && !g_Stop)
            YieldProcessor();
        InterlockedIncrement(&g_Spins);
    }
    return 0;
}

/* Pump the queue of this thread for Ms milliseconds and count WM_TIMER of the window's timer Id */
static LONG Pump(HWND Window, UINT_PTR Id, DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    LONG Count = 0;
    MSG Msg;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        if (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_TIMER && Msg.hwnd == Window && Msg.wParam == Id)
                Count++;
            DispatchMessageW(&Msg);
        }
        else
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    return Count;
}

START_TEST(TimerPublishRace)
{
    HWND Window;
    HANDLE Thread;
    DWORD Start, Loops = 0, Failures = 0;
    UINT_PTR Id, Ret;
    LONG Count;
    MSG Msg;

    Window = CreateWindowExW(0, L"STATIC", L"TimerPublishRace", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window)
        return;

    SetThreadAffinityMask(GetCurrentThread(), 1);
    Thread = CreateThread(NULL, 0, Spinner, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
    {
        DestroyWindow(Window);
        return;
    }

    Start = GetTickCount();
    while (GetTickCount() - Start < RUN_MS)
    {
        /* A new window timer (10 ms), a new window-less timer, both removed again */
        Ret = SetTimer(Window, 7, 10, NULL);
        if (Ret != 7)
            Failures++;
        Id = SetTimer(NULL, 0, 10, TickProc);
        if (Id == 0)
            Failures++;
        if (!KillTimer(Window, 7))
            Failures++;
        if (Id && !KillTimer(NULL, Id))
            Failures++;
        Loops++;
        if ((Loops & 63) == 0)
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
    }

    g_Stop = 1;
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);

    ok(Failures == 0, "%lu of %lu SetTimer/KillTimer calls failed\n", Failures, Loops);
    ok(Loops > 1000, "only %lu loops\n", Loops);
    ok(g_Spins > 50, "only %ld spins of the preempting thread\n", g_Spins);
    trace("%lu loops, %ld spins\n", Loops, g_Spins);

    /* Timers still work afterwards */
    Ret = SetTimer(Window, 9, 20, NULL);
    ok(Ret == 9, "SetTimer returned %Iu\n", Ret);
    Count = Pump(Window, 9, 1000);
    ok(Count >= 5, "the window timer fired %ld times in 1 s\n", Count);
    ok(KillTimer(Window, 9), "KillTimer failed: %lu\n", GetLastError());

    g_Ticks = 0;
    Id = SetTimer(NULL, 0, 20, TickProc);
    ok(Id != 0, "SetTimer (window-less) failed: %lu\n", GetLastError());
    Pump(NULL, 0, 1000);
    ok(g_Ticks >= 5, "the window-less timer procedure ran %ld times in 1 s\n", g_Ticks);
    ok(KillTimer(NULL, Id), "KillTimer (window-less) failed: %lu\n", GetLastError());

    DestroyWindow(Window);
}
