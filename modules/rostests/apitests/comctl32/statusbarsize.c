/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A status bar that follows the size of its parent (version 5 class): when the parent is
 *              resized at the top or at the bottom edge, the bar is moved without the no-redraw flag, gets
 *              a paint that covers the whole bar after every step, and no pixel of the bar is left over
 *              from before the step (the screen after the steps equals the screen after a full repaint).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>

extern HANDLE _CreateV5ActCtx(void);

#define STEPS       6
#define STEP_PX     8

static HWND g_Main, g_Edit, g_Bar;
static WNDPROC g_BarProc;
static UINT g_MoveFlags;
static int g_MoveCount;
static RECT g_PaintUnion;
static int g_PaintCount;

static void UnionRectInto(RECT *Dest, const RECT *Add)
{
    if (IsRectEmpty(Dest))
        *Dest = *Add;
    else
        UnionRect(Dest, Dest, Add);
}

static LRESULT CALLBACK BarProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_WINDOWPOSCHANGING)
    {
        const WINDOWPOS *Pos = (const WINDOWPOS *)lParam;

        if (!(Pos->flags & SWP_NOMOVE) || !(Pos->flags & SWP_NOSIZE))
        {
            g_MoveFlags = Pos->flags;
            g_MoveCount++;
        }
    }
    else if (msg == WM_PAINT)
    {
        RECT Update;

        if (GetUpdateRect(hwnd, &Update, FALSE))
        {
            UnionRectInto(&g_PaintUnion, &Update);
            g_PaintCount++;
        }
    }
    return CallWindowProcW(g_BarProc, hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
        {
            RECT Client, Bar;
            int Parts[3];

            if (!g_Bar)
                break;
            GetClientRect(hwnd, &Client);
            SendMessageW(g_Bar, WM_SIZE, 0, 0);
            GetWindowRect(g_Bar, &Bar);
            Client.bottom -= Bar.bottom - Bar.top;
            MoveWindow(g_Edit, 0, 0, Client.right, Client.bottom, TRUE);
            GetClientRect(g_Bar, &Bar);
            Parts[0] = max(Bar.right - 240, 120);
            Parts[1] = max(Bar.right - 120, 240);
            Parts[2] = -1;
            SendMessageW(g_Bar, SB_SETPARTS, 3, (LPARAM)Parts);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Pump(DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    while ((int)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    }
}

static BYTE *ReadScreen(int *Width, int *Height)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    HDC Screen = GetDC(NULL), Mem = CreateCompatibleDC(Screen);
    BITMAPINFO Info = {{ sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB }};
    void *Bits = NULL;
    HBITMAP Bmp = CreateDIBSection(Screen, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    HGDIOBJ Old;
    BYTE *Copy = NULL;

    if (Bmp)
    {
        Old = SelectObject(Mem, Bmp);
        BitBlt(Mem, 0, 0, w, h, Screen, 0, 0, SRCCOPY | CAPTUREBLT);
        GdiFlush();
        Copy = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)w * h * 4);
        if (Copy)
            memcpy(Copy, Bits, (SIZE_T)w * h * 4);
        SelectObject(Mem, Old);
        DeleteObject(Bmp);
    }
    DeleteDC(Mem);
    ReleaseDC(NULL, Screen);
    *Width = w;
    *Height = h;
    return Copy;
}

/* The pixels of Area that differ between the two reads by more than 40 in the sum of the colour channels */
static int CountDifferent(const BYTE *A, const BYTE *B, int Width, const RECT *Area, RECT *Box)
{
    int x, y, Count = 0;

    SetRectEmpty(Box);

    for (y = Area->top; y < Area->bottom; y++)
    {
        for (x = Area->left; x < Area->right; x++)
        {
            const BYTE *p = A + ((SIZE_T)y * Width + x) * 4, *q = B + ((SIZE_T)y * Width + x) * 4;

            if (abs(p[0] - q[0]) + abs(p[1] - q[1]) + abs(p[2] - q[2]) > 40)
            {
                RECT Pixel = { x, y, x + 1, y + 1 };

                UnionRectInto(Box, &Pixel);
                Count++;
            }
        }
    }
    return Count;
}

static void RunOperation(const char *Name, int DeltaTop, int DeltaBottom)
{
    RECT Start, Now, Area, Box;
    int Step, Width, Height, Stale;
    BYTE *Before, *After;

    GetWindowRect(g_Main, &Start);
    for (Step = 1; Step <= STEPS; Step++)
    {
        int Top = Start.top + DeltaTop * Step / STEPS;
        int Bottom = Start.bottom + DeltaBottom * Step / STEPS;
        RECT Client;

        g_MoveCount = 0;
        g_MoveFlags = 0;
        g_PaintCount = 0;
        SetRectEmpty(&g_PaintUnion);
        SetWindowPos(g_Main, NULL, Start.left, Top, Start.right - Start.left, Bottom - Top, SWP_NOZORDER | SWP_NOACTIVATE);
        Pump(60);

        ok(g_MoveCount == 1, "%s step %d: the bar was moved %d times\n", Name, Step, g_MoveCount);
        ok((g_MoveFlags & SWP_NOREDRAW) == 0, "%s step %d: the bar is moved without redraw, flags %04x\n", Name, Step, g_MoveFlags);
        ok((g_MoveFlags & ~SWP_NOACTIVATE) == SWP_NOZORDER, "%s step %d: wrong position flags %04x\n", Name, Step, g_MoveFlags);
        GetClientRect(g_Bar, &Client);
        ok(g_PaintCount >= 1, "%s step %d: the bar got no paint\n", Name, Step);
        ok(EqualRect(&g_PaintUnion, &Client), "%s step %d: the paint covers %ld,%ld,%ld,%ld of the bar %ld,%ld,%ld,%ld\n",
           Name, Step, g_PaintUnion.left, g_PaintUnion.top, g_PaintUnion.right, g_PaintUnion.bottom,
           Client.left, Client.top, Client.right, Client.bottom);
    }
    Pump(500);

    Before = ReadScreen(&Width, &Height);
    RedrawWindow(g_Main, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(400);
    After = ReadScreen(&Width, &Height);
    if (!Before || !After)
    {
        skip("%s: no screen read\n", Name);
    }
    else
    {
        GetWindowRect(g_Main, &Now);
        IntersectRect(&Area, &Now, &(RECT){ 0, 0, Width, Height });
        Stale = CountDifferent(Before, After, Width, &Area, &Box);
        ok(Stale == 0, "%s: %d pixels of the window were left over from before the steps, in %ld,%ld,%ld,%ld (window %ld,%ld,%ld,%ld)\n",
           Name, Stale, Box.left, Box.top, Box.right, Box.bottom, Now.left, Now.top, Now.right, Now.bottom);
    }
    if (Before) HeapFree(GetProcessHeap(), 0, Before);
    if (After) HeapFree(GetProcessHeap(), 0, After);
}

static void TestSteps(void)
{
    WNDCLASSW wc = { 0 };
    int Parts[3] = { 360, 480, -1 };

    wc.lpfnWndProc = MainProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"StatusBarSizeMain";
    ok(RegisterClassW(&wc), "RegisterClass failed %lu\n", GetLastError());

    g_Main = CreateWindowExW(0, wc.lpszClassName, L"statusbar", WS_OVERLAPPEDWINDOW, 100, 80, 600, 380, NULL, NULL, wc.hInstance, NULL);
    ok(g_Main != NULL, "CreateWindow failed\n");
    if (!g_Main)
        goto done;
    g_Edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
                             0, 0, 10, 10, g_Main, NULL, wc.hInstance, NULL);
    g_Bar = CreateStatusWindowW(WS_CHILD | WS_VISIBLE | CCS_BOTTOM | SBARS_SIZEGRIP, L"status", g_Main, 1);
    ok(g_Edit && g_Bar, "child windows were not created\n");
    if (!g_Edit || !g_Bar)
        goto done;
    g_BarProc = (WNDPROC)SetWindowLongPtrW(g_Bar, GWLP_WNDPROC, (LONG_PTR)BarProc);
    SendMessageW(g_Main, WM_SIZE, 0, 0);
    SendMessageW(g_Bar, SB_SETPARTS, 3, (LPARAM)Parts);
    SendMessageW(g_Bar, SB_SETTEXTW, 0, (LPARAM)L"Ln 1, Col 1");
    SendMessageW(g_Bar, SB_SETTEXTW, 1, (LPARAM)L"Windows (CRLF)");
    SendMessageW(g_Bar, SB_SETTEXTW, 2, (LPARAM)L"UTF-8");
    SetWindowPos(g_Main, HWND_TOPMOST, 100, 80, 600, 380, SWP_SHOWWINDOW);
    Pump(1000);
    RedrawWindow(g_Main, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(300);

    RunOperation("top-in", STEP_PX * STEPS, 0);
    RunOperation("top-out", -STEP_PX * STEPS, 0);
    RunOperation("bottom-out", 0, STEP_PX * STEPS);
    RunOperation("bottom-in", 0, -STEP_PX * STEPS);

done:
    if (g_Main)
        DestroyWindow(g_Main);
    g_Main = g_Edit = g_Bar = NULL;
    UnregisterClassW(L"StatusBarSizeMain", GetModuleHandleW(NULL));
}

START_TEST(statusbarsize)
{
    HANDLE hV5ActCtx;
    ULONG_PTR cookie;
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };

    LoadLibraryW(L"comctl32.dll");
    hV5ActCtx = _CreateV5ActCtx();
    ok(hV5ActCtx != INVALID_HANDLE_VALUE, "CreateActCtxW failed\n");
    if (hV5ActCtx == INVALID_HANDLE_VALUE)
        return;
    if (ActivateActCtx(hV5ActCtx, &cookie))
    {
        InitCommonControlsEx(&icc);
        TestSteps();
        DeactivateActCtx(0, cookie);
    }
    ReleaseActCtx(hV5ActCtx);
}
