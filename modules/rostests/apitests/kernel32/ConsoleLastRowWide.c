/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Full-width characters written to the last row of a screen buffer stay on that row
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * WriteConsoleOutputCharacterW of full-width characters to the LAST row of a screen buffer, from column 0, from
 * column 1, from the middle, from the last two columns and from the last column, in buffers of several widths (an
 * odd one too). Windows (measured): the characters that fit are written (a full-width character takes two cells and
 * does not cross the end of the row), the count is the number of characters written, nothing appears on any other
 * row, and the console goes on answering. The calls run in a child process with a new console; the child prints
 * what failed and exits with the number of failures. Only the behaviour is checked.
 */
#define CHILD_TIMEOUT_MS 120000

static FILE *f;
static int Fails;

static int Child(const char *path_unused)
{
    static WCHAR Row[1000], Text[400];
    static const DWORD Widths[] = { 200, 201, 250, 300 };
    HANDLE out; DWORD i, got, y, w, s, n;
    const SHORT Height = 40;
    f = stdout;
    out = CreateFileW(L"CONOUT$", GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    for (i = 0; i < _countof(Text); i++) Text[i] = 0x4E00;
    for (w = 0; w < _countof(Widths); w++)
    {
        COORD Size = { (SHORT)Widths[w], Height }, Home = { 0, 0 };
        if (!SetConsoleScreenBufferSize(out, Size)) { fprintf(f, "width %lu: SetConsoleScreenBufferSize failed %lu\n", Widths[w], GetLastError()); Fails++; continue; }
        for (s = 0; s < 5; s++)
        {
            SHORT Start = s == 0 ? 0 : s == 1 ? 1 : s == 2 ? (SHORT)(Widths[w] / 2) : s == 3 ? (SHORT)(Widths[w] - 2) : (SHORT)(Widths[w] - 1);
            COORD At = { Start, Height - 1 }, LastRow = { 0, Height - 1 };
            DWORD Expected = (Widths[w] - Start) / 2, OnRow = 0, Other = 0, Info;
            CONSOLE_SCREEN_BUFFER_INFO Csbi;
            BOOL Res, Bad = FALSE;

            FillConsoleOutputCharacterW(out, L' ', Widths[w] * Height, Home, &n);
            got = 0xDEAD;
            Res = WriteConsoleOutputCharacterW(out, Text, 300, At, &got);
            ZeroMemory(Row, sizeof(Row));
            ReadConsoleOutputCharacterW(out, Row, Widths[w], LastRow, &n);
            for (i = 0; i < Widths[w]; i++) OnRow += Row[i] == 0x4E00;
            for (y = 0; y < (DWORD)Height - 1; y++)
            {
                COORD c = { 0, (SHORT)y };
                ZeroMemory(Row, sizeof(Row));
                ReadConsoleOutputCharacterW(out, Row, Widths[w], c, &n);
                for (i = 0; i < n; i++) Other += Row[i] != L' ';
            }
            Info = GetConsoleScreenBufferInfo(out, &Csbi);
            if (!Res || got != Expected || OnRow != Expected || Other != 0 || !Info || Csbi.dwSize.X != (SHORT)Widths[w] || Csbi.dwSize.Y != Height)
                Bad = TRUE;
            /* the console still takes a write and gives it back */
            {
                WCHAR Back[2] = { 0, 0 }; COORD c = { 3, 2 };
                if (!WriteConsoleOutputCharacterW(out, L"x", 1, c, &n) || !ReadConsoleOutputCharacterW(out, Back, 1, c, &n) || Back[0] != L'x') Bad = TRUE;
            }
            fprintf(f, "  width %lu from column %d: Res=%d count=%lu (expected %lu), on the row %lu, on other rows %lu, info %lu%s\n",
                    Widths[w], Start, Res, got, Expected, OnRow, Other, Info, Bad ? "  FAILED" : "");
            Fails += Bad;
        }
    }
    fprintf(f, "fails=%d\ndone\n", Fails); fflush(f); return Fails;
}

START_TEST(ConsoleLastRowWide)
{
    int argc;
    char **argv;
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    CHAR Output[4096];
    DWORD Wait, Count, ExitCode = 1;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        ExitProcess(Child(NULL));
    }

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0x10000))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleLastRowWide child", FileName);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    StartupInfo.hStdOutput = hWrite;
    StartupInfo.hStdError = hWrite;
    StartupInfo.hStdInput = INVALID_HANDLE_VALUE;
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return;
    }
    CloseHandle(hWrite);
    CloseHandle(ProcessInfo.hThread);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIMEOUT_MS);
    ok(Wait == WAIT_OBJECT_0, "The child process did not exit: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    else
        GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);

    while (ReadFile(hRead, Output, sizeof(Output) - 1, &Count, NULL) && Count)
    {
        Output[Count] = 0;
        printf("%s", Output);
    }
    CloseHandle(hRead);
    CloseHandle(ProcessInfo.hProcess);

    ok(ExitCode == 0, "%lu checks of the full-width writes to the last row failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}
