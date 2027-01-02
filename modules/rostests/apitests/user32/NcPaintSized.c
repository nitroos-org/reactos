/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the WM_NCPAINT and WM_ERASEBKGND a top-level window gets when its size changes
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define EDGE  RGB(0, 0, 200)
#define STALE RGB(255, 255, 255)

static char s_Log[64];
static BOOL s_DrawOver;
static BOOL s_HiddenDefault;

static void Note(char c)
{
    size_t Len = strlen(s_Log);

    if (Len + 1 < sizeof(s_Log))
    {
        s_Log[Len] = c;
        s_Log[Len + 1] = 0;
    }
}

static void Fill(HDC hdc, int Left, int Top, int Right, int Bottom, COLORREF Color)
{
    RECT rc = { Left, Top, Right, Bottom };
    HBRUSH hbr = CreateSolidBrush(Color);

    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
}

/* The window has a frame of one pixel, which it draws itself */
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC hdc;

    switch (msg)
    {
        case WM_NCCALCSIZE:
            InflateRect((RECT *)lParam, -1, -1);
            return 0;

        case WM_NCACTIVATE:
            return TRUE;

        case WM_NCPAINT:
            Note('N');
            if (s_HiddenDefault)
            {
                /* DefWindowProc draws nothing in a window that is not visible */
                LONG_PTR Style = GetWindowLongPtrW(hwnd, GWL_STYLE);

                SetWindowLongPtrW(hwnd, GWL_STYLE, Style & ~WS_VISIBLE);
                DefWindowProcW(hwnd, msg, wParam, lParam);
                SetWindowLongPtrW(hwnd, GWL_STYLE, Style);
            }
            GetWindowRect(hwnd, &rc);
            OffsetRect(&rc, -rc.left, -rc.top);
            hdc = GetWindowDC(hwnd);
            Fill(hdc, 0, 0, rc.right, 1, EDGE);
            Fill(hdc, 0, 0, 1, rc.bottom, EDGE);
            Fill(hdc, rc.right - 1, 0, rc.right, rc.bottom, EDGE);
            Fill(hdc, 0, rc.bottom - 1, rc.right, rc.bottom, EDGE);
            ReleaseDC(hwnd, hdc);
            return 0;

        case WM_ERASEBKGND:
            Note('E');
            return 1;

        case WM_SIZE:
            Note('S');
            if (s_DrawOver)
            {
                hdc = GetWindowDC(hwnd);
                Fill(hdc, 1, 1, 2000, 2000, STALE);
                ReleaseDC(hwnd, hdc);
            }
            return 0;

        case WM_PAINT:
            Note('P');
            hdc = BeginPaint(hwnd, &ps);
            FillRect(hdc, &ps.rcPaint, GetStockObject(WHITE_BRUSH));
            EndPaint(hwnd, &ps);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* The system draws the frame and the background */
static LRESULT CALLBACK DefaultWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    switch (msg)
    {
        case WM_NCPAINT:
            Note('N');
            break;

        case WM_ERASEBKGND:
            Note('E');
            break;

        case WM_SIZE:
            Note('S');
            break;

        case WM_PAINT:
            Note('P');
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Pump(void)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < 300);
}

static void Size(HWND hwnd, int cx, int cy)
{
    s_Log[0] = 0;
    SetWindowPos(hwnd, NULL, 0, 0, cx, cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
}

static void CheckEdge(HWND hwnd, int cx, int cy, const char *What)
{
    HDC hdc = GetWindowDC(hwnd);
    COLORREF Right = GetPixel(hdc, cx - 1, cy / 2);
    COLORREF Bottom = GetPixel(hdc, cx / 2, cy - 1);

    ReleaseDC(hwnd, hdc);
    ok(Right == EDGE, "%s: the right edge is %06lx\n", What, Right);
    ok(Bottom == EDGE, "%s: the bottom edge is %06lx\n", What, Bottom);
}

/* A window with the frame and the background of the system gets both messages once, before WM_SIZE */
static void Test_Default(void)
{
    HRESULT (WINAPI *pDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
    WNDCLASSW wc = { 0 };
    RECT rcClient, rcWindow;
    HRGN hrgnFrame, hrgnClient;
    HMODULE hDwmApi;
    INT Policy = 1; /* DWMNCRP_DISABLED */
    HWND hwnd;

    wc.lpfnWndProc = DefaultWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"NcPaintSizedDefault";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           60, 60, 600, 400, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd)
    {
        skip("No window\n");
        return;
    }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Pump();

    Size(hwnd, 500, 320);
    ok(!strcmp(s_Log, "NES"), "default, made smaller: %s\n", s_Log);
    Size(hwnd, 600, 400);
    ok(!strcmp(s_Log, "NESP"), "default, made larger: %s\n", s_Log);

    /* Only the frame is invalid, and RDW_ERASENOW: both messages, nothing to paint */
    GetClientRect(hwnd, &rcClient);
    MapWindowPoints(hwnd, NULL, (POINT *)&rcClient, 2);
    GetWindowRect(hwnd, &rcWindow);
    OffsetRect(&rcWindow, -rcClient.left, -rcClient.top);
    OffsetRect(&rcClient, -rcClient.left, -rcClient.top);
    hrgnFrame = CreateRectRgnIndirect(&rcWindow);
    hrgnClient = CreateRectRgnIndirect(&rcClient);
    CombineRgn(hrgnFrame, hrgnFrame, hrgnClient, RGN_DIFF);
    s_Log[0] = 0;
    RedrawWindow(hwnd, NULL, hrgnFrame, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_ERASENOW);
    Pump();
    ok(!strcmp(s_Log, "NE"), "default, frame redrawn: %s\n", s_Log);
    DeleteObject(hrgnFrame);
    DeleteObject(hrgnClient);

    /* Without non-client rendering it gets them twice */
    hDwmApi = LoadLibraryW(L"dwmapi.dll");
    pDwmSetWindowAttribute = hDwmApi ? (void *)GetProcAddress(hDwmApi, "DwmSetWindowAttribute") : NULL;
    if (pDwmSetWindowAttribute && pDwmSetWindowAttribute(hwnd, 2 /* DWMWA_NCRENDERING_POLICY */, &Policy, sizeof(Policy)) == S_OK)
    {
        Pump();
        Size(hwnd, 500, 320);
        ok(!strcmp(s_Log, "NESNE"), "default, no rendering, made smaller: %s\n", s_Log);
    }
    else
    {
        skip("No DwmSetWindowAttribute\n");
    }
    if (hDwmApi)
        FreeLibrary(hDwmApi);

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

START_TEST(NcPaintSized)
{
    WNDCLASSW wc = { 0 };
    RECT rc = { 0, 0, 200, 100 };
    HWND hwnd;

    Test_Default();

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"NcPaintSizedTest";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           60, 60, 600, 400, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd)
    {
        skip("No window\n");
        return;
    }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Pump();

    /* Nothing of the client area has to be painted, and both messages come before and after WM_SIZE */
    Size(hwnd, 500, 320);
    ok(!strcmp(s_Log, "NESNE"), "made smaller: %s\n", s_Log);
    CheckEdge(hwnd, 500, 320, "made smaller");

    /* No WM_ERASEBKGND is left over for what is painted later */
    s_Log[0] = 0;
    RedrawWindow(hwnd, &rc, NULL, RDW_INVALIDATE);
    Pump();
    ok(!strcmp(s_Log, "P"), "invalidated: %s\n", s_Log);

    Size(hwnd, 600, 400);
    ok(!strcmp(s_Log, "NESNEP"), "made larger: %s\n", s_Log);
    CheckEdge(hwnd, 600, 400, "made larger");

    /* What the program draws over its frame in WM_SIZE does not stay */
    s_DrawOver = TRUE;
    Size(hwnd, 500, 320);
    s_DrawOver = FALSE;
    ok(!strcmp(s_Log, "NESNE"), "made smaller, drawn over: %s\n", s_Log);
    CheckEdge(hwnd, 500, 320, "made smaller, drawn over");

    /* Nor in a window with a region */
    SetWindowRgn(hwnd, CreateRectRgn(0, 0, 2000, 2000), TRUE);
    Pump();
    s_DrawOver = TRUE;
    Size(hwnd, 480, 300);
    s_DrawOver = FALSE;
    CheckEdge(hwnd, 480, 300, "with a region, drawn over");

    /* Nor when the program calls DefWindowProc without WS_VISIBLE and draws the frame itself */
    s_HiddenDefault = TRUE;
    Size(hwnd, 600, 400);
    s_DrawOver = TRUE;
    Size(hwnd, 500, 320);
    s_DrawOver = FALSE;
    CheckEdge(hwnd, 500, 320, "default without WS_VISIBLE, drawn over");
    s_HiddenDefault = FALSE;

    /* Both messages come after WM_SIZE for a maximized window, too */
    s_Log[0] = 0;
    ShowWindow(hwnd, SW_MAXIMIZE);
    Pump();
    ok(strstr(s_Log, "SNE") != NULL, "maximized: %s\n", s_Log);
    DestroyWindow(hwnd);

    /* A window without a caption gets them once */
    hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"", WS_POPUP, 60, 60, 600, 400,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "No window\n");
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Pump();
    Size(hwnd, 500, 320);
    ok(!strcmp(s_Log, "NES"), "popup, made smaller: %s\n", s_Log);
    DestroyWindow(hwnd);

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
