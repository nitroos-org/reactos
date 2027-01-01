/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test layered windows that change while another window covers them, and that are minimized and restored
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define WINDOW_COLOR RGB(0, 0, 200)
#define CHILD_COLOR  RGB(0, 200, 0)
#define COVER_COLOR  RGB(200, 200, 0)

static int s_paints;
static BOOL s_updateInPaint;

static void UpdateContent(HWND hwnd, int cx, int cy);

static LRESULT CALLBACK
LayeredWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rect;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH brush = CreateSolidBrush((COLORREF)GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        if (!IsIconic(hwnd))
            s_paints++;
        GetClientRect(hwnd, &rect);
        FillRect(hdc, &rect, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &ps);
        if (s_updateInPaint && !IsIconic(hwnd))
            UpdateContent(hwnd, 200, 150);
        return 0;
    }
    if (message == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static HWND
Create(HWND parent, DWORD exStyle, DWORD style, COLORREF color, int x, int y, int cx, int cy)
{
    HWND hwnd = CreateWindowExW(exStyle, L"LayeredCovered", L"", style, x, y, cx, cy, parent, NULL,
                                GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, color);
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

/* How many samples of the rectangle (coordinates of the window) do not have the color on the screen */
static int
CountWrong(HWND hwnd, int left, int top, int right, int bottom, COLORREF color, COLORREF *found)
{
    HDC screen = GetDC(NULL);
    RECT rect;
    int x, y, wrong = 0;

    GetWindowRect(hwnd, &rect);
    for (y = top + 5; y < bottom; y += 10)
    {
        for (x = left + 5; x < right; x += 10)
        {
            COLORREF pixel = GetPixel(screen, rect.left + x, rect.top + y);

            if (pixel != color)
            {
                *found = pixel;
                wrong++;
            }
        }
    }
    ReleaseDC(NULL, screen);
    return wrong;
}

static void
CheckArea(HWND hwnd, int left, int top, int right, int bottom, COLORREF color, const char *what)
{
    COLORREF found = color;
    int wrong = CountWrong(hwnd, left, top, right, bottom, color, &found);

    ok(wrong == 0, "%s: %d samples are not %06lx, one is %06lx\n", what, wrong, color, found);
}

typedef enum { GROWS, MOVES_AND_GROWS, CHILD_SHOWN, CHILD_MOVED, REGION_REMOVED, CHILD_GROWS, CHILD_HIDDEN, CHILD_DESTROYED, CHILD_MOVED_AWAY,
               CHILD_REGION_REMOVED, CHILD_REGION_SET, CHILD_RAISED, SCROLLED, CAPTION_REMOVED, CHANGES } CHANGE;

static const char *const s_changes[CHANGES] =
{
    "grows", "moves and grows", "child shown", "child moved", "region removed", "child grows",
    "child hidden", "child destroyed", "child moved away", "child region removed", "child region set", "child raised",
    "scrolled", "caption removed"
};

/* A window of SetLayeredWindowAttributes changes while another one covers the part that is new; then the cover goes */
static void
TestCovered(CHANGE change)
{
    BOOL grows = (change == GROWS || change == MOVES_AND_GROWS);
    HWND hwnd, child = NULL, cover;
    HWND other;
    BOOL gone = (change == CHILD_HIDDEN || change == CHILD_DESTROYED || change == CHILD_MOVED_AWAY ||
                 change == CHILD_REGION_SET);
    char what[64];

    sprintf(what, "covered window, %s", s_changes[change]);
    hwnd = Create(NULL, WS_EX_LAYERED, WS_POPUP | WS_CLIPCHILDREN, WINDOW_COLOR, 100, 50,
                  grows ? 200 : 300, 200);
    ok(SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA), "%s: error %lu\n", what, GetLastError());
    if (change == CAPTION_REMOVED)
    {
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_CAPTION | WS_CLIPCHILDREN);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    if (change == CHILD_SHOWN || change == CHILD_MOVED || change == CHILD_GROWS || gone ||
        change == CHILD_REGION_REMOVED || change == CHILD_RAISED || change == SCROLLED)
    {
        child = Create(hwnd, 0, WS_CHILD | WS_CLIPSIBLINGS | (change != CHILD_SHOWN ? WS_VISIBLE : 0), CHILD_COLOR,
                       (change == CHILD_MOVED || change == SCROLLED) ? 0 : 200, 50, change == CHILD_GROWS ? 20 : 100, 100);
    }
    if (change == CHILD_RAISED)
    {
        other = Create(hwnd, 0, WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE, COVER_COLOR, 200, 50, 100, 100);
        SetWindowPos(other, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (change == CHILD_REGION_REMOVED)
        SetWindowRgn(child, CreateRectRgn(0, 0, 10, 10), TRUE);
    if (change == REGION_REMOVED)
        SetWindowRgn(hwnd, CreateRectRgn(0, 0, 200, 200), TRUE);
    ShowWindow(hwnd, SW_SHOWNA);
    Pump();

    /* Over the right part of the window as it is after the change */
    cover = Create(NULL, 0, WS_POPUP, COVER_COLOR, 290, 40, 130, 230);
    ShowWindow(cover, SW_SHOWNA);
    SetWindowPos(cover, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Pump();

    s_paints = 0;
    switch (change)
    {
        case GROWS:
            SetWindowPos(hwnd, NULL, 0, 0, 300, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case MOVES_AND_GROWS:
            SetWindowPos(hwnd, NULL, 110, 60, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case CHILD_SHOWN:
            ShowWindow(child, SW_SHOWNA);
            break;
        case CHILD_MOVED:
            SetWindowPos(child, NULL, 200, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case CHILD_GROWS:
            SetWindowPos(child, NULL, 0, 0, 100, 100, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case CHILD_HIDDEN:
            ShowWindow(child, SW_HIDE);
            break;
        case CHILD_DESTROYED:
            DestroyWindow(child);
            break;
        case CHILD_MOVED_AWAY:
            SetWindowPos(child, NULL, 400, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        case CHILD_REGION_REMOVED:
            SetWindowRgn(child, NULL, TRUE);
            break;
        case CHILD_REGION_SET:
            SetWindowRgn(child, CreateRectRgn(0, 0, 0, 0), TRUE);
            break;
        case CHILD_RAISED:
            SetWindowPos(child, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            break;
        case SCROLLED:
            ScrollWindowEx(hwnd, 200, 0, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE);
            break;
        case CAPTION_REMOVED:
            SetWindowLongPtrW(hwnd, GWL_STYLE, (WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE));
            SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            break;
        default:
            SetWindowRgn(hwnd, NULL, TRUE);
            break;
    }
    Pump();
    DestroyWindow(cover);
    Pump();

    ok(s_paints > 0, "%s: no WM_PAINT\n", what);
    CheckArea(hwnd, 0, 0, 200, 200, WINDOW_COLOR, what);
    CheckArea(hwnd, 200, 50, 300, 150, (child && !gone) ? CHILD_COLOR : WINDOW_COLOR, what);
    CheckArea(hwnd, 200, 150, 300, 200, WINDOW_COLOR, what);

    DestroyWindow(hwnd);
    Pump();
}

/* Gives the window an opaque content */
static void
UpdateContent(HWND hwnd, int cx, int cy)
{
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, 0 };
    POINT source = { 0, 0 };
    SIZE size = { cx, cy };
    RECT rect = { 0, 0, cx, cy };
    HDC screen = GetDC(NULL), hdc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, cx, cy);
    HGDIOBJ old = SelectObject(hdc, bitmap);
    HBRUSH brush = CreateSolidBrush(CHILD_COLOR);

    FillRect(hdc, &rect, brush);
    DeleteObject(brush);
    ok(UpdateLayeredWindow(hwnd, screen, NULL, &size, hdc, &source, 0, &blend, ULW_ALPHA),
       "UpdateLayeredWindow failed: %lu\n", GetLastError());
    SelectObject(hdc, old);
    DeleteObject(bitmap);
    DeleteDC(hdc);
    ReleaseDC(NULL, screen);
}

/* A window with the content of UpdateLayeredWindow gets a WM_PAINT when it is restored, and shows what it is given then
   (not measured on Windows) */
static void
TestMinimized(void)
{
    const char *what = "minimized and restored";
    HWND below = Create(NULL, WS_EX_TOOLWINDOW, WS_POPUP, COVER_COLOR, 50, 20, 400, 300);
    HWND hwnd = Create(NULL, WS_EX_LAYERED, WS_POPUP, WINDOW_COLOR, 100, 50, 200, 150);

    ShowWindow(below, SW_SHOWNA);
    ShowWindow(hwnd, SW_SHOWNA);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateContent(hwnd, 200, 150);
    Pump();
    CheckArea(hwnd, 0, 0, 200, 150, CHILD_COLOR, what);

    ShowWindow(hwnd, SW_MINIMIZE);
    Pump();
    ok(IsIconic(hwnd), "%s: the window is not minimized\n", what);
    s_paints = 0;
    ShowWindow(hwnd, SW_RESTORE);
    Pump();
    ok(s_paints > 0, "%s: no WM_PAINT after the restore\n", what);

    ShowWindow(hwnd, SW_MINIMIZE);
    Pump();
    s_updateInPaint = TRUE;
    ShowWindow(hwnd, SW_RESTORE);
    Pump();
    s_updateInPaint = FALSE;
    CheckArea(hwnd, 0, 0, 200, 150, CHILD_COLOR, what);

    DestroyWindow(hwnd);
    DestroyWindow(below);
    Pump();
}

/* A window with the content of UpdateLayeredWindow that SetWindowPos makes larger keeps the content and gets a WM_PAINT
   (not measured on Windows) */
static void
TestSized(void)
{
    HWND hwnd = Create(NULL, WS_EX_LAYERED, WS_POPUP, CHILD_COLOR, 100, 50, 200, 150);

    ShowWindow(hwnd, SW_SHOWNA);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateContent(hwnd, 200, 150);
    Pump();
    s_paints = 0;
    SetWindowPos(hwnd, NULL, 0, 0, 300, 150, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    ok(s_paints > 0, "window made larger: no WM_PAINT\n");
    CheckArea(hwnd, 0, 0, 200, 150, CHILD_COLOR, "window made larger");
    DestroyWindow(hwnd);
    Pump();
}

START_TEST(LayeredCovered)
{
    WNDCLASSW wc = { 0 };
    CHANGE change;

    wc.lpfnWndProc = LayeredWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"LayeredCovered";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    for (change = GROWS; change < CHANGES; change++)
        TestCovered(change);
    TestMinimized();
    TestSized();
}
