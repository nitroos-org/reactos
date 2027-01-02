/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for SetScrollInfo and EnableScrollBar with the desktop window and a message-only window
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static UINT g_cPaint;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hDC = BeginPaint(hWnd, &ps);

        ok(hDC != NULL, "BeginPaint failed\n");
        EndPaint(hWnd, &ps);
        g_cPaint++;
        return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void Test_Refused(const char *Name, HWND hWnd)
{
    SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 10, 20, 0 };
    INT i, Pos;
    BOOL Ret;

    for (i = 0; i < 3; i++)
    {
        Pos = SetScrollInfo(hWnd, SB_VERT, &si, TRUE);
        ok(Pos == 0, "%s: SetScrollInfo returned %d\n", Name, Pos);
        Ret = EnableScrollBar(hWnd, SB_BOTH, ESB_DISABLE_BOTH);
        ok(Ret == FALSE, "%s: EnableScrollBar returned %d\n", Name, Ret);
        ok(IsWindow(hWnd), "%s: no window any more\n", Name);
    }
}

START_TEST(ScrollDesktopWindow)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd, hMessage, hDesktop = GetDesktopWindow();
    HINSTANCE hInst = GetModuleHandleW(NULL);
    RECT rc;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ScrollDesktopWindow";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    Test_Refused("desktop", hDesktop);

    hMessage = CreateWindowExW(0, L"ScrollDesktopWindow", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, hInst, NULL);
    ok(hMessage != NULL, "No message-only window, error %lu\n", GetLastError());
    if (hMessage)
    {
        /* The parent of all message-only windows */
        HWND hRoot = GetAncestor(hMessage, GA_PARENT);

        ok(hRoot != NULL && hRoot != hDesktop, "The parent is %p\n", hRoot);
        if (hRoot && hRoot != hDesktop)
            Test_Refused("parent of the message-only windows", hRoot);
        ok(DestroyWindow(hMessage), "DestroyWindow failed, error %lu\n", GetLastError());
    }

    /* The desktop goes on working */
    ok(GetDesktopWindow() == hDesktop && GetWindowRect(hDesktop, &rc) && !IsRectEmpty(&rc), "The desktop window is gone\n");
    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"ScrollDesktopWindow", L"", WS_POPUP | WS_VISIBLE, 50, 50, 100, 100,
                           NULL, NULL, hInst, NULL);
    ok(hWnd != NULL, "No window, error %lu\n", GetLastError());
    if (hWnd)
    {
        ok(GetAncestor(hWnd, GA_PARENT) == hDesktop, "The parent is not the desktop window\n");
        InvalidateRect(hWnd, NULL, TRUE);
        g_cPaint = 0;
        UpdateWindow(hWnd);
        ok(g_cPaint == 1, "%u WM_PAINT\n", g_cPaint);
        ok(DestroyWindow(hWnd), "DestroyWindow failed, error %lu\n", GetLastError());
    }
    UnregisterClassW(L"ScrollDesktopWindow", hInst);
}
