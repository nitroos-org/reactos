/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that is shown again while it is destroyed leaves nothing on the screen
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Programs show the dialogs of a window when it is activated. Closing the dialog activates the window, so the dialog is shown
 * once more while it goes away.
 */

#include "precomp.h"

#define COLOR_BELOW RGB(0, 160, 0)
#define COLOR_DYING RGB(200, 0, 0)

typedef enum { IN_NOTHING, IN_ACTIVATE, IN_DESTROY, IN_NCDESTROY } WHERE;

static HWND ghOwner, ghDying;
static WHERE gWhere;
static BOOL gbDestroying, gbShown;

static void Drain(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount() - start < ms);
}

static void ShowAgain(void)
{
    gbDestroying = FALSE;
    ShowWindow(ghDying, SW_SHOWNOACTIVATE);
    gbShown = (GetWindowLongW(ghDying, GWL_STYLE) & WS_VISIBLE) != 0;
    /* It is really drawn, not only marked as visible */
    RedrawWindow(ghDying, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HBRUSH hbr;
    RECT rc;

    switch (msg)
    {
        case WM_ACTIVATE:
            if (hwnd == ghOwner && LOWORD(wParam) != WA_INACTIVE && gbDestroying && gWhere == IN_ACTIVATE)
                ShowAgain();
            break;
        case WM_DESTROY:
            if (hwnd == ghDying && gbDestroying && gWhere == IN_DESTROY)
                ShowAgain();
            break;
        case WM_NCDESTROY:
            if (hwnd == ghDying && gbDestroying && gWhere == IN_NCDESTROY)
                ShowAgain();
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            BeginPaint(hwnd, &ps);
            hbr = CreateSolidBrush(hwnd == ghDying ? COLOR_DYING : COLOR_BELOW);
            GetClientRect(hwnd, &rc);
            FillRect(ps.hdc, &rc, hbr);
            DeleteObject(hbr);
            EndPaint(hwnd, &ps);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static COLORREF Pixel(int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF color = GetPixel(hdc, x, y);

    ReleaseDC(NULL, hdc);
    return color;
}

static void Test(const char *name, WHERE where, BOOL bChild)
{
    COLORREF color;
    RECT rc;
    int x, y, i;

    gWhere = where;
    gbDestroying = gbShown = FALSE;
    ghDying = NULL;
    ghOwner = CreateWindowExW(WS_EX_TOPMOST, L"ShownWhileDestroyed", L"below", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                              40, 40, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    /* No own painting until the handle is known */
    ghDying = CreateWindowExW(bChild ? 0 : WS_EX_TOPMOST, L"ShownWhileDestroyed", L"dying",
                              bChild ? WS_CHILD : WS_POPUP | WS_CAPTION, bChild ? 60 : 110, bChild ? 60 : 110, 200, 120,
                              ghOwner, NULL, GetModuleHandleW(NULL), NULL);
    if (!ghOwner || !ghDying)
    {
        skip("%s: no windows, error %lu\n", name, GetLastError());
        goto Done;
    }
    ShowWindow(ghDying, SW_SHOW);
    for (i = 0; !bChild && i < 40 && GetActiveWindow() != ghDying; i++)
    {
        SetForegroundWindow(ghDying);
        Drain(20);
    }
    Drain(100);
    GetWindowRect(ghDying, &rc);
    x = (rc.left + rc.right) / 2;
    y = (rc.top + rc.bottom) / 2;
    color = Pixel(x, y);
    if (color != COLOR_DYING)
    {
        skip("%s: the window is not on the screen (color 0x%06lx)\n", name, color);
        goto Done;
    }

    gbDestroying = TRUE;
    ok(DestroyWindow(ghDying), "%s: DestroyWindow failed, error %lu\n", name, GetLastError());
    gbDestroying = FALSE;
    ok(!IsWindow(ghDying), "%s: the window is still there\n", name);
    if (where != IN_NOTHING && !gbShown)
        trace("%s: the window was not shown again\n", name);

    /* The window below is on the screen again */
    for (i = 0; i < 20 && (color = Pixel(x, y)) != COLOR_BELOW; i++)
        Drain(50);
    ok(color == COLOR_BELOW, "%s: color 0x%06lx at %d,%d\n", name, color, x, y);
    color = Pixel(rc.left + 3, rc.top + 3);
    ok(color == COLOR_BELOW, "%s: color 0x%06lx at the corner %ld,%ld\n", name, color, rc.left + 3, rc.top + 3);

Done:
    if (ghDying && IsWindow(ghDying))
        DestroyWindow(ghDying);
    DestroyWindow(ghOwner);
    Drain(50);
}

START_TEST(ShownWhileDestroyed)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"ShownWhileDestroyed";
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClass failed, error %lu\n", GetLastError());
        return;
    }

    Test("not shown again", IN_NOTHING, FALSE);
    Test("shown by its owner", IN_ACTIVATE, FALSE);
    Test("shown in WM_DESTROY", IN_DESTROY, FALSE);
    Test("shown in WM_NCDESTROY", IN_NCDESTROY, FALSE);
    Test("child", IN_NOTHING, TRUE);
    Test("child shown in WM_DESTROY", IN_DESTROY, TRUE);
    Test("child shown in WM_NCDESTROY", IN_NCDESTROY, TRUE);

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
