/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     DrawThemeTextEx with DTT_COMPOSITED, DTT_CALLBACK and DTT_GLOWSIZE into a 32 bpp DIB
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <shlwapi.h>

#define DIB_W   700
#define DIB_H   54

static int g_Calls;
static HDC g_CallbackDc;
static WCHAR g_Text[64];
static int g_Cch;
static RECT g_Rect;
static UINT g_Flags;
static LPARAM g_lParam;

static int WINAPI Callback(HDC hdc, LPWSTR text, int cch, LPRECT prc, UINT flags, LPARAM lParam)
{
    g_Calls++;
    g_CallbackDc = hdc;
    lstrcpynW(g_Text, text, cch < 0 ? _countof(g_Text) : min(cch + 1, (int)_countof(g_Text)));
    g_Cch = cch;
    g_Rect = *prc;
    g_Flags = flags;
    g_lParam = lParam;
    return DrawTextW(hdc, text, cch, prc, flags);
}

static HBITMAP CreateTopDownDib(DWORD **ppBits)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER) } };

    bmi.bmiHeader.biWidth = DIB_W;
    bmi.bmiHeader.biHeight = -DIB_H;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)ppBits, NULL, 0);
}

static void PumpFor(int ms)
{
    MSG msg;
    int i;

    for (i = 0; i < ms / 20; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
}

/* Word's call for its title: DTT_COMPOSITED | DTT_CALLBACK | DTT_GLOWSIZE with glow 0 */
static void TestWordTitleCall(HTHEME hTheme, const WCHAR *Class)
{
    DWORD *bits, p;
    HBITMAP hbm;
    HDC hdc;
    DTTOPTS opts = { sizeof(opts) };
    RECT rc;
    HRESULT hr;
    int x, y, changed = 0, outside = 0, alpha0 = 0, alphaMid = 0, alphaFF = 0, notPremultiplied = 0;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateTopDownDib(&bits);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (!hdc || !hbm)
        goto cleanup;
    SelectObject(hdc, hbm);
    memset(bits, 0, DIB_W * DIB_H * sizeof(DWORD));
    SetTextColor(hdc, 0x028A8A8A);
    SetBkMode(hdc, TRANSPARENT);

    SetRect(&rc, 462, 1, 619, 31);
    opts.dwFlags = DTT_COMPOSITED | DTT_CALLBACK | DTT_GLOWSIZE;
    opts.iGlowSize = 0;
    opts.pfnDrawTextCallback = Callback;
    opts.lParam = 77;
    g_Calls = 0;
    hr = DrawThemeTextEx(hTheme, hdc, 1, 1, L"Document1", -1, 0x84008824, &rc, &opts);
    GdiFlush();

    ok(hr == S_OK, "%S: DrawThemeTextEx returned 0x%lx\n", Class, hr);
    ok(g_Calls == 1, "%S: the callback was called %d times\n", Class, g_Calls);
    if (g_Calls)
    {
        ok(g_CallbackDc != NULL, "%S: the callback got no DC\n", Class);
        ok(!wcscmp(g_Text, L"Document1"), "%S: the callback got the text %S\n", Class, g_Text);
        ok(g_Cch == -1, "%S: the callback got cch %d\n", Class, g_Cch);
        ok(g_Rect.left == 0 && g_Rect.top == 0 && g_Rect.right == 157 && g_Rect.bottom == 30,
           "%S: the callback got the rectangle %ld,%ld,%ld,%ld, not one of its own at 0,0\n",
           Class, g_Rect.left, g_Rect.top, g_Rect.right, g_Rect.bottom);
        ok(g_Flags == 0x84008824, "%S: the callback got the flags 0x%x\n", Class, g_Flags);
        ok(g_lParam == 77, "%S: the callback got lParam %ld\n", Class, (long)g_lParam);
    }
    trace("%S: the text colour of the DC is 0x%lx after the call (0x028a8a8a before)\n", Class, GetTextColor(hdc));

    for (y = 0; y < DIB_H; y++)
    {
        for (x = 0; x < DIB_W; x++)
        {
            BYTE a, r, g, b;

            p = bits[y * DIB_W + x];
            if (!p)
                continue;
            changed++;
            if (x < rc.left || x >= rc.right || y < rc.top || y >= rc.bottom)
                outside++;
            a = p >> 24; r = (p >> 16) & 0xFF; g = (p >> 8) & 0xFF; b = p & 0xFF;
            if (a == 0)
                alpha0++;
            else if (a == 0xFF)
                alphaFF++;
            else
                alphaMid++;
            if (r > a || g > a || b > a)
                notPremultiplied++;
        }
    }
    trace("%S: changed %d, alpha 0 %d, mid %d, FF %d\n", Class, changed, alpha0, alphaMid, alphaFF);
    ok(changed > 0, "%S: the text changed no pixel\n", Class);
    ok(outside == 0, "%S: %d changed pixels are outside the rectangle\n", Class, outside);
    ok(alpha0 == 0, "%S: %d changed pixels have alpha 0\n", Class, alpha0);
    ok(alphaMid > 0, "%S: no changed pixel has a partial alpha\n", Class);
    ok(alphaFF > 0, "%S: no changed pixel has alpha FF\n", Class);
    ok(notPremultiplied == 0, "%S: %d changed pixels are not premultiplied\n", Class, notPremultiplied);

cleanup:
    if (hdc)
        DeleteDC(hdc);
    if (hbm)
        DeleteObject(hbm);
}

/* Rectangles that give no composited surface (empty, inverted, very large) and glow sizes out of range: the call
 * returns cleanly and draws nothing outside the clip of the DC */
static void TestOddRectangles(HTHEME hTheme, const WCHAR *Class)
{
    static const RECT Rects[] =
    {
        { 300, 10, 300, 40 },
        { 400, 40, 300, 10 },
        { -100000, -100000, 100000, 100000 },
        { -2147483647 - 1, -2147483647 - 1, 2147483647, 2147483647 },
        { 462, 1, 2147483647, 31 },
    };
    static const int Glows[] = { 0, 24, 100000, 0x7fffffff, -5 };
    DWORD *bits;
    HBITMAP hbm;
    HDC hdc;
    HRESULT hr;
    RECT rc;
    int i, j, x, y, outside;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateTopDownDib(&bits);
    ok(hdc != NULL && hbm != NULL, "no DC or DIB\n");
    if (!hdc || !hbm)
        goto cleanup;
    SelectObject(hdc, hbm);
    for (i = 0; i < _countof(Rects); i++)
    {
        for (j = 0; j < _countof(Glows); j++)
        {
            DTTOPTS opts = { sizeof(opts) };

            memset(bits, 0, DIB_W * DIB_H * sizeof(DWORD));
            SelectClipRgn(hdc, NULL);
            IntersectClipRect(hdc, 100, 5, 600, 45);
            rc = Rects[i];
            opts.dwFlags = DTT_COMPOSITED | DTT_CALLBACK | DTT_GLOWSIZE;
            opts.iGlowSize = Glows[j];
            opts.pfnDrawTextCallback = Callback;
            opts.lParam = 77;
            g_Calls = 0;
            hr = DrawThemeTextEx(hTheme, hdc, 1, 1, L"Document1", -1, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, &rc, &opts);
            GdiFlush();
            for (y = outside = 0; y < DIB_H; y++)
                for (x = 0; x < DIB_W; x++)
                    if (bits[y * DIB_W + x] && (x < 100 || x >= 600 || y < 5 || y >= 45))
                        outside++;
            ok(hr == S_OK, "%S: rect %ld,%ld,%ld,%ld glow %d: DrawThemeTextEx returned 0x%lx\n",
               Class, Rects[i].left, Rects[i].top, Rects[i].right, Rects[i].bottom, Glows[j], hr);
            ok(outside == 0, "%S: rect %ld,%ld,%ld,%ld glow %d: %d pixels changed outside the clip\n",
               Class, Rects[i].left, Rects[i].top, Rects[i].right, Rects[i].bottom, Glows[j], outside);
            trace("%S: rect %ld,%ld,%ld,%ld glow %d: callbacks %d\n",
                  Class, Rects[i].left, Rects[i].top, Rects[i].right, Rects[i].bottom, Glows[j], g_Calls);
        }
    }
    SelectClipRgn(hdc, NULL);

cleanup:
    if (hdc)
        DeleteDC(hdc);
    if (hbm)
        DeleteObject(hbm);
}

/* The other forms of the call: traced only */
static void TraceOtherForms(HTHEME hTheme, const WCHAR *Class)
{
    static const DWORD Forms[] = { DTT_COMPOSITED, DTT_CALLBACK, DTT_COMPOSITED | DTT_GLOWSIZE };
    DWORD *bits;
    HBITMAP hbm;
    HDC hdc;
    HRESULT hr;
    RECT rc;
    int i, j, changed, alpha0;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateTopDownDib(&bits);
    if (!hdc || !hbm)
        goto cleanup;
    SelectObject(hdc, hbm);
    for (i = 0; i < _countof(Forms); i++)
    {
        DTTOPTS opts = { sizeof(opts) };

        memset(bits, 0, DIB_W * DIB_H * sizeof(DWORD));
        SetRect(&rc, 462, 1, 619, 31);
        opts.dwFlags = Forms[i];
        opts.iGlowSize = 8;
        opts.pfnDrawTextCallback = Callback;
        g_Calls = 0;
        hr = DrawThemeTextEx(hTheme, hdc, 1, 1, L"Document1", -1, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, &rc, &opts);
        GdiFlush();
        for (j = changed = alpha0 = 0; j < DIB_W * DIB_H; j++)
        {
            if (bits[j])
            {
                changed++;
                if (!(bits[j] >> 24))
                    alpha0++;
            }
        }
        trace("%S: flags 0x%lx: hr 0x%lx, callbacks %d, changed %d, alpha 0 %d\n",
              Class, Forms[i], hr, g_Calls, changed, alpha0);
    }
    hr = DrawThemeTextEx(hTheme, hdc, 1, 1, L"Document1", -1, DT_SINGLELINE, &rc, NULL);
    trace("%S: no options: hr 0x%lx\n", Class, hr);

cleanup:
    if (hdc)
        DeleteDC(hdc);
    if (hbm)
        DeleteObject(hbm);
}

START_TEST(DrawThemeTextEx)
{
    static const WCHAR *Classes[] = { L"CompositedWindow::Window", L"Window" };
    WCHAR szLautus[MAX_PATH], szOldFile[MAX_PATH], szOldColor[MAX_PATH], szOldSize[MAX_PATH];
    BOOL bApplied = FALSE, bTested = FALSE;
    HTHEME hTheme;
    HRESULT hr;
    HWND hwnd;
    int i;

    /* The theme hooks reach this process with its first window */
    hwnd = CreateWindowExW(0, L"static", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");
    PumpFor(1000);

    szOldFile[0] = szOldColor[0] = szOldSize[0] = 0;
    if (IsThemeActive())
        GetCurrentThemeName(szOldFile, _countof(szOldFile), szOldColor, _countof(szOldColor), szOldSize, _countof(szOldSize));
    if (!szOldFile[0])
    {
        GetWindowsDirectoryW(szLautus, _countof(szLautus));
        PathAppendW(szLautus, L"Resources\\Themes\\Lautus\\lautus.msstyles");
        if (GetFileAttributesW(szLautus) == INVALID_FILE_ATTRIBUTES)
        {
            skip("no visual style is active and %S is not installed\n", szLautus);
            goto cleanup;
        }
        hr = SetSystemVisualStyle(szLautus, NULL, NULL, 0);
        ok(hr == S_OK, "SetSystemVisualStyle(lautus) returned 0x%lx\n", hr);
        if (hr != S_OK)
            goto cleanup;
        bApplied = TRUE;
        PumpFor(1000);
    }

    for (i = 0; i < _countof(Classes); i++)
    {
        hTheme = OpenThemeData(hwnd, Classes[i]);
        trace("%S: handle %p\n", Classes[i], hTheme);
        if (!hTheme)
            continue;
        TestWordTitleCall(hTheme, Classes[i]);
        TestOddRectangles(hTheme, Classes[i]);
        TraceOtherForms(hTheme, Classes[i]);
        CloseThemeData(hTheme);
        bTested = TRUE;
    }
    ok(bTested, "no theme handle for CompositedWindow::Window or Window\n");

    if (bApplied)
        SetSystemVisualStyle(NULL, NULL, NULL, 0);

cleanup:
    if (hwnd)
        DestroyWindow(hwnd);
}
