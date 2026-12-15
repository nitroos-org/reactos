/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Out-of-context WinEvents queued for a hook thread that does not read its queue are limited
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An out-of-context WinEvent hook is called from the message loop of the thread that set it: each event waits in that
 * thread's queue. A thread that does not read its queue holds at most EVENT_LIMIT of them; what comes after is not
 * queued for it, and NotifyWinEvent leaves ERROR_NOT_ENOUGH_QUOTA. Once it reads its queue, it gets the events again. Posted
 * messages have their own limit: the thread still takes them. The row raises a fixed number of events (the limit and EXTRA
 * more) with app-defined event ids, for a hook of this process only. All of it was measured on Windows 10 (22H2).
 */

#include "precomp.h"

#define EVENT_LIMIT     10000           /* Windows 10, measured: per hook thread, all of its hooks together */
#define EXTRA           1000
#define EV_FIRST        0xA000          /* EVENT_AIA_START: application-defined */

static volatile LONG g_got, g_first, g_last, g_order_breaks;
static HANDLE g_ready, g_pump, g_stop;
static DWORD g_hook_tid;

static void CALLBACK OnEvent(HWINEVENTHOOK hook, DWORD ev, HWND hwnd, LONG obj, LONG child, DWORD tid, DWORD ms)
{
    if (ev != EV_FIRST) return;
    if (g_last && child != g_last + 1) g_order_breaks++;
    if (!g_first) g_first = child;
    g_last = child;
    g_got++;
}

static void reset(void) { g_got = g_first = g_last = g_order_breaks = 0; }

/* the hook thread: pumps while g_pump is set; otherwise only waits (does not read its queue) */
static DWORD WINAPI HookThread(PVOID unused)
{
    HWINEVENTHOOK hook;
    MSG msg;
    HANDLE waits[2];

    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    hook = SetWinEventHook(EV_FIRST, EV_FIRST, NULL, OnEvent, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    ok(hook != NULL, "SetWinEventHook: %lu\n", GetLastError());
    SetEvent(g_ready);
    waits[0] = g_stop; waits[1] = g_pump;
    for (;;)
    {
        /* not pumping: a plain wait, the queue is not read */
        if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0) break;
        while (WaitForSingleObject(g_pump, 0) == WAIT_OBJECT_0)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            if (WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) goto out;
            MsgWaitForMultipleObjects(1, &g_stop, FALSE, 20, QS_ALLINPUT);
        }
    }
out:
    if (hook) UnhookWinEvent(hook);
    return 0;
}

static void Send(HWND hwnd, LONG first, LONG count)
{
    LONG i;
    for (i = 0; i < count; i++) NotifyWinEvent(EV_FIRST, hwnd, OBJID_CLIENT, first + i);
}

/* lets the hook thread pump until no event came for 500 ms (at most 20 s) */
static LONG PumpUntilQuiet(void)
{
    LONG before;
    DWORD start = GetTickCount();

    SetEvent(g_pump);
    do
    {
        before = g_got;
        Sleep(500);
    } while (g_got != before && GetTickCount() - start < 20000);
    return g_got;
}

START_TEST(WinEventQueueLimit)
{
    HANDLE thread;
    HWND hwnd;
    DWORD start;

    hwnd = CreateWindowExW(0, L"STATIC", L"WinEventQueueLimit", 0, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx: %lu\n", GetLastError());
    g_ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_pump = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, HookThread, NULL, 0, &g_hook_tid);
    ok(WaitForSingleObject(g_ready, 10000) == WAIT_OBJECT_0, "the hook thread did not start\n");

    /* Q1: a hook that reads its queue gets every event, in order */
    reset();
    SetEvent(g_pump);
    Send(hwnd, 1, 100);
    start = GetTickCount();
    while (g_got < 100 && GetTickCount() - start < 10000) Sleep(20);
    PumpUntilQuiet();
    ok(g_got == 100 && g_first == 1 && g_last == 100 && !g_order_breaks, "Q1: got %ld (first %ld last %ld, %ld out of order)\n",
       g_got, g_first, g_last, g_order_breaks);
    ResetEvent(g_pump);
    Sleep(100);     /* the thread is in its plain wait again */

    /* Q2: a hook that does not read its queue: of EVENT_LIMIT + EXTRA events, the first EVENT_LIMIT are queued */
    reset();
    start = GetTickCount();
    SetLastError(0xdeadbeef);
    Send(hwnd, 1, EVENT_LIMIT);
    ok(GetLastError() == 0xdeadbeef, "Q2: up to the limit the last error is %lu\n", GetLastError());
    Send(hwnd, EVENT_LIMIT + 1, EXTRA);
    ok(GetLastError() == ERROR_NOT_ENOUGH_QUOTA, "Q2: past the limit the last error is %lu\n", GetLastError());
    trace("Q2: %d events sent in %lu ms\n", EVENT_LIMIT + EXTRA, GetTickCount() - start);
    /* the queue still takes a posted message: it has a limit of its own */
    ok(PostThreadMessageW(g_hook_tid, WM_APP, 0, 0), "Q2: PostThreadMessage to the hook thread: %lu\n", GetLastError());
    PumpUntilQuiet();
    ok(g_got == EVENT_LIMIT, "Q2: got %ld of %d, expected the limit %d\n", g_got, EVENT_LIMIT + EXTRA, EVENT_LIMIT);
    ok(g_first == 1 && g_last == EVENT_LIMIT && !g_order_breaks, "Q2: first %ld last %ld, %ld out of order\n", g_first, g_last,
       g_order_breaks);

    /* Q3: after it read its queue, it gets events again */
    reset();
    Send(hwnd, 1, 100);
    start = GetTickCount();
    while (g_got < 100 && GetTickCount() - start < 10000) Sleep(20);
    PumpUntilQuiet();
    ok(g_got == 100 && g_first == 1 && g_last == 100, "Q3: got %ld (first %ld last %ld)\n", g_got, g_first, g_last);

    SetEvent(g_stop);
    ok(WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0, "the hook thread did not end\n");
    CloseHandle(thread);
    CloseHandle(g_ready); CloseHandle(g_pump); CloseHandle(g_stop);
    DestroyWindow(hwnd);
}
