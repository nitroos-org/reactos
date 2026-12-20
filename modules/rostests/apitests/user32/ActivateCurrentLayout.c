/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Activating the keyboard layout that is already the thread's layout
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * ActivateKeyboardLayout with the current layout returns that layout and sends no WM_INPUTLANGCHANGE, with or
 * without KLF_SETFORPROCESS. DefWindowProc answers WM_INPUTLANGCHANGEREQUEST for the current layout with 0 and
 * no WM_INPUTLANGCHANGE follows, whether the request is sent, posted or DefWindowProc is called directly.
 * The checks need only the focus window of the thread, not injected keys, so they run in the whole list.
 */

#include "precomp.h"

static int g_changes, g_requests;

static LRESULT CALLBACK CurProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_INPUTLANGCHANGE:
            g_changes++;
            break;
        case WM_INPUTLANGCHANGEREQUEST:
            g_requests++;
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
        Sleep(5);
    }
}

START_TEST(ActivateCurrentLayout)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HKL hkl, ret;
    LRESULT lres;
    DWORD start = GetTickCount();
    int i;

    wc.lpfnWndProc = CurProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ActivateCurrentLayoutClass";
    ok(RegisterClassW(&wc), "RegisterClass failed %lu\n", GetLastError());

    hwnd = CreateWindowW(wc.lpszClassName, L"cur", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 200, 100,
                         NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindow failed %lu\n", GetLastError());
    if (!hwnd)
        return;

    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    Pump(100);
    if (GetFocus() != hwnd)
    {
        skip("the test window has no focus\n");
        goto done;
    }

    hkl = GetKeyboardLayout(0);
    ok(hkl != NULL, "no current layout\n");

    for (i = 0; i < 2; i++)
    {
        UINT flags = i ? KLF_SETFORPROCESS : 0;

        g_changes = g_requests = 0;
        SetLastError(0xdeadbeef);
        ret = ActivateKeyboardLayout(hkl, flags);
        ok(ret == hkl, "flags %x: returned %p, expected %p\n", flags, ret, hkl);
        ok(GetLastError() == 0xdeadbeef || GetLastError() == 0, "flags %x: error %lu\n", flags, GetLastError());
        Pump(50);
        ok(g_changes == 0, "flags %x: %d WM_INPUTLANGCHANGE\n", flags, g_changes);
        ok(g_requests == 0, "flags %x: %d requests\n", flags, g_requests);
        ok(GetKeyboardLayout(0) == hkl, "flags %x: the layout changed to %p\n", flags, GetKeyboardLayout(0));
    }

    for (i = 0; i < 2; i++)
    {
        WPARAM wp = i;

        g_changes = g_requests = 0;
        lres = SendMessageW(hwnd, WM_INPUTLANGCHANGEREQUEST, wp, (LPARAM)hkl);
        Pump(50);
        ok(g_requests == 1, "wParam %Iu: the procedure saw %d requests\n", wp, g_requests);
        ok(lres == 0, "wParam %Iu: SendMessage returned %Id\n", wp, lres);
        ok(g_changes == 0, "wParam %Iu: %d WM_INPUTLANGCHANGE after SendMessage\n", wp, g_changes);
    }

    g_changes = g_requests = 0;
    ok(PostMessageW(hwnd, WM_INPUTLANGCHANGEREQUEST, 1, (LPARAM)hkl), "PostMessage failed\n");
    Pump(100);
    ok(g_requests == 1, "posted: the procedure saw %d requests\n", g_requests);
    ok(g_changes == 0, "%d WM_INPUTLANGCHANGE after PostMessage\n", g_changes);

    g_changes = g_requests = 0;
    lres = DefWindowProcW(hwnd, WM_INPUTLANGCHANGEREQUEST, 1, (LPARAM)hkl);
    Pump(50);
    ok(lres == 0, "DefWindowProc returned %Id\n", lres);
    ok(g_changes == 0, "%d WM_INPUTLANGCHANGE after DefWindowProc\n", g_changes);
    ok(GetKeyboardLayout(0) == hkl, "the layout changed to %p\n", GetKeyboardLayout(0));

done:
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    trace("ActivateCurrentLayout: %lu ms\n", GetTickCount() - start);
}
