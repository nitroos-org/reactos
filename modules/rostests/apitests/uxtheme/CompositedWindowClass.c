/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The theme class a program opens for its title on the glass frame (CompositedWindow::Window)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <vssym32.h>
#include <shlwapi.h>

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

static void TraceClass(HTHEME hTheme, const WCHAR *Class)
{
    COLORREF crActive = 0xFFFFFFFF, crInactive = 0xFFFFFFFF;
    MARGINS m = { -1, -1, -1, -1 };
    LOGFONTW lf = { 0 };
    HRESULT h1, h2, h3, h4, h5;
    int glow = -1;

    h1 = GetThemeColor(hTheme, WP_CAPTION, CS_ACTIVE, TMT_TEXTCOLOR, &crActive);
    h2 = GetThemeColor(hTheme, WP_CAPTION, CS_INACTIVE, TMT_TEXTCOLOR, &crInactive);
    h3 = GetThemeInt(hTheme, WP_CAPTION, CS_ACTIVE, TMT_TEXTGLOWSIZE, &glow);
    h4 = GetThemeSysFont(hTheme, TMT_CAPTIONFONT, &lf);
    h5 = GetThemeMargins(hTheme, NULL, WP_CAPTION, CS_ACTIVE, TMT_CAPTIONMARGINS, NULL, &m);
    trace("%S: text colour 0x%lx %06lx / 0x%lx %06lx, glow 0x%lx %d, caption font 0x%lx %S %ld %ld, margins 0x%lx %d,%d,%d,%d\n",
          Class, h1, crActive, h2, crInactive, h3, glow, h4, lf.lfFaceName, lf.lfHeight, lf.lfWeight,
          h5, m.cxLeftWidth, m.cxRightWidth, m.cyTopHeight, m.cyBottomHeight);
}

static int WINAPI DrawCallback(HDC hdc, LPWSTR Text, int Length, LPRECT prc, UINT Flags, LPARAM lParam)
{
    (*(int *)lParam)++;
    return DrawTextW(hdc, Text, Length, prc, Flags);
}

/* Draws a composited title with glow and callback and no colour of its own, and looks for opaque black */
static BOOL DrawsBlack(HTHEME hTheme, int iPart, int iState, HRESULT *phr, int *pCalls)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 200, -40, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *pBits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    HGDIOBJ hOld = SelectObject(hdc, hbm);
    DTTOPTS Options = { sizeof(Options) };
    RECT rc = { 4, 2, 196, 38 };
    BOOL bBlack = FALSE;
    int i;

    SetTextColor(hdc, RGB(0x8A, 0x8A, 0x8A));
    Options.dwFlags = DTT_COMPOSITED | DTT_CALLBACK | DTT_GLOWSIZE;
    Options.pfnDrawTextCallback = DrawCallback;
    Options.lParam = (LPARAM)pCalls;
    *phr = DrawThemeTextEx(hTheme, hdc, iPart, iState, L"Document", -1, DT_LEFT | DT_VCENTER | DT_SINGLELINE,
                           &rc, &Options);
    GdiFlush();
    for (i = 0; i < 200 * 40; i++)
    {
        if (pBits[i] == 0xFF000000)
            bBlack = TRUE;
    }
    SelectObject(hdc, hOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    return bBlack;
}

/* What Windows 10 answers part by part: a colour for Caption and MaxCaption only, glow size 0 and black text for all */
static void TestParts(HTHEME hTheme)
{
    int iPart, iState, Calls, Glow;
    COLORREF cr;
    HRESULT hr;
    BOOL bBlack;

    Glow = -1;
    hr = GetThemeInt(hTheme, 0, 0, TMT_TEXTGLOWSIZE, &Glow);
    ok(hr == S_OK && Glow == 0, "part 0: glow size 0x%lx %d\n", hr, Glow);

    for (iPart = 1; iPart <= 8; iPart++)
    {
        for (iState = 1; iState <= 3; iState++)
        {
            cr = 0xFFFFFFFF;
            hr = GetThemeColor(hTheme, iPart, iState, TMT_TEXTCOLOR, &cr);
            if (iPart == WP_CAPTION || iPart == WP_MAXCAPTION)
                ok(hr == S_OK && cr == RGB(0, 0, 0), "part %d state %d: text colour 0x%lx %06lx\n", iPart, iState, hr, cr);
            else
                ok(hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "part %d state %d: text colour 0x%lx %06lx\n",
                   iPart, iState, hr, cr);

            Glow = -1;
            hr = GetThemeInt(hTheme, iPart, iState, TMT_TEXTGLOWSIZE, &Glow);
            ok(hr == S_OK && Glow == 0, "part %d state %d: glow size 0x%lx %d\n", iPart, iState, hr, Glow);

            Calls = 0;
            bBlack = DrawsBlack(hTheme, iPart, iState, &hr, &Calls);
            ok(hr == S_OK && Calls == 1, "part %d state %d: DrawThemeTextEx 0x%lx, %d calls\n", iPart, iState, hr, Calls);
            ok(bBlack, "part %d state %d: the title is not black\n", iPart, iState);
        }
    }
}

START_TEST(CompositedWindowClass)
{
    static const WCHAR *Classes[] = { L"CompositedWindow::Window", L"Window", L"WINDOW", L"Explorer::Window", L"DWMWINDOW", L"Navigation" };
    WCHAR szLautus[MAX_PATH], szOldFile[MAX_PATH], szOldColor[MAX_PATH], szOldSize[MAX_PATH];
    COLORREF cr;
    LOGFONTW lf;
    BOOL bApplied = FALSE;
    HTHEME hTheme;
    HRESULT hr;
    HWND hwnd;
    int i, glow;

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
    trace("style %S\n", bApplied ? szLautus : szOldFile);

    /* The class lists a program uses for a window: every one opens a handle */
    for (i = 0; i < _countof(Classes); i++)
    {
        hTheme = OpenThemeData(hwnd, Classes[i]);
        if (i < 4)
            ok(hTheme != NULL, "%S: no theme handle\n", Classes[i]);
        else
            trace("%S: handle %p\n", Classes[i], hTheme);
        if (!hTheme)
            continue;
        TraceClass(hTheme, Classes[i]);
        CloseThemeData(hTheme);
    }

    /* The composited title: black text, active and inactive, glow size 0 and a caption font */
    hTheme = OpenThemeData(hwnd, L"CompositedWindow::Window");
    if (hTheme)
    {
        cr = 0xFFFFFFFF;
        hr = GetThemeColor(hTheme, WP_CAPTION, CS_ACTIVE, TMT_TEXTCOLOR, &cr);
        ok(hr == S_OK && cr == RGB(0, 0, 0), "active text colour: 0x%lx %06lx\n", hr, cr);
        cr = 0xFFFFFFFF;
        hr = GetThemeColor(hTheme, WP_CAPTION, CS_INACTIVE, TMT_TEXTCOLOR, &cr);
        ok(hr == S_OK && cr == RGB(0, 0, 0), "inactive text colour: 0x%lx %06lx\n", hr, cr);
        glow = -1;
        hr = GetThemeInt(hTheme, WP_CAPTION, CS_ACTIVE, TMT_TEXTGLOWSIZE, &glow);
        ok(hr == S_OK && glow == 0, "glow size: 0x%lx %d\n", hr, glow);
        hr = GetThemeSysFont(hTheme, TMT_CAPTIONFONT, &lf);
        ok(hr == S_OK, "caption font: 0x%lx\n", hr);
        CloseThemeData(hTheme);
    }

    hTheme = OpenThemeData(hwnd, L"CompositedWindow::Window");
    if (hTheme)
    {
        TestParts(hTheme);
        CloseThemeData(hTheme);
    }

    if (bApplied)
        SetSystemVisualStyle(NULL, NULL, NULL, 0);

cleanup:
    if (hwnd)
        DestroyWindow(hwnd);
}
