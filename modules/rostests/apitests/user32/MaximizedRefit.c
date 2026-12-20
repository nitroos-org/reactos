/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A maximized top-level window follows a new display mode and a new work area
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Own windows: one with a caption and one WS_POPUP, both maximized, and one that is not maximized. After the display
 * mode changes the maximized ones must have the rectangle that a window maximized afresh gets, and must have been
 * asked WM_GETMINMAXINFO and told WM_SIZE (SIZE_MAXIMIZED) again; the other one is not resized. The same for a change of
 * the work area with SPI_SETWORKAREA and no mode change. Windows: to verify (the documentation of WM_DISPLAYCHANGE and
 * SPI_SETWORKAREA does not say what happens to a maximized window). The test is skipped when the mode change is
 * refused or the display has only one mode; the mode and the work area are restored in every exit path.
 */

#include "precomp.h"

#include <versionhelpers.h>

typedef struct
{
    UINT GetMinMax;
    UINT SizeMax;
} COUNTS;

static COUNTS g_Counts[3];

static LRESULT CALLBACK
RefitProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    COUNTS *c = (COUNTS *)GetWindowLongPtrW(hWnd, GWLP_USERDATA);

    if (c != NULL)
    {
        if (Msg == WM_GETMINMAXINFO)
            c->GetMinMax++;
        else if (Msg == WM_SIZE && wParam == SIZE_MAXIMIZED)
            c->SizeMax++;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void
Pump(DWORD Ms)
{
    MSG Msg;
    DWORD End = GetTickCount() + Ms;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    }
}

static HWND
Make(DWORD Style, COUNTS *Counts, BOOL Maximize)
{
    HWND hWnd = CreateWindowW(L"MaximizedRefitClass", L"refit", Style, 40, 40, 300, 200, NULL, NULL,
                              GetModuleHandleW(NULL), NULL);

    if (hWnd == NULL)
        return NULL;
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)Counts);
    ShowWindow(hWnd, Maximize ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    return hWnd;
}

static BOOL
SameRect(HWND hWnd, DWORD Style)
{
    COUNTS Unused = { 0 };
    HWND hFresh = Make(Style, &Unused, TRUE);
    RECT a, b;
    BOOL Same;

    if (hFresh == NULL)
        return FALSE;
    GetWindowRect(hWnd, &a);
    GetWindowRect(hFresh, &b);
    Same = EqualRect(&a, &b);
    if (!Same)
        trace("window (%ld,%ld,%ld,%ld), a window maximized afresh (%ld,%ld,%ld,%ld)\n",
              a.left, a.top, a.right, a.bottom, b.left, b.top, b.right, b.bottom);
    DestroyWindow(hFresh);
    return Same;
}

START_TEST(MaximizedRefit)
{
    WNDCLASSW Class = { 0 };
    DEVMODEW Orig = { 0 }, Other = { 0 }, Test;
    HWND hA, hB, hD;
    RECT WorkOrig, Work, RectD, RectD2;
    DWORD Style[2] = { WS_OVERLAPPEDWINDOW, WS_POPUP | WS_BORDER };
    BOOL Changed = FALSE;
    LONG Result;
    DWORD i;
    BOOL Found = FALSE;

    Orig.dmSize = sizeof(Orig);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Orig))
    {
        skip("no current display mode\n");
        return;
    }
    /* another mode of the same depth and frequency: the largest one that is smaller than the current one, else the
       smallest one that is larger */
    for (i = 0; ; i++)
    {
        DEVMODEW Mode = { 0 };
        BOOL Smaller, OtherSmaller;

        Mode.dmSize = sizeof(Mode);
        if (!EnumDisplaySettingsW(NULL, i, &Mode))
            break;
        if (Mode.dmBitsPerPel != Orig.dmBitsPerPel || Mode.dmDisplayFrequency != Orig.dmDisplayFrequency)
            continue;
        if (Mode.dmPelsWidth == Orig.dmPelsWidth && Mode.dmPelsHeight == Orig.dmPelsHeight)
            continue;
        if (Mode.dmPelsWidth < 640 || Mode.dmPelsHeight < 480)
            continue;
        Smaller = Mode.dmPelsWidth * Mode.dmPelsHeight < Orig.dmPelsWidth * Orig.dmPelsHeight;
        OtherSmaller = Other.dmPelsWidth * Other.dmPelsHeight < Orig.dmPelsWidth * Orig.dmPelsHeight;
        if (!Found ||
            (Smaller && !OtherSmaller) ||
            (Smaller && OtherSmaller && Mode.dmPelsWidth * Mode.dmPelsHeight > Other.dmPelsWidth * Other.dmPelsHeight) ||
            (!Smaller && !OtherSmaller && Mode.dmPelsWidth * Mode.dmPelsHeight < Other.dmPelsWidth * Other.dmPelsHeight))
        {
            Other = Mode;
            Found = TRUE;
        }
    }
    if (!Found)
    {
        skip("the display has no other mode\n");
        return;
    }

    Class.lpfnWndProc = RefitProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MaximizedRefitClass";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&Class);

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &WorkOrig, 0);
    hA = Make(Style[0], &g_Counts[0], TRUE);
    hB = Make(Style[1], &g_Counts[1], TRUE);
    hD = Make(Style[0], &g_Counts[2], FALSE);
    if (hA == NULL || hB == NULL || hD == NULL)
    {
        skip("no windows\n");
        goto Done;
    }
    Pump(300);
    GetWindowRect(hD, &RectD);
    ok(SameRect(hA, Style[0]), "the maximized window does not start in its place\n");

    /* the display mode changes */
    ZeroMemory(g_Counts, sizeof(g_Counts));
    Test = Other;
    Test.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    Result = ChangeDisplaySettingsW(&Test, CDS_FULLSCREEN);
    if (Result != DISP_CHANGE_SUCCESSFUL)
    {
        skip("the mode change to %lux%lu was refused: %ld\n", Other.dmPelsWidth, Other.dmPelsHeight, Result);
        goto Done;
    }
    Changed = TRUE;
    Pump(1500);
    trace("mode %lux%lu -> %lux%lu\n", Orig.dmPelsWidth, Orig.dmPelsHeight, Other.dmPelsWidth, Other.dmPelsHeight);

    ok(SameRect(hA, Style[0]), "the maximized window with a caption was not placed again for the new mode\n");
    ok(SameRect(hB, Style[1]), "the maximized WS_POPUP window was not placed again for the new mode\n");
    ok(g_Counts[0].GetMinMax > 0 && g_Counts[0].SizeMax > 0, "no WM_GETMINMAXINFO / WM_SIZE for the window with a caption: %u %u\n",
       g_Counts[0].GetMinMax, g_Counts[0].SizeMax);
    ok(g_Counts[1].GetMinMax > 0 && g_Counts[1].SizeMax > 0, "no WM_GETMINMAXINFO / WM_SIZE for the popup: %u %u\n",
       g_Counts[1].GetMinMax, g_Counts[1].SizeMax);
    ok(IsZoomed(hA) && IsZoomed(hB), "a window is no longer maximized\n");
    GetWindowRect(hD, &RectD2);
    /* a window that is not maximized moves with the mode (see MaximizedRefitNormal) but keeps its size */
    ok(RectD2.right - RectD2.left == RectD.right - RectD.left && RectD2.bottom - RectD2.top == RectD.bottom - RectD.top,
       "the window that is not maximized was resized\n");

    /* back to the first mode */
    ZeroMemory(g_Counts, sizeof(g_Counts));
    Result = ChangeDisplaySettingsW(NULL, 0);
    ok_long(Result, DISP_CHANGE_SUCCESSFUL);
    Changed = (Result != DISP_CHANGE_SUCCESSFUL);   /* the cleanup tries again when the mode is not back */
    Pump(1500);
    ok(SameRect(hA, Style[0]), "the maximized window with a caption was not placed again after the mode is back\n");
    ok(SameRect(hB, Style[1]), "the maximized WS_POPUP window was not placed again after the mode is back\n");

    /* the work area changes, the mode does not: what Windows does with the windows is not measured, ReactOS only */
    if (!IsReactOS())
    {
        skip("a work area change without the shell is not measured on Windows\n");
        goto Done;
    }
    GetWindowRect(hD, &RectD);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &WorkOrig, 0);
    Work = WorkOrig;
    Work.bottom -= 60;
    Work.right -= 80;
    ZeroMemory(g_Counts, sizeof(g_Counts));
    if (!SystemParametersInfoW(SPI_SETWORKAREA, 0, &Work, 0))
    {
        skip("SPI_SETWORKAREA failed: %lu\n", GetLastError());
        goto Done;
    }
    Pump(500);
    ok(SameRect(hA, Style[0]), "the maximized window with a caption was not placed again for the new work area\n");
    ok(g_Counts[0].GetMinMax > 0 && g_Counts[0].SizeMax > 0, "no WM_GETMINMAXINFO / WM_SIZE after SPI_SETWORKAREA: %u %u\n",
       g_Counts[0].GetMinMax, g_Counts[0].SizeMax);
    GetWindowRect(hD, &RectD2);
    ok(EqualRect(&RectD, &RectD2), "the window that is not maximized was moved or resized by SPI_SETWORKAREA\n");
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &WorkOrig, 0);
    Pump(500);
    ok(SameRect(hA, Style[0]), "the maximized window with a caption was not placed again for the restored work area\n");

Done:
    if (Changed)
        ChangeDisplaySettingsW(NULL, 0);
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &WorkOrig, 0);
    if (hA) DestroyWindow(hA);
    if (hB) DestroyWindow(hB);
    if (hD) DestroyWindow(hD);
    UnregisterClassW(L"MaximizedRefitClass", GetModuleHandleW(NULL));
}
