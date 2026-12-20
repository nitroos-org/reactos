/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A program that ends inside the WM_NCCALCSIZE of a SetWindowPos, or inside the paint of the
 *              parent that a child shown at its creation asks for, leaves no region object behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The count of region objects comes from a Debug build of win32k (GDI_DBG_ESCAPE_REGION_COUNT in
 * win32ss/gdi/ntgdi/region.h); on other builds the test is skipped.
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_REGION_COUNT 0x7FFE5243
#define CHILD_ENDED_IN_CALLBACK 7
#define ROUNDS 5
#define CHILDREN_PER_MODE 8
#define MODES 2

static const char *Modes[MODES] = { "nccalcsize", "parentpaint" };
static BOOL g_bArmed;
static UINT g_EndOn;

static
LRESULT
CALLBACK
ChildWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    /* The program ends while win32k is in the middle of the SetWindowPos that sent this */
    if (g_bArmed && (uMsg == g_EndOn || (g_EndOn == WM_PAINT && uMsg == WM_ERASEBKGND)))
        TerminateProcess(GetCurrentProcess(), CHILD_ENDED_IN_CALLBACK);
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static
int
ChildProcess(
    _In_ const char *Mode)
{
    WNDCLASSA Class = { 0 };
    HWND hWnd;

    Class.lpfnWndProc = ChildWndProc;
    Class.hInstance = GetModuleHandleA(NULL);
    Class.hbrBackground = GetStockObject(WHITE_BRUSH);
    Class.lpszClassName = "SetWindowPosThreadEnd";
    if (!RegisterClassA(&Class))
        return 1;
    /* No WS_CLIPCHILDREN: a child shown in it makes win32k paint the parent at once */
    hWnd = CreateWindowExA(0, Class.lpszClassName, "", WS_OVERLAPPEDWINDOW,
                           40, 40, 300, 200, NULL, NULL, Class.hInstance, NULL);
    if (!hWnd)
        return 2;
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hWnd);
    ValidateRect(hWnd, NULL);

    if (!strcmp(Mode, "nccalcsize"))
    {
        g_EndOn = WM_NCCALCSIZE;
        g_bArmed = TRUE;
        SetWindowPos(hWnd, NULL, 50, 50, 320, 220, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else
    {
        g_EndOn = WM_PAINT;
        g_bArmed = TRUE;
        CreateWindowExA(0, "static", "", WS_CHILD | WS_VISIBLE | WS_BORDER,
                        10, 10, 100, 60, hWnd, NULL, Class.hInstance, NULL);
    }
    return 3;
}

static
INT
RegionCount(void)
{
    return ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
}

START_TEST(SetWindowPosThreadEnd)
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

                sprintf(CmdLine, "\"%s\" SetWindowPosThreadEnd child %s", Path, Modes[Mode]);
                if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
                {
                    skip("CreateProcess failed with %lu\n", GetLastError());
                    return;
                }
                ok(WaitForSingleObject(Pi.hProcess, 20000) == WAIT_OBJECT_0, "child of mode %s did not end\n", Modes[Mode]);
                ExitCode = 0;
                GetExitCodeProcess(Pi.hProcess, &ExitCode);
                if (ExitCode == CHILD_ENDED_IN_CALLBACK)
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

    ok(Ended[0] == ROUNDS * CHILDREN_PER_MODE, "%lu of %d children ended in their WM_NCCALCSIZE\n", Ended[0], ROUNDS * CHILDREN_PER_MODE);
    ok(Ended[1] == ROUNDS * CHILDREN_PER_MODE, "%lu of %d children ended in the paint of the parent\n", Ended[1], ROUNDS * CHILDREN_PER_MODE);

    /* Each ended program left two regions behind before they were held (160 over the five rounds); allow for others' activity */
    After = RegionCount();
    ok(After - First < 10, "region objects %d -> %d after %d programs ended inside a SetWindowPos\n",
       First, After, ROUNDS * CHILDREN_PER_MODE * MODES);
}
