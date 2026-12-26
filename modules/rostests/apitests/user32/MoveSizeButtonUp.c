/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which move and size commands DefWindowProc starts while the left mouse button is up
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 ignores one of them: a move by the caption, SC_MOVE | HTCAPTION, also when it comes from a WM_NCLBUTTONDOWN
 * with HTCAPTION that the program sends itself. A size command with a border, a WM_NCLBUTTONDOWN on a border, and the
 * commands of the system menu start the loop, which Escape ends with the window where it was. With the button down the
 * move by the caption starts too, but only if it is down both for the thread and at this moment: not while the release
 * or the press is still in the queue of the thread.
 */

#include "precomp.h"

/* Where the button is down: for the thread, which has taken the press, and at this moment */
#define BUTTON_UP 0
#define THREAD_DOWN 1
#define SYSTEM_DOWN 2
#define BUTTON_DOWN (THREAD_DOWN | SYSTEM_DOWN)

static HWND g_hWnd;
static UINT g_cEnter, g_cExit;
static HANDLE g_hDone;
static volatile LONG g_cEscapes;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_ENTERSIZEMOVE)
        g_cEnter++;
    else if (uMsg == WM_EXITSIZEMOVE)
        g_cExit++;
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

/* Ends the loop: Escape until the call is back */
static DWORD WINAPI EscapeThread(PVOID pParameter)
{
    INPUT Input[2];
    UINT i;

    ZeroMemory(Input, sizeof(Input));
    Input[0].type = Input[1].type = INPUT_KEYBOARD;
    Input[0].ki.wVk = Input[1].ki.wVk = VK_ESCAPE;
    Input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    for (i = 0; i < 10 && WaitForSingleObject(g_hDone, 400) == WAIT_TIMEOUT; i++)
    {
        g_cEscapes++;
        SendInput(2, Input, sizeof(Input[0]));
    }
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

static VOID TestCommand(PCSTR pszWhat, UINT uMsg, WPARAM wParam, UINT Button, UINT cEnter)
{
    RECT rcBefore, rcAfter;
    HANDLE hThread;

    g_hWnd = CreateWindowExW(WS_EX_TOPMOST, L"MoveSizeButtonUp", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 400, 300,
                             NULL, NULL, NULL, NULL);
    ok(g_hWnd != NULL, "%s: CreateWindowExW failed: %lu\n", pszWhat, GetLastError());
    SetForegroundWindow(g_hWnd);
    SetCursorPos(400, 350);
    Pump(100);
    if (Button & THREAD_DOWN)
    {
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        Pump(50);
        if (!(Button & SYSTEM_DOWN))
        {
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
            Sleep(50);
        }
    }
    else if (Button & SYSTEM_DOWN)
    {
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        Sleep(50);
    }
    ok((GetKeyState(VK_LBUTTON) < 0) == !!(Button & THREAD_DOWN), "%s: the button is not %s for the thread\n", pszWhat,
       (Button & THREAD_DOWN) ? "down" : "up");
    ok((GetAsyncKeyState(VK_LBUTTON) < 0) == !!(Button & SYSTEM_DOWN), "%s: the button is not %s\n", pszWhat,
       (Button & SYSTEM_DOWN) ? "down" : "up");

    GetWindowRect(g_hWnd, &rcBefore);
    g_cEnter = g_cExit = 0;
    g_cEscapes = 0;
    ResetEvent(g_hDone);
    hThread = CreateThread(NULL, 0, EscapeThread, NULL, 0, NULL);
    ok(hThread != NULL, "%s: CreateThread failed: %lu\n", pszWhat, GetLastError());
    SendMessageW(g_hWnd, uMsg, wParam, MAKELPARAM(400, 215));
    SetEvent(g_hDone);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    GetWindowRect(g_hWnd, &rcAfter);
    /* ReactOS sends the two messages for SC_SIZE only after a key or the mouse has picked a border */
    todo_ros_if(wParam == SC_SIZE)
    ok(g_cEnter == cEnter, "%s: %u WM_ENTERSIZEMOVE, expected %u\n", pszWhat, g_cEnter, cEnter);
    todo_ros_if(wParam == SC_SIZE)
    ok(g_cExit == cEnter, "%s: %u WM_EXITSIZEMOVE, expected %u\n", pszWhat, g_cExit, cEnter);
    ok((g_cEscapes != 0) == (cEnter != 0), "%s: %ld times Escape before the call was back\n", pszWhat, g_cEscapes);
    ok(EqualRect(&rcBefore, &rcAfter), "%s: the window went from %s to %s\n", pszWhat, wine_dbgstr_rect(&rcBefore),
       wine_dbgstr_rect(&rcAfter));

    if (Button & SYSTEM_DOWN)
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    Pump(50);
    DestroyWindow(g_hWnd);
    Pump(20);
}

START_TEST(MoveSizeButtonUp)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"MoveSizeButtonUp";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());
    g_hDone = CreateEventW(NULL, TRUE, FALSE, NULL);

    TestCommand("SC_MOVE | HTCAPTION", WM_SYSCOMMAND, SC_MOVE | HTCAPTION, BUTTON_UP, 0);
    TestCommand("WM_NCLBUTTONDOWN HTCAPTION", WM_NCLBUTTONDOWN, HTCAPTION, BUTTON_UP, 0);
    TestCommand("SC_SIZE | WMSZ_RIGHT", WM_SYSCOMMAND, SC_SIZE | WMSZ_RIGHT, BUTTON_UP, 1);
    TestCommand("SC_SIZE | WMSZ_BOTTOMRIGHT", WM_SYSCOMMAND, SC_SIZE | WMSZ_BOTTOMRIGHT, BUTTON_UP, 1);
    TestCommand("WM_NCLBUTTONDOWN HTRIGHT", WM_NCLBUTTONDOWN, HTRIGHT, BUTTON_UP, 1);
    TestCommand("SC_MOVE", WM_SYSCOMMAND, SC_MOVE, BUTTON_UP, 1);
    TestCommand("SC_SIZE", WM_SYSCOMMAND, SC_SIZE, BUTTON_UP, 1);
    TestCommand("SC_MOVE | HTCAPTION, the button is down", WM_SYSCOMMAND, SC_MOVE | HTCAPTION, BUTTON_DOWN, 1);
    TestCommand("WM_NCLBUTTONDOWN HTCAPTION, the button is down", WM_NCLBUTTONDOWN, HTCAPTION, BUTTON_DOWN, 1);
    TestCommand("WM_NCLBUTTONDOWN HTCAPTION, the release is in the queue", WM_NCLBUTTONDOWN, HTCAPTION, THREAD_DOWN, 0);
    TestCommand("WM_NCLBUTTONDOWN HTCAPTION, the press is in the queue", WM_NCLBUTTONDOWN, HTCAPTION, SYSTEM_DOWN, 0);

    CloseHandle(g_hDone);
}
