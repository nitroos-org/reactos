/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A program that ends inside the WM_MOVE that ScrollWindowEx(SW_SCROLLCHILDREN) sends to a child
 *              leaves no region object behind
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
#define CHILDREN 16

static BOOL g_bArmed;

static
LRESULT
CALLBACK
ChildWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    /* The program ends while win32k is in the middle of the ScrollWindowEx that sent this */
    if (g_bArmed && uMsg == WM_MOVE)
        TerminateProcess(GetCurrentProcess(), CHILD_ENDED_IN_CALLBACK);
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static
int
ChildProcess(void)
{
    WNDCLASSA Class = { 0 };
    HWND hWnd, hChild;
    HRGN hrgn;

    Class.lpfnWndProc = ChildWndProc;
    Class.hInstance = GetModuleHandleA(NULL);
    Class.hbrBackground = GetStockObject(WHITE_BRUSH);
    Class.lpszClassName = "ScrollWindowExThreadEnd";
    if (!RegisterClassA(&Class))
        return 1;
    hWnd = CreateWindowExA(0, Class.lpszClassName, "", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           40, 40, 300, 200, NULL, NULL, Class.hInstance, NULL);
    hChild = hWnd ? CreateWindowExA(0, Class.lpszClassName, "", WS_CHILD | WS_VISIBLE,
                                    10, 10, 100, 60, hWnd, NULL, Class.hInstance, NULL) : NULL;
    if (!hChild)
        return 2;
    UpdateWindow(hWnd);
    hrgn = CreateRectRgn(0, 0, 0, 0);
    g_bArmed = TRUE;
    ScrollWindowEx(hWnd, 5, 5, NULL, NULL, hrgn, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    return 3;
}

static
INT
RegionCount(void)
{
    return ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
}

START_TEST(ScrollWindowExThreadEnd)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    char Path[MAX_PATH], CmdLine[MAX_PATH + 80];
    INT Before, After, First, Round, i;
    DWORD ExitCode, Ended = 0;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        ExitProcess(ChildProcess());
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
        for (i = 0; i < CHILDREN; i++)
        {
            STARTUPINFOA Si = { sizeof(Si) };
            PROCESS_INFORMATION Pi;

            sprintf(CmdLine, "\"%s\" ScrollWindowExThreadEnd child", Path);
            if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
            {
                skip("CreateProcess failed with %lu\n", GetLastError());
                return;
            }
            ok(WaitForSingleObject(Pi.hProcess, 20000) == WAIT_OBJECT_0, "child did not end\n");
            ExitCode = 0;
            GetExitCodeProcess(Pi.hProcess, &ExitCode);
            if (ExitCode == CHILD_ENDED_IN_CALLBACK)
                Ended++;
            CloseHandle(Pi.hProcess);
            CloseHandle(Pi.hThread);
        }
        /* What the ended programs left behind goes with their process; give the cleanup a moment */
        Sleep(200);
        After = RegionCount();
        trace("round %d: region objects %d -> %d\n", Round + 1, Before, After);
    }

    ok(Ended == ROUNDS * CHILDREN, "%lu of %d children ended in the WM_MOVE of their ScrollWindowEx\n", Ended, ROUNDS * CHILDREN);

    /* Each ended program left its scroll update region behind before it was held (80 over the five rounds) */
    After = RegionCount();
    ok(After - First < 10, "region objects %d -> %d after %d programs ended inside a ScrollWindowEx\n",
       First, After, ROUNDS * CHILDREN);
}
