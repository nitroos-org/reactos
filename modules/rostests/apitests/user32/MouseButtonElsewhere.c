/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The button state of a mouse move after the button was released over a window of another thread
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A button is pressed over a window of this thread, which does not capture the mouse, and released over a window of
 * another thread. The thread of the first window gets no message about the release. The next WM_MOUSEMOVE over that
 * window comes without the flag of the button ("MK_LBUTTON: The left mouse button is down", WM_MOUSEMOVE, Microsoft Learn),
 * and GetKeyState of the thread reads the button up. The moves that are made while the button is down have the flag, also
 * when the release waits behind them in the queue.
 */

#include "precomp.h"

#define WINDOW_W 200
#define WINDOW_H 200
#define FIRST_X  100
#define OTHER_X  400
#define WINDOW_Y 150

static HWND g_hFirst, g_hOther;
static HANDLE g_hReady;
static volatile LONG g_cOtherUps;
static UINT g_cMoves, g_cMovesWithButton, g_cUps;
static WPARAM g_fButton;

static LRESULT CALLBACK FirstProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_MOUSEMOVE)
    {
        g_cMoves++;
        if (wParam & g_fButton)
            g_cMovesWithButton++;
    }
    else if (uMsg == WM_LBUTTONUP || uMsg == WM_RBUTTONUP || uMsg == WM_MBUTTONUP)
    {
        g_cUps++;
        return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK OtherProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_LBUTTONUP || uMsg == WM_RBUTTONUP || uMsg == WM_MBUTTONUP)
    {
        InterlockedIncrement(&g_cOtherUps);
        return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static HWND MakeWindow(PCWSTR pszClass, WNDPROC pfn, INT x)
{
    WNDCLASSW Class = { 0 };

    Class.lpfnWndProc = pfn;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    Class.lpszClassName = pszClass;
    RegisterClassW(&Class);
    return CreateWindowExW(WS_EX_TOPMOST, pszClass, pszClass, WS_POPUP | WS_VISIBLE,
                           x, WINDOW_Y, WINDOW_W, WINDOW_H, NULL, NULL, Class.hInstance, NULL);
}

static DWORD WINAPI OtherThread(PVOID pParameter)
{
    MSG Msg;

    g_hOther = MakeWindow(L"MouseButtonElsewhereOther", OtherProc, OTHER_X);
    SetEvent(g_hReady);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    DestroyWindow(g_hOther);
    return 0;
}

static VOID Pump(DWORD dwMs)
{
    DWORD dwStart = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    } while (GetTickCount() - dwStart < dwMs);
}

static VOID Reset(VOID)
{
    g_cMoves = g_cMovesWithButton = g_cUps = 0;
}

static VOID TestButton(PCSTR pszName, DWORD fDown, DWORD fUp, WPARAM fButton, INT Vk)
{
    INT i, y = WINDOW_Y + WINDOW_H / 2;

    g_fButton = fButton;
    g_cOtherUps = 0;
    SetCursorPos(FIRST_X + 50, y);
    Pump(100);

    /* Pressed here, released there */
    Reset();
    mouse_event(fDown, 0, 0, 0, 0);
    Pump(100);
    ok(GetKeyState(Vk) < 0, "%s: the button does not read down after the press\n", pszName);
    SetCursorPos(FIRST_X + 60, y);
    Pump(100);
    ok(g_cMoves && g_cMoves == g_cMovesWithButton, "%s: button down: %u moves, %u with the flag\n",
       pszName, g_cMoves, g_cMovesWithButton);
    SetCursorPos(OTHER_X + 50, y);
    Pump(100);
    mouse_event(fUp, 0, 0, 0, 0);
    for (i = 0; i < 40 && !g_cOtherUps; i++)
        Pump(50);
    ok(g_cOtherUps == 1, "%s: the other window got %ld releases\n", pszName, g_cOtherUps);
    ok(g_cUps == 0, "%s: this window got %u releases\n", pszName, g_cUps);

    Reset();
    SetCursorPos(FIRST_X + 70, y);
    Pump(100);
    SetCursorPos(FIRST_X + 80, y);
    Pump(100);
    ok(g_cMoves != 0, "%s: no move after the release\n", pszName);
    ok(g_cMovesWithButton == 0, "%s: button up: %u of %u moves with the flag\n", pszName, g_cMovesWithButton, g_cMoves);
    ok(GetKeyState(Vk) >= 0, "%s: the button reads down after the release\n", pszName);

    /* A move that waits in front of the release in the queue still has the flag */
    mouse_event(fDown, 0, 0, 0, 0);
    Pump(100);
    Reset();
    SetCursorPos(FIRST_X + 90, y);
    mouse_event(fUp, 0, 0, 0, 0);
    Pump(100);
    ok(g_cUps == 1, "%s: this window got %u releases\n", pszName, g_cUps);
    ok(g_cMovesWithButton != 0, "%s: release queued: %u of %u moves with the flag\n",
       pszName, g_cMovesWithButton, g_cMoves);
    ok(GetKeyState(Vk) >= 0, "%s: the button reads down after its message\n", pszName);
}

START_TEST(MouseButtonElsewhere)
{
    POINT Old, Pt = { FIRST_X + 50, WINDOW_Y + WINDOW_H / 2 };
    HANDLE hThread;
    DWORD dwThread;

    if (GetSystemMetrics(SM_SWAPBUTTON))
    {
        skip("The mouse buttons are swapped\n");
        return;
    }

    GetCursorPos(&Old);
    g_hReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, OtherThread, NULL, 0, &dwThread);
    WaitForSingleObject(g_hReady, 10000);
    g_hFirst = MakeWindow(L"MouseButtonElsewhereFirst", FirstProc, FIRST_X);
    Pump(200);

    if (!g_hFirst || !g_hOther || WindowFromPoint(Pt) != g_hFirst)
    {
        skip("The windows cannot be used\n");
    }
    else
    {
        TestButton("left", MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, MK_LBUTTON, VK_LBUTTON);
        TestButton("right", MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, MK_RBUTTON, VK_RBUTTON);
        TestButton("middle", MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, MK_MBUTTON, VK_MBUTTON);
    }

    PostThreadMessageW(dwThread, WM_QUIT, 0, 0);
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    CloseHandle(g_hReady);
    DestroyWindow(g_hFirst);
    SetCursorPos(Old.x, Old.y);
}
