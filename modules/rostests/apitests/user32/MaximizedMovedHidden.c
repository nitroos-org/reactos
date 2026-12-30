/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for where a maximized window goes that SetWindowPos or MoveWindow moved
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * The steps and the results are those of Windows 10 22H2, written relative to what the same screen gives a window
 * that was never moved. A window with a caption and a maximize box that was moved while hidden is maximized again,
 * to the default position; a popup is maximized again where it was moved to. Restoring forgets the moved position
 * of the first kind and keeps that of the second. A window moved while visible stays where it is when it is told to
 * maximize.
 */

#define MOVED_X 44
#define MOVED_Y 44
#define MOVED_CX 400
#define MOVED_CY 300

static BOOL g_StripShow;

static LRESULT CALLBACK
MovedProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_WINDOWPOSCHANGING && g_StripShow)
        ((WINDOWPOS *)lp)->flags &= ~SWP_SHOWWINDOW;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND
CreateMoved(DWORD Style)
{
    return CreateWindowExW(0, L"MaximizedMovedHidden", L"moved", Style, 100, 100, 400, 300, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static void
Move(HWND hwnd, UINT Extra)
{
    SetWindowPos(hwnd, NULL, MOVED_X, MOVED_Y, MOVED_CX, MOVED_CY, SWP_NOZORDER | SWP_NOACTIVATE | Extra);
}

#define CHECK(hwnd, rect, x, y, name, step) Check_(__LINE__, hwnd, rect, x, y, name, step)
static void
Check_(int Line, HWND hwnd, const RECT *Expected, LONG MaxX, LONG MaxY, const char *Name, const char *Step)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };
    RECT rc;

    GetWindowRect(hwnd, &rc);
    ok_(__FILE__, Line)(EqualRect(&rc, Expected), "%s, %s: rect %ld,%ld,%ld,%ld, expected %ld,%ld,%ld,%ld\n",
                        Name, Step, rc.left, rc.top, rc.right, rc.bottom,
                        Expected->left, Expected->top, Expected->right, Expected->bottom);
    GetWindowPlacement(hwnd, &wp);
    ok_(__FILE__, Line)(wp.ptMaxPosition.x == MaxX && wp.ptMaxPosition.y == MaxY,
                        "%s, %s: max position %ld,%ld, expected %ld,%ld\n",
                        Name, Step, wp.ptMaxPosition.x, wp.ptMaxPosition.y, MaxX, MaxY);
}

/* SW_MAXIMIZE, SW_SHOW, SW_RESTORE, SW_MAXIMIZE */
static void
Finish(HWND hwnd, const char *Name, const RECT *First, LONG FirstX, LONG FirstY, const RECT *Normal,
       const RECT *Again, LONG AgainX, LONG AgainY)
{
    ShowWindow(hwnd, SW_MAXIMIZE);
    CHECK(hwnd, First, FirstX, FirstY, Name, "maximize");
    ShowWindow(hwnd, SW_SHOW);
    CHECK(hwnd, First, FirstX, FirstY, Name, "show");
    ShowWindow(hwnd, SW_RESTORE);
    CHECK(hwnd, Normal, AgainX, AgainY, Name, "restore");
    ShowWindow(hwnd, SW_MAXIMIZE);
    CHECK(hwnd, Again, AgainX, AgainY, Name, "maximize again");
    DestroyWindow(hwnd);
}

static void
TestStyle(const char *Kind, DWORD Style, BOOL Caption)
{
    RECT Work, Normal, Full, Moved, MovedFull;
    LONG MovedMaxX, MovedMaxY;
    char Name[64];
    HWND hwnd;
    int How;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    SetRect(&Normal, 100, 100, 500, 400);
    SetRect(&Moved, MOVED_X, MOVED_Y, MOVED_X + MOVED_CX, MOVED_Y + MOVED_CY);

    /* what this screen gives a window that was not moved */
    hwnd = CreateMoved(Style);
    ShowWindow(hwnd, SW_MAXIMIZE);
    GetWindowRect(hwnd, &Full);
    DestroyWindow(hwnd);

    MovedFull = Full;
    OffsetRect(&MovedFull, MOVED_X - Full.left, MOVED_Y - Full.top);
    /* the position is relative to the work area for a window with a caption, to the monitor for a popup */
    MovedMaxX = MOVED_X - (Caption ? Work.left : 0);
    MovedMaxY = MOVED_Y - (Caption ? Work.top : 0);

    /* 0: created hidden with WS_MAXIMIZE; 1: shown maximized and hidden; 2: visible (control) */
    for (How = 0; How < 3; How++)
    {
        sprintf(Name, "%s %d", Kind, How);
        hwnd = CreateMoved(How == 0 ? Style | WS_MAXIMIZE : Style);
        if (How != 0)
            ShowWindow(hwnd, SW_MAXIMIZE);
        if (How == 1)
            ShowWindow(hwnd, SW_HIDE);
        Move(hwnd, 0);
        CHECK(hwnd, &Moved, MovedMaxX, MovedMaxY, Name, "move");

        if (How == 2)
        {
            if (Caption)
                Finish(hwnd, Name, &Moved, MovedMaxX, MovedMaxY, &Normal, &Full, -1, -1);
            else
                Finish(hwnd, Name, &Moved, MovedMaxX, MovedMaxY, &Normal, &MovedFull, MovedMaxX, MovedMaxY);
        }
        else
        {
            if (Caption)
                Finish(hwnd, Name, &Full, -1, -1, &Normal, &Full, -1, -1);
            else
                Finish(hwnd, Name, &MovedFull, MovedMaxX, MovedMaxY, &Normal, &MovedFull, MovedMaxX, MovedMaxY);
        }
    }
}

START_TEST(MaximizedMovedHidden)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };
    WNDCLASSW wc = { 0 };
    RECT Full, Placed, Normal = { 100, 100, 500, 400 };
    HWND hwnd;

    wc.lpfnWndProc = MovedProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MaximizedMovedHidden";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    TestStyle("overlapped", WS_OVERLAPPEDWINDOW, TRUE);
    TestStyle("popup", WS_POPUP, FALSE);

    /* a placement that keeps the window hidden, a move without redraw, then maximize */
    hwnd = CreateMoved(WS_OVERLAPPEDWINDOW);
    ShowWindow(hwnd, SW_MAXIMIZE);
    GetWindowRect(hwnd, &Full);
    DestroyWindow(hwnd);

    hwnd = CreateMoved(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE);
    wp.flags = WPF_RESTORETOMAXIMIZED;
    wp.showCmd = SW_SHOWMAXIMIZED;
    wp.ptMinPosition.x = wp.ptMinPosition.y = -1;
    wp.ptMaxPosition.x = wp.ptMaxPosition.y = -1;
    SetRect(&Placed, MOVED_X, MOVED_Y, MOVED_X + MOVED_CX, MOVED_Y + MOVED_CY);
    wp.rcNormalPosition = Placed;
    g_StripShow = TRUE;
    SetWindowPlacement(hwnd, &wp);
    g_StripShow = FALSE;
    ok(!IsWindowVisible(hwnd), "The placement showed the window\n");
    Move(hwnd, SWP_NOREDRAW);
    /* the normal position of a placement is relative to the work area */
    {
        RECT Work;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
        OffsetRect(&Placed, Work.left, Work.top);
    }
    Finish(hwnd, "placement", &Full, -1, -1, &Placed, &Full, -1, -1);

    /* MoveWindow counts as such a move */
    hwnd = CreateMoved(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE);
    MoveWindow(hwnd, MOVED_X, MOVED_Y, MOVED_CX, MOVED_CY, FALSE);
    Finish(hwnd, "MoveWindow", &Full, -1, -1, &Normal, &Full, -1, -1);

    UnregisterClassW(L"MaximizedMovedHidden", GetModuleHandleW(NULL));
}
