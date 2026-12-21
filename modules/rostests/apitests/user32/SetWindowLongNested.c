/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Tests a held DC after SetWindowLong(GWL_STYLE) is called again inside WM_STYLECHANGING
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* The expectations are ReactOS behaviour; the Windows results of this sequence are not measured */

#include "precomp.h"

#define WIDTH  200
#define HEIGHT 120

static BOOL s_HideInStyleChanging;
static UINT s_NestedCalls;

static LRESULT CALLBACK NestedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_STYLECHANGING && wParam == (WPARAM)GWL_STYLE && s_HideInStyleChanging)
    {
        s_HideInStyleChanging = FALSE;
        s_NestedCalls++;
        /* Hide the window while the outer call that keeps it visible is in progress */
        SetWindowLongA(hwnd, GWL_STYLE, GetWindowLongA(hwnd, GWL_STYLE) & ~WS_VISIBLE);
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void NestedHide(HWND hwndTop, HWND hwndDrawn, HDC hdc, const char *what)
{
    LONG style = GetWindowLongA(hwndTop, GWL_STYLE);
    RECT rcBox, rcClient;
    COLORREF color;
    int type;

    GetClientRect(hwndDrawn, &rcClient);
    type = GetClipBox(hdc, &rcBox);
    ok(type != NULLREGION && type != ERROR && EqualRect(&rcBox, &rcClient),
       "%s: clip box of the DC is not the client area before the change (type %d)\n", what, type);

    /* The outer call keeps WS_VISIBLE; the nested call made from WM_STYLECHANGING removes it */
    s_NestedCalls = 0;
    s_HideInStyleChanging = TRUE;
    SetWindowLongA(hwndTop, GWL_STYLE, style | WS_VISIBLE);
    s_HideInStyleChanging = FALSE;
    ok(s_NestedCalls == 1, "%s: WM_STYLECHANGING handler ran %u times\n", what, s_NestedCalls);
    ok(IsWindowVisible(hwndTop), "%s: window is not visible after the outer call\n", what);

    type = GetClipBox(hdc, &rcBox);
    ok(type != NULLREGION && type != ERROR && EqualRect(&rcBox, &rcClient),
       "%s: clip box of the DC is not the client area after the outer call (type %d)\n", what, type);

    /* GetPixel gives CLR_INVALID outside the clip of the DC */
    PatBlt(hdc, 0, 0, WIDTH / 2, HEIGHT / 2, BLACKNESS);
    GdiFlush();
    color = GetPixel(hdc, 10, 10);
    ok(color == RGB(0, 0, 0), "%s: the pixel after drawing on the DC is 0x%06lx\n", what, color);
}

START_TEST(SetWindowLongNested)
{
    WNDCLASSA wc;
    HWND hwndTop, hwndChild, hwndOwn;
    HDC hdc;
    HINSTANCE hInst = GetModuleHandleA(NULL);

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = NestedWndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "SetWindowLongNestedCache";
    if (!RegisterClassA(&wc))
    {
        skip("RegisterClassA failed\n");
        return;
    }
    wc.style = CS_OWNDC;
    wc.lpszClassName = "SetWindowLongNestedOwn";
    if (!RegisterClassA(&wc))
    {
        skip("RegisterClassA failed\n");
        UnregisterClassA("SetWindowLongNestedCache", hInst);
        return;
    }

    /* A held cache DC of a child window */
    hwndTop = CreateWindowExA(WS_EX_TOPMOST, "SetWindowLongNestedCache", "top",
                              WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
                              50, 50, WIDTH, HEIGHT, NULL, NULL, hInst, NULL);
    hwndChild = CreateWindowA("SetWindowLongNestedCache", "child", WS_CHILD | WS_VISIBLE,
                              0, 0, WIDTH, HEIGHT, hwndTop, NULL, hInst, NULL);
    if (hwndTop && hwndChild)
    {
        UpdateWindow(hwndTop);
        hdc = GetDC(hwndChild);
        ok(hdc != NULL, "GetDC failed\n");
        if (hdc)
        {
            NestedHide(hwndTop, hwndChild, hdc, "held DC of a child");
            ReleaseDC(hwndChild, hdc);
        }
    }
    else
        skip("CreateWindowA failed\n");
    if (hwndTop)
        DestroyWindow(hwndTop);

    /* The own DC of a window */
    hwndOwn = CreateWindowExA(WS_EX_TOPMOST, "SetWindowLongNestedOwn", "own", WS_POPUP | WS_VISIBLE,
                              50, 50, WIDTH, HEIGHT, NULL, NULL, hInst, NULL);
    if (hwndOwn)
    {
        UpdateWindow(hwndOwn);
        hdc = GetDC(hwndOwn);
        ok(hdc != NULL, "GetDC failed\n");
        if (hdc)
        {
            NestedHide(hwndOwn, hwndOwn, hdc, "own DC");
            ReleaseDC(hwndOwn, hdc);
        }
        DestroyWindow(hwndOwn);
    }
    else
        skip("CreateWindowA failed\n");

    UnregisterClassA("SetWindowLongNestedOwn", hInst);
    UnregisterClassA("SetWindowLongNestedCache", hInst);
}
