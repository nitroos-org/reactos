/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WINDOWPOS of a minimize carries the iconic width and height
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static WINDOWPOS s_Changing, s_Changed;
static int s_cChanging, s_cChanged;

static LRESULT CALLBACK
MinimizeWindowPosProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_WINDOWPOSCHANGING && !s_cChanging++)
        s_Changing = *(const WINDOWPOS *)lParam;
    else if (uMsg == WM_WINDOWPOSCHANGED && !s_cChanged++)
        s_Changed = *(const WINDOWPOS *)lParam;

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void
CheckPos(const char *Name, const char *Msg, int Count, const WINDOWPOS *Pos, const RECT *Rect)
{
    ok(Count != 0, "%s: no %s\n", Name, Msg);
    ok(Pos->x == Rect->left && Pos->y == Rect->top, "%s: %s at %d,%d, window at %ld,%ld\n",
       Name, Msg, Pos->x, Pos->y, Rect->left, Rect->top);
    ok(Pos->cx == Rect->right - Rect->left, "%s: %s cx %d, window width %ld\n",
       Name, Msg, Pos->cx, Rect->right - Rect->left);
    ok(Pos->cy == Rect->bottom - Rect->top, "%s: %s cy %d, window height %ld\n",
       Name, Msg, Pos->cy, Rect->bottom - Rect->top);
}

static void
TestMinimize(const char *Name, int Cmd)
{
    HWND hWnd;
    RECT Rect;

    hWnd = CreateWindowW(L"MinimizeWindowPos", L"MinimizeWindowPos", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         100, 100, 600, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "%s: CreateWindowW failed, error %lu\n", Name, GetLastError());
    if (!hWnd)
        return;

    s_cChanging = s_cChanged = 0;
    ZeroMemory(&s_Changing, sizeof(s_Changing));
    ZeroMemory(&s_Changed, sizeof(s_Changed));

    if (Cmd < 0)
        SendMessageW(hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    else
        ShowWindow(hWnd, Cmd);

    ok(IsIconic(hWnd), "%s: not minimized\n", Name);
    ok(GetWindowRect(hWnd, &Rect), "%s: GetWindowRect failed\n", Name);
    ok(Rect.left == -32000 && Rect.top == -32000, "%s: window at %ld,%ld\n", Name, Rect.left, Rect.top);
    CheckPos(Name, "WM_WINDOWPOSCHANGING", s_cChanging, &s_Changing, &Rect);
    CheckPos(Name, "WM_WINDOWPOSCHANGED", s_cChanged, &s_Changed, &Rect);

    DestroyWindow(hWnd);
}

START_TEST(MinimizeWindowPos)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = MinimizeWindowPosProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MinimizeWindowPos";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    TestMinimize("SW_MINIMIZE", SW_MINIMIZE);
    TestMinimize("SC_MINIMIZE", -1);
    TestMinimize("SW_SHOWMINNOACTIVE", SW_SHOWMINNOACTIVE);
    TestMinimize("SW_SHOWMINIMIZED", SW_SHOWMINIMIZED);

    UnregisterClassW(L"MinimizeWindowPos", GetModuleHandleW(NULL));
}
