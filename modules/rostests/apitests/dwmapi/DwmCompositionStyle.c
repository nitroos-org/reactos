/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What dwmapi answers with and without desktop composition
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <dwmapi.h>

/*
 * ReactOS reports desktop composition only while a visual style is active. The rows hold in both states: the
 * calls that need composition (DwmExtendFrameIntoClientArea, DwmEnableBlurBehindWindow) answer
 * DWM_E_COMPOSITIONDISABLED without it, the answer Windows 10 gave in a session without composition; the
 * others answer as with composition. The sheet of glass (all four margins -1) is accepted in both states: programs
 * draw popups with a transparent margin into it and do not ask for composition first. The run with a style and the
 * run without one together cover both.
 */
typedef HRESULT (WINAPI *PFN_ISENABLED)(BOOL *);
typedef HRESULT (WINAPI *PFN_EXTEND)(HWND, const MARGINS *);
typedef HRESULT (WINAPI *PFN_BLUR)(HWND, const DWM_BLURBEHIND *);
typedef HRESULT (WINAPI *PFN_COLOR)(DWORD *, BOOL *);
typedef HRESULT (WINAPI *PFN_GETATTR)(HWND, DWORD, PVOID, DWORD);
typedef HRESULT (WINAPI *PFN_FLUSH)(void);
typedef BOOL (WINAPI *PFN_DEFPROC)(HWND, UINT, WPARAM, LPARAM, LRESULT *);
typedef BOOL (WINAPI *PFN_ISAPPTHEMED)(void);

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

START_TEST(DwmCompositionStyle)
{
    HMODULE hDwmapi = LoadLibraryW(L"dwmapi.dll"), hUxtheme;
    PFN_ISENABLED pIsEnabled;
    PFN_EXTEND pExtend;
    PFN_BLUR pBlur;
    PFN_COLOR pColor;
    PFN_GETATTR pGetAttr;
    PFN_FLUSH pFlush;
    PFN_DEFPROC pDefProc;
    PFN_ISAPPTHEMED pIsAppThemed, pIsThemeActive;
    static const MARGINS Sheet = { -1, -1, -1, -1 }, Strip = { 0, 0, 30, 0 }, None = { 0, 0, 0, 0 };
    WNDCLASSW wc = { 0 };
    DWM_BLURBEHIND Blur = { DWM_BB_ENABLE, TRUE, NULL, FALSE };
    HRESULT hr, hrNeed;
    BOOL Enabled = -1, Opaque = FALSE, ret;
    DWORD Color = 0, NcRendering = 2;
    LRESULT lr;
    RECT rc;
    HWND hwnd;

    if (!hDwmapi)
    {
        skip("dwmapi.dll not available\n");
        return;
    }
    pIsEnabled = (PFN_ISENABLED)GetProcAddress(hDwmapi, "DwmIsCompositionEnabled");
    pExtend = (PFN_EXTEND)GetProcAddress(hDwmapi, "DwmExtendFrameIntoClientArea");
    pBlur = (PFN_BLUR)GetProcAddress(hDwmapi, "DwmEnableBlurBehindWindow");
    pColor = (PFN_COLOR)GetProcAddress(hDwmapi, "DwmGetColorizationColor");
    pGetAttr = (PFN_GETATTR)GetProcAddress(hDwmapi, "DwmGetWindowAttribute");
    pFlush = (PFN_FLUSH)GetProcAddress(hDwmapi, "DwmFlush");
    pDefProc = (PFN_DEFPROC)GetProcAddress(hDwmapi, "DwmDefWindowProc");
    if (!pIsEnabled || !pExtend || !pBlur || !pColor || !pGetAttr || !pFlush || !pDefProc)
    {
        skip("dwmapi.dll lacks an export\n");
        return;
    }

    hr = pIsEnabled(&Enabled);
    ok(hr == S_OK, "DwmIsCompositionEnabled returned 0x%08lx\n", hr);
    ok(Enabled == TRUE || Enabled == FALSE, "DwmIsCompositionEnabled gave %d\n", Enabled);
    ok(pIsEnabled(NULL) == E_INVALIDARG, "DwmIsCompositionEnabled(NULL) did not fail\n");
    trace("composition %s\n", Enabled ? "on" : "off");

    /* ReactOS: composition is on exactly while a visual style is loaded in the process (IsAppThemed) */
    hUxtheme = LoadLibraryW(L"uxtheme.dll");
    pIsAppThemed = hUxtheme ? (PFN_ISAPPTHEMED)GetProcAddress(hUxtheme, "IsAppThemed") : NULL;
    pIsThemeActive = hUxtheme ? (PFN_ISAPPTHEMED)GetProcAddress(hUxtheme, "IsThemeActive") : NULL;
    if (is_reactos() && pIsAppThemed)
    {
        BOOL Themed = pIsAppThemed();

        ok(!Enabled == !Themed, "composition %d while IsAppThemed is %d\n", Enabled, Themed);
        /*
         * The answer follows the style loaded in the process, not the registry value that IsThemeActive falls back
         * to while the theme hooks are not registered (the Themes service is stopped): composition is never on
         * without a loaded style
         */
        if (pIsThemeActive && pIsThemeActive() && !Themed)
            trace("IsThemeActive says a style is active, none is loaded: composition %d\n", Enabled);
        /* the answer does not change the last error (IsAppThemed sets it) */
        SetLastError(0xdeadbeef);
        pIsEnabled(&ret);
        ok(GetLastError() == 0xdeadbeef, "DwmIsCompositionEnabled changed the last error to %lu\n", GetLastError());
    }

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DwmCompositionStyleTest";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"composition", WS_OVERLAPPEDWINDOW, 0, 0, 300, 200,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    /* The checks of the arguments come first, in both states */
    ok(pExtend(hwnd, NULL) == E_POINTER, "NULL margins\n");
    ok(pExtend((HWND)(ULONG_PTR)0xdead0, &Sheet) == E_HANDLE, "invalid window\n");

    /* Extending the frame needs composition, the sheet of glass and taking the glass off do not */
    hrNeed = Enabled ? S_OK : DWM_E_COMPOSITIONDISABLED;
    if (is_reactos() || Enabled)
    {
        hr = pExtend(hwnd, &Sheet);
        ok(hr == S_OK, "sheet of glass: 0x%08lx, expected S_OK\n", hr);
        hr = pExtend(hwnd, &Strip);
        ok(hr == hrNeed, "strip: 0x%08lx, expected 0x%08lx\n", hr, hrNeed);
        hr = pExtend(hwnd, &None);
        ok(hr == S_OK, "no margins: 0x%08lx, expected S_OK\n", hr);
    }

    /* Blur behind: without composition it is refused the same way; with it, ReactOS does not do it */
    hr = pBlur(hwnd, &Blur);
    if (!Enabled && is_reactos())
        ok(hr == DWM_E_COMPOSITIONDISABLED, "blur behind, composition off: 0x%08lx\n", hr);
    else
        trace("blur behind, composition on: 0x%08lx\n", hr);

    /* What does not need composition answers in both states */
    ok(pColor(&Color, &Opaque) == S_OK, "DwmGetColorizationColor failed\n");
    ok(pGetAttr(hwnd, 1 /* DWMWA_NCRENDERING_ENABLED */, &NcRendering, sizeof(NcRendering)) == S_OK,
       "DwmGetWindowAttribute(NCRENDERING_ENABLED) failed\n");
    /* Not measured on Windows with composition off: only with composition is the value checked */
    if (Enabled)
        ok(NcRendering == TRUE, "NCRENDERING_ENABLED of a window with a caption: %lu\n", NcRendering);
    else
        trace("NCRENDERING_ENABLED with composition off: %lu\n", NcRendering);
    ok(pGetAttr(hwnd, 9 /* DWMWA_EXTENDED_FRAME_BOUNDS */, &rc, sizeof(rc)) == S_OK,
       "DwmGetWindowAttribute(EXTENDED_FRAME_BOUNDS) failed\n");
    ok(pFlush() == S_OK, "DwmFlush failed\n");

    /* A window with a strip keeps it while composition stays on, also when it hears of a composition change */
    if (Enabled && is_reactos())
    {
        RECT wr;

        ok(pExtend(hwnd, &Strip) == S_OK, "strip again\n");
        lr = 0;
        ok(!pDefProc(hwnd, WM_DWMCOMPOSITIONCHANGED, 0, 0, &lr), "DwmDefWindowProc took WM_DWMCOMPOSITIONCHANGED\n");
        GetWindowRect(hwnd, &wr);
        lr = 0;
        ret = pDefProc(hwnd, WM_NCHITTEST, 0, MAKELPARAM(wr.right - 12, wr.top + 10), &lr);
        ok(ret && lr == HTCLOSE, "the close button of the strip after the message: %d %ld\n", ret, (long)lr);
    }
    else if (is_reactos())
    {
        /* Nothing was extended: DwmDefWindowProc leaves the hit test to the window */
        GetWindowRect(hwnd, &rc);
        lr = 0;
        ret = pDefProc(hwnd, WM_NCHITTEST, 0, MAKELPARAM(rc.right - 12, rc.top + 10), &lr);
        ok(!ret, "composition off: DwmDefWindowProc handled the hit test (%ld)\n", (long)lr);
    }

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (hUxtheme)
        FreeLibrary(hUxtheme);
    FreeLibrary(hDwmapi);
}
