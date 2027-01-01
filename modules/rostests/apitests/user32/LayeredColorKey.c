/*
 * PROJECT:     NitroOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for SetLayeredWindowAttributes with LWA_COLORKEY: what is below the window shows where it has the key's colour
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define KEY     RGB(255, 0, 255)
#define RED     RGB(200, 0, 0)
#define GREEN   RGB(0, 200, 0)
#define BLUE    RGB(0, 0, 200)
#define YELLOW  RGB(200, 200, 0)

static COLORREF g_Below = RED, g_Right = BLUE;
static LONG g_cPaint;

/* The left half of the client area has the key's colour, the right half g_Right */
static LRESULT CALLBACK TopProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rc, rcLeft;
        HBRUSH hbr;
        HDC hdc = BeginPaint(hWnd, &ps);

        g_cPaint++;
        GetClientRect(hWnd, &rc);
        rcLeft = rc;
        rcLeft.right = rc.left = 100;
        hbr = CreateSolidBrush(KEY);
        FillRect(hdc, &rcLeft, hbr);
        DeleteObject(hbr);
        hbr = CreateSolidBrush(g_Right);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        EndPaint(hWnd, &ps);
        return 0;
    }
    if (uMsg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK BelowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_ERASEBKGND)
    {
        RECT rc;
        HBRUSH hbr = CreateSolidBrush(g_Below);

        GetClientRect(hWnd, &rc);
        FillRect((HDC)wParam, &rc, hbr);
        DeleteObject(hbr);
        return 1;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void Pump(void)
{
    DWORD End = GetTickCount() + 150;
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while ((LONG)(End - GetTickCount()) > 0);
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, x, y);

    ReleaseDC(NULL, hdc);
    return c;
}

static BOOL Near(COLORREF a, COLORREF b)
{
    return abs(GetRValue(a) - GetRValue(b)) <= 10 && abs(GetGValue(a) - GetGValue(b)) <= 10 &&
           abs(GetBValue(a) - GetBValue(b)) <= 10;
}

#define ok_pixel(x, y, Expected, What) \
    do { COLORREF c_ = ScreenPixel(x, y); \
         ok(Near(c_, Expected), "%s: 0x%06lx at %d,%d, expected 0x%06lx\n", What, c_, x, y, (COLORREF)(Expected)); } while (0)

static void Below(HWND hBelow, COLORREF Colour)
{
    g_Below = Colour;
    InvalidateRect(hBelow, NULL, TRUE);
    Pump();
}

static HWND CreateBelow(void)
{
    HWND hWnd;

    g_Below = RED;
    hWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"LckBelow", L"", WS_POPUP | WS_VISIBLE,
                           50, 50, 500, 350, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    UpdateWindow(hWnd);
    return hWnd;
}

/* 200 x 150 at 100, 100: 150, 175 has the key's colour, 250, 175 has not */
static HWND CreateTop(DWORD ExStyle)
{
    HWND hWnd;

    g_Right = BLUE;
    hWnd = CreateWindowExW(ExStyle | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"LckTop", L"", WS_POPUP,
                           100, 100, 200, 150, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    return hWnd;
}

static void Test_KeyBeforeShow(DWORD ExStyle)
{
    HWND hBelow = CreateBelow(), hWnd = CreateTop(ExStyle | WS_EX_LAYERED);
    COLORREF Key = 0;
    BYTE Alpha = 0;
    DWORD Flags = 0;
    HDC hdc;
    HBRUSH hbr;
    RECT rc = { 20, 20, 60, 60 };

    ok(SetLayeredWindowAttributes(hWnd, KEY, 0, LWA_COLORKEY), "SetLayeredWindowAttributes failed: %lu\n", GetLastError());
    ok(GetLayeredWindowAttributes(hWnd, &Key, &Alpha, &Flags), "GetLayeredWindowAttributes failed: %lu\n", GetLastError());
    ok(Key == KEY && Flags == LWA_COLORKEY, "key 0x%06lx, flags 0x%lx\n", Key, Flags);
    g_cPaint = 0;
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok(g_cPaint >= 1, "no WM_PAINT\n");
    ok_pixel(150, 175, RED, "shown, key");
    ok_pixel(250, 175, BLUE, "shown, other colour");

    /* The window below changes: it shows through at once */
    Below(hBelow, GREEN);
    ok_pixel(150, 175, GREEN, "below changed, key");
    ok_pixel(250, 175, BLUE, "below changed, other colour");
    ok_pixel(75, 75, GREEN, "below changed, beside the window");

    /* The window draws without a paint message: into the key's part, and the key's colour over its own */
    hdc = GetDC(hWnd);
    hbr = CreateSolidBrush(YELLOW);
    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
    OffsetRect(&rc, 100, 0);
    hbr = CreateSolidBrush(KEY);
    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
    ReleaseDC(hWnd, hdc);
    Pump();
    ok_pixel(140, 140, YELLOW, "drawn into the key's part");
    ok_pixel(240, 140, GREEN, "the key's colour drawn");
    ok_pixel(150, 175, GREEN, "beside it, key");

    /* The window paints itself again */
    g_Right = YELLOW;
    InvalidateRect(hWnd, NULL, FALSE);
    Pump();
    ok_pixel(140, 140, GREEN, "painted again, key");
    ok_pixel(250, 175, YELLOW, "painted again, other colour");

    /* Moved over the edge of the window below (nothing of it stays at the old place) */
    SetWindowPos(hWnd, NULL, 200, 150, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    ok_pixel(150, 175, GREEN, "moved, old place");
    ok_pixel(250, 225, GREEN, "moved, key");
    ok_pixel(350, 225, YELLOW, "moved, other colour");

    /* Larger: the new part is painted */
    SetWindowPos(hWnd, NULL, 0, 0, 260, 180, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    ok_pixel(250, 315, GREEN, "larger, key in the new part");
    ok_pixel(440, 315, YELLOW, "larger, other colour in the new part");

    /* Hidden and shown again */
    ShowWindow(hWnd, SW_HIDE);
    Pump();
    ok_pixel(350, 225, GREEN, "hidden");
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok_pixel(250, 225, GREEN, "shown again, key");
    ok_pixel(350, 225, YELLOW, "shown again, other colour");

    /* The window below goes: what is below that shows */
    ShowWindow(hBelow, SW_HIDE);
    Pump();
    {
        COLORREF c = ScreenPixel(250, 225);

        ok(!Near(c, GREEN) && !Near(c, KEY), "the window below hidden, key: 0x%06lx\n", c);
    }
    ok_pixel(350, 225, YELLOW, "the window below hidden, other colour");

    DestroyWindow(hWnd);
    DestroyWindow(hBelow);
}

/* Also with WS_EX_TRANSPARENT: what the window drew while it had a key covers what is below it once the key is gone */
static void Test_KeyChanged(DWORD ExStyle)
{
    HWND hBelow = CreateBelow(), hWnd = CreateTop(ExStyle | WS_EX_LAYERED);

    /* Shown opaque first, then a key, without a paint message of its own being needed */
    SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok_pixel(150, 175, KEY, "alpha 255, left");
    ok_pixel(250, 175, BLUE, "alpha 255, right");
    ok(SetLayeredWindowAttributes(hWnd, KEY, 255, LWA_COLORKEY | LWA_ALPHA), "SetLayeredWindowAttributes failed: %lu\n", GetLastError());
    Pump();
    ok_pixel(150, 175, RED, "key given while shown, key");
    ok_pixel(250, 175, BLUE, "key given while shown, other colour");

    /* Another key: the two halves change their roles */
    SetLayeredWindowAttributes(hWnd, BLUE, 0, LWA_COLORKEY);
    Pump();
    ok_pixel(150, 175, KEY, "another key, left");
    ok_pixel(250, 175, RED, "another key, right");

    /* No key any more */
    SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
    Pump();
    ok_pixel(150, 175, KEY, "key gone, left");
    ok_pixel(250, 175, BLUE, "key gone, right");
    Below(hBelow, GREEN);
    ok_pixel(150, 175, KEY, "key gone, below changed, left");
    ok_pixel(250, 175, BLUE, "key gone, below changed, right");
    ok_pixel(75, 75, GREEN, "key gone, below changed, beside the window");

    /* And again; then not layered any more */
    SetLayeredWindowAttributes(hWnd, KEY, 0, LWA_COLORKEY);
    Pump();
    ok_pixel(150, 175, GREEN, "key given again, key");
    SetWindowLongPtrW(hWnd, GWL_EXSTYLE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
    Pump();
    ok_pixel(150, 175, KEY, "not layered, left");
    ok_pixel(250, 175, BLUE, "not layered, right");

    DestroyWindow(hWnd);
    DestroyWindow(hBelow);
}

/* A window that is given its key before it is shown, paints once and then loses the key */
static void Test_KeyTakenAway(DWORD ExStyle)
{
    HWND hBelow = CreateBelow(), hWnd = CreateTop(ExStyle | WS_EX_LAYERED);

    SetLayeredWindowAttributes(hWnd, KEY, 0, LWA_COLORKEY);
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok_pixel(250, 175, BLUE, "key given before the window is shown, other colour");
    SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
    Pump();
    ok_pixel(150, 175, KEY, "key taken away, left");
    ok_pixel(250, 175, BLUE, "key taken away, right");
    Below(hBelow, GREEN);
    ok_pixel(150, 175, KEY, "key taken away, below changed, left");
    ok_pixel(250, 175, BLUE, "key taken away, below changed, right");
    ok_pixel(75, 75, GREEN, "key taken away, below changed, beside the window");

    DestroyWindow(hWnd);
    DestroyWindow(hBelow);
}

/* The alpha that goes with the key applies to the rest of the window */
static void Test_KeyAndAlpha(void)
{
    HWND hBelow = CreateBelow(), hWnd = CreateTop(WS_EX_LAYERED);

    SetLayeredWindowAttributes(hWnd, KEY, 128, LWA_COLORKEY | LWA_ALPHA);
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok_pixel(150, 175, RED, "key and alpha 128, key");
    ok_pixel(250, 175, RGB(100, 0, 100), "key and alpha 128, other colour");

    DestroyWindow(hWnd);
    DestroyWindow(hBelow);
}

/* A child window with the key's colour, and a window region */
static void Test_KeyChildAndRegion(void)
{
    HWND hBelow = CreateBelow(), hWnd = CreateTop(WS_EX_LAYERED), hChild;

    SetLayeredWindowAttributes(hWnd, KEY, 0, LWA_COLORKEY);
    SetWindowLongPtrW(hWnd, GWL_STYLE, GetWindowLongPtrW(hWnd, GWL_STYLE) | WS_CLIPCHILDREN);
    /* Its left 100 pixels have the key's colour, the next 20 are blue */
    hChild = CreateWindowExW(0, L"LckTop", L"", WS_CHILD | WS_VISIBLE, 70, 20, 120, 60, hWnd, NULL, GetModuleHandleW(NULL), NULL);
    ok(hChild != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    Pump();
    ok_pixel(250, 150, RED, "key in a child window");
    ok_pixel(280, 150, BLUE, "other colour in a child window");
    ok_pixel(250, 220, BLUE, "other colour below the child window");

    SetWindowRgn(hWnd, CreateRectRgn(0, 0, 150, 150), TRUE);
    Pump();
    ok_pixel(280, 220, RED, "outside the window region");
    ok_pixel(240, 220, BLUE, "inside the window region");
    ok_pixel(150, 220, RED, "inside the window region, key");

    DestroyWindow(hWnd);
    DestroyWindow(hBelow);
}

START_TEST(LayeredColorKey)
{
    WNDCLASSW wc = { 0 };
    HDC hdc = GetDC(NULL);
    INT Bpp = GetDeviceCaps(hdc, BITSPIXEL);

    ReleaseDC(NULL, hdc);
    if (Bpp != 32)
    {
        skip("needs a screen of 32 bpp\n");
        return;
    }
#ifndef _WIN64
    if (is_reactos())
    {
        BOOL bWow64 = FALSE;

        if (!IsWow64Process(GetCurrentProcess(), &bWow64) || !bWow64)
        {
            skip("windows have no surfaces on this architecture, the colour key is not applied\n");
            return;
        }
    }
#endif
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = TopProc;
    wc.lpszClassName = L"LckTop";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());
    wc.lpfnWndProc = BelowProc;
    wc.lpszClassName = L"LckBelow";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    Test_KeyBeforeShow(0);
    Test_KeyBeforeShow(WS_EX_TRANSPARENT);
    Test_KeyChanged(0);
    Test_KeyChanged(WS_EX_TRANSPARENT);
    Test_KeyTakenAway(0);
    Test_KeyTakenAway(WS_EX_TRANSPARENT);
    Test_KeyAndAlpha();
    Test_KeyChildAndRegion();
}
