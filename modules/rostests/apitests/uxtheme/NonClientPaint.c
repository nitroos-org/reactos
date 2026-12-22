/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The themed frame is painted in the non-client area only: a client area that covers the caption keeps its pixels
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <uxtheme.h>
#include <uxundoc.h>
#include <shlwapi.h>

#define STRIP 40
#define OWN_COLOR RGB(200, 0, 0)

static BOOL g_Cover;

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

static LRESULT CALLBACK CoverProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCALCSIZE && wParam && g_Cover)
    {
        NCCALCSIZE_PARAMS *Params = (NCCALCSIZE_PARAMS *)lParam;
        LONG Top = Params->rgrc[0].top;

        DefWindowProcW(hwnd, msg, wParam, lParam);
        Params->rgrc[0].top = Top;
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH hbr = CreateSolidBrush(OWN_COLOR);
        RECT rc;

        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* Counts the pixels of the screen rectangle that do not have the window's own colour. What the window region
 * leaves out (hrgn, in screen coordinates) is not part of the window and is not counted. */
static int CountForeign(const RECT *prc, HRGN hrgn)
{
    int cx = prc->right - prc->left, cy = prc->bottom - prc->top;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    DWORD *pBits;
    HBITMAP hbm = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    HGDIOBJ hOld = SelectObject(hdcMem, hbm);
    int i, Foreign = 0;

    BitBlt(hdcMem, 0, 0, cx, cy, hdcScreen, prc->left, prc->top, SRCCOPY);
    GdiFlush();
    for (i = 0; i < cx * cy; i++)
    {
        if ((pBits[i] & 0xFFFFFF) != 0xC80000 &&
            (!hrgn || PtInRegion(hrgn, prc->left + i % cx, prc->top + i / cx)))
        {
            Foreign++;
        }
    }
    SelectObject(hdcMem, hOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return Foreign;
}

/* The top strip of the client area that is on the screen */
static void ClientStrip(HWND hwnd, RECT *prc)
{
    POINT pt = { 0, 0 };

    GetClientRect(hwnd, prc);
    ClientToScreen(hwnd, &pt);
    OffsetRect(prc, pt.x, pt.y);
    prc->bottom = prc->top + STRIP;
    prc->top = max(prc->top, 0);
    prc->left = max(prc->left, 0);
    prc->right = min(prc->right, GetSystemMetrics(SM_CXSCREEN));
}

static void TestWindow(BOOL bCover, int nShow)
{
    const char *Show = (nShow == SW_SHOWMAXIMIZED) ? "maximized" : "restored";
    HWND hwnd;
    RECT rc, rcWindow;
    POINT pt = { 0, 0 };

    g_Cover = bCover;
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"NonClientPaint", L"NonClientPaint", WS_OVERLAPPEDWINDOW,
                           40, 40, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed\n");
    ShowWindow(hwnd, nShow);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    SetForegroundWindow(hwnd);
    PumpFor(500);

    /* The whole client area is painted with the window's colour once it has its final size */
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);

    /* The frame is painted again when the window loses and gets the activation */
    SendMessageW(hwnd, WM_NCACTIVATE, FALSE, 0);
    SendMessageW(hwnd, WM_NCACTIVATE, TRUE, 0);
    PumpFor(500);

    ClientToScreen(hwnd, &pt);
    GetWindowRect(hwnd, &rcWindow);
    if (bCover)
    {
        /* The visual style may shape the window: rows cut off at the top show what lies behind */
        HRGN hrgn = CreateRectRgn(0, 0, 0, 0);
        int Foreign;

        if (GetWindowRgn(hwnd, hrgn) == ERROR)
        {
            DeleteObject(hrgn);
            hrgn = NULL;
        }
        else
        {
            OffsetRgn(hrgn, rcWindow.left, rcWindow.top);
        }
        ClientStrip(hwnd, &rc);
        Foreign = CountForeign(&rc, hrgn);
        ok(Foreign == 0, "%s: %d pixels of the client area were painted over\n", Show, Foreign);
        if (hrgn)
            DeleteObject(hrgn);
    }
    else
    {
        /* A window that keeps its caption still gets it painted, above the client area */
        rc = rcWindow;
        rc.left = max(rc.left, 0);
        rc.top = max(rc.top, 0);
        rc.right = min(rc.right, GetSystemMetrics(SM_CXSCREEN));
        rc.bottom = pt.y;
        ok(rc.bottom > rc.top && CountForeign(&rc, NULL) == (rc.right - rc.left) * (rc.bottom - rc.top),
           "%s: the caption was not painted\n", Show);
    }
    DestroyWindow(hwnd);
    PumpFor(200);
}

START_TEST(NonClientPaint)
{
    WCHAR szLautus[MAX_PATH], szOldFile[MAX_PATH], szOldColor[MAX_PATH], szOldSize[MAX_PATH];
    WNDCLASSW wc = { 0 };
    BOOL bApplied = FALSE;
    HWND hwnd;
    HRESULT hr;

    /* The theme hooks reach this process with its first window */
    hwnd = CreateWindowExW(0, L"static", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed\n");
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

    wc.lpfnWndProc = CoverProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NonClientPaint";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    TestWindow(TRUE, SW_SHOWMAXIMIZED);
    TestWindow(TRUE, SW_SHOWNORMAL);
    TestWindow(FALSE, SW_SHOWMAXIMIZED);
    TestWindow(FALSE, SW_SHOWNORMAL);

    UnregisterClassW(L"NonClientPaint", GetModuleHandleW(NULL));
    if (bApplied)
        SetSystemVisualStyle(NULL, NULL, NULL, 0);

cleanup:
    DestroyWindow(hwnd);
}
