/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:         Tests for visual style enumeration and activation
 */

#include <apitest.h>
#include <stdio.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <shlwapi.h>
#include <vsstyle.h>
#include <vssym32.h>

typedef struct _ENUM_CTX
{
    INT Count;
    INT BadName;
    INT MissingFile;
    WCHAR FirstFile[MAX_PATH];
} ENUM_CTX;

static BOOL CALLBACK
EnumProc(LPVOID Reserved, LPCWSTR pszFile, LPCWSTR pszName, LPCWSTR pszTip, LPVOID Reserved2, LPVOID Data)
{
    ENUM_CTX *ctx = Data;

    if (!pszName || !*pszName)
        ctx->BadName++;
    if (!pszFile || GetFileAttributesW(pszFile) == INVALID_FILE_ATTRIBUTES)
        ctx->MissingFile++;
    if (!ctx->Count && pszFile)
        lstrcpynW(ctx->FirstFile, pszFile, MAX_PATH);
    ctx->Count++;
    return TRUE;
}

/* An enabled default push button must not look like a disabled one: it has the text colour of the
   other enabled buttons. */
static void
TestDefaultButtonText(HWND hwnd, const char *pszStyle)
{
    COLORREF normal = CLR_INVALID, defaulted = CLR_INVALID;
    HTHEME hTheme = OpenThemeData(hwnd, L"Button");
    HRESULT hr;

    ok(hTheme != NULL, "%s: OpenThemeData(Button) failed\n", pszStyle);
    if (!hTheme)
        return;

    hr = GetThemeColor(hTheme, BP_PUSHBUTTON, PBS_NORMAL, TMT_TEXTCOLOR, &normal);
    ok(hr == S_OK, "%s: GetThemeColor(PBS_NORMAL) returned 0x%lx\n", pszStyle, hr);
    hr = GetThemeColor(hTheme, BP_PUSHBUTTON, PBS_DEFAULTED, TMT_TEXTCOLOR, &defaulted);
    ok(hr == S_OK, "%s: GetThemeColor(PBS_DEFAULTED) returned 0x%lx\n", pszStyle, hr);
    ok(defaulted == normal, "%s: the text of the default button is 0x%06lx, of a normal one 0x%06lx\n",
       pszStyle, defaulted, normal);
    CloseThemeData(hTheme);
}

/* The darkest pixel (green channel; the art is grey) of a check box glyph drawn into a bitmap, or -1 */
static int
DarkestCheckBoxPixel(HWND hwnd, HTHEME hTheme, int iState)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 64, -64, 1, 32, BI_RGB } };
    HDC hdcScreen, hdc;
    HBITMAP hbm, hbmOld;
    DWORD *bits;
    SIZE size;
    RECT rc;
    int x, y, darkest = -1;

    hdcScreen = GetDC(hwnd);
    hdc = CreateCompatibleDC(hdcScreen);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (hbm)
    {
        hbmOld = SelectObject(hdc, hbm);
        if (GetThemePartSize(hTheme, hdc, BP_CHECKBOX, iState, NULL, TS_TRUE, &size) == S_OK &&
            size.cx > 0 && size.cx <= 64 && size.cy > 0 && size.cy <= 64)
        {
            SetRect(&rc, 0, 0, size.cx, size.cy);
            FillRect(hdc, &rc, GetStockObject(WHITE_BRUSH));
            if (DrawThemeBackground(hTheme, hdc, BP_CHECKBOX, iState, &rc, NULL) == S_OK)
            {
                GdiFlush();
                darkest = 255;
                for (y = 0; y < size.cy; y++)
                {
                    for (x = 0; x < size.cx; x++)
                        darkest = min(darkest, (int)((bits[y * 64 + x] >> 8) & 0xff));
                }
            }
        }
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
    }
    DeleteDC(hdc);
    ReleaseDC(hwnd, hdcScreen);
    return darkest;
}

/* The mark of an enabled check box stands out from the mark of a disabled one */
static void
TestCheckBoxGlyphs(HWND hwnd, const char *pszStyle)
{
    HTHEME hTheme = OpenThemeData(hwnd, L"Button");
    int enabled, disabled;

    ok(hTheme != NULL, "%s: OpenThemeData(Button) failed\n", pszStyle);
    if (!hTheme)
        return;

    enabled = DarkestCheckBoxPixel(hwnd, hTheme, CBS_CHECKEDNORMAL);
    disabled = DarkestCheckBoxPixel(hwnd, hTheme, CBS_CHECKEDDISABLED);
    ok(enabled >= 0 && disabled >= 0, "%s: the check boxes were not drawn (%d, %d)\n",
       pszStyle, enabled, disabled);
    ok(disabled - enabled >= 50, "%s: the darkest pixel of an enabled check box is %d, of a disabled one %d\n",
       pszStyle, enabled, disabled);
    CloseThemeData(hTheme);
}

/* Drawing a part succeeds whatever last error the thread had before: a background with a glyph (the close button)
   and one without */
static void
TestDrawResult(HWND hwnd, const char *pszStyle)
{
    static const struct { LPCWSTR Class; int Part; int State; } Parts[] =
    {
        { L"Window", WP_CLOSEBUTTON, CBS_NORMAL },
        { L"Button", BP_PUSHBUTTON, PBS_NORMAL },
    };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 64, -64, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm, hbmOld;
    void *bits;
    RECT rc = { 0, 0, 32, 24 };
    HRESULT hr;
    int i;

    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (!hbm)
    {
        DeleteDC(hdc);
        return;
    }
    hbmOld = SelectObject(hdc, hbm);
    for (i = 0; i < _countof(Parts); i++)
    {
        HTHEME hTheme = OpenThemeData(hwnd, Parts[i].Class);

        ok(hTheme != NULL, "%s: OpenThemeData(%S) failed\n", pszStyle, Parts[i].Class);
        if (!hTheme)
            continue;
        SetLastError(ERROR_RESOURCE_NAME_NOT_FOUND);
        hr = DrawThemeBackground(hTheme, hdc, Parts[i].Part, Parts[i].State, &rc, NULL);
        ok(hr == S_OK, "%s: DrawThemeBackground(%S, %d) returned 0x%lx\n", pszStyle, Parts[i].Class, Parts[i].Part, hr);
        CloseThemeData(hTheme);
    }
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

START_TEST(VisualStyles)
{
    WCHAR szThemes[MAX_PATH], szLautus[MAX_PATH];
    WCHAR szOldFile[MAX_PATH], szOldColor[MAX_PATH], szOldSize[MAX_PATH];
    WCHAR szFile[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH];
    ENUM_CTX ctx = { 0 };
    HRESULT hr;
    BOOL wasActive;
    HWND hwnd;
    MSG msg;
    INT i;

    GetWindowsDirectoryW(szThemes, _countof(szThemes));
    PathAppendW(szThemes, L"Resources\\Themes");
    lstrcpyW(szLautus, szThemes);
    PathAppendW(szLautus, L"Lautus\\lautus.msstyles");

    if (GetFileAttributesW(szLautus) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is not installed\n", szLautus);
        return;
    }

    /* The theme hooks reach a process through its first window: create one and
       let the message loop run before the theme functions are used */
    hwnd = CreateWindowExA(0, "static", "", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed\n");
    for (i = 0; i < 100; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }

    /* The visual styles installed under Resources\Themes are enumerable */
    hr = EnumThemes(szThemes, EnumProc, &ctx);
    ok(hr == S_OK, "EnumThemes returned 0x%lx\n", hr);
    ok(ctx.Count >= 1, "EnumThemes found %d styles\n", ctx.Count);
    ok(ctx.BadName == 0, "%d styles without a display name\n", ctx.BadName);
    ok(ctx.MissingFile == 0, "%d styles reported with a missing file\n", ctx.MissingFile);

    /* A style file can be opened (the process has the theme hooks) */
    {
        HTHEMEFILE hFile = NULL;
        hr = OpenThemeFile(szLautus, NULL, NULL, &hFile, 0);
        ok(hr == S_OK, "OpenThemeFile returned 0x%lx\n", hr);
        if (hr == S_OK)
            CloseThemeFile(hFile);
    }

    /* Remember the current state to restore it at the end */
    wasActive = IsThemeActive();
    szOldFile[0] = szOldColor[0] = szOldSize[0] = 0;
    if (wasActive)
        GetCurrentThemeName(szOldFile, _countof(szOldFile), szOldColor, _countof(szOldColor),
                            szOldSize, _countof(szOldSize));

    /* Activate Lautus */
    hr = SetSystemVisualStyle(szLautus, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(lautus) returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        ok(IsThemeActive(), "IsThemeActive is FALSE after activating a style\n");
        szFile[0] = 0;
        hr = GetCurrentThemeName(szFile, _countof(szFile), szColor, _countof(szColor), szSize, _countof(szSize));
        ok(hr == S_OK, "GetCurrentThemeName returned 0x%lx\n", hr);
        ok(!lstrcmpiW(szFile, szLautus), "Current theme is %S, expected %S\n", szFile, szLautus);

        /* The text of an inactive title bar is light enough for the dark bar of this style (it was
           180,180,180, a contrast of 4.5 : 1); the title bars take this system colour of the style */
        if (hwnd)
        {
            HTHEME hTheme = OpenThemeData(hwnd, L"Window");
            ok(hTheme != NULL, "OpenThemeData(Window) failed\n");
            if (hTheme)
            {
                COLORREF color = GetThemeSysColor(hTheme, COLOR_INACTIVECAPTIONTEXT);
                ok(color == RGB(220, 220, 220), "The inactive caption text is 0x%06lx\n", color);
                CloseThemeData(hTheme);
            }

            TestDefaultButtonText(hwnd, "Lautus");
            TestCheckBoxGlyphs(hwnd, "Lautus");
            TestDrawResult(hwnd, "Lautus");
        }
    }

    /* The default button of the Lunar style */
    lstrcpyW(szFile, szThemes);
    PathAppendW(szFile, L"Lunar\\lunar.msstyles");
    if (!hwnd || GetFileAttributesW(szFile) == INVALID_FILE_ATTRIBUTES)
    {
        skip("Lunar is not installed\n");
    }
    else
    {
        hr = SetSystemVisualStyle(szFile, NULL, NULL, 0);
        ok(hr == S_OK, "SetSystemVisualStyle(lunar) returned 0x%lx\n", hr);
        if (hr == S_OK)
            TestDefaultButtonText(hwnd, "Lunar");
    }

    /* Back to the classic theme */
    hr = SetSystemVisualStyle(NULL, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
    ok(!IsThemeActive(), "IsThemeActive is TRUE after returning to the classic theme\n");

    /* Restore */
    if (wasActive && szOldFile[0])
        SetSystemVisualStyle(szOldFile, szOldColor, szOldSize, 0);

    if (hwnd)
        DestroyWindow(hwnd);
}
