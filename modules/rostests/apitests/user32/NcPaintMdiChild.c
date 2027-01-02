/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The default WM_NCPAINT of an MDI child draws the active frame for the active child of the
 *              active window, and the inactive frame for every other MDI child.
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define ACTIVE_COLOR   RGB(255, 0, 0)
#define INACTIVE_COLOR RGB(0, 0, 255)
#define FOUND_ACTIVE   1
#define FOUND_INACTIVE 2

static void
Pump(DWORD Ms)
{
    MSG Msg;
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    }
}

static BOOL
IsColor(COLORREF c, COLORREF Expected)
{
    return c != CLR_INVALID && abs((int)GetRValue(c) - (int)GetRValue(Expected)) <= 8 &&
           abs((int)GetGValue(c) - (int)GetGValue(Expected)) <= 8 && abs((int)GetBValue(c) - (int)GetBValue(Expected)) <= 8;
}

/* Paints the frame and tells which of the two border colours its left side shows, at half its height */
static UINT
PaintedFrame(HWND hWnd, HDC hScreen)
{
    RECT Rect;
    UINT Found = 0;
    int x, y;

    SendMessageW(hWnd, WM_NCPAINT, 1, 0);
    GdiFlush();
    GetWindowRect(hWnd, &Rect);
    y = (Rect.top + Rect.bottom) / 2;
    for (x = Rect.left; x < Rect.left + 12; x++)
    {
        COLORREF c = GetPixel(hScreen, x, y);

        if (IsColor(c, ACTIVE_COLOR))
            Found |= FOUND_ACTIVE;
        if (IsColor(c, INACTIVE_COLOR))
            Found |= FOUND_INACTIVE;
    }
    return Found;
}

static void
CheckChildren(HWND hFirst, UINT First, HWND hSecond, UINT Second, HDC hScreen, const char *What)
{
    UINT Found;

    Found = PaintedFrame(hFirst, hScreen);
    ok(Found == First, "%s: the first child shows border colours %u, expected %u\n", What, Found, First);
    Found = PaintedFrame(hSecond, hScreen);
    ok(Found == Second, "%s: the second child shows border colours %u, expected %u\n", What, Found, Second);
}

static HWND
CreateChild(HWND hClient, HINSTANCE hInstance, PCWSTR Title, int x)
{
    HWND hChild = CreateWindowExW(WS_EX_MDICHILD, L"NcPaintMdiChild", Title, WS_CHILD | WS_VISIBLE | WS_OVERLAPPEDWINDOW,
                                  x, 10, 200, 150, hClient, NULL, hInstance, NULL);

    ok(hChild != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    return hChild;
}

START_TEST(NcPaintMdiChild)
{
    static const INT Elements[] = { COLOR_ACTIVEBORDER, COLOR_INACTIVEBORDER };
    COLORREF Saved[2], Colors[2] = { ACTIVE_COLOR, INACTIVE_COLOR };
    CLIENTCREATESTRUCT Create = { NULL, 100 };
    WNDCLASSW Class = { 0 };
    HWND hFrame, hClient, hFirst, hSecond, hOther;
    HDC hScreen;

    Class.hInstance = GetModuleHandleW(NULL);
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    Class.lpfnWndProc = DefMDIChildProcW;
    Class.lpszClassName = L"NcPaintMdiChild";
    RegisterClassW(&Class);
    Class.lpfnWndProc = DefWindowProcW;
    Class.lpszClassName = L"NcPaintMdiFrame";
    RegisterClassW(&Class);

    hFrame = CreateWindowExW(WS_EX_TOPMOST, L"NcPaintMdiFrame", L"frame", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                             60, 60, 500, 260, NULL, NULL, Class.hInstance, NULL);
    hOther = CreateWindowExW(WS_EX_TOPMOST, L"NcPaintMdiFrame", L"other", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             60, 340, 300, 120, NULL, NULL, Class.hInstance, NULL);
    hClient = CreateWindowExW(0, L"MDICLIENT", NULL, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE,
                              0, 0, 480, 220, hFrame, NULL, Class.hInstance, &Create);
    ok(hFrame && hOther && hClient, "CreateWindowEx failed: %lu\n", GetLastError());
    hFirst = CreateChild(hClient, Class.hInstance, L"first", 10);
    hSecond = CreateChild(hClient, Class.hInstance, L"second", 230);
    if (!hFrame || !hOther || !hClient || !hFirst || !hSecond)
        goto Done;

    SetForegroundWindow(hFrame);
    SetActiveWindow(hFrame);
    Pump(200);
    if (GetForegroundWindow() != hFrame || GetActiveWindow() != hFrame)
    {
        skip("The window is not in the foreground (%p)\n", GetForegroundWindow());
        goto Done;
    }

    Saved[0] = GetSysColor(COLOR_ACTIVEBORDER);
    Saved[1] = GetSysColor(COLOR_INACTIVEBORDER);
    SetSysColors(2, Elements, Colors);
    Pump(200);
    hScreen = GetDC(NULL);

    SendMessageW(hClient, WM_MDIACTIVATE, (WPARAM)hFirst, 0);
    ok((HWND)SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) == hFirst, "the first child is not the active one\n");
    CheckChildren(hFirst, FOUND_ACTIVE, hSecond, FOUND_INACTIVE, hScreen, "first child active");

    SendMessageW(hClient, WM_MDIACTIVATE, (WPARAM)hSecond, 0);
    ok((HWND)SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) == hSecond, "the second child is not the active one\n");
    CheckChildren(hFirst, FOUND_INACTIVE, hSecond, FOUND_ACTIVE, hScreen, "second child active");

    /* The second child stays the active one of its client, in a window that is not the active one */
    SetForegroundWindow(hOther);
    SetActiveWindow(hOther);
    Pump(100);
    ok(GetForegroundWindow() == hOther, "the foreground window is %p\n", GetForegroundWindow());
    ok((HWND)SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) == hSecond, "the second child is not the active one\n");
    CheckChildren(hFirst, FOUND_INACTIVE, hSecond, FOUND_INACTIVE, hScreen, "other window active");

    ReleaseDC(NULL, hScreen);
    SetSysColors(2, Elements, Saved);

Done:
    if (hFrame)
        DestroyWindow(hFrame);
    if (hOther)
        DestroyWindow(hOther);
    UnregisterClassW(L"NcPaintMdiFrame", Class.hInstance);
    UnregisterClassW(L"NcPaintMdiChild", Class.hInstance);
}
