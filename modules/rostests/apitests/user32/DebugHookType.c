/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The hook type a WH_DEBUG hook passes to CallNextHookEx: with the type it was given the next
 *              debug hook is called with the record; with a value that is no hook type it is not called
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DHT_CLASS   L"DebugHookTypeTest"
#define DHT_MSG     (WM_APP + 77)
#define DHT_WPARAM  0x1357
#define DHT_FILTER  0x2468      /* the code of the message filter call */

/* What the outer debug hook passes on as the hook type for the calls of this test */
typedef enum { AsGiven, LowHalfOnly, HighBitsSet, NoHookType, NegativeNoHookType } TYPE_MODE;

static HWND g_Window;
static TYPE_MODE g_Mode;
static LONG g_OuterWndProc, g_OuterFilter;      /* calls of the outer debug hook for the two events of the test */
static LONG g_InnerWndProc, g_InnerFilter;      /* calls of the inner one */
static LONG g_InnerWrongRecord;

static BOOL IsTestWndProcCall(WPARAM wParam, LPARAM lParam)
{
    DEBUGHOOKINFO *Info = (DEBUGHOOKINFO *)lParam;
    CWPSTRUCT *Cwp;

    if ((INT)wParam != WH_CALLWNDPROC || !Info || !Info->lParam)
        return FALSE;
    Cwp = (CWPSTRUCT *)Info->lParam;
    return Cwp->message == DHT_MSG && Cwp->hwnd == g_Window;
}

static BOOL IsTestFilterCall(WPARAM wParam, LPARAM lParam)
{
    DEBUGHOOKINFO *Info = (DEBUGHOOKINFO *)lParam;

    return (INT)wParam == WH_MSGFILTER && Info && Info->code == DHT_FILTER;
}

static LRESULT CALLBACK InnerDebug(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HC_ACTION)
    {
        if (IsTestWndProcCall(wParam, lParam))
        {
            CWPSTRUCT *Cwp = (CWPSTRUCT *)((DEBUGHOOKINFO *)lParam)->lParam;

            InterlockedIncrement(&g_InnerWndProc);
            if (Cwp->wParam != DHT_WPARAM)
                InterlockedIncrement(&g_InnerWrongRecord);
        }
        else if (IsTestFilterCall(wParam, lParam))
        {
            MSG *Msg = (MSG *)((DEBUGHOOKINFO *)lParam)->lParam;

            InterlockedIncrement(&g_InnerFilter);
            if (!Msg || Msg->message != DHT_MSG || Msg->wParam != DHT_WPARAM)
                InterlockedIncrement(&g_InnerWrongRecord);
        }
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK OuterDebug(int Code, WPARAM wParam, LPARAM lParam)
{
    BOOL WndProcCall = (Code == HC_ACTION) && IsTestWndProcCall(wParam, lParam);
    BOOL FilterCall = (Code == HC_ACTION) && IsTestFilterCall(wParam, lParam);
    WPARAM Type = wParam;

    if (WndProcCall) InterlockedIncrement(&g_OuterWndProc);
    if (FilterCall) InterlockedIncrement(&g_OuterFilter);

    /* The record passed on is always the one this hook was given: memory of this process */
    if (WndProcCall || FilterCall)
    {
        switch (g_Mode)
        {
            case AsGiven:
                break;
            case LowHalfOnly:
                Type = (WPARAM)(ULONG)(INT)wParam;
                break;
            case HighBitsSet:
#ifdef _WIN64
                Type = (WPARAM)(ULONG)(INT)wParam | ((WPARAM)1 << 32);
#endif
                break;
            case NoHookType:
                Type = 1000;
                break;
            case NegativeNoHookType:
                Type = (WPARAM)(LONG_PTR)-100;
                break;
        }
    }
    return CallNextHookEx(NULL, Code, Type, lParam);
}

static LRESULT CALLBACK PassOn(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

/* One window message and one message filter call with the outer hook in the given mode */
static void Run(TYPE_MODE Mode, BOOL ExpectInner, const char *What)
{
    MSG Msg = { g_Window, DHT_MSG, DHT_WPARAM, 0 };

    g_Mode = Mode;
    g_OuterWndProc = g_OuterFilter = g_InnerWndProc = g_InnerFilter = g_InnerWrongRecord = 0;

    SendMessageW(g_Window, DHT_MSG, DHT_WPARAM, 0);
    CallMsgFilterW(&Msg, DHT_FILTER);
    g_Mode = AsGiven;

    ok(g_OuterWndProc == 1, "%s: the first debug hook was called %ld times for the window message\n", What, g_OuterWndProc);
    ok(g_OuterFilter == 1, "%s: the first debug hook was called %ld times for the message filter\n", What, g_OuterFilter);
    if (ExpectInner)
    {
        ok(g_InnerWndProc == 1, "%s: the next debug hook was called %ld times for the window message\n", What, g_InnerWndProc);
        ok(g_InnerFilter == 1, "%s: the next debug hook was called %ld times for the message filter\n", What, g_InnerFilter);
        ok(g_InnerWrongRecord == 0, "%s: the next debug hook got %ld wrong records\n", What, g_InnerWrongRecord);
    }
    else
    {
        ok(g_InnerWndProc == 0 && g_InnerFilter == 0, "%s: the next debug hook was called (%ld, %ld)\n",
           What, g_InnerWndProc, g_InnerFilter);
    }
}

START_TEST(DebugHookType)
{
    WNDCLASSW wc = { 0 };
    HHOOK Hooks[4];
    DWORD Tid = GetCurrentThreadId();
    BOOL Wow64 = FALSE;
    int i;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = DHT_CLASS;
    RegisterClassW(&wc);
    g_Window = CreateWindowExW(0, DHT_CLASS, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    ok(g_Window != NULL, "No window\n");
    if (!g_Window)
        return;
    IsWow64Process(GetCurrentProcess(), &Wow64);

    /* The hooks installed last run first */
    Hooks[0] = SetWindowsHookExW(WH_CALLWNDPROC, PassOn, NULL, Tid);
    Hooks[1] = SetWindowsHookExW(WH_MSGFILTER, PassOn, NULL, Tid);
    Hooks[2] = SetWindowsHookExW(WH_DEBUG, InnerDebug, NULL, Tid);
    Hooks[3] = SetWindowsHookExW(WH_DEBUG, OuterDebug, NULL, Tid);
    for (i = 0; i < 4; i++)
        ok(Hooks[i] != NULL, "Hook %d not set, error %lu\n", i, GetLastError());

    if (Wow64)
    {
        /* The records of CallNextHookEx of a WH_DEBUG hook do not go through the 32-bit layer yet */
        skip("32-bit program on a 64-bit system\n");
    }
    else
    {
        Run(AsGiven, TRUE, "type as given");
        /* The type as a 32-bit value: a negative type then has an empty upper half in a 64-bit program */
        Run(LowHalfOnly, TRUE, "type as 32 bits");
#ifdef _WIN64
        Run(HighBitsSet, FALSE, "type with upper bits set");
#endif
        Run(NoHookType, FALSE, "a number that is no hook type");
        Run(NegativeNoHookType, FALSE, "a negative number that is no hook type");
        Run(AsGiven, TRUE, "type as given, again");
    }

    for (i = 0; i < 4; i++)
        if (Hooks[i]) UnhookWindowsHookEx(Hooks[i]);
    DestroyWindow(g_Window);
    UnregisterClassW(DHT_CLASS, wc.hInstance);
}
