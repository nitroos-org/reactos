/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test moving, resizing and hiding windows while a popup covers them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define PARENT_COLOR RGB(200, 0, 0)
#define UPPER_COLOR  RGB(0, 200, 0)
#define LOWER_COLOR  RGB(0, 0, 200)

static int s_minimizedPaints, s_minimizedNcPaints;
static HWND s_calcWindow, s_calcHide;

static LRESULT CALLBACK
CoveredWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (IsIconic(hwnd))
    {
        if (message == WM_PAINT)
            s_minimizedPaints++;
        if (message == WM_NCPAINT)
            s_minimizedNcPaints++;
    }
    /* As when another thread hides the window above at that moment */
    if (message == WM_NCCALCSIZE && hwnd == s_calcWindow && s_calcHide != NULL)
    {
        HWND hide = s_calcHide;

        s_calcHide = NULL;
        ShowWindow(hide, SW_HIDE);
    }
    if (message == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rect;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH brush = CreateSolidBrush((COLORREF)GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        GetClientRect(hwnd, &rect);
        FillRect(hdc, &rect, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static HWND
Create(HWND parent, DWORD style, COLORREF color, int x, int y, int cx, int cy)
{
    HWND hwnd = CreateWindowExW(0, L"CoveredTest", L"", style, x, y, cx, cy, parent, NULL,
                                GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, color);
    ShowWindow(hwnd, SW_SHOWNA);
    InvalidateRect(hwnd, NULL, FALSE);
    return hwnd;
}

static void
Pump(void)
{
    DWORD end = GetTickCount() + 200;
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while ((LONG)(GetTickCount() - end) < 0);
}

/* Every sample of the rows y1 to y2 of the parent's client area has the color */
static void
CheckArea(HWND parent, int y1, int y2, COLORREF color, const char *what)
{
    HDC screen = GetDC(NULL);
    int x, y, wrong = 0;
    COLORREF found = 0;

    for (y = y1; y < y2; y += 3)
    {
        for (x = 5; x < 290; x += 15)
        {
            POINT pt = { x, y };
            COLORREF pixel;

            ClientToScreen(parent, &pt);
            pixel = GetPixel(screen, pt.x, pt.y);
            if (pixel != color)
            {
                found = pixel;
                wrong++;
            }
        }
    }
    ReleaseDC(NULL, screen);
    ok(wrong == 0, "%s: %d samples are not %06lx, one is %06lx\n", what, wrong, color, found);
}

static void
TestCase(const char *what, BOOL defer, BOOL hide)
{
    HWND parent, upper, inner, lower, popup;
    DWORD child = WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    POINT pt = { 30, 90 };

    parent = Create(NULL, WS_POPUP | WS_CLIPCHILDREN, PARENT_COLOR, 100, 50, 300, 400);
    SetForegroundWindow(parent);
    upper = Create(parent, child, UPPER_COLOR, 0, 100, 300, 34);
    inner = Create(upper, child, UPPER_COLOR, 0, 0, 300, 34);
    lower = Create(parent, child, LOWER_COLOR, 0, 134, 300, 200);
    SetWindowPos(upper, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    Pump();

    ClientToScreen(parent, &pt);
    popup = Create(parent, WS_POPUP, RGB(200, 200, 0), pt.x, pt.y, 200, 150);
    Pump();

    if (hide)
    {
        ShowWindow(upper, SW_HIDE);
    }
    else if (defer)
    {
        HDWP hdwp = BeginDeferWindowPos(1);

        hdwp = DeferWindowPos(hdwp, upper, NULL, 0, 129, 300, 34, SWP_NOZORDER | SWP_NOACTIVATE);
        ok(EndDeferWindowPos(hdwp), "EndDeferWindowPos failed: %lu\n", GetLastError());
    }
    else
    {
        SetWindowPos(upper, NULL, 0, 129, 300, 34, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    DestroyWindow(popup);
    Pump();

    if (hide)
        CheckArea(parent, 100, 134, PARENT_COLOR, what);
    else
        CheckArea(parent, 129, 163, UPPER_COLOR, what);
    CheckArea(parent, 163, 334, LOWER_COLOR, what);

    ok(IsWindow(inner) && IsWindow(lower), "%s: a child window is gone\n", what);
    DestroyWindow(parent);
    Pump();
}

typedef enum { GROWS, GROWS_FRAME, MOVED_UNPAINTED } CHANGE;

/* The top-level window itself changes while another window covers a part of it */
static void
TestTopLevel(const char *what, CHANGE change)
{
    COLORREF color = (change == MOVED_UNPAINTED) ? UPPER_COLOR : LOWER_COLOR;
    HWND hwnd, cover;

    hwnd = Create(NULL, WS_POPUP, LOWER_COLOR, 100, 50, (change == MOVED_UNPAINTED) ? 300 : 200, 200);
    Pump();
    cover = Create(NULL, WS_POPUP, RGB(200, 200, 0), 250, 100, 100, 100);
    Pump();

    if (change == MOVED_UNPAINTED)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, color);
        InvalidateRect(hwnd, NULL, FALSE);
        SetWindowPos(hwnd, NULL, 110, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else
    {
        SetWindowPos(hwnd, NULL, 0, 0, 300, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE |
                                                 (change == GROWS_FRAME ? SWP_FRAMECHANGED : 0));
    }
    Pump();

    DestroyWindow(cover);
    Pump();
    CheckArea(hwnd, 5, 195, color, what);

    DestroyWindow(hwnd);
    Pump();
}

/* A window grows while a part of it is off the screen, then it moves inside */
static void
TestOffScreen(const char *what, BOOL below, UINT flags)
{
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = Create(NULL, WS_POPUP, LOWER_COLOR, below ? 100 : width - 100, below ? height - 60 : 50,
                       below ? 300 : 90, below ? 50 : 200);

    Pump();
    SetWindowPos(hwnd, NULL, 0, 0, 300, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | flags);
    Pump();
    SetWindowPos(hwnd, NULL, 100, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    CheckArea(hwnd, 5, 195, LOWER_COLOR, what);

    DestroyWindow(hwnd);
    Pump();
}

static DWORD WINAPI
MinimizeThread(LPVOID param)
{
    ShowWindow((HWND)param, SW_MINIMIZE);
    return 0;
}

/* A window that another thread minimizes is not painted while it is minimized, and is right when it is restored
   (not measured on Windows) */
static void
TestMinimizedByThread(void)
{
    HWND hwnd = Create(NULL, WS_OVERLAPPEDWINDOW, LOWER_COLOR, 100, 50, 400, 300);
    HANDLE thread;
    DWORD wait = WAIT_TIMEOUT;
    int i;

    Pump();
    s_minimizedPaints = s_minimizedNcPaints = 0;
    thread = CreateThread(NULL, 0, MinimizeThread, hwnd, 0, NULL);
    ok(thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (thread != NULL)
    {
        /* The thread sends messages to the window */
        for (i = 0; i < 25; i++)
        {
            Pump();
            wait = WaitForSingleObject(thread, 0);
            if (wait == WAIT_OBJECT_0)
                break;
        }
        ok(wait == WAIT_OBJECT_0, "ShowWindow in the other thread did not return\n");
        CloseHandle(thread);
        Pump();
        ok(IsIconic(hwnd), "the window is not minimized\n");
        ok(s_minimizedPaints == 0, "%d WM_PAINT while minimized\n", s_minimizedPaints);
        ok(s_minimizedNcPaints == 0, "%d WM_NCPAINT while minimized\n", s_minimizedNcPaints);

        ShowWindow(hwnd, SW_RESTORE);
        Pump();
        CheckArea(hwnd, 5, 195, LOWER_COLOR, "window restored");
    }
    DestroyWindow(hwnd);
    Pump();
}

/* The window above goes away while the window under it is asked for its client area: nothing of the two stays behind */
static void
TestUncoveredMeanwhile(const char *what, BOOL minimize)
{
    HWND below, hwnd, cover;

    below = Create(NULL, WS_POPUP, PARENT_COLOR, 10, 50, 300, 400);
    hwnd = Create(NULL, WS_POPUP | WS_MINIMIZEBOX, LOWER_COLOR, 10, 100, 300, 200);
    Pump();
    cover = Create(NULL, WS_POPUP, RGB(200, 200, 0), 10, 100, 300, 200);
    Pump();
    CheckArea(hwnd, 5, 195, RGB(200, 200, 0), "covered");

    s_calcWindow = hwnd;
    s_calcHide = cover;
    if (minimize)
        ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    else
        SetWindowPos(hwnd, NULL, 320, 100, 300, 100, SWP_NOZORDER | SWP_NOACTIVATE);
    ok(s_calcHide == NULL, "%s: no WM_NCCALCSIZE\n", what);
    s_calcWindow = s_calcHide = NULL;
    Pump();
    CheckArea(below, 5, 395, PARENT_COLOR, what);
    if (!minimize)
        CheckArea(hwnd, 5, 95, LOWER_COLOR, what);

    DestroyWindow(cover);
    DestroyWindow(hwnd);
    DestroyWindow(below);
    Pump();
}

typedef enum { REGION_GROWS, REGION_REMOVED, REGION_RESTORED, REGION_SHRINKS } REGION_CHANGE;

/* A window gets a new window region while another window covers a part of it: nothing is missing when that one goes */
static void
TestNewRegion(const char *what, REGION_CHANGE change)
{
    HWND hwnd = Create(NULL, WS_POPUP | WS_MINIMIZEBOX, LOWER_COLOR, 100, 50, 300, 200), cover;
    BOOL shrinks = (change == REGION_SHRINKS);

    ok(SetWindowRgn(hwnd, shrinks ? CreateRectRgn(0, 0, 300, 200) : CreateRectRgn(0, 0, 160, 25), TRUE),
       "%s: SetWindowRgn failed\n", what);
    Pump();
    if (change == REGION_RESTORED)
    {
        ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        Pump();
    }
    cover = Create(NULL, WS_POPUP, RGB(200, 200, 0), 150, 60, 200, 100);
    SetWindowPos(cover, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Pump();
    if (change == REGION_RESTORED)
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    ok(SetWindowRgn(hwnd, change == REGION_REMOVED ? NULL : CreateRectRgn(0, 0, 300, shrinks ? 100 : 200), TRUE),
       "%s: SetWindowRgn failed\n", what);
    Pump();

    DestroyWindow(cover);
    Pump();
    CheckArea(hwnd, 2, shrinks ? 99 : 199, LOWER_COLOR, what);

    DestroyWindow(hwnd);
    Pump();
}

START_TEST(SetWindowPosCovered)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = CoveredWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CoveredTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    TestCase("moved", FALSE, FALSE);
    TestCase("moved in a batch", TRUE, FALSE);
    TestCase("hidden", FALSE, TRUE);
    TestTopLevel("window grows", GROWS);
    TestTopLevel("window grows, new frame", GROWS_FRAME);
    TestTopLevel("window moved before it painted", MOVED_UNPAINTED);
    TestOffScreen("window grows to the right of the screen", FALSE, 0);
    TestOffScreen("window grows below the screen", TRUE, 0);
    TestOffScreen("window grows to the right of the screen, new frame", FALSE, SWP_FRAMECHANGED);
    TestMinimizedByThread();
    TestUncoveredMeanwhile("minimized, uncovered meanwhile", TRUE);
    TestUncoveredMeanwhile("moved and resized, uncovered meanwhile", FALSE);
    TestNewRegion("new region is larger", REGION_GROWS);
    TestNewRegion("region removed", REGION_REMOVED);
    TestNewRegion("restored, then a new region", REGION_RESTORED);
    TestNewRegion("new region is smaller", REGION_SHRINKS);

    UnregisterClassW(L"CoveredTest", GetModuleHandleW(NULL));
}
