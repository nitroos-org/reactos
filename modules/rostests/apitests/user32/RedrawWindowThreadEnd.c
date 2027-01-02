/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A program that ends inside the paint of a RedrawWindow, an erase or a PrintWindow leaves no region
 *              object behind (a logoff ends every program of the session wherever it is)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The count of region objects comes from a Debug build of win32k (GDI_DBG_ESCAPE_REGION_COUNT in
 * win32ss/gdi/ntgdi/region.h); on other builds the test is skipped.
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_REGION_COUNT 0x7FFE5243
#define CHILD_ENDED_IN_PAINT 7
#define ROUNDS 5
#define CHILDREN_PER_MODE 8
#define MODES 4

static const char *Modes[MODES] = { "redraw", "erasenow", "print", "region" };
static BOOL g_bArmed;

static
LRESULT
CALLBACK
ChildWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    /* The program ends while win32k is in the middle of the paint it asked for */
    if (g_bArmed && (uMsg == WM_PAINT || uMsg == WM_ERASEBKGND))
        TerminateProcess(GetCurrentProcess(), CHILD_ENDED_IN_PAINT);
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static
int
ChildProcess(
    _In_ const char *Mode)
{
    WNDCLASSA Class = { 0 };
    HWND hWnd;
    HDC hdc;

    Class.lpfnWndProc = ChildWndProc;
    Class.hInstance = GetModuleHandleA(NULL);
    Class.lpszClassName = "RedrawWindowThreadEnd";
    if (!RegisterClassA(&Class))
        return 1;
    hWnd = CreateWindowExA(0, Class.lpszClassName, "", WS_OVERLAPPEDWINDOW,
                           40, 40, 200, 150, NULL, NULL, Class.hInstance, NULL);
    if (!hWnd)
        return 2;
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    /* Nothing to paint now: the paint comes from the call below */
    UpdateWindow(hWnd);
    ValidateRect(hWnd, NULL);
    g_bArmed = TRUE;

    if (!strcmp(Mode, "print"))
    {
        hdc = CreateCompatibleDC(NULL);
        PrintWindow(hWnd, hdc, 0);
    }
    else if (!strcmp(Mode, "erasenow"))
    {
        RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ERASENOW);
    }
    else if (!strcmp(Mode, "region"))
    {
        RedrawWindow(hWnd, NULL, CreateRectRgn(10, 10, 50, 50), RDW_INVALIDATE | RDW_UPDATENOW);
    }
    else
    {
        RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    }
    /* PrintWindow without a paint (a window that is not redirected may be printed without one) */
    return 3;
}

static
INT
RegionCount(void)
{
    return ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
}

START_TEST(RedrawWindowThreadEnd)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    char Path[MAX_PATH], CmdLine[MAX_PATH + 80];
    INT Before, After, First, Round, Mode, i;
    DWORD ExitCode, Ended[MODES] = { 0 };

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ExitProcess(ChildProcess(argv[3]));
    }

    First = RegionCount();
    if (First <= 0)
    {
        skip("No region count (not a Debug build of win32k)\n");
        return;
    }

    GetModuleFileNameA(NULL, Path, sizeof(Path));
    for (Round = 0; Round < ROUNDS; Round++)
    {
        Before = RegionCount();
        for (Mode = 0; Mode < MODES; Mode++)
        {
            for (i = 0; i < CHILDREN_PER_MODE; i++)
            {
                STARTUPINFOA Si = { sizeof(Si) };
                PROCESS_INFORMATION Pi;

                sprintf(CmdLine, "\"%s\" RedrawWindowThreadEnd child %s", Path, Modes[Mode]);
                if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
                {
                    skip("CreateProcess failed with %lu\n", GetLastError());
                    return;
                }
                ok(WaitForSingleObject(Pi.hProcess, 20000) == WAIT_OBJECT_0, "child of mode %s did not end\n", Modes[Mode]);
                ExitCode = 0;
                GetExitCodeProcess(Pi.hProcess, &ExitCode);
                if (ExitCode == CHILD_ENDED_IN_PAINT)
                    Ended[Mode]++;
                CloseHandle(Pi.hProcess);
                CloseHandle(Pi.hThread);
            }
        }
        /* What the ended programs left behind goes with their process; give the cleanup a moment */
        Sleep(200);
        After = RegionCount();
        trace("round %d: region objects %d -> %d\n", Round + 1, Before, After);
    }

    /* RedrawWindow always paints; PrintWindow of a window that has no surface may not */
    ok(Ended[0] == ROUNDS * CHILDREN_PER_MODE, "%lu of %d redraw children ended in their paint\n", Ended[0], ROUNDS * CHILDREN_PER_MODE);
    ok(Ended[1] == ROUNDS * CHILDREN_PER_MODE, "%lu of %d erase children ended in their paint\n", Ended[1], ROUNDS * CHILDREN_PER_MODE);
    ok(Ended[3] == ROUNDS * CHILDREN_PER_MODE, "%lu of %d region children ended in their paint\n", Ended[3], ROUNDS * CHILDREN_PER_MODE);
    trace("print children that ended in their paint: %lu of %d\n", Ended[2], ROUNDS * CHILDREN_PER_MODE);

    /* Each ended program left one region behind before the fix (120 over the five rounds); allow for others' activity */
    After = RegionCount();
    ok(After - First < 10, "region objects %d -> %d after %d programs ended in a paint\n",
       First, After, ROUNDS * CHILDREN_PER_MODE * MODES);
}
