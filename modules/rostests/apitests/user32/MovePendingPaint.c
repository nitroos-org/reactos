/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the windows inside a window still have to paint stays theirs when that window is moved
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An update region stays until it is painted or validated (BeginPaint, ValidateRect). A part of a window is
 * invalidated, the window around it is moved, and the part must still be the same one: in GetUpdateRect, in the
 * rectangle of BeginPaint and on the screen.
 */

#include "precomp.h"

#define OLD_COLOR RGB(200, 0, 0)
#define NEW_COLOR RGB(0, 0, 200)

static HWND g_hBar, g_hLeaf;
static RECT g_rcPaintBar, g_rcPaintLeaf;
static UINT g_cPaintBar, g_cPaintLeaf;
static COLORREF g_Color;

typedef enum { MOVE_HOST, MOVE_TOP, MOVE_DEFER, MOVE_NOREDRAW, MOVE_NOCOPYBITS, MOVE_TWICE } HOWMOVED;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    if (uMsg == WM_ERASEBKGND)
        return 1;
    if (uMsg != WM_PAINT)
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);

    BeginPaint(hWnd, &ps);
    SetBkColor(ps.hdc, g_Color);
    ExtTextOutW(ps.hdc, 0, 0, ETO_OPAQUE, &ps.rcPaint, NULL, 0, NULL);
    EndPaint(hWnd, &ps);
    if (hWnd == g_hBar)
    {
        g_rcPaintBar = ps.rcPaint;
        g_cPaintBar++;
    }
    else if (hWnd == g_hLeaf)
    {
        g_rcPaintLeaf = ps.rcPaint;
        g_cPaintLeaf++;
    }
    return 0;
}

static VOID Pump(VOID)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

static VOID CheckRect(PCSTR pszWhat, PCSTR pszWhere, const RECT *prc, const RECT *prcExpected)
{
    ok(EqualRect(prc, prcExpected), "%s: %s is %s, expected %s\n", pszWhat, pszWhere,
       wine_dbgstr_rect(prc), wine_dbgstr_rect(prcExpected));
}

static VOID CheckPixel(PCSTR pszWhat, HWND hWnd, INT x, INT y, COLORREF Expected)
{
    HDC hDC = GetDC(hWnd);
    COLORREF Color = GetPixel(hDC, x, y);

    ReleaseDC(hWnd, hDC);
    ok(Color == Expected, "%s: the pixel at %d,%d is %06lx, expected %06lx\n", pszWhat, x, y, Color, Expected);
}

static VOID TestMove(PCSTR pszWhat, HOWMOVED How, INT dx, INT dy, DWORD HostStyle)
{
    static const RECT rcBar = { 5, 5, 60, 40 }, rcLeaf = { 2, 3, 20, 15 };
    const UINT Flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
    HWND hTop, hHost;
    RECT rc;
    HDWP hdwp;

    g_Color = OLD_COLOR;
    hTop = CreateWindowExW(WS_EX_TOPMOST, L"MovePendingPaint", NULL, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
                           100, 100, 400, 400, NULL, NULL, NULL, NULL);
    hHost = CreateWindowExW(0, L"MovePendingPaint", NULL, WS_CHILD | WS_VISIBLE | HostStyle,
                            50, 150, 200, 100, hTop, NULL, NULL, NULL);
    g_hBar = CreateWindowExW(0, L"MovePendingPaint", NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                             10, 10, 150, 60, hHost, NULL, NULL, NULL);
    g_hLeaf = CreateWindowExW(0, L"MovePendingPaint", NULL, WS_CHILD | WS_VISIBLE,
                              80, 10, 50, 30, g_hBar, NULL, NULL, NULL);
    ok(g_hLeaf != NULL, "%s: no window\n", pszWhat);
    RedrawWindow(hTop, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump();
    CheckPixel(pszWhat, g_hBar, 30, 20, OLD_COLOR);

    g_Color = NEW_COLOR;
    InvalidateRect(g_hBar, &rcBar, FALSE);
    InvalidateRect(g_hLeaf, &rcLeaf, FALSE);
    g_cPaintBar = g_cPaintLeaf = 0;

    switch (How)
    {
        case MOVE_TOP:
            SetWindowPos(hTop, NULL, 100 + dx, 100 + dy, 0, 0, Flags);
            break;
        case MOVE_DEFER:
            hdwp = BeginDeferWindowPos(1);
            hdwp = DeferWindowPos(hdwp, hHost, NULL, 50 + dx, 150 + dy, 0, 0, Flags);
            ok(EndDeferWindowPos(hdwp), "%s: EndDeferWindowPos failed\n", pszWhat);
            break;
        case MOVE_TWICE:
            SetWindowPos(hHost, NULL, 50 - dx, 150 - dy, 0, 0, Flags);
            SetWindowPos(hHost, NULL, 50 + dx, 150 + dy, 0, 0, Flags);
            break;
        default:
            SetWindowPos(hHost, NULL, 50 + dx, 150 + dy, 0, 0,
                         Flags | (How == MOVE_NOREDRAW ? SWP_NOREDRAW : How == MOVE_NOCOPYBITS ? SWP_NOCOPYBITS : 0));
            break;
    }

    if (How == MOVE_NOCOPYBITS)
    {
        /* All of the host is painted again */
        Pump();
        CheckPixel(pszWhat, g_hBar, 30, 20, NEW_COLOR);
        CheckPixel(pszWhat, g_hBar, 70, 50, NEW_COLOR);
        CheckPixel(pszWhat, g_hLeaf, 10, 10, NEW_COLOR);
        DestroyWindow(hTop);
        return;
    }

    ok(GetUpdateRect(g_hBar, &rc, FALSE), "%s: nothing to paint in the bar\n", pszWhat);
    CheckRect(pszWhat, "the update rectangle of the bar", &rc, &rcBar);
    ok(GetUpdateRect(g_hLeaf, &rc, FALSE), "%s: nothing to paint in the leaf\n", pszWhat);
    CheckRect(pszWhat, "the update rectangle of the leaf", &rc, &rcLeaf);
    ok(!GetUpdateRect(hHost, NULL, FALSE), "%s: the host has something to paint\n", pszWhat);

    Pump();
    ok(g_cPaintBar == 1 && g_cPaintLeaf == 1, "%s: %u and %u paints\n", pszWhat, g_cPaintBar, g_cPaintLeaf);
    CheckRect(pszWhat, "the paint rectangle of the bar", &g_rcPaintBar, &rcBar);
    CheckRect(pszWhat, "the paint rectangle of the leaf", &g_rcPaintLeaf, &rcLeaf);
    if (How != MOVE_NOREDRAW)
    {
        CheckPixel(pszWhat, g_hBar, 30, 20, NEW_COLOR);
        CheckPixel(pszWhat, g_hBar, 70, 50, OLD_COLOR);
        CheckPixel(pszWhat, g_hLeaf, 10, 10, NEW_COLOR);
        CheckPixel(pszWhat, g_hLeaf, 40, 20, OLD_COLOR);
    }
    DestroyWindow(hTop);
}

START_TEST(MovePendingPaint)
{
    static const DWORD Styles[] = { 0, WS_CLIPCHILDREN | WS_CLIPSIBLINGS };
    WNDCLASSW wc = { 0 };
    CHAR szWhat[80];
    UINT i;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"MovePendingPaint";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    for (i = 0; i < _countof(Styles); i++)
    {
#define TEST_MOVE(how, dx, dy) \
        sprintf(szWhat, "%s by %d,%d%s", #how, dx, dy, i ? ", clipping host" : ""); \
        TestMove(szWhat, how, dx, dy, Styles[i])
        TEST_MOVE(MOVE_HOST, 0, -80);
        TEST_MOVE(MOVE_HOST, 0, 30);
        TEST_MOVE(MOVE_HOST, 60, 0);
        TEST_MOVE(MOVE_HOST, -7, 90);
        TEST_MOVE(MOVE_TOP, 60, 40);
        TEST_MOVE(MOVE_TOP, 0, -90);
        TEST_MOVE(MOVE_DEFER, 0, -80);
        TEST_MOVE(MOVE_TWICE, 20, -80);
        TEST_MOVE(MOVE_NOREDRAW, 0, -80);
        TEST_MOVE(MOVE_NOCOPYBITS, 0, -80);
#undef TEST_MOVE
    }
}
