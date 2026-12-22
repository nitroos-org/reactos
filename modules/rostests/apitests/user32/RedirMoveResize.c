/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a window shows after it is moved and resized at once (an edge dragged at the top or the left,
 *              a maximize and a restore) is what it painted, at the place where it painted it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The window paints a pattern of 16x16 blocks whose colour tells the block's place in the client area, and paints
 * only what it is asked to (no CS_HREDRAW or CS_VREDRAW): what SetWindowPos keeps of it is not painted again. After
 * every change the pixels on the screen at the centres of the blocks must have the colour of the block that is there.
 * A part that was kept must therefore have moved with the window, as a copy of the bits does.
 *
 * The expected colour is what the window paints itself, so the test holds whatever the system keeps or paints
 * again; that it holds on Windows 10 was not measured (verify on Windows: run this test there). With redirected
 * window surfaces (amd64), the content kept in the surface must not be moved a second time when the window changes
 * its place and its size together.
 */

#include "precomp.h"

#define WX  100
#define WY  100
#define WCX 320
#define WCY 240
#define EDGE 40
#define BLK 16

static COLORREF BlockColour(int x, int y)
{
    return RGB(8 * ((x / BLK) % 32), 8 * ((y / BLK) % 32), 0x80);
}

static LRESULT CALLBACK PatternProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            int x, y;

            for (y = (ps.rcPaint.top / BLK) * BLK; y < ps.rcPaint.bottom; y += BLK)
            {
                for (x = (ps.rcPaint.left / BLK) * BLK; x < ps.rcPaint.right; x += BLK)
                {
                    RECT rc = { x, y, x + BLK, y + BLK };
                    HBRUSH hbr = CreateSolidBrush(BlockColour(x, y));

                    FillRect(hdc, &rc, hbr);
                    DeleteObject(hbr);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Pump(DWORD Ms)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

/* The centre of every third block of the client area that is on the screen: its colour on the screen */
static void CheckWindow(HWND hwnd, const char *Step)
{
    HDC hdcScreen = GetDC(NULL);
    RECT rcClient;
    POINT org = { 0, 0 };
    int x, y, cxScreen = GetSystemMetrics(SM_CXSCREEN), cyScreen = GetSystemMetrics(SM_CYSCREEN);
    int Checked = 0, Wrong = 0;
    COLORREF Got = 0, Want = 0;
    POINT First = { 0, 0 };

    GetClientRect(hwnd, &rcClient);
    ClientToScreen(hwnd, &org);
    for (y = BLK / 2; y < rcClient.bottom; y += 3 * BLK)
    {
        for (x = BLK / 2; x < rcClient.right; x += 3 * BLK)
        {
            COLORREF c;

            if (org.x + x < 0 || org.y + y < 0 || org.x + x >= cxScreen || org.y + y >= cyScreen)
                continue;
            c = GetPixel(hdcScreen, org.x + x, org.y + y);
            Checked++;
            if (c != BlockColour(x, y))
            {
                if (!Wrong)
                {
                    First.x = x;
                    First.y = y;
                    Got = c;
                    Want = BlockColour(x, y);
                }
                Wrong++;
            }
        }
    }
    ReleaseDC(NULL, hdcScreen);
    ok(Checked > 0, "%s: no point of the client area is on the screen\n", Step);
    ok(Wrong == 0, "%s: %d of %d points show another block than the one there, first at client %ld,%ld: %06lX, want %06lX\n",
       Step, Wrong, Checked, First.x, First.y, (ULONG)Got, (ULONG)Want);
}

static void SetPos(HWND hwnd, int x, int y, int cx, int cy, const char *Step)
{
    ok(SetWindowPos(hwnd, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE), "%s: SetWindowPos failed (%lu)\n",
       Step, GetLastError());
    Pump(400);
    CheckWindow(hwnd, Step);
}

START_TEST(RedirMoveResize)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HDC hdc;
    int Bits;

    hdc = GetDC(NULL);
    Bits = GetDeviceCaps(hdc, BITSPIXEL);
    ReleaseDC(NULL, hdc);
    if (Bits < 24)
    {
        skip("the screen has %d bits per pixel: the colours of the blocks are not kept exactly\n", Bits);
        return;
    }

    wc.lpfnWndProc = PatternProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"RedirMoveResize";
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed (%lu)\n", GetLastError());

    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"RedirMoveResize", WS_POPUP | WS_VISIBLE,
                           WX, WY, WCX, WCY, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (!hwnd)
        return;
    UpdateWindow(hwnd);
    Pump(500);
    CheckWindow(hwnd, "shown");

    /* Only moved, or only resized at the bottom and the right: the place of the content in the window is the same */
    SetPos(hwnd, WX + 30, WY + 20, WCX, WCY, "moved");
    SetPos(hwnd, WX, WY, WCX, WCY, "moved back");
    SetPos(hwnd, WX, WY, WCX, WCY + EDGE, "bottom edge out");
    SetPos(hwnd, WX, WY, WCX, WCY, "bottom edge in");
    SetPos(hwnd, WX, WY, WCX + EDGE, WCY, "right edge out");
    SetPos(hwnd, WX, WY, WCX, WCY, "right edge in");

    /* Moved and resized together: an edge dragged at the top or at the left */
    SetPos(hwnd, WX, WY + EDGE, WCX, WCY - EDGE, "top edge in");
    SetPos(hwnd, WX, WY, WCX, WCY, "top edge out");
    SetPos(hwnd, WX + EDGE, WY, WCX - EDGE, WCY, "left edge in");
    SetPos(hwnd, WX, WY, WCX, WCY, "left edge out");
    SetPos(hwnd, WX + EDGE, WY + EDGE, WCX - EDGE, WCY - EDGE, "top left corner in");
    SetPos(hwnd, WX, WY, WCX, WCY, "top left corner out");

    /* Maximized and restored: the frame changes as well (SWP_FRAMECHANGED) */
    ShowWindow(hwnd, SW_MAXIMIZE);
    Pump(600);
    CheckWindow(hwnd, "maximized");
    ShowWindow(hwnd, SW_RESTORE);
    Pump(600);
    CheckWindow(hwnd, "restored");

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
