/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A screen buffer width that a program sets right at the start of its console stays
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A program in a new console sets the buffer to 15 columns (the rows stay as they are) at once and watches the width
 * for a while: it stays 15 (Windows does not take a narrower buffer than 15 columns, so 15 is the smallest a program can
 * ask for).
 * Four consoles are started at the same time, so that the window of one is not yet shown when its program already
 * runs: three threads keep the processors busy while the consoles start (the window thread of the console server is
 * then late), and the same test on an idle machine misses the race. The child prints the changes it saw and exits
 * with their number.
 */
#define WIDTH 15
#define CONSOLES 6
#define BURNERS 3
#define ROUNDS 3
#define WATCH_MS 2500
#define CHILD_TIMEOUT_MS 120000

static volatile LONG StopBurn;

static DWORD WINAPI Burn(PVOID Unused)
{
    volatile DWORD x = 0;

    while (!StopBurn)
        x++;
    return x;
}

static int Child(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    COORD Size = { WIDTH, 0 };
    SMALL_RECT View = { 0, 0, WIDTH - 1, 0 };
    CONSOLE_SCREEN_BUFFER_INFO Info;
    DWORD Start, Last = WIDTH, Changes = 0;

    if (hOut == INVALID_HANDLE_VALUE)
        return 100;

    if (!GetConsoleScreenBufferInfo(hOut, &Info))
        return 98;
    Size.Y = Info.dwSize.Y;
    View.Bottom = Info.srWindow.Bottom - Info.srWindow.Top;
    {
        DWORD E1 = 0, E2 = 0, E3 = 0;
        BOOL R1, R2, R3;

        R1 = SetConsoleWindowInfo(hOut, TRUE, &View); if (!R1) E1 = GetLastError();
        R2 = SetConsoleScreenBufferSize(hOut, Size); if (!R2) E2 = GetLastError();
        R3 = SetConsoleWindowInfo(hOut, TRUE, &View); if (!R3) E3 = GetLastError();
        if (!GetConsoleScreenBufferInfo(hOut, &Info) || Info.dwSize.X != WIDTH)
        {
            printf("the buffer did not take %d columns: %d (window info %d/%lu, size %d/%lu, window info %d/%lu; view %d..%d x %d..%d, rows %d)\n",
                   WIDTH, Info.dwSize.X, R1, E1, R2, E2, R3, E3, Info.srWindow.Left, Info.srWindow.Right,
                   Info.srWindow.Top, Info.srWindow.Bottom, Info.dwSize.Y);
            return 99;
        }
    }

    Start = GetTickCount();
    while (GetTickCount() - Start < WATCH_MS)
    {
        if (GetConsoleScreenBufferInfo(hOut, &Info) && (DWORD)Info.dwSize.X != Last)
        {
            printf("after %lu ms the width is %d (was %lu)\n", GetTickCount() - Start, Info.dwSize.X, Last);
            Last = Info.dwSize.X;
            Changes++;
        }
        Sleep(1);
    }
    return Changes > 90 ? 90 : (int)Changes;
}

START_TEST(ConsoleBufferWidthSetAtStart)
{
    int argc, Round, i;
    char **argv;
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        ExitProcess(Child());
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBufferWidthSetAtStart child", FileName);

    for (Round = 0; Round < ROUNDS; Round++)
    {
        HANDLE Burners[BURNERS];
        int b;

        PROCESS_INFORMATION Pi[CONSOLES];
        HANDLE Read[CONSOLES];
        BOOL Started[CONSOLES];

        StopBurn = 0;
        for (b = 0; b < BURNERS; b++)
            Burners[b] = CreateThread(NULL, 0, Burn, NULL, 0, NULL);

        for (i = 0; i < CONSOLES; i++)
        {
            SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
            STARTUPINFOW Si;
            HANDLE Write;

            Started[i] = FALSE;
            Read[i] = NULL;
            if (!CreatePipe(&Read[i], &Write, &Sa, 0x1000))
                continue;
            SetHandleInformation(Read[i], HANDLE_FLAG_INHERIT, 0);
            RtlZeroMemory(&Si, sizeof(Si));
            Si.cb = sizeof(Si);
            Si.dwFlags = STARTF_USESTDHANDLES;
            Si.hStdOutput = Write;
            Si.hStdError = Write;
            Si.hStdInput = INVALID_HANDLE_VALUE;
            Started[i] = CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &Si, &Pi[i]);
            CloseHandle(Write);
            if (Started[i])
                CloseHandle(Pi[i].hThread);
        }

        Sleep(500);
        StopBurn = 1;
        for (b = 0; b < BURNERS; b++)
        {
            if (Burners[b])
            {
                WaitForSingleObject(Burners[b], INFINITE);
                CloseHandle(Burners[b]);
            }
        }

        for (i = 0; i < CONSOLES; i++)
        {
            DWORD Wait, ExitCode = 1, Count;
            CHAR Output[512];

            if (!Started[i])
            {
                skip("CreateProcess failed with %lu\n", GetLastError());
                if (Read[i])
                    CloseHandle(Read[i]);
                continue;
            }
            Wait = WaitForSingleObject(Pi[i].hProcess, CHILD_TIMEOUT_MS);
            ok(Wait == WAIT_OBJECT_0, "Round %d console %d: the child did not exit: %lu\n", Round, i, Wait);
            if (Wait != WAIT_OBJECT_0)
                TerminateProcess(Pi[i].hProcess, 1);
            else
                GetExitCodeProcess(Pi[i].hProcess, &ExitCode);
            while (ReadFile(Read[i], Output, sizeof(Output) - 1, &Count, NULL) && Count)
            {
                Output[Count] = 0;
                printf("round %d console %d: %s", Round, i, Output);
            }
            ok(ExitCode == 0, "Round %d console %d: the buffer width set at the start changed %lu times (99: it was not taken)\n",
               Round, i, ExitCode);
            CloseHandle(Read[i]);
            CloseHandle(Pi[i].hProcess);
        }
    }
}
