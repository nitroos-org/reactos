/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         The layout toggle keys with a single keyboard layout installed
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Ctrl+Shift and Left Alt+Shift are the keys that switch the keyboard layout. With one layout installed there is
 * nothing to switch to: the focus window must not be asked to activate the layout that is already active. A program
 * that answers such a request with DefWindowProc activates that layout for the process, the activation sends
 * WM_INPUTLANGCHANGE to the focus window, and a window procedure that passes that message on the same way runs
 * until the stack is gone.
 */

#include "precomp.h"

static int g_requests, g_changes, g_keys;
static HKL g_lastRequest;

static LRESULT CALLBACK ToggleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_INPUTLANGCHANGEREQUEST:
            g_requests++;
            g_lastRequest = (HKL)lp;
            return 0;
        case WM_INPUTLANGCHANGE:
            g_changes++;
            break;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU)
                g_keys++;
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static void Combo(BYTE first, BYTE second)
{
    keybd_event(first, 0, 0, 0);
    keybd_event(second, 0, 0, 0);
    Pump(100);
    keybd_event(second, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(first, 0, KEYEVENTF_KEYUP, 0);
    Pump(400);
}

START_TEST(LayoutToggleSingle)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    UINT nLayouts;
    int i;
    static const struct { BYTE first, second; const char *name; } combos[] =
    {
        { VK_LCONTROL, VK_LSHIFT, "Ctrl+Shift" },
        { VK_LMENU,    VK_LSHIFT, "Left Alt+Shift" },
    };

    nLayouts = GetKeyboardLayoutList(0, NULL);
    if (nLayouts != 1)
    {
        skip("%u keyboard layouts installed, the test needs exactly one\n", nLayouts);
        return;
    }

    wc.lpfnWndProc = ToggleProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"LayoutToggleSingleClass";
    ok(RegisterClassW(&wc), "RegisterClass failed %lu\n", GetLastError());

    hwnd = CreateWindowW(wc.lpszClassName, L"toggle", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 200, 100,
                         NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindow failed %lu\n", GetLastError());
    if (!hwnd)
        return;

    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    Pump(300);

    for (i = 0; i < _countof(combos); i++)
    {
        g_requests = g_changes = g_keys = 0;
        Combo(combos[i].first, combos[i].second);
        if (!g_keys)
        {
            skip("%s: the window did not get the keys (no input focus here)\n", combos[i].name);
            continue;
        }
        ok(g_requests == 0, "%s with one layout: %d layout change requests (last %p)\n",
           combos[i].name, g_requests, g_lastRequest);
        ok(g_changes == 0, "%s with one layout: %d WM_INPUTLANGCHANGE\n", combos[i].name, g_changes);
    }

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
