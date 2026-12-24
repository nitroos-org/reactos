/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A minimized window keeps its empty client area until it is restored
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static HWND s_hWnd;
static RECT s_OldWindow, s_OldClient;
static int s_cRestore;

static LRESULT CALLBACK
MinimizedClientProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    /* The first frame calculation of the restore: what the window had while it was minimized */
    if (uMsg == WM_NCCALCSIZE && wParam && hWnd == s_hWnd && !IsIconic(hWnd) && !s_cRestore++)
    {
        s_OldWindow = ((const NCCALCSIZE_PARAMS *)lParam)->rgrc[1];
        s_OldClient = ((const NCCALCSIZE_PARAMS *)lParam)->rgrc[2];
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static HWND
CreateTestWindow(int x)
{
    return CreateWindowW(L"MinimizedClientArea", L"MinimizedClientArea", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         x, 100, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

enum action
{
    DoNothing,
    DoSwpNoChange,
    DoSwpTop,
    DoSwpFrameChanged,
    DoSwpMove
};

static void
TestAction(const char *Name, enum action Action)
{
    const UINT Still = SWP_NOMOVE | SWP_NOSIZE;
    HWND hOther;
    RECT rcClient;

    hOther = CreateTestWindow(550);
    s_hWnd = CreateTestWindow(100);
    ok(hOther != NULL && s_hWnd != NULL, "%s: CreateWindowW failed, error %lu\n", Name, GetLastError());
    if (!hOther || !s_hWnd)
        goto Cleanup;

    ShowWindow(s_hWnd, SW_MINIMIZE);
    SetActiveWindow(hOther);

    switch (Action)
    {
        case DoSwpNoChange:
            SetWindowPos(s_hWnd, NULL, 0, 0, 0, 0, Still | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case DoSwpTop:
            SetWindowPos(s_hWnd, HWND_TOP, 0, 0, 0, 0, Still);
            break;
        case DoSwpFrameChanged:
            SetWindowPos(s_hWnd, NULL, 0, 0, 0, 0, Still | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            break;
        case DoSwpMove:
            SetWindowPos(s_hWnd, HWND_TOP, -31000, -31000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        default:
            break;
    }
    ok(IsIconic(s_hWnd), "%s: not minimized any more\n", Name);
    SetRect(&rcClient, 1, 1, 1, 1);
    ok(GetClientRect(s_hWnd, &rcClient), "%s: GetClientRect failed\n", Name);
    ok(IsRectEmpty(&rcClient) && !rcClient.right && !rcClient.bottom, "%s: GetClientRect gave %ld,%ld,%ld,%ld\n",
       Name, rcClient.left, rcClient.top, rcClient.right, rcClient.bottom);

    s_cRestore = 0;
    ShowWindow(s_hWnd, SW_RESTORE);

    ok(s_cRestore != 0, "%s: no WM_NCCALCSIZE at the restore\n", Name);
    /* Where the window itself ends up after a move is not what this test is about */
    if (Action == DoSwpMove)
    {
        ok(s_OldClient.left == s_OldClient.right && s_OldClient.top == s_OldClient.bottom,
           "%s: client area while minimized %ld,%ld,%ld,%ld\n",
           Name, s_OldClient.left, s_OldClient.top, s_OldClient.right, s_OldClient.bottom);
    }
    else
    {
        ok(s_OldWindow.left == -32000 && s_OldWindow.top == -32000, "%s: minimized window at %ld,%ld\n",
           Name, s_OldWindow.left, s_OldWindow.top);
        ok(s_OldClient.left == -32000 && s_OldClient.top == -32000 &&
           s_OldClient.right == -32000 && s_OldClient.bottom == -32000,
           "%s: client area while minimized %ld,%ld,%ld,%ld\n",
           Name, s_OldClient.left, s_OldClient.top, s_OldClient.right, s_OldClient.bottom);
    }

Cleanup:
    if (s_hWnd)
        DestroyWindow(s_hWnd);
    if (hOther)
        DestroyWindow(hOther);
    s_hWnd = NULL;
}

START_TEST(MinimizedClientArea)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = MinimizedClientProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MinimizedClientArea";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    TestAction("restore only", DoNothing);
    TestAction("SetWindowPos without a change", DoSwpNoChange);
    TestAction("SetWindowPos HWND_TOP", DoSwpTop);
    TestAction("SetWindowPos SWP_FRAMECHANGED", DoSwpFrameChanged);
    TestAction("SetWindowPos with a move", DoSwpMove);

    UnregisterClassW(L"MinimizedClientArea", GetModuleHandleW(NULL));
}
