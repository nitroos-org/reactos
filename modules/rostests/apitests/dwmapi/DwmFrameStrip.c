/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The strip of a window that extends its frame into the top of the client area
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <dwmapi.h>

/*
 * A program written for the Desktop Window Manager that takes the caption into its client area
 * (WM_NCCALCSIZE) and asks for the frame to show through its top strip (DwmExtendFrameIntoClientArea,
 * a top margin only) clears the strip with black, which the Desktop Window Manager shows as the frame,
 * and draws its caption text and fades into the client area as a 32 bpp copy with alpha. There is no
 * compositor here: the strip shows the colour that DwmGetColorizationColor answers, and the copy is
 * blended over it. What lies outside the strip is drawn as the program draws it (black stays black).
 * What Windows shows in the strip was not measured: this checks what ReactOS shows, and is skipped
 * where the private export that marks a glass window is not present.
 */

typedef HRESULT (WINAPI *PFN_DWMEXTEND)(HWND, const MARGINS *);
typedef HRESULT (WINAPI *PFN_DWMCOLOR)(DWORD *, BOOL *);
typedef BOOL (WINAPI *PFN_SETGLASS)(HWND, BOOL);

#define WX     120
#define WY     90
#define WCX    420
#define WCY    240
#define STRIP  60

/* 0: the strip is cleared with black; 1: a copy of a DIB section with alpha; 2: StretchDIBits of bits with alpha;
   3: AlphaBlend; 4: the frame drawn into a bitmap of the program first, and that copied */
static int g_Mode;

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

static void
Paint(HDC hdc)
{
    RECT rc;
    HBRUSH hbr;

    /* below the strip: white, with a black block */
    SetRect(&rc, 0, STRIP, WCX, WCY);
    FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetRect(&rc, 300, 150, 380, 220);
    FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));

    /* the strip: black, then a copy with alpha on it */
    SetRect(&rc, 0, 0, WCX, STRIP);
    hbr = (HBRUSH)GetStockObject(BLACK_BRUSH);
    FillRect(hdc, &rc, hbr);
    if (g_Mode == 4)
    {
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), WCX, -STRIP, 1, 32, BI_RGB } };
        HDC hdcMem = CreateCompatibleDC(hdc);
        HBITMAP hbm = CreateCompatibleBitmap(hdc, WCX, STRIP + 40);
        DWORD *pBits = HeapAlloc(GetProcessHeap(), 0, WCX * STRIP * sizeof(DWORD));
        HGDIOBJ old = SelectObject(hdcMem, hbm);
        HBRUSH hbrCol = CreateSolidBrush(RGB(200, 100, 50));
        int x, y;

        PatBlt(hdcMem, 0, 0, WCX, STRIP + 40, BLACKNESS);
        SetRect(&rc, 0, STRIP, WCX, STRIP + 40);
        FillRect(hdcMem, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
        if (pBits)
        {
            for (y = 0; y < STRIP; y++)
            {
                DWORD a = y * 255 / (STRIP - 1);

                for (x = 0; x < WCX; x++)
                    pBits[y * WCX + x] = (a << 24) | (a << 16) | (a << 8) | a;
            }
            StretchDIBits(hdcMem, 0, 0, WCX, STRIP, 0, 0, WCX, STRIP, pBits, &bmi, DIB_RGB_COLORS, SRCCOPY);
            HeapFree(GetProcessHeap(), 0, pBits);
        }
        SetRect(&rc, 300, 10, 340, 30);
        FillRect(hdcMem, &rc, hbrCol);
        BitBlt(hdc, 0, 0, WCX, STRIP + 40, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, old);
        DeleteObject(hbm);
        DeleteObject(hbrCol);
        DeleteDC(hdcMem);
    }
    else if (g_Mode)
    {
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), WCX, -STRIP, 1, 32, BI_RGB } };
        DWORD *pBits = NULL, *pOwn = NULL;
        HDC hdcMem = CreateCompatibleDC(hdc);
        HBITMAP hbm = NULL;
        HGDIOBJ old = NULL;
        int x, y;

        if (g_Mode != 2)
        {
            hbm = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
            if (hbm)
                old = SelectObject(hdcMem, hbm);
        }
        else
        {
            pOwn = pBits = HeapAlloc(GetProcessHeap(), 0, WCX * STRIP * sizeof(DWORD));
        }
        if (pBits)
        {
            for (y = 0; y < STRIP; y++)
            {
                /* a fade from transparent to opaque white, or (3) one translucent white card */
                DWORD a = g_Mode == 3 ? ((y >= 10 && y < 30) ? 128 : 0) : y * 255 / (STRIP - 1);

                for (x = 0; x < WCX; x++)
                    pBits[y * WCX + x] = (g_Mode == 3 && (x < 100 || x >= 200)) ? 0 : ((a << 24) | (a << 16) | (a << 8) | a);
            }
            if (g_Mode == 2)
                StretchDIBits(hdc, 0, 0, WCX, STRIP, 0, 0, WCX, STRIP, pBits, &bmi, DIB_RGB_COLORS, SRCCOPY);
            else if (g_Mode == 3)
            {
                BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

                GdiAlphaBlend(hdc, 0, 0, WCX, STRIP, hdcMem, 0, 0, WCX, STRIP, bf);
            }
            else
                BitBlt(hdc, 0, 0, WCX, STRIP, hdcMem, 0, 0, SRCCOPY);
        }
        if (hbm)
        {
            SelectObject(hdcMem, old);
            DeleteObject(hbm);
        }
        if (pOwn)
            HeapFree(GetProcessHeap(), 0, pOwn);
        DeleteDC(hdcMem);
    }
}

static LRESULT CALLBACK
ChildProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK
WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_NCCALCSIZE:
            /* the client area is the whole window */
            return 0;
        case WM_NCPAINT:
            return 0;
        case WM_NCACTIVATE:
            return TRUE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static COLORREF
Screen(int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, WX + x, WY + y);

    ReleaseDC(NULL, hdc);
    return c;
}

static void
Near(const char *What, COLORREF c, int r, int g, int b)
{
    int Diff = abs((int)GetRValue(c) - r) + abs((int)GetGValue(c) - g) + abs((int)GetBValue(c) - b);

    ok(Diff <= 6, "%s: %02x%02x%02x, expected about %02x%02x%02x\n", What, GetRValue(c), GetGValue(c), GetBValue(c), r, g, b);
}

/* ReactOS reports composition only while a visual style is active */
static BOOL CompositionOn(HMODULE hDwmapi)
{
    HRESULT (WINAPI *pIsEnabled)(BOOL *) = (HRESULT (WINAPI *)(BOOL *))GetProcAddress(hDwmapi, "DwmIsCompositionEnabled");
    BOOL Enabled = FALSE;

    return pIsEnabled && SUCCEEDED(pIsEnabled(&Enabled)) && Enabled;
}

START_TEST(DwmFrameStrip)
{
    HMODULE hDwmapi = LoadLibraryW(L"dwmapi.dll");
    PFN_DWMEXTEND pExtend;
    PFN_DWMCOLOR pColor;
    PFN_SETGLASS pSetGlass = (PFN_SETGLASS)GetProcAddress(GetModuleHandleW(L"user32.dll"), "NitroSetWindowGlass");
    WNDCLASSW wc = { 0 };
    MARGINS Margins = { 0, 0, STRIP, 0 };
    DWORD Color = 0;
    BOOL Opaque = FALSE;
    HWND hwnd;
    HDC hdc;
    int r, g, b, a, y, mode;

    if (!hDwmapi || !pSetGlass)
    {
        skip("dwmapi.dll or the glass export of user32 is not available\n");
        return;
    }
    pExtend = (PFN_DWMEXTEND)GetProcAddress(hDwmapi, "DwmExtendFrameIntoClientArea");
    pColor = (PFN_DWMCOLOR)GetProcAddress(hDwmapi, "DwmGetColorizationColor");
    if (!pExtend || !pColor || FAILED(pColor(&Color, &Opaque)))
    {
        skip("DwmExtendFrameIntoClientArea or DwmGetColorizationColor is not available\n");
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

    r = (Color >> 16) & 0xFF;
    g = (Color >> 8) & 0xFF;
    b = Color & 0xFF;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DwmFrameStripTest";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"strip", WS_OVERLAPPEDWINDOW,
                           WX, WY, WCX, WCY, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;
    if (!CompositionOn(hDwmapi))
    {
        /* No visual style: no strip (the colour is still answered, as above) */
        ok(pExtend(hwnd, &Margins) == DWM_E_COMPOSITIONDISABLED, "DwmExtendFrameIntoClientArea did not report composition off\n");
        DestroyWindow(hwnd);
        skip("Desktop composition is off (no visual style is active): the rows of the strip need one\n");
        return;
    }
    ok(SUCCEEDED(pExtend(hwnd, &Margins)), "DwmExtendFrameIntoClientArea failed\n");

    /* the strip cleared with black */
    g_Mode = 0;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    Pump();
    Near("cleared strip, top", Screen(100, 2), r, g, b);
    Near("cleared strip, bottom", Screen(100, STRIP - 2), r, g, b);
    Near("client area below the strip", Screen(100, STRIP + 30), 255, 255, 255);
    Near("black block below the strip stays black", Screen(340, 190), 0, 0, 0);

    /* the strip with a copy with alpha on it: a DIB section, then the bits of a DIB */
    for (mode = 1; mode <= 2; mode++)
    {
        g_Mode = mode;
        InvalidateRect(hwnd, NULL, FALSE);
        UpdateWindow(hwnd);
        Pump();
        Near(mode == 1 ? "DIB section: transparent end" : "StretchDIBits: transparent end", Screen(100, 0), r, g, b);
        y = STRIP / 2;
        a = y * 255 / (STRIP - 1);
        Near(mode == 1 ? "DIB section: middle" : "StretchDIBits: middle", Screen(100, y), a + (r * (255 - a) + 127) / 255,
             a + (g * (255 - a) + 127) / 255, a + (b * (255 - a) + 127) / 255);
        Near(mode == 1 ? "DIB section: opaque end" : "StretchDIBits: opaque end", Screen(100, STRIP - 1), 255, 255, 255);
        Near("black block below the strip stays black (2)", Screen(340, 190), 0, 0, 0);
    }

    /* the frame drawn into a bitmap of the program first (a memory DC), and that copied over the strip and below it */
    g_Mode = 4;
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
    Pump();
    Near("bitmap copy: transparent end", Screen(100, 0), r, g, b);
    y = STRIP / 2;
    a = y * 255 / (STRIP - 1);
    Near("bitmap copy: middle", Screen(100, y), a + (r * (255 - a) + 127) / 255, a + (g * (255 - a) + 127) / 255,
         a + (b * (255 - a) + 127) / 255);
    Near("bitmap copy: opaque end", Screen(100, STRIP - 1), 255, 255, 255);
    Near("bitmap copy: a colour drawn by GDI stays", Screen(320, 20), 200, 100, 50);
    Near("bitmap copy: below the strip as it is", Screen(100, STRIP + 20), 255, 255, 255);

    /* AlphaBlend of a translucent card over the frame */
    g_Mode = 3;
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
    Pump();
    Near("AlphaBlend: inside the card", Screen(150, 20), 128 + (r * 127 + 127) / 255, 128 + (g * 127 + 127) / 255,
         128 + (b * 127 + 127) / 255);
    Near("AlphaBlend: beside the card", Screen(250, 20), r, g, b);

    /* no margin: black stays black */
    Margins.cyTopHeight = 0;
    ok(SUCCEEDED(pExtend(hwnd, &Margins)), "DwmExtendFrameIntoClientArea failed\n");
    g_Mode = 0;
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
    Pump();
    Near("strip of a window without a margin", Screen(100, 20), 0, 0, 0);

    /* a child window that covers the strip draws into it: the same, the frame belongs to the top-level window */
    {
        WNDCLASSW wcc = { 0 };
        HWND hChild;

        wcc.lpfnWndProc = ChildProc;
        wcc.hInstance = wc.hInstance;
        wcc.lpszClassName = L"DwmFrameStripChild";
        RegisterClassW(&wcc);
        Margins.cyTopHeight = STRIP;
        ok(SUCCEEDED(pExtend(hwnd, &Margins)), "DwmExtendFrameIntoClientArea failed\n");
        g_Mode = 4;
        hChild = CreateWindowExW(0, wcc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, WCX, WCY, hwnd, NULL, wc.hInstance, NULL);
        ok(hChild != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
        InvalidateRect(hwnd, NULL, FALSE);
        UpdateWindow(hwnd);
        Pump();
        Near("child window: transparent end", Screen(100, 0), r, g, b);
        y = STRIP / 2;
        a = y * 255 / (STRIP - 1);
        Near("child window: middle", Screen(100, y), a + (r * (255 - a) + 127) / 255, a + (g * (255 - a) + 127) / 255,
             a + (b * (255 - a) + 127) / 255);
        Near("child window: opaque end", Screen(100, STRIP - 1), 255, 255, 255);
        Near("child window: a colour drawn by GDI stays", Screen(320, 20), 200, 100, 50);
    }

    DestroyWindow(hwnd);
}
