/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateWindowExW when the window is destroyed in its own creation hook or in a message of its creation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The thread destroys the window that is being made (and unregisters the class in the modes 1 to 3) inside the WH_CBT hook at
 * HCBT_CREATEWND, in WM_GETMINMAXINFO, in WM_NCCREATE, in WM_NCCALCSIZE, in WM_CREATE and, for a child window, in WM_SIZE. The
 * creation goes on with a window that is gone if it does not look again. The row asserts that no window is returned, that the
 * process is alive, that the class name can be used again, and the last error of every mode as it was measured on Windows 10
 * (see the table at the check).
 */

#include "precomp.h"

static const WCHAR g_Class[] = L"HookEndClass";
static int g_Mode;           /* 1: the hook returns 0, 2: WM_GETMINMAXINFO, 3: the hook returns 1, 4: WM_NCCREATE (TRUE), 5: WM_NCCALCSIZE,
                                6: WM_NCCREATE (FALSE), 7: WM_CREATE (0), 8: WM_CREATE (-1); modes 10 to 14 are 4, 7, 5, 6 and WM_SIZE (0) for a child window;
                                15: WM_NCCALCSIZE for a WS_CHILD|WS_POPUP window, 16: for a WS_POPUP window, 17: WM_MOVE (0) for a child window */
static HWND g_Parent;
static int g_Ended;
static BOOL g_Unregistered;

static LRESULT CALLBACK EndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static const int ChildMode[] = { 4, 7, 5, 6, 9, 5, 5, 11 };
    int m = g_Mode >= 10 ? ChildMode[g_Mode - 10] : g_Mode;  /* the child modes act as the mode they stand for */

    if (g_Ended)
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    if ((m == 2 && uMsg == WM_GETMINMAXINFO) || ((m == 4 || m == 6) && uMsg == WM_NCCREATE) ||
        (m == 5 && uMsg == WM_NCCALCSIZE) || (m == 11 && uMsg == WM_MOVE) || ((m == 7 || m == 8) && uMsg == WM_CREATE) || (m == 9 && uMsg == WM_SIZE))
    {
        g_Ended++;
        DestroyWindow(hwnd);
        /* the class is unregistered only in the modes 1 to 3: the others are measured without it */
        if (g_Mode <= 3)
            g_Unregistered = UnregisterClassW(g_Class, GetModuleHandleW(NULL));
        if (m == 4)
            return TRUE;
        if (m == 6)
            return FALSE;
        if (m == 8)
            return -1;
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK CbtProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND && (g_Mode == 1 || g_Mode == 3) && !g_Ended)
    {
        g_Ended++;
        DestroyWindow((HWND)wParam);
        g_Unregistered = UnregisterClassW(g_Class, GetModuleHandleW(NULL));
        if (g_Mode == 3)
            return 1;
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static BOOL RegisterIt(void)
{
    WNDCLASSEXW wc;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = EndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = g_Class;
    return RegisterClassExW(&wc) != 0;
}

static void RunCase(int Mode)
{
    HINSTANCE hInst = GetModuleHandleW(NULL);
    HHOOK hook = NULL;
    HWND hwnd;
    DWORD Error;

    ok(RegisterIt(), "RegisterClassEx failed: %lu\n", GetLastError());
    g_Mode = Mode;
    g_Ended = 0;
    g_Unregistered = FALSE;
    if (Mode == 1 || Mode == 3)
    {
        hook = SetWindowsHookExW(WH_CBT, CbtProc, NULL, GetCurrentThreadId());
        ok(hook != NULL, "SetWindowsHookEx failed: %lu\n", GetLastError());
    }
    if (Mode >= 10)
    {
        g_Parent = CreateWindowExW(0, L"STATIC", L"parent", WS_POPUP, 0, 0, 200, 200, NULL, NULL, hInst, NULL);
        ok(g_Parent != NULL, "no parent window: %lu\n", GetLastError());
    }
    SetLastError(0xdeadbeef);
    /* WS_OVERLAPPED with a frame: WM_GETMINMAXINFO is sent for windows that are not popups or children */
    if (Mode == 16)
        hwnd = CreateWindowExW(0, g_Class, L"x", WS_POPUP, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    else if (Mode == 15)
        hwnd = CreateWindowExW(0, g_Class, L"x", WS_CHILD | WS_POPUP, 0, 0, 100, 100, g_Parent, NULL, hInst, NULL);
    else if (Mode >= 10)
        hwnd = CreateWindowExW(0, g_Class, L"x", WS_CHILD, 0, 0, 100, 100, g_Parent, NULL, hInst, NULL);
    else
        hwnd = CreateWindowExW(0, g_Class, L"x", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    Error = GetLastError();
    trace("mode %d: window %p, error %lu, ended %d, class unregistered %d\n", Mode, hwnd, Error, g_Ended, g_Unregistered);
    ok(g_Ended == 1, "the window was ended %d times\n", g_Ended);
    /* measured on Windows 10 (the window is destroyed by its own procedure or hook, the creation gives NULL): the hook that returns 0 and
       WM_GETMINMAXINFO ERROR_INVALID_PARAMETER, the hook that returns 1 ERROR_INVALID_HANDLE, WM_NCCREATE that returns TRUE 87 (top and
       child), WM_NCCREATE that returns FALSE and WM_CREATE that returns 0 or -1 ERROR_INVALID_WINDOW_HANDLE (1400), WM_NCCALCSIZE
       the error 0 (top) and the error as it was (child), WM_SIZE (child; a top-level window that is not visible gets none while
       it is made) and WM_MOVE (child) the error as it was; a window with WS_POPUP destroyed in WM_NCCALCSIZE (modes 15 and 16) is not
       measured and keeps ERROR_INVALID_PARAMETER, as before */
    {
        DWORD Want;

        switch (Mode)
        {
        case 3: Want = ERROR_INVALID_HANDLE; break;
        case 6: case 7: case 8: case 11: case 13: Want = ERROR_INVALID_WINDOW_HANDLE; break;
        case 5: Want = 0; break;
        case 12: case 14: case 17: Want = 0xdeadbeef; break;
        default: Want = ERROR_INVALID_PARAMETER; break;
        }
        ok(hwnd == NULL && Error == Want, "mode %d: result %p, last error %lu, expected %lu\n", Mode, hwnd, Error, Want);
    }
    ok(hwnd == NULL || !IsWindow(hwnd), "CreateWindowEx gave a usable window: %p\n", hwnd);
    if (hook)
        UnhookWindowsHookEx(hook);
    if (g_Parent)
    {
        DestroyWindow(g_Parent);
        g_Parent = NULL;
    }
    g_Mode = 0;
    if (hwnd && IsWindow(hwnd))
        DestroyWindow(hwnd);

    /* the class name is free again and a creation works */
    if (!g_Unregistered)
        UnregisterClassW(g_Class, hInst);
    ok(RegisterIt(), "RegisterClassEx again failed: %lu\n", GetLastError());
    hwnd = CreateWindowExW(0, g_Class, L"y", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    ok(hwnd != NULL, "no window after the case: %lu\n", GetLastError());
    if (hwnd)
        DestroyWindow(hwnd);
    UnregisterClassW(g_Class, hInst);
}

START_TEST(CreateWindowHookEnd)
{
    RunCase(1);
    RunCase(2);
    RunCase(3);
    RunCase(4);
    RunCase(5);
    RunCase(6);
    RunCase(7);
    RunCase(8);
    RunCase(10);
    RunCase(11);
    RunCase(12);
    RunCase(13);
    RunCase(14);
    RunCase(15);
    RunCase(16);
    RunCase(17);
}
