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

/* A window that has not painted yet what a scroll invalidated shows the same pixels after it was moved, and they still have
   to be painted. Measured on Windows 10 (build 19045) with a window whose upper 100 lines were above the screen; only
   the lines below them are checked here */
static VOID TestOwnPixels(INT dx, INT dy)
{
    WCHAR szClass[] = L"MovePendingPaint";
    HWND hWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, szClass, L"", WS_POPUP | WS_VISIBLE,
                                150, -100, 300, 300, NULL, NULL, NULL, NULL);
    HRGN hRgn = CreateRectRgn(0, 0, 0, 0);
    INT x, y, cWrong = 0, cValid = 0;
    HDC hDC;

    ok(hWnd != NULL, "No window\n");
    hDC = GetDC(hWnd);
    for (y = 0; y < 300; y += 20)
    {
        for (x = 0; x < 300; x += 20)
        {
            RECT rc = { x, y, x + 20, y + 20 };

            SetBkColor(hDC, RGB(16 * (x / 20) + 8, 16 * (y / 20) + 8, 0x40));
            ExtTextOutW(hDC, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);
        }
    }
    ReleaseDC(hWnd, hDC);
    ValidateRect(hWnd, NULL);

    ScrollWindowEx(hWnd, dx, dy, NULL, NULL, NULL, NULL, SW_INVALIDATE);
    SetWindowPos(hWnd, NULL, 150, 70, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetUpdateRgn(hWnd, hRgn, FALSE);

    hDC = GetDC(NULL);
    for (y = 110; y < 300; y += 20)
    {
        for (x = 10; x < 300; x += 20)
        {
            /* Where nothing visible was scrolled to, the old pixels stay */
            BOOL bOld = x - dx < 0 || x - dx >= 300 || y - dy < 100 || y - dy >= 300;
            INT cx = bOld ? x : x - dx, cy = bOld ? y : y - dy;

            if (GetPixel(hDC, 150 + x, 70 + y) != RGB(16 * (cx / 20) + 8, 16 * (cy / 20) + 8, 0x40))
                cWrong++;
            if (bOld && !PtInRegion(hRgn, x, y))
                cValid++;
        }
    }
    ReleaseDC(NULL, hDC);
    ok(cWrong == 0, "Scrolled by %d,%d and moved: %d wrong pixels\n", dx, dy, cWrong);
    ok(cValid == 0, "Scrolled by %d,%d and moved: %d uncovered pixels are not in the update region\n", dx, dy, cValid);

    DeleteObject(hRgn);
    DestroyWindow(hWnd);
}

static VOID DrawStripes(HWND hWnd, INT cx, INT cy, BYTE Blue)
{
    HDC hDC = GetDC(hWnd);
    INT x, y;

    for (y = 0; y < cy; y += 20)
    {
        for (x = 0; x < cx; x += 20)
        {
            RECT rc = { x, y, x + 20, y + 20 };

            SetBkColor(hDC, RGB(8 * (x / 20) + 8, 8 * (y / 20) + 8, Blue));
            ExtTextOutW(hDC, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);
        }
    }
    ReleaseDC(hWnd, hDC);
    ValidateRect(hWnd, NULL);
}

/* All of a window waits to be painted when it is moved: what was drawn into it goes along, but where nothing was drawn
   yet, the screen shows what is behind it at the new place. Measured on Windows 10 (build 19045) */
static VOID TestAllPending(BOOL bDrawn)
{
    HWND hWall, hWnd;
    INT x, y, cWrong = 0;
    HDC hDC;

    hWall = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"MovePendingPaint", L"", WS_POPUP | WS_VISIBLE,
                            40, 40, 500, 400, NULL, NULL, NULL, NULL);
    DrawStripes(hWall, 500, 400, 0x90);
    hWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"MovePendingPaint", L"", WS_POPUP | WS_VISIBLE,
                           60, 60, 160, 120, NULL, NULL, NULL, NULL);
    ok(hWall != NULL && hWnd != NULL, "No window\n");
    if (bDrawn)
    {
        DrawStripes(hWnd, 160, 120, 0x40);
        InvalidateRect(hWnd, NULL, FALSE);
    }

    SetWindowPos(hWnd, NULL, 300, 240, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ok(GetUpdateRect(hWnd, NULL, FALSE), "Nothing to paint\n");
    GdiFlush();

    hDC = GetDC(NULL);
    for (y = 10; y < 120; y += 20)
    {
        for (x = 10; x < 160; x += 20)
        {
            COLORREF Expected = bDrawn ? RGB(8 * (x / 20) + 8, 8 * (y / 20) + 8, 0x40)
                                       : RGB(8 * ((x + 260) / 20) + 8, 8 * ((y + 200) / 20) + 8, 0x90);

            if (GetPixel(hDC, 300 + x, 240 + y) != Expected)
                cWrong++;
        }
    }
    ReleaseDC(NULL, hDC);
    ok(cWrong == 0, "All of a window that was %sdrawn into: %d wrong pixels\n", bDrawn ? "" : "not ", cWrong);

    DestroyWindow(hWnd);
    DestroyWindow(hWall);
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

    TestOwnPixels(0, 0);
    TestOwnPixels(40, 0);
    TestOwnPixels(-40, 0);
    TestOwnPixels(0, -40);
    TestOwnPixels(1000, 0);
    TestAllPending(TRUE);
    TestAllPending(FALSE);
}
