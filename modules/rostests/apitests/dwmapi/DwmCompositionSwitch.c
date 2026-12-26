/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What dwmapi answers while the visual style of the session is switched on and off, and the glass
 *              marks of the process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <dwmapi.h>

/*
 * The test changes the style of the session (as the Display properties do) and puts it back before it returns. The rows:
 *  - a style switched on: the windows hear WM_THEMECHANGED, then WM_DWMCOMPOSITIONCHANGED, and composition
 *    is on when they ask;
 *  - a style switched off: the same order, composition is off, and every strip of glass of the process (the frame
 *    extended into the top of the client area) is gone without the program calling dwmapi: the window shows what is
 *    drawn into it again. A window that is a sheet of glass as a whole stays glass and shows what lies behind it
 *    where it is drawn with alpha 0; any other window is black there.
 * The Themes service going away cannot be done from a test (only a caller with the privilege of winlogon registers
 * or removes the theme hooks), see the contract rows of DwmCompositionStyle for the state without hooks.
 */
typedef HRESULT (WINAPI *PFN_ISENABLED)(BOOL *);
typedef HRESULT (WINAPI *PFN_EXTEND)(HWND, const MARGINS *);
typedef HRESULT (WINAPI *PFN_SETSTYLE)(PCWSTR, PCWSTR, PCWSTR, UINT);
typedef BOOL (WINAPI *PFN_ISAPPTHEMED)(void);
typedef BOOL (WINAPI *PFN_SETGLASS)(HWND, BOOL);

#define LOG_MAX 64
static struct { UINT msg; BOOL composition; } g_log[LOG_MAX];
static int g_logcount;
static PFN_ISENABLED g_pIsEnabled;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if ((msg == WM_THEMECHANGED || msg == WM_DWMCOMPOSITIONCHANGED) && g_logcount < LOG_MAX)
    {
        BOOL composition = -1;

        g_pIsEnabled(&composition);
        g_log[g_logcount].msg = msg;
        g_log[g_logcount].composition = composition;
        g_logcount++;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Pump(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - start < ms);
}

static LRESULT CALLBACK BackProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH hbrRed = CreateSolidBrush(RGB(200, 0, 0)), hbrBlue = CreateSolidBrush(RGB(0, 0, 200));
        RECT rc;
        int x;

        for (x = 0; x < 700; x += 10)
        {
            SetRect(&rc, x, 0, x + 10, 500);
            FillRect(hdc, &rc, (x / 10) % 2 ? hbrBlue : hbrRed);
        }
        DeleteObject(hbrRed);
        DeleteObject(hbrBlue);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/*
 * Draws a 32 bpp copy of alpha 0 into the window and reports whether a pixel of the window shows what lies behind it
 * (the stripes of the back window, 10 px wide, blue at the x of the test): that is what a window marked as glass does
 * with such a copy. A window that is not glass shows black.
 */
static BOOL ShowsBackdrop(HWND hwnd, int cx, int cy, int x, int y)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    DWORD *pBits;
    HDC hdcMem = CreateCompatibleDC(NULL), hdc = GetDC(hwnd), hdcScreen;
    HBITMAP hbm = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    COLORREF c;

    SelectObject(hdcMem, hbm);
    ZeroMemory(pBits, (SIZE_T)cx * cy * 4);
    BitBlt(hdc, 0, 0, cx, cy, hdcMem, 0, 0, SRCCOPY);
    ReleaseDC(hwnd, hdc);
    DeleteDC(hdcMem);
    DeleteObject(hbm);
    Pump(150);
    hdcScreen = GetDC(NULL);
    c = GetPixel(hdcScreen, x, y);
    ReleaseDC(NULL, hdcScreen);
    return c != RGB(0, 0, 0) && c != CLR_INVALID;
}

/* The first WM_DWMCOMPOSITIONCHANGED of the log and whether a WM_THEMECHANGED came before it */
static int FindComposition(int *pThemeBefore)
{
    int i;

    *pThemeBefore = 0;
    for (i = 0; i < g_logcount; i++)
    {
        if (g_log[i].msg == WM_THEMECHANGED)
            *pThemeBefore = 1;
        else
            return i;
    }
    return -1;
}

static void CheckSwitch(const char *what, BOOL expected)
{
    int theme, i = FindComposition(&theme);

    ok(i >= 0, "%s: WM_DWMCOMPOSITIONCHANGED did not arrive (%d messages)\n", what, g_logcount);
    if (i < 0)
        return;
    ok(theme, "%s: WM_DWMCOMPOSITIONCHANGED came before WM_THEMECHANGED\n", what);
    ok(!g_log[i].composition == !expected, "%s: composition is %d when the message arrives, expected %d\n",
       what, g_log[i].composition, expected);
}

/*
 * What the session had before the test applied a style. The restore runs at the end of the test and also from the
 * unhandled-exception filter: a crash after the style was applied must not leave every later row in the session themed.
 */
static PFN_SETSTYLE g_pSetStyle;
static WCHAR g_szOld[MAX_PATH], g_szColor[64], g_szSize[64];
static BOOL g_touched;

static void RestoreSession(void)
{
    if (!g_touched || !g_pSetStyle)
        return;
    g_touched = FALSE;
    if (g_szOld[0])
        g_pSetStyle(g_szOld, g_szColor[0] ? g_szColor : NULL, g_szSize[0] ? g_szSize : NULL, 0);
    else
        g_pSetStyle(NULL, NULL, NULL, 0);
}

static LONG WINAPI CrashFilter(PEXCEPTION_POINTERS pep)
{
    (void)pep;
    RestoreSession();
    return EXCEPTION_CONTINUE_SEARCH;
}

START_TEST(DwmCompositionSwitch)
{
    static const MARGINS Sheet = { -1, -1, -1, -1 }, Strip = { 0, 0, 30, 0 };
    WCHAR szStyle[MAX_PATH];
    LPTOP_LEVEL_EXCEPTION_FILTER pOldFilter = NULL;
    HMODULE hDwmapi = LoadLibraryW(L"dwmapi.dll"), hUxtheme = LoadLibraryW(L"uxtheme.dll"), hUser;
    PFN_EXTEND pExtend;
    PFN_SETSTYLE pSetStyle;
    PFN_ISAPPTHEMED pIsAppThemed;
    PFN_SETGLASS pSetGlass;
    HRESULT (WINAPI *pGetName)(LPWSTR, int, LPWSTR, int, LPWSTR, int);
    WNDCLASSW wc = { 0 };
    HWND hwnd = NULL, hback = NULL, hdirect = NULL, hplain = NULL;
    BOOL wasThemed, Enabled, backdrop;
    HRESULT hr;

    if (!is_reactos())
    {
        skip("ReactOS composition rules\n");
        return;
    }
    hUser = GetModuleHandleW(L"user32.dll");
    pSetGlass = hUser ? (PFN_SETGLASS)GetProcAddress(hUser, "NitroSetWindowGlass") : NULL;
    if (!hDwmapi || !hUxtheme || !pSetGlass)
    {
        skip("dwmapi, uxtheme or NitroSetWindowGlass is not available\n");
        return;
    }
    g_pIsEnabled = (PFN_ISENABLED)GetProcAddress(hDwmapi, "DwmIsCompositionEnabled");
    pExtend = (PFN_EXTEND)GetProcAddress(hDwmapi, "DwmExtendFrameIntoClientArea");
    pSetStyle = (PFN_SETSTYLE)GetProcAddress(hUxtheme, MAKEINTRESOURCEA(65));
    pIsAppThemed = (PFN_ISAPPTHEMED)GetProcAddress(hUxtheme, "IsAppThemed");
    pGetName = (HRESULT (WINAPI *)(LPWSTR, int, LPWSTR, int, LPWSTR, int))GetProcAddress(hUxtheme, "GetCurrentThemeName");
    if (!g_pIsEnabled || !pExtend || !pSetStyle || !pIsAppThemed || !pGetName)
    {
        skip("an export is missing\n");
        return;
    }

    GetWindowsDirectoryW(szStyle, MAX_PATH);
    lstrcatW(szStyle, L"\\Resources\\Themes\\Lunar\\lunar.msstyles");
    if (GetFileAttributesW(szStyle) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is not installed\n", szStyle);
        return;
    }

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DwmCompositionSwitchTest";
    RegisterClassW(&wc);
    wc.lpfnWndProc = BackProc;
    wc.lpszClassName = L"DwmCompositionSwitchBack";
    RegisterClassW(&wc);
    /* The window that hears the messages (hidden), and the stripes behind the glass windows */
    hwnd = CreateWindowExW(0, L"DwmCompositionSwitchTest", L"switch", WS_OVERLAPPEDWINDOW, 0, 0, 300, 200,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        goto done;

    /* The theme hooks reach a process through its first window: let the messages run */
    Pump(300);

    /*
     * Remember the style of the session, to put it back. It is the style this process has loaded (IsAppThemed), not the
     * registry value IsThemeActive falls back to without theme hooks: that one can say "active" for a session that has none.
     */
    wasThemed = pIsAppThemed();
    g_pSetStyle = pSetStyle;
    g_touched = TRUE;
    pOldFilter = SetUnhandledExceptionFilter(CrashFilter);
    if (wasThemed && FAILED(pGetName(g_szOld, MAX_PATH, g_szColor, _countof(g_szColor), g_szSize, _countof(g_szSize))))
        g_szOld[0] = 0;

    /* Start from no style */
    if (pIsAppThemed())
    {
        hr = pSetStyle(NULL, NULL, NULL, 0);
        ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%08lx\n", hr);
        Pump(200);
    }
    ok(!pIsAppThemed(), "IsAppThemed is TRUE without a style\n");
    g_pIsEnabled(&Enabled);
    ok(!Enabled, "composition is on without a style\n");

    /* A style switched on */
    g_logcount = 0;
    hr = pSetStyle(szStyle, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(lunar) returned 0x%08lx\n", hr);
    Pump(200);
    ok(pIsAppThemed(), "IsAppThemed is FALSE with a style\n");
    g_pIsEnabled(&Enabled);
    ok(Enabled, "composition is off with a style\n");
    CheckSwitch("style on", TRUE);
    if (!Enabled)
        goto done;

    /* Two glass windows, one marked through dwmapi, one marked directly, and one that is not glass, over the stripes */
    hback = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DwmCompositionSwitchBack", L"", WS_POPUP | WS_VISIBLE,
                            0, 0, 700, 500, NULL, NULL, wc.hInstance, NULL);
    ok(hback != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hback)
        goto done;
    UpdateWindow(hback);
    Pump(200);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"DwmCompositionSwitchGlass";
    RegisterClassW(&wc);
    hdirect = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DwmCompositionSwitchGlass", L"", WS_POPUP,
                              350, 100, 200, 150, NULL, NULL, wc.hInstance, NULL);
    hplain = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DwmCompositionSwitchGlass", L"", WS_POPUP,
                             350, 300, 200, 150, NULL, NULL, wc.hInstance, NULL);
    DestroyWindow(hwnd);
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DwmCompositionSwitchTest", L"", WS_POPUP,
                           100, 100, 200, 150, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd && hdirect && hplain, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd || !hdirect || !hplain)
        goto done;
    ok(pExtend(hwnd, &Sheet) == S_OK, "sheet of glass failed\n");
    ok(pSetGlass(hdirect, TRUE), "NitroSetWindowGlass failed: %lu\n", GetLastError());
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    ShowWindow(hdirect, SW_SHOWNOACTIVATE);
    ShowWindow(hplain, SW_SHOWNOACTIVATE);
    Pump(200);
    backdrop = ShowsBackdrop(hwnd, 200, 150, 101, 175);
    ok(backdrop, "style on: the sheet of glass does not show what lies behind it\n");
    ok(ShowsBackdrop(hdirect, 200, 150, 351, 175), "style on: the marked window does not show what lies behind it\n");
    ok(!ShowsBackdrop(hplain, 200, 150, 351, 375), "style on: a window that is not glass shows what lies behind it\n");

    /* The plain window gets a strip of glass at its top: alpha 0 shows the frame there */
    ok(pExtend(hplain, &Strip) == S_OK, "strip of glass failed\n");
    ok(ShowsBackdrop(hplain, 200, 150, 351, 310), "style on: the strip of glass does not show the frame\n");

    if (backdrop)
    {
        /* A style switched off: the strips of the process go, no dwmapi call needed, and the sheets stay glass */
        g_logcount = 0;
        hr = pSetStyle(NULL, NULL, NULL, 0);
        ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%08lx\n", hr);
        Pump(200);
        ok(!pIsAppThemed(), "IsAppThemed is TRUE after the style went\n");
        g_pIsEnabled(&Enabled);
        ok(!Enabled, "composition is on after the style went\n");
        CheckSwitch("style off", FALSE);
        ok(ShowsBackdrop(hwnd, 200, 150, 101, 175), "style off: the sheet of glass does not show what lies behind it\n");
        ok(ShowsBackdrop(hdirect, 200, 150, 351, 175), "style off: the marked window does not show what lies behind it\n");
        ok(!ShowsBackdrop(hplain, 200, 150, 351, 310), "style off: the strip of glass is still there\n");
        ok(pExtend(hplain, &Strip) == DWM_E_COMPOSITIONDISABLED, "strip after the style went\n");
        ok(pExtend(hwnd, &Sheet) == S_OK, "sheet of glass after the style went\n");
        ok(ShowsBackdrop(hwnd, 200, 150, 101, 175), "style off: the sheet of glass set again does not show what lies behind it\n");
    }

done:
    /* Put the session back as it was */
    if (g_touched)
    {
        RestoreSession();
        Pump(200);
    }
    if (pOldFilter)
        SetUnhandledExceptionFilter(pOldFilter);
    if (hplain)
        DestroyWindow(hplain);
    if (hdirect)
        DestroyWindow(hdirect);
    if (hback)
        DestroyWindow(hback);
    if (hwnd)
        DestroyWindow(hwnd);
    UnregisterClassW(L"DwmCompositionSwitchGlass", wc.hInstance);
    UnregisterClassW(L"DwmCompositionSwitchBack", wc.hInstance);
    UnregisterClassW(L"DwmCompositionSwitchTest", wc.hInstance);
}
