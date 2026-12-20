/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shell hook window notifications for the window changes that make or remove a task bar button:
 *              hiding a window reports it destroyed, showing it reports it created, style changes alone report
 *              nothing, giving a window an owner reports it destroyed (and clearing the owner reports nothing),
 *              and a visible WS_EX_APPWINDOW popup child window is reported created
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#ifndef HSHELL_WINDOWCREATED
#define HSHELL_WINDOWCREATED   1
#define HSHELL_WINDOWDESTROYED 2
#endif

#define MAX_EVENTS 256

static UINT g_uShellMsg;
static struct { WPARAM Kind; HWND hWnd; } g_Events[MAX_EVENTS];
static LONG g_nEvents;

static
LRESULT
CALLBACK
HookProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == g_uShellMsg && g_uShellMsg != 0)
    {
        if ((wParam == HSHELL_WINDOWCREATED || wParam == HSHELL_WINDOWDESTROYED) && g_nEvents < MAX_EVENTS)
        {
            g_Events[g_nEvents].Kind = wParam;
            g_Events[g_nEvents].hWnd = (HWND)lParam;
            g_nEvents++;
        }
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* Lets the posted notifications arrive */
static
VOID
Pump(VOID)
{
    MSG Msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    } while (GetTickCount() - Start < 300);
}

/* The number of notifications of the kind for the window since the mark */
static
LONG
Count(LONG Mark, WPARAM Kind, HWND hWnd)
{
    LONG i, n = 0;

    for (i = Mark; i < g_nEvents; i++)
    {
        if (g_Events[i].Kind == Kind && g_Events[i].hWnd == hWnd)
            n++;
    }
    return n;
}

static
HWND
MakeWindow(DWORD ExStyle, DWORD Style, HWND hWndParent)
{
    return CreateWindowExW(ExStyle, L"TaskButtonEventsClass", L"TaskButtonEvents", Style, 40, 40, 200, 120,
                           hWndParent, NULL, GetModuleHandleW(NULL), NULL);
}

START_TEST(TaskButtonEvents)
{
    WNDCLASSW Class = {0};
    HWND hwndHook, hwndMain, hwnd, hwndChild;
    LONG Mark;

    Class.lpfnWndProc = HookProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"TaskButtonEventsClass";
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    if (!RegisterClassW(&Class))
    {
        skip("RegisterClass failed: %lu\n", GetLastError());
        return;
    }

    g_uShellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    hwndHook = MakeWindow(0, WS_OVERLAPPEDWINDOW, NULL);
    ok(hwndHook != NULL, "no hook window: %lu\n", GetLastError());
    if (!hwndHook)
        return;
    if (!RegisterShellHookWindow(hwndHook))
    {
        skip("RegisterShellHookWindow failed: %lu\n", GetLastError());
        DestroyWindow(hwndHook);
        return;
    }

    hwndMain = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    hwnd = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    ok(hwndMain != NULL && hwnd != NULL, "the windows were not created: %lu\n", GetLastError());
    Pump();
    ok(Count(0, HSHELL_WINDOWCREATED, hwnd) == 1, "creation: %ld created\n", Count(0, HSHELL_WINDOWCREATED, hwnd));

    /* Hide: destroyed; show: created */
    Mark = g_nEvents;
    ShowWindow(hwnd, SW_HIDE);
    Pump();
    ok(Count(Mark, HSHELL_WINDOWDESTROYED, hwnd) == 1, "hide: %ld destroyed\n", Count(Mark, HSHELL_WINDOWDESTROYED, hwnd));
    ok(Count(Mark, HSHELL_WINDOWCREATED, hwnd) == 0, "hide: %ld created\n", Count(Mark, HSHELL_WINDOWCREATED, hwnd));

    Mark = g_nEvents;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Pump();
    ok(Count(Mark, HSHELL_WINDOWCREATED, hwnd) == 1, "show: %ld created\n", Count(Mark, HSHELL_WINDOWCREATED, hwnd));
    ok(Count(Mark, HSHELL_WINDOWDESTROYED, hwnd) == 0, "show: %ld destroyed\n", Count(Mark, HSHELL_WINDOWDESTROYED, hwnd));

    /* Style changes alone, also followed by SWP_FRAMECHANGED: nothing */
    Mark = g_nEvents;
    SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) & ~WS_EX_TOOLWINDOW);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    Pump();
    ok(Count(Mark, HSHELL_WINDOWCREATED, hwnd) == 0 && Count(Mark, HSHELL_WINDOWDESTROYED, hwnd) == 0,
       "tool window style set and cleared: %ld created, %ld destroyed\n",
       Count(Mark, HSHELL_WINDOWCREATED, hwnd), Count(Mark, HSHELL_WINDOWDESTROYED, hwnd));

    /* An owner given: destroyed; the owner cleared again: nothing */
    Mark = g_nEvents;
    SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)hwndMain);
    Pump();
    ok(GetWindow(hwnd, GW_OWNER) == hwndMain, "the owner was not set\n");
    ok(Count(Mark, HSHELL_WINDOWDESTROYED, hwnd) == 1, "owner set: %ld destroyed\n",
       Count(Mark, HSHELL_WINDOWDESTROYED, hwnd));

    Mark = g_nEvents;
    SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
    Pump();
    ok(Count(Mark, HSHELL_WINDOWCREATED, hwnd) == 0 && Count(Mark, HSHELL_WINDOWDESTROYED, hwnd) == 0,
       "owner cleared: %ld created, %ld destroyed\n",
       Count(Mark, HSHELL_WINDOWCREATED, hwnd), Count(Mark, HSHELL_WINDOWDESTROYED, hwnd));

    /* A visible popup child window with WS_EX_APPWINDOW: created, and destroyed with it */
    Mark = g_nEvents;
    hwndChild = MakeWindow(WS_EX_APPWINDOW, WS_CHILD | WS_POPUP | WS_CAPTION | WS_VISIBLE, hwndMain);
    ok(hwndChild != NULL, "no popup child: %lu\n", GetLastError());
    Pump();
    ok(Count(Mark, HSHELL_WINDOWCREATED, hwndChild) == 1, "popup child: %ld created\n",
       Count(Mark, HSHELL_WINDOWCREATED, hwndChild));
    Mark = g_nEvents;
    DestroyWindow(hwndChild);
    Pump();
    ok(Count(Mark, HSHELL_WINDOWDESTROYED, hwndChild) >= 1, "popup child destroyed: %ld destroyed\n",
       Count(Mark, HSHELL_WINDOWDESTROYED, hwndChild));

    DestroyWindow(hwnd);
    DestroyWindow(hwndMain);
    DeregisterShellHookWindow(hwndHook);
    DestroyWindow(hwndHook);
    UnregisterClassW(L"TaskButtonEventsClass", GetModuleHandleW(NULL));
}
