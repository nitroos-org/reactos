/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a program draws on a screen DC of a desktop that does not have the input is not seen by
 *              the screen DC of another such desktop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Two desktops (A and C) of the test's window station, neither of them shown: the input stays on the desktop the test
 * started on. A thread on A draws a rectangle of a known colour on its screen DC, then a thread on C asks its own
 * screen DC about a pixel at the same place (ExtFloodFill with FLOODFILLSURFACE succeeds only when the pixel at the
 * start has the colour given; it also paints over what it found, so nothing else touches the pixel first). A drawing on a desktop without the input goes nowhere, so C must not find the colour
 * of A's rectangle, as a control a memory DC does find the colour of its own rectangle.
 */

#include "precomp.h"

#define MARK        RGB(0xE1, 0x2B, 0x7D)
#define DESK_A      L"BlindDcIsolationA"
#define DESK_C      L"BlindDcIsolationC"

static HDESK s_hdeskA, s_hdeskC;
static volatile LONG s_Drew;        /* TRUE: the rectangle was drawn on A's DC */
static volatile LONG s_Found;       /* ExtFloodFill on C's DC found the colour at the pixel */
static volatile LONG s_Ready;
static HANDLE s_hDrawn;

static BOOL Draw(HDC hdc, int x, int y)
{
    HBRUSH hbr = CreateSolidBrush(MARK);
    HGDIOBJ hOld = SelectObject(hdc, hbr);
    BOOL ret = Rectangle(hdc, x, y, x + 60, y + 60);

    /* The fill of a rectangle goes by the brush; a pen of the same colour keeps the edge from being another one */
    SelectObject(hdc, hOld);
    DeleteObject(hbr);
    return ret;
}

static DWORD WINAPI ThreadA(LPVOID Param)
{
    HDC hdc;

    if (!SetThreadDesktop(s_hdeskA))
        return 1;
    hdc = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    if (!hdc)
        return 2;
    s_Drew = Draw(hdc, 200, 200);
    GdiFlush();
    SetEvent(s_hDrawn);
    /* the DC lives until the other thread is done: what is drawn is gone with it otherwise */
    Sleep(1500);
    DeleteDC(hdc);
    return 0;
}

static DWORD WINAPI ThreadC(LPVOID Param)
{
    HDC hdc;

    if (!SetThreadDesktop(s_hdeskC))
        return 1;
    hdc = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    if (!hdc)
        return 2;
    WaitForSingleObject(s_hDrawn, 10000);
    s_Found = ExtFloodFill(hdc, 230, 230, MARK, FLOODFILLSURFACE);
    s_Ready = 1;
    DeleteDC(hdc);
    return 0;
}

START_TEST(BlindDcIsolation)
{
    HANDLE hThreads[2];
    HDC hdcMem, hdcScreen;
    HBITMAP hbm, hbmOld;
    DWORD dwWait;

    /* control: the pixel test finds the colour on a DC that has a surface of its own */
    hdcScreen = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdcScreen);
    hbm = CreateCompatibleBitmap(hdcScreen, 400, 400);
    hbmOld = SelectObject(hdcMem, hbm);
    ok(Draw(hdcMem, 200, 200), "Rectangle on a memory DC failed\n");
    ok(ExtFloodFill(hdcMem, 230, 230, MARK, FLOODFILLSURFACE), "the control did not find the colour on a memory DC\n");
    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);

    s_hdeskA = CreateDesktopW(DESK_A, NULL, NULL, 0, GENERIC_ALL, NULL);
    s_hdeskC = CreateDesktopW(DESK_C, NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!s_hdeskA || !s_hdeskC)
    {
        skip("no second desktops: %lu\n", GetLastError());
        goto Done;
    }
    s_hDrawn = CreateEventW(NULL, TRUE, FALSE, NULL);
    hThreads[0] = CreateThread(NULL, 0, ThreadA, NULL, 0, NULL);
    hThreads[1] = CreateThread(NULL, 0, ThreadC, NULL, 0, NULL);
    dwWait = WaitForMultipleObjects(2, hThreads, TRUE, 30000);
    ok(dwWait == WAIT_OBJECT_0, "the threads did not end: %lu\n", dwWait);
    if (dwWait == WAIT_OBJECT_0)
    {
        DWORD ExitA = 0, ExitC = 0;

        GetExitCodeThread(hThreads[0], &ExitA);
        GetExitCodeThread(hThreads[1], &ExitC);
        if (ExitA || ExitC)
        {
            skip("no screen DC on a second desktop (%lu, %lu)\n", ExitA, ExitC);
        }
        else
        {
            trace("A drew %ld\n", s_Drew);
            ok(!s_Found, "a screen DC of another desktop without the input found what A drew\n");
        }
    }
    CloseHandle(hThreads[0]);
    CloseHandle(hThreads[1]);
    CloseHandle(s_hDrawn);

Done:
    if (s_hdeskA)
        CloseDesktop(s_hdeskA);
    if (s_hdeskC)
        CloseDesktop(s_hdeskC);
}
