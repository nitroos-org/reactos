/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DragDetect compares the position of a mouse message with the rectangle around the given point
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * DragDetect takes the position of a WM_MOUSEMOVE message as it is posted (the window's client coordinates) and
 * compares it, unconverted, with the rectangle around the point it was given, wherever the cursor is. The
 * cases post the mouse messages to a window of their own, which is away from the screen origin, and the cursor
 * is parked over that window only (once in the middle, once in its far corner) and put back at the end. No
 * real input is sent; the left button is marked down in the key state of this thread only and cleared again.
 * A watchdog thread posts WM_LBUTTONUP to the window if a call does not return.
 */

#include "precomp.h"

#define WINDOW_X 400
#define WINDOW_Y 300
#define WINDOW_W 300
#define WINDOW_H 200

static HWND ghwnd;
static volatile LONG gDone;

static void SetLeftButton(BOOL Down)
{
    BYTE Keys[256];

    GetKeyboardState(Keys);
    if (Down)
        Keys[VK_LBUTTON] |= 0x80;
    else
        Keys[VK_LBUTTON] &= ~0x80;
    SetKeyboardState(Keys);
}

static DWORD WINAPI Watchdog(LPVOID Param)
{
    int i;

    UNREFERENCED_PARAMETER(Param);
    for (i = 0; i < 30 && !gDone; i++)
        Sleep(100);
    while (!gDone && i++ < 60)
    {
        PostMessageW(ghwnd, WM_LBUTTONUP, 0, 0);
        Sleep(100);
    }
    return 0;
}

static void Flush(void)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

/* Which: 1 move out of the rectangle, 2 move inside it and the button up, 3 move out of it, 4 move to 0,0,
   5 move inside it and the button up; 1 and 2 give the point 0,0, 3 to 5 the client origin on the screen */
static void RunCase(int Which, int ParkX, int ParkY, BOOL Expected, const char *Where)
{
    int cx = GetSystemMetrics(SM_CXDRAG), cy = GetSystemMetrics(SM_CYDRAG);
    POINT Pt = { 0, 0 }, Now;
    HANDLE hThread;
    BOOL Ret;

    SetCursorPos(ParkX, ParkY);
    GetCursorPos(&Now);
    if (Now.x != ParkX || Now.y != ParkY || WindowFromPoint(Now) != ghwnd)
    {
        skip("The cursor cannot be put over the test window (case %d, %s)\n", Which, Where);
        return;
    }

    SetLeftButton(TRUE);
    switch (Which)
    {
        case 1:
        case 3:
            PostMessageW(ghwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(cx, cy));
            break;
        case 2:
        case 5:
            PostMessageW(ghwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(cx - 1, cy - 1));
            PostMessageW(ghwnd, WM_LBUTTONUP, 0, 0);
            break;
        case 4:
            PostMessageW(ghwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 0));
            break;
    }
    if (Which >= 3)
        ClientToScreen(ghwnd, &Pt);

    gDone = 0;
    hThread = CreateThread(NULL, 0, Watchdog, NULL, 0, NULL);
    Ret = DragDetect(ghwnd, Pt);
    gDone = 1;
    ok(Ret == Expected, "case %d (%s): DragDetect(%ld,%ld) returned %d, expected %d\n",
       Which, Where, Pt.x, Pt.y, Ret, Expected);
    if (hThread)
    {
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
    Flush();
    SetLeftButton(FALSE);
}

START_TEST(DragDetect)
{
    POINT Old;
    WNDCLASSW Class = { 0 };
    int Round;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"DragDetectOwner";
    if (!RegisterClassW(&Class))
    {
        skip("The window class cannot be registered: %lu\n", GetLastError());
        return;
    }

    /* a class of its own: a static control is transparent to the hit test and would not be found by
       WindowFromPoint */
    ghwnd = CreateWindowExW(WS_EX_TOPMOST, Class.lpszClassName, L"DragDetect", WS_POPUP | WS_VISIBLE,
                            WINDOW_X, WINDOW_Y, WINDOW_W, WINDOW_H, NULL, NULL, Class.hInstance, NULL);
    if (!ghwnd)
    {
        skip("The test window cannot be created: %lu\n", GetLastError());
        UnregisterClassW(Class.lpszClassName, Class.hInstance);
        return;
    }
    Flush();
    GetCursorPos(&Old);

    for (Round = 0; Round < 2; Round++)
    {
        int x = Round ? WINDOW_X + WINDOW_W - 4 : WINDOW_X + WINDOW_W / 2;
        int y = Round ? WINDOW_Y + WINDOW_H - 4 : WINDOW_Y + WINDOW_H / 2;
        const char *Where = Round ? "cursor in the far corner" : "cursor in the middle";

        RunCase(1, x, y, TRUE, Where);
        RunCase(2, x, y, FALSE, Where);
        RunCase(3, x, y, TRUE, Where);
        RunCase(4, x, y, TRUE, Where);
        RunCase(5, x, y, TRUE, Where);
    }

    SetCursorPos(Old.x, Old.y);
    DestroyWindow(ghwnd);
    UnregisterClassW(Class.lpszClassName, Class.hInstance);
}
