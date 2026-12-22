/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ScrollWindowEx with SW_SCROLLCHILDREN and ScrollWindow move a child with all that is inside it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Documented: the child windows that intersect the scroll rectangle are scrolled by dx, dy. A child window has its
 * place in its parent, so the windows inside a scrolled child keep theirs, and so does what they still have to paint.
 */

#include "precomp.h"

#define OLD_COLOR RGB(200, 0, 0)
#define NEW_COLOR RGB(0, 0, 200)

static HWND g_hTop, g_hNear, g_hInner, g_hDeep, g_hFar;
static RECT g_rcPaint;
static UINT g_cPaint, g_cMoveNear, g_cMoveFar;
static COLORREF g_Color;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    if (uMsg == WM_ERASEBKGND)
        return 1;
    if (uMsg == WM_MOVE && hWnd == g_hNear)
        g_cMoveNear++;
    if (uMsg == WM_MOVE && hWnd == g_hFar)
        g_cMoveFar++;
    if (uMsg != WM_PAINT)
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);

    BeginPaint(hWnd, &ps);
    SetBkColor(ps.hdc, g_Color);
    ExtTextOutW(ps.hdc, 0, 0, ETO_OPAQUE, &ps.rcPaint, NULL, 0, NULL);
    EndPaint(hWnd, &ps);
    if (hWnd == g_hDeep)
    {
        g_rcPaint = ps.rcPaint;
        g_cPaint++;
    }
    return 0;
}

static VOID Pump(VOID)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

static HWND Create(PCWSTR pszClass, HWND hParent, INT x, INT y, INT cx, INT cy)
{
    HWND hWnd = CreateWindowExW(0, pszClass, NULL, WS_VISIBLE | (hParent ? WS_CHILD : WS_POPUP),
                                x, y, cx, cy, hParent, NULL, NULL, NULL);

    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    return hWnd;
}

/* The place of a window in its parent */
static VOID CheckPlace(PCSTR pszWhat, PCSTR pszWindow, HWND hWnd, INT x, INT y, INT cx, INT cy)
{
    RECT rc;

    GetWindowRect(hWnd, &rc);
    MapWindowPoints(NULL, GetParent(hWnd), (LPPOINT)&rc, 2);
    ok(rc.left == x && rc.top == y && rc.right == x + cx && rc.bottom == y + cy,
       "%s: %s is at %s, expected %d,%d %dx%d\n", pszWhat, pszWindow, wine_dbgstr_rect(&rc), x, y, cx, cy);
}

static VOID TestScroll(PCSTR pszWhat, INT dx, INT dy, const RECT *prcScroll, BOOL bOld, PCWSTR pszInner)
{
    static const RECT rcDirty = { 3, 4, 30, 20 };
    POINT pt = { 0, 0 }, ptDC, ptTopDC;
    HDC hDC, hDCDeep, hDCTop;
    COLORREF Color;
    RECT rc;

    g_Color = OLD_COLOR;
    g_hTop = Create(L"ScrollChildWindows", NULL, 100, 100, 400, 400);
    SetWindowPos(g_hTop, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_hNear = Create(L"ScrollChildWindows", g_hTop, 50, 120, 200, 100);
    g_hInner = Create(L"ScrollChildWindows", g_hNear, 10, 10, 150, 80);
    g_hDeep = Create(pszInner, g_hInner, 20, 5, 60, 40);
    g_hFar = Create(L"ScrollChildWindows", g_hTop, 50, 330, 100, 30);
    RedrawWindow(g_hTop, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump();

    g_Color = NEW_COLOR;
    hDCDeep = GetDC(g_hDeep);
    InvalidateRect(g_hDeep, &rcDirty, FALSE);
    g_cPaint = g_cMoveNear = g_cMoveFar = 0;
    if (bOld)
        ok(ScrollWindow(g_hTop, dx, dy, prcScroll, NULL), "%s: ScrollWindow failed\n", pszWhat);
    else
        ok(ScrollWindowEx(g_hTop, dx, dy, prcScroll, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE) != ERROR,
           "%s: ScrollWindowEx failed\n", pszWhat);

    CheckPlace(pszWhat, "the child", g_hNear, 50 + dx, 120 + dy, 200, 100);
    CheckPlace(pszWhat, "the window in the child", g_hInner, 10, 10, 150, 80);
    CheckPlace(pszWhat, "the window two levels down", g_hDeep, 20, 5, 60, 40);
    if (!prcScroll)
        CheckPlace(pszWhat, "the other child", g_hFar, 50 + dx, 330 + dy, 100, 30);
    ok(g_cMoveNear == 1, "%s: %u WM_MOVE for the child\n", pszWhat, g_cMoveNear);
    ok(g_cMoveFar == (prcScroll ? 0 : 1), "%s: %u WM_MOVE for the other child\n", pszWhat, g_cMoveFar);

    /* A DC the program holds draws at the new place */
    MapWindowPoints(g_hDeep, g_hTop, &pt, 1);
    hDCTop = GetDC(g_hTop);
    GetDCOrgEx(hDCTop, &ptTopDC);
    GetDCOrgEx(hDCDeep, &ptDC);
    ok(pt.x == ptDC.x - ptTopDC.x && pt.y == ptDC.y - ptTopDC.y,
       "%s: the DC is at %ld,%ld in the top-level window, the window at %ld,%ld\n",
       pszWhat, ptDC.x - ptTopDC.x, ptDC.y - ptTopDC.y, pt.x, pt.y);
    ReleaseDC(g_hTop, hDCTop);
    ReleaseDC(g_hDeep, hDCDeep);

    ok(GetUpdateRect(g_hDeep, &rc, FALSE), "%s: nothing to paint\n", pszWhat);
    ok(rc.left <= rcDirty.left && rc.top <= rcDirty.top && rc.right >= rcDirty.right && rc.bottom >= rcDirty.bottom,
       "%s: the update rectangle is %s, without all of %s\n", pszWhat, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&rcDirty));
    Pump();
    ok(g_cPaint == 1, "%s: %u paints\n", pszWhat, g_cPaint);
    ok(g_rcPaint.left <= rcDirty.left && g_rcPaint.bottom >= rcDirty.bottom, "%s: the paint rectangle is %s\n",
       pszWhat, wine_dbgstr_rect(&g_rcPaint));

    hDC = GetDC(g_hDeep);
    Color = GetPixel(hDC, 15, 10);
    ReleaseDC(g_hDeep, hDC);
    ok(Color == NEW_COLOR, "%s: the pixel is %06lx, expected %06lx\n", pszWhat, Color, NEW_COLOR);
    DestroyWindow(g_hTop);
}

START_TEST(ScrollChildWindows)
{
    static const RECT rcPart = { 0, 0, 400, 300 };
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"ScrollChildWindows";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());
    wc.style = CS_OWNDC;
    wc.lpszClassName = L"ScrollChildWindowsOwnDC";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    TestScroll("Up", 0, -80, NULL, FALSE, L"ScrollChildWindows");
    TestScroll("Up, ScrollWindow", 0, -80, NULL, TRUE, L"ScrollChildWindows");
    TestScroll("Down", 0, 15, NULL, FALSE, L"ScrollChildWindows");
    TestScroll("Right", 40, 0, NULL, FALSE, L"ScrollChildWindows");
    TestScroll("Up, a part", 0, -80, &rcPart, FALSE, L"ScrollChildWindows");
    TestScroll("Up, own DC", 0, -80, NULL, FALSE, L"ScrollChildWindowsOwnDC");
    TestScroll("Up, own DC, ScrollWindow", 0, -80, NULL, TRUE, L"ScrollChildWindowsOwnDC");
}
