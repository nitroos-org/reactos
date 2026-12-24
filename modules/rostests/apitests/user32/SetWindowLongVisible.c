/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Tests that a DC held across SetWindowLong(GWL_STYLE) hiding and showing a window draws again
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* After the window is shown again the held DC keeps its region and what is drawn through it appears
   (measured on Windows 10). What a DC draws while the window is hidden through the style bit is only traced. */

#define WIDTH  200
#define HEIGHT 120

static BOOL ClipBoxIsClient(HDC hdc, HWND hwnd, int *pType)
{
    RECT rcBox, rcClient;
    int type = GetClipBox(hdc, &rcBox);

    GetClientRect(hwnd, &rcClient);
    *pType = type;
    return type != NULLREGION && type != ERROR && EqualRect(&rcBox, &rcClient);
}

static void HideAndShow(HWND hwndTop, HWND hwndDrawn, HDC hdc, const char *what)
{
    LONG style = GetWindowLongA(hwndTop, GWL_STYLE);
    POINT pt = { 10, 10 };
    RECT rcHidden;
    COLORREF color;
    int type;

    ok(ClipBoxIsClient(hdc, hwndDrawn, &type), "%s: clip box of the DC is not the client area before the hide (type %d)\n", what, type);

    SetWindowLongA(hwndTop, GWL_STYLE, style & ~WS_VISIBLE);
    ok(!IsWindowVisible(hwndTop), "%s: window is still visible\n", what);
    trace("%s: clip box type while hidden %d\n", what, GetClipBox(hdc, &rcHidden));
    SetWindowLongA(hwndTop, GWL_STYLE, style | WS_VISIBLE);
    ok(IsWindowVisible(hwndTop), "%s: window is not visible\n", what);

    ok(ClipBoxIsClient(hdc, hwndDrawn, &type), "%s: clip box of the DC is not the client area after the show (type %d)\n", what, type);

    /* GetPixel gives CLR_INVALID outside the clip of the DC */
    PatBlt(hdc, 0, 0, WIDTH / 2, HEIGHT / 2, BLACKNESS);
    GdiFlush();
    color = GetPixel(hdc, pt.x, pt.y);
    ok(color == RGB(0, 0, 0), "%s: the pixel after drawing on the DC after the show is 0x%06lx\n", what, color);
}

START_TEST(SetWindowLongVisible)
{
    WNDCLASSA wc;
    HWND hwndTop, hwndChild, hwndOwn;
    HDC hdcChild, hdcOwn;
    HINSTANCE hInst = GetModuleHandleA(NULL);

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = hInst;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "SetWindowLongVisibleCache";
    if (!RegisterClassA(&wc))
    {
        skip("RegisterClassA failed\n");
        return;
    }
    wc.style = CS_OWNDC;
    wc.lpszClassName = "SetWindowLongVisibleOwn";
    if (!RegisterClassA(&wc))
    {
        skip("RegisterClassA failed\n");
        UnregisterClassA("SetWindowLongVisibleCache", hInst);
        return;
    }

    /* A held cache DC of a child window */
    hwndTop = CreateWindowExA(WS_EX_TOPMOST, "SetWindowLongVisibleCache", "top",
                              WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
                              50, 50, WIDTH, HEIGHT, NULL, NULL, hInst, NULL);
    hwndChild = CreateWindowA("SetWindowLongVisibleCache", "child", WS_CHILD | WS_VISIBLE,
                              0, 0, WIDTH, HEIGHT, hwndTop, NULL, hInst, NULL);
    if (hwndTop && hwndChild)
    {
        UpdateWindow(hwndTop);
        hdcChild = GetDC(hwndChild);
        ok(hdcChild != NULL, "GetDC failed\n");
        if (hdcChild)
        {
            HideAndShow(hwndTop, hwndChild, hdcChild, "held DC of a child");
            ReleaseDC(hwndChild, hdcChild);
        }
    }
    else
        skip("CreateWindowA failed\n");
    if (hwndTop)
        DestroyWindow(hwndTop);

    /* The own DC of a window */
    hwndOwn = CreateWindowExA(WS_EX_TOPMOST, "SetWindowLongVisibleOwn", "own", WS_POPUP | WS_VISIBLE,
                              50, 50, WIDTH, HEIGHT, NULL, NULL, hInst, NULL);
    if (hwndOwn)
    {
        UpdateWindow(hwndOwn);
        hdcOwn = GetDC(hwndOwn);
        ok(hdcOwn != NULL, "GetDC failed\n");
        if (hdcOwn)
        {
            HideAndShow(hwndOwn, hwndOwn, hdcOwn, "own DC");
            ReleaseDC(hwndOwn, hdcOwn);
        }
        DestroyWindow(hwndOwn);
    }
    else
        skip("CreateWindowA failed\n");

    UnregisterClassA("SetWindowLongVisibleOwn", hInst);
    UnregisterClassA("SetWindowLongVisibleCache", hInst);
}
