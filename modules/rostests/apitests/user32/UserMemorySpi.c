/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SystemParametersInfo with a structure that changes while the call works on it
 *
 * One child process per row (see usermemoryrow.h). The checks are "the call fails, or succeeds with consistent
 * data, and the system stays up". Nothing here asserts how Windows answers.
 */

#include "precomp.h"
#include "../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS


static volatile LONG g_Stop;
static RECT g_Rect[2];
static RECT *g_FlipRect;
static volatile UINT *g_FlipUint;
static UINT g_FlipValues[2];

static DWORD WINAPI FlipRectThread(PVOID Arg)
{
    LONG n = 0;

    UNREFERENCED_PARAMETER(Arg);
    while (!g_Stop)
    {
        *(volatile RECT *)g_FlipRect = g_Rect[n++ & 1];
        if ((n & 0xFF) == 0)
            Sleep(0);
    }
    return 0;
}

static DWORD WINAPI FlipUintThread(PVOID Arg)
{
    LONG n = 0;

    UNREFERENCED_PARAMETER(Arg);
    while (!g_Stop)
        *g_FlipUint = g_FlipValues[n++ & 1];
    return 0;
}

/* The work area is checked on the caller's copy and then used: the rectangle that is set is the one that was checked */
static int RowSpiWorkAreaRace(void)
{
    RECT Orig, Cur, Mon;
    MONITORINFO mi = { sizeof(mi) };
    HANDLE hThread;
    RECT Buffer;
    DWORD End;
    int Bad = 0;

    CHECK(SystemParametersInfoW(SPI_GETWORKAREA, 0, &Orig, 0));
    CHECK(GetMonitorInfoW(MonitorFromRect(&Orig, MONITOR_DEFAULTTOPRIMARY), &mi));
    Mon = mi.rcMonitor;

    g_Rect[0] = Orig;                       /* inside the monitor */
    g_Rect[1].left = 0;                     /* far outside it */
    g_Rect[1].top = 0;
    g_Rect[1].right = 0x3FFF;
    g_Rect[1].bottom = 0x3FFF;
    g_FlipRect = &Buffer;
    Buffer = Orig;
    g_Stop = 0;
    hThread = CreateThread(NULL, 0, FlipRectThread, NULL, 0, NULL);
    CHECK(hThread != NULL);

    End = GetTickCount() + 2000;
    while (GetTickCount() < End)
    {
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &Buffer, 0);
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &Cur, 0) &&
            (Cur.left < Mon.left || Cur.top < Mon.top || Cur.right > Mon.right || Cur.bottom > Mon.bottom))
        {
            Bad++;
            break;
        }
    }
    g_Stop = 1;
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);

    /* put back what the system had */
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &Orig, 0);
    CHECK(SystemParametersInfoW(SPI_GETWORKAREA, 0, &Cur, 0));
    CHECK(EqualRect(&Cur, &Orig));
    return Bad ? 1 : ROW_PASS;
}

/* The size of a structure that changes while the call works on it: the call fails or succeeds, the system stays up */
static int RowSpiCbSizeRace(void)
{
    static FILTERKEYS Fk;
    HANDLE hThread;
    DWORD End;

    Fk.cbSize = sizeof(Fk);
    g_FlipUint = (volatile UINT *)&Fk.cbSize;
    g_FlipValues[0] = sizeof(Fk);
    g_FlipValues[1] = 0;
    g_Stop = 0;
    hThread = CreateThread(NULL, 0, FlipUintThread, NULL, 0, NULL);
    CHECK(hThread != NULL);

    End = GetTickCount() + 2000;
    while (GetTickCount() < End)
    {
        SystemParametersInfoW(SPI_GETFILTERKEYS, 0, &Fk, 0);
        SystemParametersInfoW(SPI_GETTOGGLEKEYS, 0, &Fk, 0);
    }
    g_Stop = 1;
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "spi_workarea_race", RowSpiWorkAreaRace },
    { "spi_cbsize_race", RowSpiCbSizeRace },
};

USERMEMORY_MAIN(UserMemorySpi)
