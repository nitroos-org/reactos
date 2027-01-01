/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test a window region that grows where the window is covered or off the screen
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define WINDOW_COLOR RGB(0, 0, 200)
#define COVER_COLOR  RGB(200, 200, 0)

static LRESULT CALLBACK
RgnWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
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

/* The samples of the part of the window from left to right that do not have the color */
static void
CheckColumns(HWND hwnd, int left, int right, COLORREF color, const char *what)
{
    HDC screen = GetDC(NULL);
    COLORREF found = color;
    RECT rect;
    int x, y, wrong = 0;

    GetWindowRect(hwnd, &rect);
    for (y = 5; y < 200; y += 10)
    {
        for (x = left + 5; x < right; x += 10)
        {
            COLORREF pixel = GetPixel(screen, rect.left + x, rect.top + y);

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

/*
 * The region of a window of 300 x 200 that shows its left 100 columns grows to width columns (0: it has none any more)
 * while the window is covered, or is off the screen. Then the cover goes, or the window moves inside.
 */
static void
TestRegion(const char *what, BOOL cover, int width)
{
    HWND below, hwnd, over = NULL;

    below = CreateWindowExW(WS_EX_TOOLWINDOW, L"WindowRgnCovered", L"", WS_POPUP, 50, 20, 450, 300, NULL, NULL,
                            GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(below, GWLP_USERDATA, COVER_COLOR);
    ShowWindow(below, SW_SHOWNA);
    hwnd = CreateWindowExW(0, L"WindowRgnCovered", L"", WS_POPUP, 100, 50, 300, 200, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    ok(below != NULL && hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, WINDOW_COLOR);
    ok(SetWindowRgn(hwnd, CreateRectRgn(0, 0, 100, 200), TRUE), "%s: SetWindowRgn failed\n", what);
    ShowWindow(hwnd, SW_SHOWNA);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Pump();
    if (!cover)
    {
        SetWindowPos(hwnd, NULL, GetSystemMetrics(SM_CXSCREEN) + 50, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump();
    }
    else
    {
        /* It leaves the left 50 columns of the window uncovered */
        over = CreateWindowExW(WS_EX_TOOLWINDOW, L"WindowRgnCovered", L"", WS_POPUP, 150, 30, 300, 250, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
        SetWindowLongPtrW(over, GWLP_USERDATA, COVER_COLOR);
        ShowWindow(over, SW_SHOWNA);
        SetWindowPos(over, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        Pump();
    }

    ok(SetWindowRgn(hwnd, width ? CreateRectRgn(0, 0, width, 200) : NULL, TRUE), "%s: SetWindowRgn failed\n", what);
    Pump();
    if (cover)
        DestroyWindow(over);
    else
        SetWindowPos(hwnd, NULL, 100, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();

    CheckColumns(hwnd, 0, width ? width : 300, WINDOW_COLOR, what);
    if (width)
        CheckColumns(hwnd, width, 300, COVER_COLOR, what);

    DestroyWindow(hwnd);
    DestroyWindow(below);
    Pump();
}

START_TEST(WindowRgnCovered)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = RgnWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"WindowRgnCovered";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    TestRegion("covered, region removed", TRUE, 0);
    TestRegion("covered, region grows", TRUE, 200);
    TestRegion("off the screen, region removed", FALSE, 0);
    TestRegion("off the screen, region grows", FALSE, 200);
}
