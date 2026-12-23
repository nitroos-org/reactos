/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the client area shows moves with the client area when it moves inside its window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A top-level window with a menu of nine items and one child that fills its client area (a STATIC with a sunken edge
 * that paints a white rectangle) is sized in steps like a drag. When the window gets narrower the menu wraps to more
 * rows and the client area moves down inside the window, when it gets wider again the menu unwraps and the client
 * area moves up; a change of the caption, of the thick frame or of the tool window style moves it as well.
 * The child is moved and sized with MoveWindow in the parent's WM_SIZE. What the screen shows afterwards must be
 * what a repaint of the whole window shows: no pixel may differ (the edge of the child, in the place the client area
 * had before, is what stays behind when the old pixels are not moved).
 */

#include "precomp.h"

static HWND g_hwndChild;

static LRESULT CALLBACK ShiftProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_SIZE:
            if (g_hwndChild)
            {
                RECT rc;

                GetClientRect(hWnd, &rc);
                MoveWindow(g_hwndChild, 0, 0, rc.right, rc.bottom, TRUE);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void Pump(DWORD ms)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < ms);
}

/* The screen inside prc, 32 bits per pixel, top-down; NULL when the screen cannot be read */
static DWORD *GrabScreen(const RECT *prc)
{
    int cx = prc->right - prc->left, cy = prc->bottom - prc->top;
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    DWORD *pBits = NULL, *pCopy = NULL;
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    HGDIOBJ old;

    if (hbm && pBits)
    {
        old = SelectObject(hdcMem, hbm);
        if (BitBlt(hdcMem, 0, 0, cx, cy, hdcScreen, prc->left, prc->top, SRCCOPY | CAPTUREBLT))
        {
            GdiFlush();
            pCopy = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cx * cy * sizeof(DWORD));
            if (pCopy)
                CopyMemory(pCopy, pBits, (SIZE_T)cx * cy * sizeof(DWORD));
        }
        SelectObject(hdcMem, old);
    }
    if (hbm)
        DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return pCopy;
}

static int CountDifferent(const DWORD *a, const DWORD *b, int cPixels)
{
    int i, n = 0;

    for (i = 0; i < cPixels; i++)
    {
        int d = abs((int)(a[i] & 0xFF) - (int)(b[i] & 0xFF)) + abs((int)((a[i] >> 8) & 0xFF) - (int)((b[i] >> 8) & 0xFF)) +
                abs((int)((a[i] >> 16) & 0xFF) - (int)((b[i] >> 16) & 0xFF));
        if (d > 40)
            n++;
    }
    return n;
}

/* What a step does: the edges move by dl, dt, dr and db in six steps, or (nStyle) a style comes or goes */
typedef struct
{
    const char *Name;
    int dl, dt, dr, db;
    int Style;  /* 0: none, 1: WS_CAPTION, 2: WS_THICKFRAME, 3: WS_EX_TOOLWINDOW */
} STEP;

static const STEP g_Steps[] =
{
    { "right edge in 1", 0, 0, -150, 0, 0 }, { "right edge in 2", 0, 0, -150, 0, 0 }, { "right edge in 3", 0, 0, -100, 0, 0 },
    { "right edge out 1", 0, 0, 100, 0, 0 }, { "right edge out 2", 0, 0, 150, 0, 0 }, { "right edge out 3", 0, 0, 150, 0, 0 },
    { "left edge in 1", 150, 0, 0, 0, 0 }, { "left edge in 2", 150, 0, 0, 0, 0 }, { "left edge in 3", 100, 0, 0, 0, 0 },
    { "left edge out 1", -100, 0, 0, 0, 0 }, { "left edge out 2", -150, 0, 0, 0, 0 }, { "left edge out 3", -150, 0, 0, 0, 0 },
    { "top left corner in", 200, 40, 0, 0, 0 }, { "top left corner out", -200, -40, 0, 0, 0 },
    { "bottom right corner in", 0, 0, -300, -40, 0 }, { "bottom right corner out", 0, 0, 300, 40, 0 },
    { "caption off", 0, 0, 0, 0, 1 }, { "caption on", 0, 0, 0, 0, 1 },
    { "thick frame off", 0, 0, 0, 0, 2 }, { "thick frame on", 0, 0, 0, 0, 2 },
    { "tool window on", 0, 0, 0, 0, 3 }, { "tool window off", 0, 0, 0, 0, 3 },
};

/* Does one step and returns the pixels that differ from a repaint (-1: no screen) */
static int DoStep(HWND hWnd, const STEP *p)
{
    RECT rc, rcAfter;
    int i, n = -1;
    DWORD *pBefore, *pAfter;

    GetWindowRect(hWnd, &rc);
    if (p->Style)
    {
        LONG_PTR Style = GetWindowLongPtrW(hWnd, GWL_STYLE), ExStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);

        if (p->Style == 1)
            Style ^= WS_CAPTION;
        else if (p->Style == 2)
            Style ^= WS_THICKFRAME;
        else
            ExStyle ^= WS_EX_TOOLWINDOW;
        SetWindowLongPtrW(hWnd, GWL_STYLE, Style);
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, ExStyle);
        SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump(60);
    }
    else
    {
        for (i = 1; i <= 6; i++)
        {
            int l = rc.left + p->dl * i / 6, t = rc.top + p->dt * i / 6;
            int r = rc.right + p->dr * i / 6, b = rc.bottom + p->db * i / 6;

            SetWindowPos(hWnd, NULL, l, t, r - l, b - t, SWP_NOZORDER | SWP_NOACTIVATE);
            Pump(40);
        }
    }
    Pump(150);
    GetWindowRect(hWnd, &rcAfter);
    pBefore = GrabScreen(&rcAfter);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(150);
    pAfter = GrabScreen(&rcAfter);
    if (pBefore && pAfter)
        n = CountDifferent(pBefore, pAfter, (rcAfter.right - rcAfter.left) * (rcAfter.bottom - rcAfter.top));
    HeapFree(GetProcessHeap(), 0, pBefore);
    HeapFree(GetProcessHeap(), 0, pAfter);
    return n;
}

static int ClientTop(HWND hWnd)
{
    POINT pt = { 0, 0 };

    ClientToScreen(hWnd, &pt);
    return pt.y;
}

static int ClientLeft(HWND hWnd)
{
    POINT pt = { 0, 0 };

    ClientToScreen(hWnd, &pt);
    return pt.x;
}

/*
 * The client area moves inside the window at the same size: the vertical scroll bar goes to the left side and the
 * client area moves to the right by its width. Another window, of another colour, overlaps the left part of the
 * window. What the client area shows afterwards must be what a repaint shows, and no pixel of the other window may
 * be in it (outside the place of that window).
 */
static void TestScrollBarSide(HINSTANCE hInst)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd, hOther;
    RECT rcWnd, rcOther;
    int Step, Before, After, n, cRed;
    DWORD *pBefore, *pAfter;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.hbrBackground = CreateSolidBrush(RGB(255, 0, 0));
    wc.lpszClassName = L"ClientAreaShiftRed";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"ClientAreaShift", L"bar", WS_OVERLAPPEDWINDOW | WS_VSCROLL, 100, 80, 640, 420,
                           NULL, NULL, hInst, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hWnd)
        return;
    g_hwndChild = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_WHITERECT, 0, 0, 10, 10, hWnd,
                                  NULL, hInst, NULL);
    SetScrollRange(hWnd, SB_VERT, 0, 100, TRUE);
    SendMessageW(hWnd, WM_SIZE, 0, 0);
    SetWindowPos(hWnd, HWND_TOPMOST, 100, 80, 640, 420, SWP_SHOWWINDOW);
    GetWindowRect(hWnd, &rcWnd);
    SetRect(&rcOther, rcWnd.left + 60, rcWnd.top + 120, rcWnd.left + 260, rcWnd.top + 330);
    hOther = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"ClientAreaShiftRed", NULL,
                             WS_POPUP | WS_VISIBLE, rcOther.left, rcOther.top, rcOther.right - rcOther.left,
                             rcOther.bottom - rcOther.top, NULL, NULL, hInst, NULL);
    ok(hOther != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    Pump(500);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(300);

    for (Step = 0; Step < 3; Step++)
    {
        const char *Name = (Step == 1) ? "scroll bar to the right" :
                           (Step == 2) ? "scroll bar to the left, band not painted" : "scroll bar to the left";
        int x, y, cx, cy, cBlue = 0;

        if (Step == 2)
        {
            /*
             * A band of the client area shows pixels that a repaint would not show (drawn in blue) and is invalid:
             * it is not painted before the client area moves. What is not painted must not be copied to a place that
             * then stays valid: after the move the band is painted again, wherever its pixels would have gone.
             */
            RECT rcBand = { 300, 100, 500, 140 };
            HDC hdc = GetDC(hWnd);
            HBRUSH hBlue = CreateSolidBrush(RGB(0, 0, 255));

            FillRect(hdc, &rcBand, hBlue);
            ReleaseDC(hWnd, hdc);
            DeleteObject(hBlue);
            RedrawWindow(hWnd, &rcBand, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }

        Before = ClientLeft(hWnd);
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE) ^ WS_EX_LEFTSCROLLBAR);
        SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump(300);
        After = ClientLeft(hWnd);
        ok(After != Before, "%s: the client area did not move (%d, %d)\n", Name, Before, After);

        GetWindowRect(hWnd, &rcWnd);
        cx = rcWnd.right - rcWnd.left;
        cy = rcWnd.bottom - rcWnd.top;
        pBefore = GrabScreen(&rcWnd);
        RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
        Pump(300);
        pAfter = GrabScreen(&rcWnd);
        n = -1;
        cRed = -1;
        if (pBefore && pAfter)
        {
            n = CountDifferent(pBefore, pAfter, cx * cy);
            cRed = 0;
            for (y = 0; y < cy; y++)
            {
                for (x = 0; x < cx; x++)
                {
                    DWORD c = pBefore[y * cx + x];
                    POINT pt = { rcWnd.left + x, rcWnd.top + y };

                    if (((c >> 16) & 0xFF) > 200 && ((c >> 8) & 0xFF) < 60 && (c & 0xFF) < 60 && !PtInRect(&rcOther, pt))
                        cRed++;
                    if (((c >> 16) & 0xFF) < 60 && ((c >> 8) & 0xFF) < 60 && (c & 0xFF) > 200)
                        cBlue++;
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, pBefore);
        HeapFree(GetProcessHeap(), 0, pAfter);
        ok(n == 0, "%s: %d pixels of the window differ from what a repaint shows (-1: no screen)\n", Name, n);
        ok(cRed == 0, "%s: %d pixels of the other window are in this one (-1: no screen)\n", Name, cRed);
        if (Step == 2)
            ok(cBlue == 0, "%s: %d pixels that were not painted are in the window (-1: no screen)\n", Name, cBlue);
    }

    DestroyWindow(hOther);
    DestroyWindow(hWnd);
    UnregisterClassW(L"ClientAreaShiftRed", hInst);
    DeleteObject(wc.hbrBackground);
}

START_TEST(ClientAreaShift)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd;
    HMENU hMenu;
    WCHAR Text[32];
    UINT i;
    int TopWide, TopNarrow = 0, n;

    wc.lpfnWndProc = ShiftProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ClientAreaShift";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hMenu = CreateMenu();
    for (i = 0; i < 9; i++)
    {
        wsprintfW(Text, L"&Menu item %u", i + 1);
        AppendMenuW(hMenu, MF_STRING, 100 + i, Text);
    }
    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"ClientAreaShift", L"shift", WS_OVERLAPPEDWINDOW, 100, 80, 640, 420, NULL, hMenu,
                           wc.hInstance, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hWnd)
        return;
    g_hwndChild = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_WHITERECT, 0, 0, 10, 10, hWnd,
                                  NULL, wc.hInstance, NULL);
    ok(g_hwndChild != NULL, "CreateWindowExW STATIC failed: %lu\n", GetLastError());
    SendMessageW(hWnd, WM_SIZE, 0, 0);
    ShowWindow(hWnd, SW_SHOW);
    SetWindowPos(hWnd, HWND_TOPMOST, 100, 80, 640, 420, SWP_SHOWWINDOW);
    Pump(500);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(300);

    if (g_hwndChild)
    {
        TopWide = ClientTop(hWnd);
        for (i = 0; i < ARRAYSIZE(g_Steps); i++)
        {
            n = DoStep(hWnd, &g_Steps[i]);
            ok(n == 0, "%s: %d pixels of the window differ from what a repaint shows (-1: no screen)\n", g_Steps[i].Name, n);
            if (i == 2)
                TopNarrow = ClientTop(hWnd);
        }
        /* The steps are only worth something when the menu did wrap */
        ok(TopNarrow > TopWide, "the menu did not wrap: client top %d narrow, %d wide\n", TopNarrow, TopWide);
    }

    DestroyWindow(hWnd);
    g_hwndChild = NULL;
    TestScrollBarSide(wc.hInstance);
    UnregisterClassW(L"ClientAreaShift", wc.hInstance);
}
