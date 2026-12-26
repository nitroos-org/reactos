/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The application clip of a long-lived DC stays where it was when its window is resized or moved
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A child window (class DC style CS_OWNDC, or a DC taken once with GetDC and kept) gets IntersectClipRect at the
 * width it has. Its frame is then widened at the left edge with SetWindowPos and later moved left without a size
 * change. Measured on Windows 10 (build 19045): the clip box of such a DC stays exactly as it was after the resize
 * and after the move, on a plain frame and on a frame that extends its glass into the client area
 * (DwmExtendFrameIntoClientArea); a DC taken from the cache for each use covers the whole client area.
 */

#include "precomp.h"

#define FRAMECLASS L"OwnDcClipMoveFrame"
#define DOCOWNDC   L"OwnDcClipMoveDocOwn"
#define DOCCACHE   L"OwnDcClipMoveDocCache"
#define DELTA      40

typedef struct { int left, right, top, bottom; } MARGINS_T;
typedef HRESULT (WINAPI *PFN_EXTEND)(HWND, const MARGINS_T *);

static HWND g_hwndDoc;

static void Pump(void)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < 250);
}

static LRESULT CALLBACK DocProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK FrameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_SIZE && g_hwndDoc)
    {
        RECT rc;

        GetClientRect(hwnd, &rc);
        SetWindowPos(g_hwndDoc, NULL, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL EqualBox(const RECT *a, const RECT *b)
{
    return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom;
}

/* mode 0: CS_OWNDC class DC; 1: DC taken once and kept; 2: DC taken for each use */
static void RunCase(int mode, BOOL bGlass, PFN_EXTEND pExtend)
{
    HWND hwndFrame;
    HDC hdc = NULL;
    RECT rcClient, rcFrame, rcBefore, rc;
    int type;

    g_hwndDoc = NULL;
    hwndFrame = CreateWindowExW(WS_EX_TOPMOST, FRAMECLASS, L"OwnDcClipMove", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                120, 40, 600, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndFrame != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwndFrame)
        return;
    if (bGlass)
    {
        MARGINS_T m = { 0, 0, 30, 0 };

        ok(pExtend(hwndFrame, &m) == S_OK, "DwmExtendFrameIntoClientArea failed\n");
    }
    GetClientRect(hwndFrame, &rcClient);
    g_hwndDoc = CreateWindowExW(0, mode == 0 ? DOCOWNDC : DOCCACHE, L"doc", WS_CHILD | WS_VISIBLE, 0, 0,
                                rcClient.right, rcClient.bottom, hwndFrame, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_hwndDoc != NULL, "CreateWindowExW (document) failed: %lu\n", GetLastError());
    if (!g_hwndDoc)
    {
        DestroyWindow(hwndFrame);
        return;
    }
    Pump();

    GetClientRect(g_hwndDoc, &rc);
    if (mode != 2)
    {
        hdc = GetDC(g_hwndDoc);
        ok(hdc != NULL, "GetDC failed\n");
        if (!hdc)
            goto Done;
        IntersectClipRect(hdc, 0, 0, rc.right, rc.bottom);
        type = GetClipBox(hdc, &rcBefore);
        ok(type == SIMPLEREGION, "GetClipBox returned %d\n", type);
        ok(rcBefore.right == rc.right && rcBefore.bottom == rc.bottom, "clip box %ld,%ld,%ld,%ld, client %ld x %ld\n",
           rcBefore.left, rcBefore.top, rcBefore.right, rcBefore.bottom, rc.right, rc.bottom);
    }

    /* The frame is widened at its left edge */
    GetWindowRect(hwndFrame, &rcFrame);
    SetWindowPos(hwndFrame, NULL, rcFrame.left - DELTA, rcFrame.top, rcFrame.right - rcFrame.left + DELTA,
                 rcFrame.bottom - rcFrame.top, SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    GetClientRect(g_hwndDoc, &rc);
    ok(rc.right > rcClient.right, "the document did not become wider (%ld, was %ld)\n", rc.right, rcClient.right);
    if (mode != 2)
    {
        GetClipBox(hdc, &rcFrame);
        ok(rcFrame.left == rcBefore.left && rcFrame.top == rcBefore.top && rcFrame.right == rcBefore.right &&
           rcFrame.bottom == rcBefore.bottom,
           "mode %d glass %d: clip box after the resize %ld,%ld,%ld,%ld, before %ld,%ld,%ld,%ld\n", mode, bGlass,
           rcFrame.left, rcFrame.top, rcFrame.right, rcFrame.bottom,
           rcBefore.left, rcBefore.top, rcBefore.right, rcBefore.bottom);
    }
    else
    {
        HDC hdcCache = GetDC(g_hwndDoc);

        type = GetClipBox(hdcCache, &rcFrame);
        ok(type == SIMPLEREGION, "GetClipBox returned %d\n", type);
        ok(EqualBox(&rcFrame, &rc), "mode 2 glass %d: clip box %ld,%ld,%ld,%ld, client %ld,%ld,%ld,%ld\n", bGlass,
           rcFrame.left, rcFrame.top, rcFrame.right, rcFrame.bottom, rc.left, rc.top, rc.right, rc.bottom);
        ReleaseDC(g_hwndDoc, hdcCache);
    }

    /* The frame is moved left, same size */
    GetWindowRect(hwndFrame, &rcFrame);
    SetWindowPos(hwndFrame, NULL, rcFrame.left - DELTA, rcFrame.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    if (mode != 2)
    {
        GetClipBox(hdc, &rcFrame);
        ok(EqualBox(&rcFrame, &rcBefore),
           "mode %d glass %d: clip box after the move %ld,%ld,%ld,%ld, before %ld,%ld,%ld,%ld\n", mode, bGlass,
           rcFrame.left, rcFrame.top, rcFrame.right, rcFrame.bottom,
           rcBefore.left, rcBefore.top, rcBefore.right, rcBefore.bottom);
    }
    else
    {
        HDC hdcCache = GetDC(g_hwndDoc);

        GetClientRect(g_hwndDoc, &rc);
        GetClipBox(hdcCache, &rcFrame);
        ok(EqualBox(&rcFrame, &rc), "mode 2 glass %d: clip box after the move %ld,%ld,%ld,%ld, client %ld,%ld,%ld,%ld\n",
           bGlass, rcFrame.left, rcFrame.top, rcFrame.right, rcFrame.bottom, rc.left, rc.top, rc.right, rc.bottom);
        ReleaseDC(g_hwndDoc, hdcCache);
    }

Done:
    if (hdc)
        ReleaseDC(g_hwndDoc, hdc);
    DestroyWindow(hwndFrame);
    g_hwndDoc = NULL;
    Pump();
}

/*
 * ReactOS reports composition only while a visual style is active, and refuses to extend the frame into the top of the
 * client area without it (DWM_E_COMPOSITIONDISABLED). The glass rows need it: without it that answer is checked and
 * they are skipped with the reason.
 */
static BOOL GlassNeedsStyle(HMODULE hDwm, const char *Rows)
{
    HRESULT (WINAPI *pIsEnabled)(BOOL *) = hDwm ? (HRESULT (WINAPI *)(BOOL *))GetProcAddress(hDwm, "DwmIsCompositionEnabled") : NULL;
    HRESULT (WINAPI *pExtendFrame)(HWND, const void *) = hDwm ? (HRESULT (WINAPI *)(HWND, const void *))GetProcAddress(hDwm, "DwmExtendFrameIntoClientArea") : NULL;
    static const MARGINS_T Strip = { 0, 0, 30, 0 };
    BOOL Enabled = FALSE;
    HWND hWnd;

    if (!pIsEnabled || !pExtendFrame || (SUCCEEDED(pIsEnabled(&Enabled)) && Enabled))
        return FALSE;
    hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 50, 50, NULL, NULL, NULL, NULL);
    ok(hWnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (hWnd)
    {
        HRESULT hr = pExtendFrame(hWnd, &Strip);

        ok(hr == DWM_E_COMPOSITIONDISABLED, "%s: composition off, DwmExtendFrameIntoClientArea returned 0x%08lx\n", Rows, hr);
        DestroyWindow(hWnd);
    }
    skip("%s: desktop composition is off (no visual style is active), the glass rows need one\n", Rows);
    return TRUE;
}

START_TEST(OwnDcClipMove)
{
    WNDCLASSW wc = { 0 };
    HMODULE hDwm;
    PFN_EXTEND pExtend = NULL;
    int mode, glass;

    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = FRAMECLASS;
    wc.lpfnWndProc = FrameProc;
    RegisterClassW(&wc);
    wc.lpszClassName = DOCOWNDC;
    wc.lpfnWndProc = DocProc;
    wc.style = CS_OWNDC;
    RegisterClassW(&wc);
    wc.lpszClassName = DOCCACHE;
    wc.style = 0;
    RegisterClassW(&wc);

    hDwm = LoadLibraryW(L"dwmapi.dll");
    if (hDwm)
        pExtend = (PFN_EXTEND)GetProcAddress(hDwm, "DwmExtendFrameIntoClientArea");
    /* The cases without glass run in both states */
    if (pExtend && GlassNeedsStyle(hDwm, "OwnDcClipMove glass cases"))
        pExtend = NULL;

    for (mode = 0; mode < 3; mode++)
    {
        for (glass = 0; glass < 2; glass++)
        {
            if (glass && !pExtend)
                continue;
            RunCase(mode, glass, pExtend);
        }
    }

    if (hDwm)
        FreeLibrary(hDwm);
    UnregisterClassW(DOCCACHE, wc.hInstance);
    UnregisterClassW(DOCOWNDC, wc.hInstance);
    UnregisterClassW(FRAMECLASS, wc.hInstance);
}
