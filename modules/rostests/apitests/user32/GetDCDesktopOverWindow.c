/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The DC of the desktop window reaches the screen under a window that covers it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Windows 10 (measured, 1280x800, topmost full-screen popup shown): GetDC(GetDesktopWindow()) and GetWindowDC(GetDesktopWindow())
 * give a clip box of the whole screen (SIMPLEREGION), and a fill through them shows on the screen under the cover window;
 * GetDCEx(desktop, NULL, DCX_CACHE | DCX_LOCKWINDOWUPDATE) and GetDC(NULL) behave the same.
 */

#include "precomp.h"

#define MARK RGB(0xFF, 0x00, 0x00)
#define COVER RGB(0x00, 0xC8, 0x00)

static LRESULT CALLBACK
CoverProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH hbr = CreateSolidBrush(COVER);
        RECT rc;

        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void
Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static void
Probe(const char *name, HDC hdc, int x, int y)
{
    RECT rcClip = { 0 }, rcFill = { x, y, x + 40, y + 40 };
    HBRUSH hbr = CreateSolidBrush(MARK);
    HDC hdcScreen = GetDC(NULL);
    COLORREF mark;
    int type, cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);

    ok(hdc != NULL, "%s: no DC\n", name);
    if (!hdc)
        goto done;

    type = GetClipBox(hdc, &rcClip);
    ok(type == SIMPLEREGION, "%s: clip box type %d (%ld,%ld)-(%ld,%ld)\n", name, type,
       rcClip.left, rcClip.top, rcClip.right, rcClip.bottom);
    ok(rcClip.left == 0 && rcClip.top == 0 && rcClip.right == cx && rcClip.bottom == cy,
       "%s: clip box (%ld,%ld)-(%ld,%ld), expected (0,0)-(%d,%d)\n", name,
       rcClip.left, rcClip.top, rcClip.right, rcClip.bottom, cx, cy);
    FillRect(hdc, &rcFill, hbr);
    GdiFlush();
    /* Read right after the fill: a repaint of the cover window must not be able to hide the mark */
    mark = GetPixel(hdcScreen, x + 20, y + 20);
    ok(mark == MARK, "%s: the screen under the cover window reads 0x%08lx\n", name, mark);
done:
    ReleaseDC(NULL, hdcScreen);
    DeleteObject(hbr);
}

START_TEST(GetDCDesktopOverWindow)
{
    WNDCLASSW wc = { 0 };
    HWND hwndCover, hwndDesktop = GetDesktopWindow();
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    HDC hdc;

    wc.lpfnWndProc = CoverProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GetDCDesktopOverWindowCover";
    RegisterClassW(&wc);
    hwndCover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"cover", WS_POPUP | WS_VISIBLE,
                                0, 0, cx, cy, NULL, NULL, wc.hInstance, NULL);
    if (!hwndCover)
    {
        skip("no cover window (%lu)\n", GetLastError());
        return;
    }
    Pump(500);

    hdc = GetDC(hwndDesktop);
    Probe("GetDC(desktop)", hdc, 100, 100);
    ReleaseDC(hwndDesktop, hdc);

    hdc = GetWindowDC(hwndDesktop);
    Probe("GetWindowDC(desktop)", hdc, 200, 100);
    ReleaseDC(hwndDesktop, hdc);

    hdc = GetDCEx(hwndDesktop, NULL, DCX_CACHE | DCX_LOCKWINDOWUPDATE);
    Probe("GetDCEx(desktop, DCX_LOCKWINDOWUPDATE)", hdc, 300, 100);
    ReleaseDC(hwndDesktop, hdc);

    hdc = GetDC(NULL);
    Probe("GetDC(NULL)", hdc, 400, 100);
    ReleaseDC(NULL, hdc);

    DestroyWindow(hwndCover);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
