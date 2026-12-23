/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The content of a client area that gets another place in its window goes with it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Documented for WM_NCCALCSIZE: when the answer is 0, the old client area is preserved and is aligned with the
 * upper-left corner of the new client area. The window procedure below keeps a part of the window above and at the
 * left of its client area and changes its size in a frame change; SetMenu does the same with the menu bar.
 */

#include "precomp.h"

#define STRIPE 8

static HWND g_hTop, g_hChild;
static INT g_cxFrame, g_cyFrame;
static BOOL g_bOwnFrame;

/* The colors tell the window and the row */
static COLORREF Expected(HWND hWnd, INT y)
{
    BYTE Row = (BYTE)(16 + (y / STRIPE) % 24 * 8);

    return hWnd == g_hChild ? RGB(0, Row, 128) : RGB(Row, 64, 0);
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    RECT rc;
    INT y;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_NCCALCSIZE:
            if (hWnd != g_hTop || !g_bOwnFrame)
                break;
            ((LPRECT)lParam)->left += g_cxFrame;
            ((LPRECT)lParam)->top += g_cyFrame;
            return 0;

        case WM_NCPAINT:
            if (hWnd == g_hTop && g_bOwnFrame)
                return 0;
            break;

        case WM_PAINT:
            BeginPaint(hWnd, &ps);
            GetClientRect(hWnd, &rc);
            for (y = 0; y < rc.bottom; y += STRIPE)
            {
                RECT rcRow = { 0, y, rc.right, y + STRIPE };

                SetBkColor(ps.hdc, Expected(hWnd, y));
                ExtTextOutW(ps.hdc, 0, 0, ETO_OPAQUE, &rcRow, NULL, 0, NULL);
            }
            EndPaint(hWnd, &ps);
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static VOID Pump(VOID)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

/* One pixel in the middle of every row of a column */
static VOID CheckColumn(PCSTR pszWhat, PCSTR pszWindow, HWND hWnd, INT x)
{
    HDC hDC = GetDC(hWnd);
    INT y, cWrong = 0, yFirst = -1;
    COLORREF Color, First = 0;
    RECT rc;

    GetClientRect(hWnd, &rc);
    for (y = STRIPE / 2; y < rc.bottom; y += STRIPE)
    {
        /* The child is not part of its parent's content */
        if (hWnd == g_hTop)
        {
            POINT pt = { x, y };

            if (ChildWindowFromPoint(hWnd, pt) == g_hChild)
                continue;
        }
        Color = GetPixel(hDC, x, y);
        if (Color == Expected(hWnd, y))
            continue;
        if (!cWrong++)
        {
            yFirst = y;
            First = Color;
        }
    }
    ReleaseDC(hWnd, hDC);
    ok(cWrong == 0, "%s: %s: %d rows are wrong at x %d, the first at y %d is %06lx, expected %06lx\n",
       pszWhat, pszWindow, cWrong, x, yFirst, First, yFirst < 0 ? 0 : Expected(hWnd, yFirst));
}

static VOID CheckContent(PCSTR pszWhat)
{
    CheckColumn(pszWhat, "the window", g_hTop, 4);
    CheckColumn(pszWhat, "the window", g_hTop, 100);
    CheckColumn(pszWhat, "the child", g_hChild, 4);
    CheckColumn(pszWhat, "the child", g_hChild, 90);
}

static BOOL Create(BOOL bOwnFrame, DWORD dwStyle, DWORD dwStyleChild)
{
    g_bOwnFrame = bOwnFrame;
    g_cxFrame = g_cyFrame = 0;
    g_hChild = NULL;
    g_hTop = CreateWindowExW(WS_EX_TOPMOST, L"ClientOriginShift", L"Top", dwStyle, 100, 100, 300, 260,
                             NULL, NULL, NULL, NULL);
    ok(g_hTop != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    g_hChild = CreateWindowExW(0, L"ClientOriginShift", NULL, WS_CHILD | WS_VISIBLE | dwStyleChild, 50, 60, 120, 90,
                               g_hTop, NULL, NULL, NULL);
    ok(g_hChild != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!g_hTop || !g_hChild)
        return FALSE;
    ShowWindow(g_hTop, SW_SHOWNOACTIVATE);
    Pump();
    RedrawWindow(g_hTop, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
    Pump();
    CheckContent("Before");
    return TRUE;
}

static VOID TestOwnFrame(DWORD dwStyle)
{
    static const struct { PCSTR pszWhat; INT cx, cy, dx, dy, dcx, dcy; } Steps[] =
    {
        { "A part above", 0, 21, 0, 0, 0, 0 },
        { "A part above and at the left", 13, 40, 0, 0, 0, 0 },
        { "A smaller part above", 13, 9, 0, 0, 0, 0 },
        { "No part", 0, 0, 0, 0, 0, 0 },
        { "A part above, moved", 0, 30, 17, 23, 0, 0 },
        { "No part, moved back", 0, 0, -17, -23, 0, 0 },
        { "A part above, resized", 0, 19, 0, 0, 20, 30 },
        { "No part, moved and resized", 0, 0, 11, 5, -20, -30 },
        { "A part above, smaller", 0, 25, 0, 0, -10, -30 },
        { "No part, smaller", 0, 0, 0, 0, -10, -30 },
    };
    INT i, x = 100, y = 100, cx = 300, cy = 260;

    if (!Create(TRUE, dwStyle, 0))
        return;
    for (i = 0; i < (INT)_countof(Steps); i++)
    {
        g_cxFrame = Steps[i].cx;
        g_cyFrame = Steps[i].cy;
        x += Steps[i].dx;
        y += Steps[i].dy;
        cx += Steps[i].dcx;
        cy += Steps[i].dcy;
        ok(SetWindowPos(g_hTop, NULL, x, y, cx, cy, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE),
           "%s: SetWindowPos failed: %lu\n", Steps[i].pszWhat, GetLastError());

        /* The child was all visible and stays so: it is preserved, before any paint message is dispatched */
        CheckColumn(Steps[i].pszWhat, "the child, before a paint", g_hChild, 4);
        Pump();
        CheckContent(Steps[i].pszWhat);
    }
    DestroyWindow(g_hTop);
}

static VOID TestMenu(DWORD dwStyle, DWORD dwStyleChild)
{
    HMENU hMenu = CreateMenu();
    RECT rcBefore, rcAfter;

    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");
    if (!Create(FALSE, dwStyle, dwStyleChild))
        return;

    GetWindowRect(g_hChild, &rcBefore);
    ok(SetMenu(g_hTop, hMenu), "SetMenu failed: %lu\n", GetLastError());
    GetWindowRect(g_hChild, &rcAfter);
    ok(rcAfter.top >= rcBefore.top + GetSystemMetrics(SM_CYMENU) - 1, "The child went from %ld to %ld\n",
       rcBefore.top, rcAfter.top);
    Pump();
    CheckContent("SetMenu, a menu");

    ok(SetMenu(g_hTop, NULL), "SetMenu failed: %lu\n", GetLastError());
    Pump();
    CheckContent("SetMenu, no menu");

    DestroyWindow(g_hTop);
    DestroyMenu(hMenu);
}

START_TEST(ClientOriginShift)
{
    WNDCLASSW wc = { 0 };
    POINT pt;

    /* The cursor is not over the windows */
    GetCursorPos(&pt);
    SetCursorPos(0, 0);

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"ClientOriginShift";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    TestOwnFrame(WS_POPUP);
    TestOwnFrame(WS_POPUP | WS_CLIPCHILDREN);
    TestMenu(WS_POPUP | WS_CAPTION, 0);
    TestMenu(WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0);
    TestMenu(WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, WS_CLIPSIBLINGS);

    SetCursorPos(pt.x, pt.y);
}
