/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UpdateLayeredWindow on a child window keeps the content at the child's place
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045, process with a Windows 8+ compatibility manifest; without it a
 * layered child window is not created): UpdateLayeredWindow on a layered child with pptDst NULL shows the
 * content at the child's own place and nothing at the screen origin. A layered child with
 * SetLayeredWindowAttributes(255) shows what is drawn into it with GDI.
 */

#include "precomp.h"

#define CHILD_X 60
#define CHILD_Y 40
#define CHILD_W 70
#define CHILD_H 50

static void Pump(void)
{
    MSG Msg;
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < 300)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    }
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 1, 1), hbmOld = SelectObject(hdcMem, hbm);
    COLORREF Color;

    BitBlt(hdcMem, 0, 0, 1, 1, hdcScreen, x, y, SRCCOPY | CAPTUREBLT);
    Color = GetPixel(hdcMem, 0, 0);
    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return Color;
}

static LRESULT CALLBACK GreenProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_ERASEBKGND)
    {
        RECT rc;
        HBRUSH hbr = CreateSolidBrush(RGB(0, 160, 0));

        GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, hbr);
        DeleteObject(hbr);
        return 1;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

START_TEST(UpdateLayeredChild)
{
    static const COLORREF ParentColor = RGB(240, 240, 240);
    WNDCLASSW wc = { 0 }, wcGreen = { 0 };
    HWND Top, Child;
    HDC hdcScreen, hdcMem;
    HBITMAP hbm;
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), CHILD_W, -CHILD_H, 1, 32, BI_RGB } };
    DWORD *Bits;
    SIZE Size = { CHILD_W, CHILD_H };
    POINT Src = { 0, 0 };
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    COLORREF Before, Got;
    int i;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = CreateSolidBrush(ParentColor);
    wc.lpszClassName = L"UpdateLayeredChildTop";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");
    wcGreen = wc;
    wcGreen.lpfnWndProc = GreenProc;
    wcGreen.lpszClassName = L"UpdateLayeredChildGreen";
    ok(RegisterClassW(&wcGreen) != 0, "RegisterClassW failed\n");

    /* Top-level window at 200,150: any content shown at the screen origin is a fault */
    Top = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 200, 150, 300, 200, NULL, NULL, wc.hInstance, NULL);
    ok(Top != NULL, "top-level window not created\n");
    if (!Top)
        return;
    Pump();

    /* Layered child, UpdateLayeredWindow with pptDst NULL: content stays at the child's place */
    Child = CreateWindowExW(WS_EX_LAYERED, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, CHILD_X, CHILD_Y, CHILD_W, CHILD_H,
                            Top, NULL, wc.hInstance, NULL);
    ok(Child != NULL, "layered child not created (error %lu)\n", GetLastError());
    hdcScreen = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdcScreen);
    hbm = CreateDIBSection(hdcMem, &bi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (Child && hbm)
    {
        SelectObject(hdcMem, hbm);
        for (i = 0; i < CHILD_W * CHILD_H; i++)
            Bits[i] = 0xff00ff00;   /* opaque green, premultiplied */
        Before = ScreenPixel(CHILD_W / 2, CHILD_H / 2);
        ok(UpdateLayeredWindow(Child, hdcScreen, NULL, &Size, hdcMem, &Src, 0, &Blend, ULW_ALPHA),
           "UpdateLayeredWindow failed, error %lu\n", GetLastError());
        Pump();
        Got = ScreenPixel(200 + CHILD_X + CHILD_W / 2, 150 + CHILD_Y + CHILD_H / 2);
        ok(Got == RGB(0, 255, 0), "content at the child's place is %06lx\n", Got);
        Got = ScreenPixel(CHILD_W / 2, CHILD_H / 2);
        ok(Got == Before, "screen origin changed from %06lx to %06lx\n", Before, Got);
        DestroyWindow(Child);
    }

    /* Layered child with SetLayeredWindowAttributes(255): its own background is shown */
    Child = CreateWindowExW(WS_EX_LAYERED, wcGreen.lpszClassName, L"", WS_CHILD | WS_VISIBLE, CHILD_X, CHILD_Y, CHILD_W, CHILD_H,
                            Top, NULL, wc.hInstance, NULL);
    ok(Child != NULL, "layered child not created (error %lu)\n", GetLastError());
    if (Child)
    {
        ok(SetLayeredWindowAttributes(Child, 0, 255, LWA_ALPHA), "SetLayeredWindowAttributes failed\n");
        Pump();
        Got = ScreenPixel(200 + CHILD_X + CHILD_W / 2, 150 + CHILD_Y + CHILD_H / 2);
        ok(Got == RGB(0, 160, 0), "layered child with attributes shows %06lx\n", Got);
        DestroyWindow(Child);
    }

    if (hbm) DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    DestroyWindow(Top);
}
