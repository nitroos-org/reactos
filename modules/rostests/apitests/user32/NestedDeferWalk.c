/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A DeferWindowPos call made on a handle while its EndDeferWindowPos call walks the list
 *
 * Values as measured on Windows 10.
 */

#include "precomp.h"

static LONG g_Armed;
static HDWP g_Hdwp;
static HWND g_W1, g_W3;
static HDWP g_InnerNew, g_InnerOld;
static DWORD g_ErrNew, g_ErrOld;

static LRESULT CALLBACK RowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_WINDOWPOSCHANGING && InterlockedExchange(&g_Armed, 0))
    {
        {
            SetLastError(0xdeadbeef);
            g_InnerNew = DeferWindowPos(g_Hdwp, g_W3, NULL, 300, 300, 40, 40, SWP_NOZORDER | SWP_NOACTIVATE);
            g_ErrNew = GetLastError();
            SetLastError(0xdeadbeef);
            g_InnerOld = DeferWindowPos(g_Hdwp, g_W1, NULL, 400, 400, 41, 41, SWP_NOZORDER | SWP_NOACTIVATE);
            g_ErrOld = GetLastError();
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void DeferRow(const WNDCLASSW *wc)
{
    HWND w2;
    RECT r1, r2, r3;
    BOOL End;

    g_W1 = CreateWindowExW(0, wc->lpszClassName, L"1", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc->hInstance, NULL);
    w2 = CreateWindowExW(0, wc->lpszClassName, L"2", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc->hInstance, NULL);
    g_W3 = CreateWindowExW(0, wc->lpszClassName, L"3", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc->hInstance, NULL);
    if (!g_W1 || !w2 || !g_W3)
    {
        skip("windows not created\n");
        return;
    }
    g_Hdwp = BeginDeferWindowPos(8);
    ok(g_Hdwp != NULL, "BeginDeferWindowPos failed\n");
    g_Hdwp = DeferWindowPos(g_Hdwp, g_W1, NULL, 100, 100, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE);
    g_Hdwp = DeferWindowPos(g_Hdwp, w2, NULL, 200, 200, 30, 30, SWP_NOZORDER | SWP_NOACTIVATE);
    ok(g_Hdwp != NULL, "DeferWindowPos failed\n");
    InterlockedExchange(&g_Armed, 1);
    g_InnerNew = g_InnerOld = (HDWP)1;
    End = EndDeferWindowPos(g_Hdwp);
    InterlockedExchange(&g_Armed, 0);
    ok(End, "EndDeferWindowPos returned FALSE\n");
    ok(g_InnerNew == NULL, "DeferWindowPos of a new window inside the walk returned %p\n", g_InnerNew);
    ok(g_ErrNew == ERROR_INVALID_DWP_HANDLE, "error %lu, expected %u\n", g_ErrNew, ERROR_INVALID_DWP_HANDLE);
    ok(g_InnerOld == NULL, "DeferWindowPos of a deferred window inside the walk returned %p\n", g_InnerOld);
    ok(g_ErrOld == ERROR_INVALID_DWP_HANDLE, "error %lu, expected %u\n", g_ErrOld, ERROR_INVALID_DWP_HANDLE);
    GetWindowRect(g_W1, &r1);
    GetWindowRect(w2, &r2);
    GetWindowRect(g_W3, &r3);
    ok(r1.left == 100 && r1.top == 100 && r1.right == 120 && r1.bottom == 120, "first window is at (%ld,%ld)-(%ld,%ld), not the outer rectangle\n", r1.left, r1.top, r1.right, r1.bottom);
    ok(r2.left == 200 && r2.top == 200 && r2.right == 230 && r2.bottom == 230, "second window is at (%ld,%ld)-(%ld,%ld)\n", r2.left, r2.top, r2.right, r2.bottom);
    ok(r3.left == 0 && r3.top == 0 && r3.right == 10 && r3.bottom == 10, "third window was moved to (%ld,%ld)-(%ld,%ld)\n", r3.left, r3.top, r3.right, r3.bottom);
    DestroyWindow(g_W1);
    DestroyWindow(w2);
    DestroyWindow(g_W3);
}

START_TEST(NestedDeferWalk)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = RowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NestedDeferWalkClass";
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClass failed\n");
        return;
    }
    DeferRow(&wc);
}
