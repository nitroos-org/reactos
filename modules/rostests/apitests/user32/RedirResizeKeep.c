/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A top-level window whose top edge moves while its size changes keeps the pixels of its client area
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A top-level window with one child that fills its client area (a STATIC that paints a white rectangle) is dragged
 * at its top edge in steps. The child is moved with MoveWindow(TRUE) in the parent's WM_SIZE and does not paint
 * again for a size change that leaves its position in the parent as it is, so what the screen shows afterwards is
 * what the move left there. A repaint of the whole window shows what it has to look like: no pixel may differ.
 */

#include "precomp.h"

static HWND g_hwndChild;

static LRESULT CALLBACK KeepProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_SIZE:
            if (g_hwndChild)
            {
                RECT rc;

                GetClientRect(hWnd, &rc);
                MoveWindow(g_hwndChild, 0, 0, rc.right, rc.bottom, TRUE);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void Pump(DWORD ms)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < ms);
}

/* The screen inside prc, 32 bits per pixel, top-down; NULL when the screen cannot be read */
static DWORD *GrabScreen(const RECT *prc)
{
    int cx = prc->right - prc->left, cy = prc->bottom - prc->top;
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    DWORD *pBits = NULL, *pCopy = NULL;
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
    HGDIOBJ old;

    if (hbm && pBits)
    {
        old = SelectObject(hdcMem, hbm);
        if (BitBlt(hdcMem, 0, 0, cx, cy, hdcScreen, prc->left, prc->top, SRCCOPY | CAPTUREBLT))
        {
            GdiFlush();
            pCopy = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cx * cy * sizeof(DWORD));
            if (pCopy)
                CopyMemory(pCopy, pBits, (SIZE_T)cx * cy * sizeof(DWORD));
        }
        SelectObject(hdcMem, old);
    }
    if (hbm)
        DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return pCopy;
}

static int CountDifferent(const DWORD *a, const DWORD *b, int cPixels)
{
    int i, n = 0;

    for (i = 0; i < cPixels; i++)
    {
        int d = abs((int)(a[i] & 0xFF) - (int)(b[i] & 0xFF)) + abs((int)((a[i] >> 8) & 0xFF) - (int)((b[i] >> 8) & 0xFF)) +
                abs((int)((a[i] >> 16) & 0xFF) - (int)((b[i] >> 16) & 0xFF));
        if (d > 40)
            n++;
    }
    return n;
}

/* Moves the top edge by dy in six steps like a drag, the bottom edge stays; returns the pixels that differ from a repaint */
static int DragTopEdge(HWND hWnd, int dy, const char *Name)
{
    RECT rc, rcAfter;
    int i, n = -1;
    DWORD *pBefore, *pAfter;

    GetWindowRect(hWnd, &rc);
    for (i = 1; i <= 6; i++)
    {
        int top = rc.top + dy * i / 6;

        SetWindowPos(hWnd, NULL, rc.left, top, rc.right - rc.left, rc.bottom - top, SWP_NOZORDER | SWP_NOACTIVATE);
        Pump(60);
    }
    Pump(300);
    GetWindowRect(hWnd, &rcAfter);
    pBefore = GrabScreen(&rcAfter);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(300);
    pAfter = GrabScreen(&rcAfter);
    if (pBefore && pAfter)
        n = CountDifferent(pBefore, pAfter, (rcAfter.right - rcAfter.left) * (rcAfter.bottom - rcAfter.top));
    HeapFree(GetProcessHeap(), 0, pBefore);
    HeapFree(GetProcessHeap(), 0, pAfter);
    ok(n == 0, "%s: %d pixels of the window differ from what a repaint shows (-1: no screen)\n", Name, n);
    return n;
}

START_TEST(RedirResizeKeep)
{
    WNDCLASSW wc = { 0 };
    HWND hWnd;

    wc.lpfnWndProc = KeepProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RedirResizeKeep";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"RedirResizeKeep", L"keep", WS_OVERLAPPEDWINDOW, 100, 80, 640, 420, NULL, NULL,
                           wc.hInstance, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hWnd)
        return;
    g_hwndChild = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_WHITERECT, 0, 0, 10, 10, hWnd, NULL,
                                  wc.hInstance, NULL);
    ok(g_hwndChild != NULL, "CreateWindowExW STATIC failed: %lu\n", GetLastError());
    SendMessageW(hWnd, WM_SIZE, 0, 0);
    ShowWindow(hWnd, SW_SHOW);
    SetWindowPos(hWnd, HWND_TOPMOST, 100, 80, 640, 420, SWP_SHOWWINDOW);
    Pump(500);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump(300);

    if (g_hwndChild)
    {
        DragTopEdge(hWnd, 60, "top edge down");
        DragTopEdge(hWnd, -60, "top edge up");
    }

    DestroyWindow(hWnd);
    UnregisterClassW(L"RedirResizeKeep", wc.hInstance);
}
