/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A glass window that moves or grows blends over what lies behind it, not over its own old pixels
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Vertical red and blue stripes 10 px wide are drawn by a window of the test. A glass popup with a transparent margin
 * (a 32 bpp copy whose margin has alpha 0) is shown over them, drawn, moved to the right and grown; after each step the
 * margin of the popup must show the stripe that is really under it.
 */

#include "precomp.h"

typedef BOOL (WINAPI *PFN_SETGLASS)(HWND, BOOL);

static LRESULT CALLBACK
BackProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH hbrRed = CreateSolidBrush(RGB(200, 0, 0)), hbrBlue = CreateSolidBrush(RGB(0, 0, 200));
        RECT rc;
        int x;

        for (x = 0; x < 700; x += 10)
        {
            SetRect(&rc, x, 0, x + 10, 500);
            FillRect(hdc, &rc, (x / 10) % 2 ? hbrBlue : hbrRed);
        }
        DeleteObject(hbrRed);
        DeleteObject(hbrBlue);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void
Pump(void)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < 200);
}

static void
Draw(HWND hwnd, int cx, int cy)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    DWORD *pBits;
    HDC hdcMem = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    HDC hdc = GetDC(hwnd);
    int i;

    SelectObject(hdcMem, hbm);
    for (i = 0; i < cx * cy; i++)
    {
        BOOL bCard = i % cx >= 20 && i % cx < cx - 20 && i / cx >= 20 && i / cx < cy - 20;
        pBits[i] = bCard ? 0xFFFFFFFF : 0;
    }
    BitBlt(hdc, 0, 0, cx, cy, hdcMem, 0, 0, SRCCOPY);
    ReleaseDC(hwnd, hdc);
    DeleteDC(hdcMem);
    DeleteObject(hbm);
}

static void
Check(const char *What, int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, x, y);
    COLORREF e = (x / 10) % 2 ? RGB(0, 0, 200) : RGB(200, 0, 0);
    int Diff = abs((int)GetRValue(c) - (int)GetRValue(e)) + abs((int)GetBValue(c) - (int)GetBValue(e)) + GetGValue(c);

    ReleaseDC(NULL, hdc);
    ok(Diff < 10, "%s (%d,%d): %06lx, the stripe behind is %06lx\n", What, x, y, c, e);
}

START_TEST(GlassMove)
{
    PFN_SETGLASS pSetGlass = (PFN_SETGLASS)GetProcAddress(GetModuleHandleW(L"user32.dll"), "NitroSetWindowGlass");
    WNDCLASSW wc = { 0 };
    HWND hwndBack, hwnd;
    HDC hdc;
    int x;

    if (!pSetGlass)
    {
        skip("NitroSetWindowGlass is not exported\n");
        return;
    }
    hdc = GetDC(NULL);
    if (GetDeviceCaps(hdc, BITSPIXEL) < 24)
    {
        skip("screen has fewer than 24 bits per pixel\n");
        ReleaseDC(NULL, hdc);
        return;
    }
    ReleaseDC(NULL, hdc);

    wc.lpfnWndProc = BackProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GlassMoveBack";
    RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"GlassMoveGlass";
    RegisterClassW(&wc);

    hwndBack = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"GlassMoveBack", L"", WS_POPUP | WS_VISIBLE,
                               0, 0, 700, 500, NULL, NULL, wc.hInstance, NULL);
    ok(hwndBack != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hwndBack)
        return;
    UpdateWindow(hwndBack);
    Pump();

    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"GlassMoveGlass", L"", WS_POPUP,
                           100, 100, 200, 150, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hwnd)
    {
        DestroyWindow(hwndBack);
        return;
    }
    ok(pSetGlass(hwnd, TRUE), "NitroSetWindowGlass failed: %lu\n", GetLastError());

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Pump();
    Draw(hwnd, 200, 150);
    Pump();
    for (x = 101; x < 120; x += 6)
        Check("shown, margin", x, 175);

    SetWindowPos(hwnd, NULL, 135, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    Draw(hwnd, 200, 150);
    Pump();
    for (x = 136; x < 155; x += 6)
        Check("moved, margin left", x, 175);
    for (x = 316; x < 335; x += 6)
        Check("moved, margin right", x, 175);

    SetWindowPos(hwnd, NULL, 0, 0, 260, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    Draw(hwnd, 260, 200);
    Pump();
    for (x = 376; x < 395; x += 6)
        Check("grown, margin right", x, 200);
    Check("grown, margin bottom", 200, 290);

    DestroyWindow(hwnd);
    DestroyWindow(hwndBack);
}
