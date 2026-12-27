/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the lParam of a key message is a 32-bit value
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static void CheckKey(HWND hwnd, BYTE vk, UINT message)
{
    MSG msg;
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < 2000)
    {
        if (!PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
            continue;
        }
        if (msg.hwnd != hwnd || msg.message != message || msg.wParam != vk)
            continue;

        ok((ULONG_PTR)msg.lParam == (ULONG)msg.lParam, "message 0x%x: lParam %p\n", message, (void *)msg.lParam);
        ok(((ULONG)msg.lParam & 0xC0000000) == (message == WM_KEYUP ? 0xC0000000 : 0),
           "message 0x%x: lParam %p\n", message, (void *)msg.lParam);
        return;
    }
    skip("message 0x%x did not arrive\n", message);
}

START_TEST(KeyMessageLParam)
{
    HWND hwnd;
    MSG msg;

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"KeyMessageLParam", WS_POPUP | WS_VISIBLE,
                           0, 0, 100, 100, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed %lu\n", GetLastError());
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);

    if (GetFocus() != hwnd || GetForegroundWindow() != hwnd)
    {
        skip("the window did not get the keyboard\n");
        DestroyWindow(hwnd);
        return;
    }

    keybd_event(VK_F24, 0, 0, 0);
    CheckKey(hwnd, VK_F24, WM_KEYDOWN);
    keybd_event(VK_F24, 0, KEYEVENTF_KEYUP, 0);
    CheckKey(hwnd, VK_F24, WM_KEYUP);

    DestroyWindow(hwnd);
}
