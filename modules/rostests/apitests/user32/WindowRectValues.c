/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The window rectangle that large and negative positions and sizes give
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Measured on Windows 10 22H2 with windows that are never shown */

#define KEEP 0x12345678

static INT g_x = KEEP, g_y = KEEP, g_cx = KEEP, g_cy = KEEP, g_MinTrack;
static WINDOWPOS g_Changed;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_WINDOWPOSCHANGING)
    {
        WINDOWPOS *pPos = (WINDOWPOS *)lParam;
        LRESULT Result = DefWindowProcW(hwnd, uMsg, wParam, lParam);

        if (g_x != KEEP)
            pPos->x = g_x;
        if (g_y != KEEP)
            pPos->y = g_y;
        if (g_cx != KEEP)
            pPos->cx = g_cx;
        if (g_cy != KEEP)
            pPos->cy = g_cy;
        return Result;
    }
    if (uMsg == WM_WINDOWPOSCHANGED)
        g_Changed = *(WINDOWPOS *)lParam;
    if (uMsg == WM_GETMINMAXINFO && g_MinTrack)
    {
        MINMAXINFO *pInfo = (MINMAXINFO *)lParam;

        pInfo->ptMinTrackSize.x = pInfo->ptMinTrackSize.y = g_MinTrack;
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void CheckRect(int line, HWND hwnd, LONG left, LONG top, LONG right, LONG bottom)
{
    RECT rc = { 0 };

    ok_(__FILE__, line)(GetWindowRect(hwnd, &rc), "GetWindowRect failed %lu\n", GetLastError());
    ok_(__FILE__, line)(rc.left == left && rc.top == top && rc.right == right && rc.bottom == bottom,
                        "window %s, expected (%ld,%ld)-(%ld,%ld)\n", wine_dbgstr_rect(&rc), left, top, right, bottom);
}

static void CheckClient(int line, HWND hwnd, LONG cx, LONG cy)
{
    RECT rc = { 0 };

    ok_(__FILE__, line)(GetClientRect(hwnd, &rc), "GetClientRect failed %lu\n", GetLastError());
    ok_(__FILE__, line)(rc.right == cx && rc.bottom == cy, "client %ldx%ld, expected %ldx%ld\n", rc.right, rc.bottom, cx, cy);
}

/* What the last WM_WINDOWPOSCHANGED said */
static void CheckChanged(int line, int x, int y, int cx, int cy)
{
    ok_(__FILE__, line)(g_Changed.x == x && g_Changed.y == y && g_Changed.cx == cx && g_Changed.cy == cy,
                        "WM_WINDOWPOSCHANGED %d,%d %dx%d, expected %d,%d %dx%d\n",
                        g_Changed.x, g_Changed.y, g_Changed.cx, g_Changed.cy, x, y, cx, cy);
}

/* SetWindowPos to 110,120 310x210 of a window whose procedure changes members of the WINDOWPOS */
static void SetPos(HWND hwnd, INT x, INT y, INT cx, INT cy, UINT Flags)
{
    ZeroMemory(&g_Changed, sizeof(g_Changed));
    g_x = x;
    g_y = y;
    g_cx = cx;
    g_cy = cy;
    ok(SetWindowPos(hwnd, NULL, 110, 120, 310, 210, SWP_NOZORDER | SWP_NOACTIVATE | Flags),
       "SetWindowPos failed %lu\n", GetLastError());
    g_x = g_y = g_cx = g_cy = KEEP;
}

static HWND CreateEx(DWORD ExStyle, DWORD Style, HWND hwndParent, INT x, INT y, INT cx, INT cy)
{
    HWND hwnd = CreateWindowExW(ExStyle, L"WindowRectValuesTest", L"", Style, x, y, cx, cy, hwndParent, NULL,
                                GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "window not created, error %lu\n", GetLastError());
    return hwnd;
}

static HWND Create(DWORD Style, HWND hwndParent, INT x, INT y, INT cx, INT cy)
{
    return CreateEx(0, Style, hwndParent, x, y, cx, cy);
}

/* A minimum tracking size larger than the size that is asked for */
static void TestMinTrack(int line, INT MinTrack, LONG Size)
{
    HWND hwnd = Create(WS_OVERLAPPEDWINDOW, NULL, 100, 100, 300, 200);
    RECT rc = { 0 };

    if (!hwnd)
        return;
    ZeroMemory(&g_Changed, sizeof(g_Changed));
    g_MinTrack = MinTrack;
    ok_(__FILE__, line)(SetWindowPos(hwnd, NULL, 10, 10, 300, 300, SWP_NOZORDER | SWP_NOACTIVATE),
                        "SetWindowPos failed %lu\n", GetLastError());
    g_MinTrack = 0;
    CheckRect(line, hwnd, 10, 10, 10 + Size, 10 + Size);
    CheckChanged(line, 10, 10, Size, Size);
    ok_(__FILE__, line)(GetClientRect(hwnd, &rc) && rc.right > Size - 1000 && rc.bottom > Size - 1000,
                        "client %s\n", wine_dbgstr_rect(&rc));
    DestroyWindow(hwnd);
}

static void TestChangedByProcedure(void)
{
    HWND hwnd = Create(WS_POPUP, NULL, 100, 100, 300, 200), hwndParent, hwndChild;

    if (!hwnd)
        return;

    SetPos(hwnd, KEEP, KEEP, 40000, 40000, 0);
    CheckRect(__LINE__, hwnd, 110, 120, 40110, 40120);

    SetPos(hwnd, 100000, 100000, KEEP, KEEP, 0);
    CheckRect(__LINE__, hwnd, 100000, 100000, 100310, 100210);

    /* An edge that does not fit in a LONG leaves the window empty in that direction */
    SetPos(hwnd, KEEP, KEEP, INT_MAX, INT_MAX, 0);
    CheckRect(__LINE__, hwnd, 110, 120, 110, 120);
    CheckClient(__LINE__, hwnd, 0, 0);
    CheckChanged(__LINE__, 110, 120, INT_MAX, INT_MAX);

    SetPos(hwnd, INT_MAX, INT_MAX, KEEP, KEEP, 0);
    CheckRect(__LINE__, hwnd, INT_MAX, INT_MAX, INT_MAX, INT_MAX);
    CheckChanged(__LINE__, INT_MAX, INT_MAX, 310, 210);

    SetPos(hwnd, INT_MAX, KEEP, INT_MAX, KEEP, 0);
    CheckRect(__LINE__, hwnd, INT_MAX, 120, INT_MAX, 330);
    CheckClient(__LINE__, hwnd, 0, 210);
    CheckChanged(__LINE__, INT_MAX, 120, INT_MAX, 210);

    SetPos(hwnd, KEEP, KEEP, KEEP, KEEP, 0);
    SetPos(hwnd, KEEP, KEEP, 300, 200, 0);
    SetPos(hwnd, INT_MAX, KEEP, KEEP, KEEP, SWP_NOSIZE);
    CheckRect(__LINE__, hwnd, INT_MAX, 120, INT_MAX, 320);
    CheckClient(__LINE__, hwnd, 300, 200);
    CheckChanged(__LINE__, INT_MAX, 120, 300, 200);

    /* A negative size counts as zero */
    SetPos(hwnd, KEEP, KEEP, -100, -100, 0);
    CheckRect(__LINE__, hwnd, 110, 120, 110, 120);
    CheckChanged(__LINE__, 110, 120, 0, 0);
    DestroyWindow(hwnd);

    /* A child: the origin of the parent's client area is added as on a 32-bit number */
    hwndParent = Create(WS_POPUP, NULL, 50, 60, 400, 300);
    if (!hwndParent)
        return;
    hwndChild = Create(WS_CHILD, hwndParent, 100, 100, 300, 200);
    if (hwndChild)
    {
        SetPos(hwndChild, INT_MAX, INT_MAX, KEEP, KEEP, 0);
        CheckRect(__LINE__, hwndChild, -2147483599, -2147483589, -2147483289, -2147483379);
        CheckChanged(__LINE__, INT_MAX, INT_MAX, 310, 210);

        SetPos(hwndChild, KEEP, KEEP, INT_MAX, INT_MAX, 0);
        CheckRect(__LINE__, hwndChild, 160, 180, 160, 180);
    }
    DestroyWindow(hwndParent);
}

static void CheckCreated(int line, HWND hwnd, LONG left, LONG top, LONG right, LONG bottom)
{
    if (!hwnd)
        return;
    CheckRect(line, hwnd, left, top, right, bottom);
    DestroyWindow(hwnd);
}

static void TestCreation(void)
{
    HWND hwndParent;

    CheckCreated(__LINE__, Create(WS_POPUP, NULL, INT_MAX - 16, INT_MAX - 16, 100, 100), 32767, 32767, 32867, 32867);
    CheckCreated(__LINE__, Create(WS_POPUP, NULL, 10, 10, INT_MAX, INT_MAX), 10, 10, 65545, 65545);
    CheckCreated(__LINE__, Create(WS_POPUP, NULL, 10, 10, -100, -100), 10, 10, 10, 10);

    g_MinTrack = INT_MAX;
    CheckCreated(__LINE__, Create(WS_OVERLAPPEDWINDOW, NULL, 10, 10, 300, 200), 10, 10, 65545, 65545);
    g_MinTrack = 0;

    hwndParent = Create(WS_POPUP, NULL, 50, 60, 400, 300);
    if (!hwndParent)
        return;
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, INT_MAX - 16, INT_MAX - 16, 100, 100),
                 -32768, -32768, -32668, -32668);
    DestroyWindow(hwndParent);
}

/* A new window is kept in the coordinates and sizes of 16 bits, with no sum overflowing */
static void TestCreationBeyond16Bits(void)
{
    HWND hwndParent;

    CheckCreated(__LINE__, Create(WS_POPUP, NULL, 40000, 40000, 100, 100), 32767, 32767, 32867, 32867);
    CheckCreated(__LINE__, Create(WS_POPUP, NULL, -40000, -40000, 100, 100), -32768, -32768, -32668, -32668);
    CheckCreated(__LINE__, Create(WS_POPUP, NULL, 10, 10, 70000, 70000), 10, 10, 65545, 65545);

    /* For a child it is the position on the screen */
    hwndParent = Create(WS_POPUP, NULL, 100, 100, 400, 300);
    if (!hwndParent)
        return;
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 10, 40000, 50, 50), 110, 32767, 160, 32817);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 40000, 10, 50, 50), 32767, 110, 32817, 160);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 10, -40000, 50, 50), 110, -32768, 160, -32718);
    DestroyWindow(hwndParent);

    /* A child of a right-to-left parent is mirrored after that */
    hwndParent = CreateEx(WS_EX_LAYOUTRTL, WS_POPUP, NULL, 100, 100, 400, 300);
    if (!hwndParent)
        return;
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 10, 10, 100, 100), 390, 110, 490, 210);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 40000, 10, 100, 100), -32267, 110, -32167, 210);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, -40000, 10, 100, 100), 33268, 110, 33368, 210);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 10, 10, -100, 100), 490, 110, 490, 210);
    CheckCreated(__LINE__, Create(WS_CHILD, hwndParent, 10, 10, 70000, 100), -65045, 110, 490, 210);
    DestroyWindow(hwndParent);
}

START_TEST(WindowRectValues)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"WindowRectValuesTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    TestChangedByProcedure();
    TestMinTrack(__LINE__, 40000, 40000);
    TestMinTrack(__LINE__, INT_MAX, 65535);
    TestCreation();
    TestCreationBeyond16Bits();

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
