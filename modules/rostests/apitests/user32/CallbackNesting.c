/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How deep window procedure and hook callbacks may nest in one thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A WH_CALLWNDPROC hook of the thread calls SetWindowPos on the thread's window from inside WM_WINDOWPOSCHANGING, so
 * every level sends the next WM_WINDOWPOSCHANGING, which calls the hook again: one more nested callback from the
 * kernel to user mode per level, down to a fixed depth. Applications nest like this (a window procedure that moves
 * its window while it is being moved): 31 levels must all run. A much deeper chain ends quietly: the innermost
 * callback is left out, SetWindowPos still returns TRUE, and the thread goes on normally.
 *
 * Two threads that send a message back and forth (the window procedure of each sends the next one to the other
 * thread's window) nest the same way, half the levels in each thread. Windows 10 ends such a chain after 63 levels
 * (32 + 31): the innermost SendMessageW returns 0 and every outer one returns normally. At least as many levels must
 * run here, with the same clean end, and both threads must be usable afterwards.
 */

#include "precomp.h"

#define CN_CLASS        L"CallbackNestingClass"
#define CN_ECHO         (WM_APP + 9)
#define CN_XNEST        (WM_APP + 10)
#define CN_DEEP         256
#define CN_MUST_REACH   31
#define CN_X_MUST_REACH 63

/* The cross-thread chain: the two windows, its depth and what happened */
static HWND g_XWnd[2];
static volatile LONG g_XTarget, g_XLevel, g_XMax, g_XFail, g_XFailLevel;
static volatile LRESULT g_XFailRet;
static HANDLE g_XReady;

/* State of the running chain; the chains of the two threads run one after the other */
static HWND g_Wnd;
static HHOOK g_Hook;
static int g_Target, g_Level, g_Max, g_Fail, g_X;
static BOOL g_Active;

static LRESULT CALLBACK NestHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION && g_Active)
    {
        CWPSTRUCT *Cwp = (CWPSTRUCT *)lParam;

        if (Cwp->hwnd == g_Wnd && Cwp->message == WM_WINDOWPOSCHANGING)
        {
            g_Level++;
            if (g_Level > g_Max)
                g_Max = g_Level;
            if (g_Level < g_Target)
            {
                /* The position really changes, so the message is sent each time */
                g_X ^= 1;
                if (!SetWindowPos(g_Wnd, NULL, 40 + g_X, 40, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
                    g_Fail++;
            }
            g_Level--;
        }
    }
    return CallNextHookEx(g_Hook, Code, wParam, lParam);
}

static LRESULT CALLBACK NestProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == CN_ECHO)
        return wParam + 1;
    if (Msg == CN_XNEST)
    {
        /* One level of the cross-thread chain: send the next level to the other thread's window */
        HWND Other = (hWnd == g_XWnd[0]) ? g_XWnd[1] : g_XWnd[0];
        LRESULT Ret;

        g_XLevel++;
        if (g_XLevel > g_XMax)
            g_XMax = g_XLevel;
        if (g_XLevel < g_XTarget)
        {
            Ret = SendMessageW(Other, CN_XNEST, 0, 0);
            if (Ret != 1)
            {
                if (!g_XFail)
                {
                    g_XFailLevel = g_XLevel;
                    g_XFailRet = Ret;
                }
                g_XFail++;
            }
        }
        g_XLevel--;
        return 1;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* Runs one cross-thread chain down to Target levels; returns what the outermost SendMessageW returned */
static LRESULT RunCrossChain(int Target)
{
    g_XTarget = Target;
    g_XLevel = g_XMax = g_XFail = g_XFailLevel = 0;
    g_XFailRet = 0;
    return SendMessageW(g_XWnd[0], CN_XNEST, 0, 0);
}

/* The other thread of the cross-thread chain: one window and a message loop */
static DWORD WINAPI CrossThread(PVOID Param)
{
    MSG Msg;

    g_XWnd[1] = CreateWindowExW(0, CN_CLASS, L"CallbackNesting B", WS_OVERLAPPEDWINDOW, 360, 40, 300, 200,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(g_XReady);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    if (g_XWnd[1])
        DestroyWindow(g_XWnd[1]);
    return 0;
}

static void RunCross(void)
{
    HANDLE Thread;
    DWORD ThreadId;
    LRESULT Outer;

    g_XWnd[0] = CreateWindowExW(0, CN_CLASS, L"CallbackNesting A", WS_OVERLAPPEDWINDOW, 40, 40, 300, 200,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_XWnd[0] != NULL, "cross-thread: CreateWindowExW failed: %lu\n", GetLastError());
    g_XReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, CrossThread, NULL, 0, &ThreadId);
    ok(Thread != NULL, "cross-thread: CreateThread failed: %lu\n", GetLastError());
    if (!g_XWnd[0] || !Thread || !g_XReady)
        goto Cleanup;
    ok(WaitForSingleObject(g_XReady, 30000) == WAIT_OBJECT_0, "cross-thread: the second thread did not start\n");
    ok(g_XWnd[1] != NULL, "cross-thread: the second window was not made\n");
    if (!g_XWnd[1])
        goto Cleanup;

    /* A chain of 31 levels runs completely */
    Outer = RunCrossChain(CN_MUST_REACH);
    ok(g_XMax == CN_MUST_REACH && Outer == 1 && g_XFail == 0,
       "cross-thread: depth %d: %ld levels, outer result %Id, %ld nested sends failed\n",
       CN_MUST_REACH, g_XMax, Outer, g_XFail);

    /* A much deeper chain ends after at least as many levels as on Windows: the innermost send returns 0 */
    Outer = RunCrossChain(CN_DEEP);
    trace("cross-thread: a chain of %d levels ended after %ld\n", CN_DEEP, g_XMax);
    ok(g_XMax >= CN_X_MUST_REACH && g_XMax < CN_DEEP, "cross-thread: depth %d: %ld levels\n", CN_DEEP, g_XMax);
    ok(Outer == 1, "cross-thread: depth %d: the outer SendMessageW returned %Id\n", CN_DEEP, Outer);
    ok(g_XFail == 1 && g_XFailLevel == g_XMax && g_XFailRet == 0,
       "cross-thread: depth %d: %ld nested sends failed, the first at level %ld (deepest %ld) with %Id\n",
       CN_DEEP, g_XFail, g_XFailLevel, g_XMax, g_XFailRet);

    /* Both threads are still usable: message round trips and a new chain work */
    ok(SendMessageW(g_XWnd[0], CN_ECHO, 41, 0) == 42, "cross-thread: the first window did not answer\n");
    ok(SendMessageW(g_XWnd[1], CN_ECHO, 41, 0) == 42, "cross-thread: the second window did not answer\n");
    Outer = RunCrossChain(8);
    ok(g_XMax == 8 && Outer == 1 && g_XFail == 0,
       "cross-thread: chain after the deep one: %ld levels, outer result %Id, %ld nested sends failed\n",
       g_XMax, Outer, g_XFail);

Cleanup:
    if (Thread)
    {
        PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
        ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "cross-thread: the second thread did not end\n");
        CloseHandle(Thread);
    }
    if (g_XReady)
        CloseHandle(g_XReady);
    if (g_XWnd[0])
        DestroyWindow(g_XWnd[0]);
    g_XWnd[0] = g_XWnd[1] = NULL;
}

/* Runs one chain down to Target levels; returns the deepest level whose hook ran */
static int RunChain(int Target, BOOL *OuterOk)
{
    g_Target = Target;
    g_Level = g_Max = g_Fail = 0;
    g_X ^= 1;
    g_Active = TRUE;
    *OuterOk = SetWindowPos(g_Wnd, NULL, 40 + g_X, 40, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_Active = FALSE;
    return g_Max;
}

/* The checks, in the calling thread (Who names it in the messages) */
static void RunAll(const char *Who)
{
    static const int Depths[] = { 8, 16, 24, CN_MUST_REACH };
    BOOL OuterOk;
    int i, Reached;

    g_Wnd = CreateWindowExW(0, CN_CLASS, L"CallbackNesting", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 300, 200,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_Wnd != NULL, "%s: CreateWindowExW failed: %lu\n", Who, GetLastError());
    if (!g_Wnd)
        return;
    g_Hook = SetWindowsHookExW(WH_CALLWNDPROC, NestHook, NULL, GetCurrentThreadId());
    ok(g_Hook != NULL, "%s: SetWindowsHookExW failed: %lu\n", Who, GetLastError());
    if (!g_Hook)
    {
        DestroyWindow(g_Wnd);
        return;
    }

    /* Every level of these chains runs */
    for (i = 0; i < ARRAYSIZE(Depths); i++)
    {
        Reached = RunChain(Depths[i], &OuterOk);
        ok(Reached == Depths[i], "%s: depth %d: the hook ran %d levels deep\n", Who, Depths[i], Reached);
        ok(OuterOk, "%s: depth %d: SetWindowPos failed\n", Who, Depths[i]);
        ok(g_Fail == 0, "%s: depth %d: %d nested SetWindowPos calls failed\n", Who, Depths[i], g_Fail);
    }

    /* A much deeper chain ends quietly somewhere below: the calls still succeed */
    Reached = RunChain(CN_DEEP, &OuterOk);
    trace("%s: a chain of %d levels ended after %d\n", Who, CN_DEEP, Reached);
    ok(Reached >= CN_MUST_REACH && Reached < CN_DEEP, "%s: depth %d: the hook ran %d levels deep\n",
       Who, CN_DEEP, Reached);
    ok(OuterOk, "%s: depth %d: SetWindowPos failed\n", Who, CN_DEEP);
    ok(g_Fail == 0, "%s: depth %d: %d nested SetWindowPos calls failed\n", Who, CN_DEEP, g_Fail);

    /* The thread is still usable: a message round trip and a new chain work */
    ok(SendMessageW(g_Wnd, CN_ECHO, 41, 0) == 42, "%s: the window procedure did not answer\n", Who);
    Reached = RunChain(8, &OuterOk);
    ok(Reached == 8 && OuterOk, "%s: chain after the deep one: %d levels, SetWindowPos %d\n", Who, Reached, OuterOk);

    UnhookWindowsHookEx(g_Hook);
    DestroyWindow(g_Wnd);
    g_Hook = NULL;
    g_Wnd = NULL;
}

static DWORD WINAPI SecondThread(PVOID Param)
{
    /* A new thread: its kernel stack becomes a GUI thread's stack at its first window call */
    RunAll("second thread");
    return 0;
}

START_TEST(CallbackNesting)
{
    WNDCLASSW Class = { 0 };
    HANDLE Thread;

#ifdef _M_IX86
    BOOL Wow64 = FALSE;

    /* The GUI kernel stack was made larger for 64-bit kernels only; a 32-bit program under WoW64 is checked */
    if (!IsWow64Process(GetCurrentProcess(), &Wow64) || !Wow64)
    {
        skip("Native 32-bit kernel: its GUI kernel stack is not checked here\n");
        return;
    }
#endif

    Class.lpfnWndProc = NestProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = CN_CLASS;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    RunAll("main thread");

    Thread = CreateThread(NULL, 0, SecondThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the second thread did not end\n");
        CloseHandle(Thread);
    }

    RunCross();

    UnregisterClassW(CN_CLASS, GetModuleHandleW(NULL));
}
