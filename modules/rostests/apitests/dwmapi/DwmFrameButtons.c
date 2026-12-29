/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The caption buttons of a window that extends its frame into the top of the client area
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <dwmapi.h>

/*
 * A program written for the Desktop Window Manager that takes the caption into its client area and extends the
 * frame into the top of it passes the messages of its window to DwmDefWindowProc first: the answer for the hit test
 * over the minimize, maximize and close buttons comes from there, and the buttons are drawn in the strip.
 * The size, place and look of the buttons that Windows draws were not measured: this checks the ones ReactOS uses,
 * the size and place of the classic frame (SM_CXSIZE by SM_CYSIZE, at the top right edge of the window, inside its
 * border) and the look of the caption buttons of the loaded visual style.
 * The click is made without the mouse: the hit test is asked for the point as the system asks for it, and the
 * answer is sent with the button message of the system, with the release of the button posted before it.
 */

typedef HRESULT (WINAPI *PFN_DWMEXTEND)(HWND, const MARGINS *);
typedef BOOL (WINAPI *PFN_DWMDEF)(HWND, UINT, WPARAM, LPARAM, LRESULT *);
typedef BOOL (WINAPI *PFN_SETGLASSIMAGE)(HWND, HBITMAP);

#define WX     120
#define WY     90
#define WCX    420
#define WCY    240
#define STRIP  60

static PFN_DWMDEF g_pDef;
static UINT g_Command;
static int g_Closes;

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
    } while (GetTickCount() - Start < 300);
}

static LRESULT CALLBACK
WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT lr;

    if (g_pDef && g_pDef(hwnd, msg, wParam, lParam, &lr))
        return lr;
    switch (msg)
    {
        case WM_NCCALCSIZE:
            return 0;
        case WM_NCPAINT:
            return 0;
        case WM_NCACTIVATE:
            return TRUE;
        case WM_ERASEBKGND:
            return 1;
        case WM_SYSCOMMAND:
            g_Command = (UINT)(wParam & 0xFFF0);
            break;
        case WM_CLOSE:
            g_Closes++;
            return 0;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;

            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
            rc.bottom = STRIP;
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static COLORREF
ScreenAt(int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, x, y);

    ReleaseDC(NULL, hdc);
    return c;
}

static void
NearColor(const char *What, COLORREF c, COLORREF Want)
{
    int Diff = abs((int)GetRValue(c) - (int)GetRValue(Want)) + abs((int)GetGValue(c) - (int)GetGValue(Want)) +
               abs((int)GetBValue(c) - (int)GetBValue(Want));

    ok(Diff <= 6, "%s: %02x%02x%02x, expected about %02x%02x%02x\n", What, GetRValue(c), GetGValue(c), GetBValue(c),
       GetRValue(Want), GetGValue(Want), GetBValue(Want));
}

/* The button on the screen is the part of the style's WINDOW class, drawn on the colour of the frame */
static void
StyleButton(const char *What, const RECT *rc, int Part)
{
    HMODULE hUxtheme = LoadLibraryW(L"uxtheme.dll");
    HANDLE (WINAPI *pOpen)(HWND, LPCWSTR) = (void *)GetProcAddress(hUxtheme, "OpenThemeData");
    HRESULT (WINAPI *pDraw)(HANDLE, HDC, int, int, const RECT *, const RECT *) = (void *)GetProcAddress(hUxtheme, "DrawThemeBackground");
    HRESULT (WINAPI *pClose)(HANDLE) = (void *)GetProcAddress(hUxtheme, "CloseThemeData");
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 0, 0, 1, 32, BI_RGB } };
    RECT r = { 0, 0, rc->right - rc->left, rc->bottom - rc->top };
    HANDLE theme = pOpen ? pOpen(NULL, L"WINDOW") : NULL;
    HDC hdc = CreateCompatibleDC(NULL);
    HBRUSH frame = CreateSolidBrush(RGB(0x00, 0x6F, 0xC7));
    HBITMAP hbm, old;
    void *bits;
    int x, y, Wrong = 0;

    bmi.bmiHeader.biWidth = r.right;
    bmi.bmiHeader.biHeight = -r.bottom;
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    old = SelectObject(hdc, hbm);
    FillRect(hdc, &r, frame);
    ok(theme && pDraw && SUCCEEDED(pDraw(theme, hdc, Part, 1, &r, NULL)), "%s: the style did not draw part %d\n", What, Part);
    for (y = 0; y < r.bottom; y++)
    {
        for (x = 0; x < r.right; x++)
        {
            COLORREF Got = ScreenAt(rc->left + x, rc->top + y), Want = GetPixel(hdc, x, y);

            if (abs((int)GetRValue(Got) - (int)GetRValue(Want)) + abs((int)GetGValue(Got) - (int)GetGValue(Want)) +
                abs((int)GetBValue(Got) - (int)GetBValue(Want)) > 6)
                Wrong++;
        }
    }
    ok(!Wrong, "%s: %d of %ld pixels differ from the style's button\n", What, Wrong, r.right * r.bottom);
    if (theme)
        pClose(theme);
    SelectObject(hdc, old);
    DeleteObject(hbm);
    DeleteObject(frame);
    DeleteDC(hdc);
}

/* The rectangles of the buttons in screen coordinates, as the classic frame has them */
static void
ButtonRects(HWND hwnd, RECT *close, RECT *max, RECT *min)
{
    RECT wnd;
    int bx = GetSystemMetrics(SM_CXFRAME), by = GetSystemMetrics(SM_CYFRAME);
    int cx = GetSystemMetrics(SM_CXSIZE), cy = GetSystemMetrics(SM_CYSIZE);
    int right;

    GetWindowRect(hwnd, &wnd);
    right = wnd.right - bx;
    SetRect(close, right - cx, wnd.top + by + 2, right - 2, wnd.top + by + cy - 2);
    right -= cx + 1;
    SetRect(max, right - cx + 1, wnd.top + by + 2, right - 1, wnd.top + by + cy - 2);
    right -= cx - 2;
    SetRect(min, right - cx + 1, wnd.top + by + 2, right - 1, wnd.top + by + cy - 2);
}

static LRESULT
HitTest(HWND hwnd, int x, int y)
{
    return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y));
}

/* A click on the button the hit test finds at the point */
static UINT
Click(HWND hwnd, const RECT *rc)
{
    int x = (rc->left + rc->right) / 2, y = (rc->top + rc->bottom) / 2;
    LRESULT ht = HitTest(hwnd, x, y);

    g_Command = 0;
    PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(0, 0));
    SendMessageW(hwnd, WM_NCLBUTTONDOWN, ht, MAKELPARAM(x, y));
    Pump();
    return g_Command;
}

/* ReactOS reports composition only while a visual style is active */
static BOOL CompositionOn(HMODULE hDwmapi)
{
    HRESULT (WINAPI *pIsEnabled)(BOOL *) = (HRESULT (WINAPI *)(BOOL *))GetProcAddress(hDwmapi, "DwmIsCompositionEnabled");
    BOOL Enabled = FALSE;

    return pIsEnabled && SUCCEEDED(pIsEnabled(&Enabled)) && Enabled;
}

START_TEST(DwmFrameButtons)
{
    HMODULE hDwmapi = LoadLibraryW(L"dwmapi.dll");
    PFN_DWMEXTEND pExtend;
    PFN_SETGLASSIMAGE pImage = (PFN_SETGLASSIMAGE)GetProcAddress(GetModuleHandleW(L"user32.dll"), "NitroSetWindowGlassImage");
    WNDCLASSW wc = { 0 };
    MARGINS Margins = { 0, 0, STRIP, 0 };
    RECT close, max, min, rcOut;
    HWND hwnd;
    HDC hdc;
    LRESULT lr = 0;
    BOOL ret;

    if (!hDwmapi || !pImage)
    {
        skip("dwmapi.dll or the glass export of user32 is not available\n");
        return;
    }
    pExtend = (PFN_DWMEXTEND)GetProcAddress(hDwmapi, "DwmExtendFrameIntoClientArea");
    g_pDef = (PFN_DWMDEF)GetProcAddress(hDwmapi, "DwmDefWindowProc");
    if (!pExtend || !g_pDef)
    {
        skip("DwmExtendFrameIntoClientArea or DwmDefWindowProc is not available\n");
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

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DwmFrameButtonsTest";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"buttons", WS_OVERLAPPEDWINDOW,
                           WX, WY, WCX, WCY, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    /* A window without the frame extended: DwmDefWindowProc leaves the hit test alone */
    ButtonRects(hwnd, &close, &max, &min);
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM((close.left + close.right) / 2, (close.top + close.bottom) / 2), &lr);
    ok(!ret, "DwmDefWindowProc handled the hit test of a window that has no extended frame\n");

    if (!CompositionOn(hDwmapi))
    {
        /* No visual style: the frame is not extended, the window keeps its own caption and the hit test stays its own */
        ok(pExtend(hwnd, &Margins) == DWM_E_COMPOSITIONDISABLED, "DwmExtendFrameIntoClientArea did not report composition off\n");
        lr = 0;
        ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM((close.left + close.right) / 2, (close.top + close.bottom) / 2), &lr);
        ok(!ret, "composition off: DwmDefWindowProc handled the hit test\n");
        DestroyWindow(hwnd);
        skip("Desktop composition is off (no visual style is active): the rows of the frame's buttons need one\n");
        return;
    }

    ok(SUCCEEDED(pExtend(hwnd, &Margins)), "DwmExtendFrameIntoClientArea failed\n");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    Pump();

    ButtonRects(hwnd, &close, &max, &min);
    GetWindowRect(hwnd, &rcOut);
    ok(rcOut.left == WX && rcOut.top == WY, "window at %ld,%ld\n", rcOut.left, rcOut.top);

    /* the hit test over the buttons, through DwmDefWindowProc */
    lr = 0;
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM((close.left + close.right) / 2, (close.top + close.bottom) / 2), &lr);
    ok(ret && lr == HTCLOSE, "close: handled %d, result %ld\n", ret, (long)lr);
    lr = 0;
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM((max.left + max.right) / 2, (max.top + max.bottom) / 2), &lr);
    ok(ret && lr == HTMAXBUTTON, "maximize: handled %d, result %ld\n", ret, (long)lr);
    lr = 0;
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM((min.left + min.right) / 2, (min.top + min.bottom) / 2), &lr);
    ok(ret && lr == HTMINBUTTON, "minimize: handled %d, result %ld\n", ret, (long)lr);
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM(WX + 30, WY + 30), &lr);
    ok(!ret, "DwmDefWindowProc handled a point of the strip that is no button\n");
    ret = g_pDef(hwnd, WM_NCHITTEST, 0, MAKELPARAM(WX + 100, WY + STRIP + 40), &lr);
    ok(!ret, "DwmDefWindowProc handled a point of the client area\n");
    ok(HitTest(hwnd, (close.left + close.right) / 2, (close.top + close.bottom) / 2) == HTCLOSE, "the window proc does not see HTCLOSE\n");

    /* the buttons are drawn in the strip, on the colour of the frame */
    SetCursorPos(WX + WCX / 2, WY + WCY - 20);
    Pump();
    StyleButton("close button", &close, 18);
    StyleButton("maximize button", &max, 17);
    StyleButton("minimize button", &min, 15);
    NearColor("strip left of the buttons", ScreenAt(WX + 30, WY + 30), RGB(0x00, 0x6F, 0xC7));
    NearColor("client area below the strip", ScreenAt(WX + 100, WY + STRIP + 40), RGB(255, 255, 255));

    /* clicking the buttons */
    ok(Click(hwnd, &max) == SC_MAXIMIZE, "maximize button: command %04x\n", g_Command);
    ok(IsZoomed(hwnd), "the window is not maximized\n");
    ShowWindow(hwnd, SW_RESTORE);
    Pump();
    ok(!IsZoomed(hwnd), "the window is still maximized\n");
    ButtonRects(hwnd, &close, &max, &min);
    ok(Click(hwnd, &min) == SC_MINIMIZE, "minimize button: command %04x\n", g_Command);
    ok(IsIconic(hwnd), "the window is not minimized\n");
    ShowWindow(hwnd, SW_RESTORE);
    Pump();
    ok(!IsIconic(hwnd), "the window is still minimized\n");
    ButtonRects(hwnd, &close, &max, &min);
    g_Closes = 0;
    ok(Click(hwnd, &close) == SC_CLOSE, "close button: command %04x\n", g_Command);
    ok(g_Closes == 1, "WM_CLOSE sent %d times\n", g_Closes);

    /* what the picture under the strip is checked for (return values only) */
    {
        typedef BOOL (WINAPI *PFN_SETTOP)(HWND, int);
        PFN_SETTOP pTop = (PFN_SETTOP)GetProcAddress(GetModuleHandleW(L"user32.dll"), "NitroSetWindowGlassTop");
        BITMAPINFO bmi;
        HBITMAP hbm;
        void *bits;
        HDC hdcScr = GetDC(NULL);
        HWND hwndPlain;

        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        /* The strip has a window of its own (extended again after the clicks), the picture is bigger than the strip: it is cut */
        ok(SUCCEEDED(pExtend(hwnd, &Margins)), "DwmExtendFrameIntoClientArea failed\n");
        bmi.bmiHeader.biWidth = 3000;
        bmi.bmiHeader.biHeight = -200;
        hbm = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ok(hbm != NULL, "CreateDIBSection failed\n");
        if (hbm)
        {
            memset(bits, 0, 3000 * 200 * 4);
            ok(pImage(hwnd, hbm) != FALSE, "a picture bigger than the strip was refused\n");
            ok(pImage(hwnd, NULL) != FALSE, "removing the picture failed\n");
            DeleteObject(hbm);
        }
        /* a bitmap that is not a 32 bpp DIB section */
        hbm = CreateCompatibleBitmap(hdcScr, 100, 20);
        ok(!pImage(hwnd, hbm), "a device bitmap was taken\n");
        DeleteObject(hbm);
        bmi.bmiHeader.biWidth = 100;
        bmi.bmiHeader.biHeight = -20;
        bmi.bmiHeader.biBitCount = 16;
        hbm = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ok(!pImage(hwnd, hbm), "a 16 bpp DIB section was taken\n");
        DeleteObject(hbm);
        ok(!pImage(hwnd, (HBITMAP)(ULONG_PTR)0x12345), "an invalid handle was taken\n");
        /* a window that has no strip, and a window of another process */
        hwndPlain = CreateWindowExW(0, L"STATIC", L"plain", WS_POPUP, 0, 0, 50, 50, NULL, NULL, wc.hInstance, NULL);
        bmi.bmiHeader.biBitCount = 32;
        hbm = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ok(!pImage(hwndPlain, hbm), "a picture was taken for a window without a strip\n");
        ok(!pImage(GetDesktopWindow(), hbm), "a picture was taken for the desktop window\n");
        ok(!pImage(GetShellWindow(), hbm), "a picture was taken for the shell window\n");
        DeleteObject(hbm);
        if (hwndPlain)
            DestroyWindow(hwndPlain);
        /* the height of the strip is bounded */
        if (pTop)
        {
            ok(!pTop(hwnd, 0x8000), "a strip of 0x8000 pixels was taken\n");
            ok(!pTop(hwnd, -1), "a negative strip was taken\n");
            ok(pTop(hwnd, 0x7FFF) != FALSE, "a strip of 0x7FFF pixels was refused\n");
            ok(pTop(hwnd, STRIP) != FALSE, "the strip could not be set back\n");
            /* a strip higher than the window: the picture is cut to the window */
            ok(pTop(hwnd, 0x7FFF) != FALSE, "a strip of 0x7FFF pixels was refused\n");
            bmi.bmiHeader.biWidth = 100;
            bmi.bmiHeader.biHeight = -4000;
            hbm = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
            if (hbm)
            {
                memset(bits, 0, 100 * 4000 * 4);
                ok(pImage(hwnd, hbm) != FALSE, "a picture taller than the window was refused\n");
                DeleteObject(hbm);
            }
            ok(pImage(hwnd, NULL) != FALSE, "removing the picture failed\n");
            ok(pTop(hwnd, STRIP) != FALSE, "the strip could not be set back\n");
        }
        /* a picture of more than a million pixels is refused; the call changes nothing */
        if (pTop)
        {
            HWND hwndBig = CreateWindowExW(0, wc.lpszClassName, L"big", WS_OVERLAPPEDWINDOW, 0, 0, 2400, 800,
                                           NULL, NULL, wc.hInstance, NULL);

            ok(hwndBig != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
            if (hwndBig)
            {
                RECT rcc;

                GetClientRect(hwndBig, &rcc);
                /* the strip is as high as the client area (the call cuts it to it) */
                ok(pTop(hwndBig, 2000) != FALSE, "a strip of 2000 pixels was refused\n");
                if ((ULONGLONG)rcc.right * rcc.bottom <= 1024 * 1024)
                {
                    skip("the client area of the window is too small: %ldx%ld\n", rcc.right, rcc.bottom);
                }
                else
                {
                    bmi.bmiHeader.biWidth = rcc.right;
                    bmi.bmiHeader.biHeight = -rcc.bottom;
                    hbm = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
                    ok(hbm != NULL, "CreateDIBSection failed\n");
                    if (hbm)
                    {
                        memset(bits, 0, (SIZE_T)rcc.right * rcc.bottom * 4);
                        ok(!pImage(hwndBig, hbm), "a picture of more than a million pixels was taken\n");
                        ok(pTop(hwndBig, 100) != FALSE, "the strip could not be made smaller\n");
                        ok(pImage(hwndBig, hbm) != FALSE, "a picture cut to a strip of 100 pixels was refused\n");
                        DeleteObject(hbm);
                    }
                }
                DestroyWindow(hwndBig);
            }
        }
        ReleaseDC(NULL, hdcScr);
    }

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
