/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A new console whose STARTUPINFO carries a buffer size smaller than the window gets a buffer as large as the window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The child reports the buffer and the window of its console */
static int Child(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;

    if (hOut == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(hOut, &Info))
        return 100;
    printf("SIZE %d %d WINDOW %d %d %d %d\n", Info.dwSize.X, Info.dwSize.Y,
           Info.srWindow.Left, Info.srWindow.Top, Info.srWindow.Right, Info.srWindow.Bottom);
    return 0;
}

/*
 * Windows 10 22H2 measured (STARTF_USECOUNTCHARS only, a console that starts with a window of 120 x 30): a count of
 * 0 x 0, 80 x 25, 10 x 5 or negative gives a buffer of 120 x 30; a count of 120 x 40 gives a buffer of 120 x 40. The window is
 * only reported: its width depends on the screen. A count of 500 x 300 gave a buffer of 155 x 300 there (the width cut by the screen): the
 * width is not asserted here. STARTF_USESIZE with a size of 800 x 600 (and no count) gave a buffer of 120 x 9001 there: the
 * window size of the process does not change the console, so the buffer is the default 120 x 9001.
 */
static const struct
{
    DWORD Flags;
    DWORD CountX, CountY;
    int ExpectX, ExpectY;
    PCSTR What;
} Cases[] =
{
    { STARTF_USECOUNTCHARS, 0, 0, 120, 30, "count 0 x 0" },
    { STARTF_USECOUNTCHARS, 80, 25, 120, 30, "count 80 x 25" },
    { STARTF_USECOUNTCHARS, 10, 5, 120, 30, "count 10 x 5" },
    { STARTF_USECOUNTCHARS, 0xFFFFFFFB, 0xFFFFFFFB, 120, 30, "count -5 x -5" },
    { STARTF_USECOUNTCHARS, 120, 40, 120, 40, "count 120 x 40" },
    { STARTF_USECOUNTCHARS, 500, 300, 0, 300, "count 500 x 300" },
    { STARTF_USESIZE, 0, 0, 120, 9001, "size 800 x 600" },
};

START_TEST(ConsoleStartupCounts)
{
    int argc, i;
    char **argv;
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(Child());

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleStartupCounts child", FileName);

    for (i = 0; i < _countof(Cases); i++)
    {
        SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
        STARTUPINFOW Si;
        PROCESS_INFORMATION Pi;
        HANDLE Read, Write;
        DWORD Wait, ExitCode = 1, Count;
        CHAR Output[256];
        int X = 0, Y = 0, L = -1, T = -1, R = -1, B = -1;

        if (!CreatePipe(&Read, &Write, &Sa, 0x1000))
            continue;
        SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
        RtlZeroMemory(&Si, sizeof(Si));
        Si.cb = sizeof(Si);
        Si.dwFlags = STARTF_USESTDHANDLES | Cases[i].Flags;
        Si.dwXSize = 800;
        Si.dwYSize = 600;
        Si.hStdOutput = Write;
        Si.hStdError = Write;
        Si.hStdInput = INVALID_HANDLE_VALUE;
        Si.dwXCountChars = Cases[i].CountX;
        Si.dwYCountChars = Cases[i].CountY;
        if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &Si, &Pi))
        {
            skip("%s: CreateProcess failed with %lu\n", Cases[i].What, GetLastError());
            CloseHandle(Write);
            CloseHandle(Read);
            continue;
        }
        CloseHandle(Write);
        CloseHandle(Pi.hThread);
        Wait = WaitForSingleObject(Pi.hProcess, 60000);
        ok(Wait == WAIT_OBJECT_0, "%s: the child did not exit: %lu\n", Cases[i].What, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Pi.hProcess, 1);
        else
            GetExitCodeProcess(Pi.hProcess, &ExitCode);
        Count = 0;
        ZeroMemory(Output, sizeof(Output));
        ReadFile(Read, Output, sizeof(Output) - 1, &Count, NULL);
        sscanf(Output, "SIZE %d %d WINDOW %d %d %d %d", &X, &Y, &L, &T, &R, &B);
        trace("%s: buffer %d x %d, window (%d,%d)-(%d,%d)\n", Cases[i].What, X, Y, L, T, R, B);
        ok(ExitCode == 0, "%s: no console in the child (%lu)\n", Cases[i].What, ExitCode);
        if (Cases[i].ExpectX)
            ok(X == Cases[i].ExpectX && Y == Cases[i].ExpectY, "%s: the buffer is %d x %d, expected %d x %d\n",
               Cases[i].What, X, Y, Cases[i].ExpectX, Cases[i].ExpectY);
        else
            ok(Y == Cases[i].ExpectY && X >= 120, "%s: the buffer is %d x %d, expected a height of %d\n",
               Cases[i].What, X, Y, Cases[i].ExpectY);
        CloseHandle(Read);
        CloseHandle(Pi.hProcess);
    }
}
