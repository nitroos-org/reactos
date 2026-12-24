/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that WM_NCDESTROY is the last message of a window, with and without a visual style
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <shlwapi.h>

/* An application frees what it keeps per window in WM_NCDESTROY, so a later message finds nothing to work on */
static BOOL s_bNcDestroyed;
static UINT s_cLate;
static UINT s_Late[16];

static LRESULT CALLBACK NcDestroyProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (s_bNcDestroyed)
    {
        if (s_cLate < _countof(s_Late))
            s_Late[s_cLate] = uMsg;
        s_cLate++;
    }
    if (uMsg == WM_NCDESTROY)
        s_bNcDestroyed = TRUE;
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void Pump(DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - dwStart < dwMilliseconds);
}

static void TestDestroy(const char *Look, int nCmdShow)
{
    HWND hwnd;
    UINT i;

    s_bNcDestroyed = FALSE;
    s_cLate = 0;
    hwnd = CreateWindowExW(0, L"NcDestroy", L"NcDestroy", WS_OVERLAPPEDWINDOW,
                           50, 50, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed\n");
    if (!hwnd)
        return;
    ShowWindow(hwnd, nCmdShow);
    Pump(200);

    ok(DestroyWindow(hwnd), "DestroyWindow failed: %lu\n", GetLastError());
    Pump(200);
    ok(s_bNcDestroyed, "%s, show %d: no WM_NCDESTROY\n", Look, nCmdShow);
    ok(s_cLate == 0, "%s, show %d: %u messages after WM_NCDESTROY\n", Look, nCmdShow, s_cLate);
    for (i = 0; i < min(s_cLate, _countof(s_Late)); i++)
        trace("  message 0x%x\n", s_Late[i]);
}

START_TEST(NcDestroy)
{
    WCHAR szLautus[MAX_PATH];
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HRESULT hr;

    wc.lpfnWndProc = NcDestroyProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NcDestroy";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    /* The theme hooks reach this process with its first window */
    hwnd = CreateWindowExW(0, L"static", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed\n");
    Pump(1000);

    TestDestroy(IsThemeActive() ? "visual style" : "classic", SW_SHOWNORMAL);
    TestDestroy(IsThemeActive() ? "visual style" : "classic", SW_SHOWMAXIMIZED);

    if (!IsThemeActive())
    {
        GetWindowsDirectoryW(szLautus, _countof(szLautus));
        PathAppendW(szLautus, L"Resources\\Themes\\Lautus\\lautus.msstyles");
        if (GetFileAttributesW(szLautus) == INVALID_FILE_ATTRIBUTES)
        {
            skip("no visual style is active and %S is not installed\n", szLautus);
        }
        else
        {
            hr = SetSystemVisualStyle(szLautus, NULL, NULL, 0);
            ok(hr == S_OK, "SetSystemVisualStyle(lautus) returned 0x%lx\n", hr);
            if (hr == S_OK)
            {
                Pump(1000);
                TestDestroy("Lautus", SW_SHOWNORMAL);
                TestDestroy("Lautus", SW_SHOWMAXIMIZED);
                SetSystemVisualStyle(NULL, NULL, NULL, 0);
            }
        }
    }

    DestroyWindow(hwnd);
    UnregisterClassW(L"NcDestroy", GetModuleHandleW(NULL));
}
