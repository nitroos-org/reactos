/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A thread that destroyed a hidden window still activates its next window and takes the foreground like a
 *              thread that did not; SetWindowLong(GWL_STYLE) when
 *              WM_STYLECHANGING minimizes the window or takes WS_CHILD out of the new style (traced only)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations of the first part are ours. The two WM_STYLECHANGING cases are not measured on Windows: their
 * results are traced, not asserted.
 */

#include "precomp.h"

static const WCHAR g_Class[] = L"StyleChangingStateClass";
static int g_Mode;

#define MODE_NONE 0
#define MODE_MINIMIZE 1
#define MODE_DROP_CHILD 2

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_STYLECHANGING && wParam == GWL_STYLE)
    {
        STYLESTRUCT *pStyle = (STYLESTRUCT *)lParam;
        int Mode = g_Mode;

        g_Mode = MODE_NONE;
        if (Mode == MODE_MINIMIZE)
            ShowWindow(hwnd, SW_MINIMIZE);
        else if (Mode == MODE_DROP_CHILD)
            pStyle->styleNew &= ~WS_CHILD;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND MakeWindow(DWORD Style, HMENU hMenu)
{
    return CreateWindowExW(0, g_Class, L"state", Style, 10, 10, 200, 150, NULL, hMenu, GetModuleHandleW(NULL), NULL);
}

static void Pump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

/* A new thread: destroying a window that was never shown, then hiding and destroying a shown one, leaves the thread
   able to activate the next window it shows */
static DWORD WINAPI CountThread(PVOID Param)
{
    HWND hwnd;
    int i;

    UNREFERENCED_PARAMETER(Param);
    for (i = 0; i < 3; i++)
    {
        hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, NULL);
        ok(hwnd != NULL, "hidden window %d: CreateWindowExW failed: %lu\n", i, GetLastError());
        if (hwnd)
            ok(DestroyWindow(hwnd), "hidden window %d: DestroyWindow failed: %lu\n", i, GetLastError());
    }
    hwnd = MakeWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    ok(hwnd != NULL, "shown window: CreateWindowExW failed: %lu\n", GetLastError());
    if (hwnd)
    {
        ShowWindow(hwnd, SW_HIDE);
        ok(!IsWindowVisible(hwnd), "the window is still visible\n");
        ok(DestroyWindow(hwnd), "shown window: DestroyWindow failed: %lu\n", GetLastError());
    }

    hwnd = MakeWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    ok(hwnd != NULL, "last window: CreateWindowExW failed: %lu\n", GetLastError());
    if (hwnd)
    {
        Pump();
        SetActiveWindow(hwnd);
        ok(GetActiveWindow() == hwnd, "active window %p, expected %p\n", GetActiveWindow(), hwnd);
        trace("foreground is the last window: %d\n", GetForegroundWindow() == hwnd);
        ok(DestroyWindow(hwnd), "last window: DestroyWindow failed: %lu\n", GetLastError());
    }
    return 0;
}

/* Two threads that differ only in one hidden window created and destroyed first run the same sequence: activate an
   own hidden window, the main thread takes the foreground back, activate a second own hidden window. Both must end
   the same way, whatever that is. */
static HWND g_hwndMain;
static HANDLE g_hStepDone, g_hGo;

typedef struct _ACTIVATION_RESULT
{
    int Foreground; /* 0 the second window, 1 the main window, 2 another window or none */
    BOOL Active;    /* the second window is the active window */
} ACTIVATION_RESULT;

static DWORD WINAPI ActivationThread(PVOID Param)
{
    ACTIVATION_RESULT *Result = Param;
    HWND hwnd1, hwnd2, hwndFg;

    if (Result->Foreground)
        DestroyWindow(MakeWindow(WS_OVERLAPPEDWINDOW, NULL));
    hwnd1 = MakeWindow(WS_OVERLAPPEDWINDOW, NULL);
    hwnd2 = MakeWindow(WS_OVERLAPPEDWINDOW, NULL);
    SetActiveWindow(hwnd1);
    SetEvent(g_hStepDone);
    WaitForSingleObject(g_hGo, 10000);
    SetActiveWindow(hwnd2);
    hwndFg = GetForegroundWindow();
    Result->Foreground = hwndFg == hwnd2 ? 0 : hwndFg == g_hwndMain ? 1 : 2;
    Result->Active = GetActiveWindow() == hwnd2;
    DestroyWindow(hwnd1);
    DestroyWindow(hwnd2);
    return 0;
}

static void WaitPumping(HANDLE hObject)
{
    while (MsgWaitForMultipleObjects(1, &hObject, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        Pump();
}

static BOOL RunActivation(BOOL HiddenFirst, ACTIVATION_RESULT *Result)
{
    HANDLE hThread;
    BOOL MainForeground;

    SetForegroundWindow(g_hwndMain);
    Pump();
    if (GetForegroundWindow() != g_hwndMain)
        return FALSE;
    ResetEvent(g_hStepDone);
    ResetEvent(g_hGo);
    Result->Foreground = HiddenFirst;
    hThread = CreateThread(NULL, 0, ActivationThread, Result, 0, NULL);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!hThread)
        return FALSE;
    WaitPumping(g_hStepDone);
    SetForegroundWindow(g_hwndMain);
    Pump();
    MainForeground = GetForegroundWindow() == g_hwndMain;
    SetEvent(g_hGo);
    WaitPumping(hThread);
    CloseHandle(hThread);
    return MainForeground;
}

static void TestEqualActivation(void)
{
    ACTIVATION_RESULT Plain, Hidden;

    g_hStepDone = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_hGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_hwndMain = MakeWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    ok(g_hwndMain != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (g_hwndMain && RunActivation(FALSE, &Plain) && RunActivation(TRUE, &Hidden))
    {
        ok(Plain.Foreground == Hidden.Foreground, "foreground after the second activation: %d without, %d with a destroyed hidden window\n",
           Plain.Foreground, Hidden.Foreground);
        ok(Plain.Active == Hidden.Active, "second window active: %d without, %d with a destroyed hidden window\n",
           Plain.Active, Hidden.Active);
    }
    else
    {
        skip("the main window could not take the foreground\n");
    }
    if (g_hwndMain)
        DestroyWindow(g_hwndMain);
    CloseHandle(g_hStepDone);
    CloseHandle(g_hGo);
}

static void TestStyleChanging(void)
{
    HWND hwnd;
    HMENU hMenu;
    RECT rcBefore, rcAfter;

    /* WM_STYLECHANGING minimizes the window while the new style has no WS_MINIMIZE */
    hwnd = MakeWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (hwnd)
    {
        g_Mode = MODE_MINIMIZE;
        SetWindowLongW(hwnd, GWL_STYLE, GetWindowLongW(hwnd, GWL_STYLE) & ~WS_MINIMIZE);
        trace("minimized in WM_STYLECHANGING: IsIconic %d, WS_MINIMIZE in the style %d\n",
              IsIconic(hwnd), (GetWindowLongW(hwnd, GWL_STYLE) & WS_MINIMIZE) != 0);
        DestroyWindow(hwnd);
    }

    /* a top-level window with a menu; SetWindowLong asks for WS_CHILD and WM_STYLECHANGING takes it out again */
    hMenu = CreateMenu();
    AppendMenuW(hMenu, MF_STRING, 1, L"&File");
    hwnd = MakeWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMenu);
    ok(hwnd != NULL, "CreateWindowExW with a menu failed: %lu\n", GetLastError());
    if (hwnd)
    {
        GetClientRect(hwnd, &rcBefore);
        g_Mode = MODE_DROP_CHILD;
        SetWindowLongW(hwnd, GWL_STYLE, GetWindowLongW(hwnd, GWL_STYLE) | WS_CHILD);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        GetClientRect(hwnd, &rcAfter);
        ok(!(GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD), "the window became a child\n");
        trace("WS_CHILD taken out in WM_STYLECHANGING: GetMenu is the menu %d, client height %ld before, %ld after\n",
              GetMenu(hwnd) == hMenu, rcBefore.bottom, rcAfter.bottom);
        DestroyWindow(hwnd);
    }
    else
    {
        DestroyMenu(hMenu);
    }
}

START_TEST(StyleChangingState)
{
    WNDCLASSW wc = { 0 };
    HANDLE hThread;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = g_Class;
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hThread = CreateThread(NULL, 0, CountThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (hThread)
    {
        ok(WaitForSingleObject(hThread, 20000) == WAIT_OBJECT_0, "the thread did not end\n");
        CloseHandle(hThread);
    }

    TestEqualActivation();
    TestStyleChanging();
    UnregisterClassW(g_Class, GetModuleHandleW(NULL));
}
