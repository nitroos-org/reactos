/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A screen buffer size that a program sets stays as it was set
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winuser.h>

/*
 * A program may set a screen buffer wider than its window (the window then shows a horizontal scroll bar). The width
 * stays as the program set it: nothing in the console changes it without the program or the user doing so. The rows
 * start 30 fresh consoles one after the other; each sets a size wider than the window, a different height and width
 * every time, and watches the size for half a second. In half of the consoles the window frame is made narrower just
 * before (the buffer follows the window then, as on Windows); the size the program sets afterwards stays as set.
 */
#define CONSOLES      30
#define WATCH_MS      500
#define CHILD_TIMEOUT 60000

static int ChildMain(int Index)
{
    HANDLE Out = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    COORD Size;
    DWORD Start;

    /*
     * Of four consoles one is left as it is, two start with their window made narrower, as a user or another program does
     * with the window frame (the buffer follows the window on Windows: it is cut to its width), and the program sets its size
     * afterwards: in one of them after the console has taken the width of the window (waited for, at most 300 ms), in the other
     * a short time after the call without waiting for it.
     */
    if ((Index & 3) == 1 || (Index & 3) == 3)
    {
        HWND hWnd = GetConsoleWindow();
        RECT Rect;

        if (hWnd && GetWindowRect(hWnd, &Rect) && GetConsoleScreenBufferInfo(Out, &Csbi))
        {
            SHORT Before = Csbi.dwSize.X;

            SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left - 40, Rect.bottom - Rect.top, SWP_NOMOVE | SWP_NOZORDER);
            Start = GetTickCount();
            if ((Index & 3) == 1)
            {
                while (GetTickCount() - Start < 300 && GetConsoleScreenBufferInfo(Out, &Csbi) && Csbi.dwSize.X == Before)
                    Sleep(5);
            }
            else
            {
                Sleep(40);
            }
        }
    }

    Size.X = (SHORT)(200 + 7 * Index);
    Size.Y = (SHORT)(1000 + 13 * Index);
    if (!SetConsoleScreenBufferSize(Out, Size))
        return 1;

    Start = GetTickCount();
    do
    {
        if (!GetConsoleScreenBufferInfo(Out, &Csbi))
            return 2;
        if (Csbi.dwSize.X != Size.X || Csbi.dwSize.Y != Size.Y)
            return 3 | ((Csbi.dwSize.X & 0xFFFF) << 8) | ((((GetTickCount() - Start) / 8) & 0xFF) << 24);
        Sleep(10);
    } while (GetTickCount() - Start < WATCH_MS);

    return 0;
}

START_TEST(ConsoleBufferWidthKept)
{
    int argc, i;
    char **argv;
    WCHAR FileName[MAX_PATH];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(ChildMain(atoi(argv[3])));

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    for (i = 0; i < CONSOLES; i++)
    {
        WCHAR CommandLine[MAX_PATH + 60];
        STARTUPINFOW StartupInfo;
        PROCESS_INFORMATION ProcessInfo;
        DWORD Wait, ExitCode = 99;

        StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBufferWidthKept child %d", FileName, i);
        RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
        StartupInfo.cb = sizeof(StartupInfo);
        if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL,
                            &StartupInfo, &ProcessInfo))
        {
            skip("CreateProcess failed with %lu\n", GetLastError());
            return;
        }
        CloseHandle(ProcessInfo.hThread);
        Wait = WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIMEOUT);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(ProcessInfo.hProcess, 1);
        else
            GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
        CloseHandle(ProcessInfo.hProcess);
        ok(ExitCode == 0, "console %d did not keep the size the program set: result %08lx (low byte 1: the size was refused, 2: it could not be read, 3: it changed; then the width it changed to and the time in 8 ms)\n", i, ExitCode);
    }
}
