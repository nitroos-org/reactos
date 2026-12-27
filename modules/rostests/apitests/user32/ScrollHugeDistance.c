/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ScrollWindowEx by more than the size of the window invalidates all that was scrolled, up to INT_MIN and INT_MAX
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045).
 */

#include "precomp.h"

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Scroll(const char *name, HWND hwnd, int dx, int dy, const RECT *prcScroll, int cx, int cy)
{
    RECT rc = { -1, -1, -1, -1 };
    int ret;

    ValidateRect(hwnd, NULL);
    ret = ScrollWindowEx(hwnd, dx, dy, prcScroll, NULL, NULL, &rc, SW_SCROLLCHILDREN | SW_INVALIDATE);
    ok(ret == SIMPLEREGION, "%s by %d,%d: returned %d\n", name, dx, dy, ret);
    ok(rc.left == 0 && rc.top == 0 && rc.right == cx && rc.bottom == cy, "%s by %d,%d: update rectangle %s, expected 0,0-%d,%d\n",
       name, dx, dy, wine_dbgstr_rect(&rc), cx, cy);
}

/* Of a window that is partly or wholly off the screen, only what is on the screen is reported */
static void OffScreen(int x, int y, const RECT *prcScroll, int left, int top, int right, int bottom)
{
    static const POINT distance[] = { { 0, INT_MAX }, { INT_MIN, 0 }, { INT_MAX, INT_MAX } };
    RECT rc, rcRgn, rcExpect = { left, top, right, bottom };
    int i, ret, type = IsRectEmpty(&rcExpect) ? NULLREGION : SIMPLEREGION;
    HWND hwnd;
    HRGN hrgn;

    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"ScrollHugeDistance", L"", WS_POPUP | WS_VISIBLE,
                           x, y, 400, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "No window at %d,%d\n", x, y);
    hrgn = CreateRectRgn(0, 0, 1, 1);
    for (i = 0; i < (int)_countof(distance); i++)
    {
        ValidateRect(hwnd, NULL);
        SetRect(&rc, -1, -1, -1, -1);
        ret = ScrollWindowEx(hwnd, distance[i].x, distance[i].y, prcScroll, NULL, hrgn, &rc, SW_SCROLLCHILDREN | SW_INVALIDATE);
        ok(ret == type, "window at %d,%d by %ld,%ld: returned %d, expected %d\n", x, y, distance[i].x, distance[i].y, ret, type);
        ok(EqualRect(&rc, &rcExpect), "window at %d,%d by %ld,%ld: update rectangle %s, expected %s\n",
           x, y, distance[i].x, distance[i].y, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&rcExpect));
        ret = GetRgnBox(hrgn, &rcRgn);
        ok(ret == type, "window at %d,%d by %ld,%ld: region %d, expected %d\n", x, y, distance[i].x, distance[i].y, ret, type);
        ok(EqualRect(&rcRgn, &rcExpect), "window at %d,%d by %ld,%ld: region %s, expected %s\n",
           x, y, distance[i].x, distance[i].y, wine_dbgstr_rect(&rcRgn), wine_dbgstr_rect(&rcExpect));
    }
    DeleteObject(hrgn);
    DestroyWindow(hwnd);
}

START_TEST(ScrollHugeDistance)
{
    static const RECT rcMiddle = { 100, 60, 300, 250 }, rcCorner = { -50, -50, 90, 90 }, rcPixel = { 160, 120, 161, 121 };
    static const int distance[] = { 5000, 32767, 32768, -32768, -32769, 65536, 100000, 0x3FFFFFFF, 0x40000000, -0x40000000, 0x7FFFFF00,
                                    INT_MAX, -INT_MAX, INT_MIN };
    static const RECT rcPart = { 0, 0, 300, 200 };
    WNDCLASSW wc = { 0 };
    HWND hwndTop, hwndPanel;
    int i;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ScrollHugeDistance";
    RegisterClassW(&wc);

    hwndTop = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE,
                              150, 70, 400, 400, NULL, NULL, wc.hInstance, NULL);
    ok(hwndTop != NULL, "No window\n");
    for (i = 0; i < (int)_countof(distance); i++)
    {
        Scroll("window", hwndTop, distance[i], 0, NULL, 400, 400);
        Scroll("window", hwndTop, 0, distance[i], NULL, 400, 400);
        Scroll("window, part", hwndTop, distance[i], 0, &rcPart, 300, 200);
        Scroll("window, part", hwndTop, 0, distance[i], &rcPart, 300, 200);
    }

    hwndPanel = CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 40, 30, 300, 300, hwndTop, NULL, wc.hInstance, NULL);
    ok(hwndPanel != NULL, "No child window\n");
    for (i = 0; i < (int)_countof(distance); i++)
    {
        Scroll("child", hwndPanel, distance[i], 0, NULL, 300, 300);
        Scroll("child", hwndPanel, 0, distance[i], NULL, 300, 300);
        Scroll("child, part", hwndPanel, distance[i], 0, &rcPart, 300, 200);
        Scroll("child, part", hwndPanel, 0, distance[i], &rcPart, 300, 200);
    }
    DestroyWindow(hwndTop);

    OffScreen(-150, 70, NULL, 150, 0, 400, 400);
    OffScreen(-150, 70, &rcMiddle, 150, 60, 300, 250);
    OffScreen(-150, 70, &rcCorner, 0, 0, 0, 0);
    OffScreen(-150, 70, &rcPixel, 160, 120, 161, 121);
    OffScreen(150, -90, &rcMiddle, 100, 90, 300, 250);
    OffScreen(150, -90, &rcCorner, 0, 0, 0, 0);
    OffScreen(-150, -90, &rcMiddle, 150, 90, 300, 250);
    OffScreen(-150, -90, &rcCorner, 0, 0, 0, 0);
    OffScreen(-380, -380, &rcMiddle, 0, 0, 0, 0);
    OffScreen(-380, -380, &rcCorner, 0, 0, 0, 0);
    OffScreen(-380, -380, &rcPixel, 0, 0, 0, 0);
    OffScreen(-500, -500, NULL, 0, 0, 0, 0);
    OffScreen(-500, -500, &rcMiddle, 0, 0, 0, 0);
    OffScreen(-500, -500, &rcCorner, 0, 0, 0, 0);
    OffScreen(-500, -500, &rcPixel, 0, 0, 0, 0);

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
