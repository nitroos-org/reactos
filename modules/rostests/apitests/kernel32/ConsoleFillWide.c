/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FillConsoleOutputCharacter with a full-width character leaves what Windows leaves
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * FillConsoleOutputCharacterW of a full-width character (measured on Windows 10 22H2, buffers of 15, 16 and 17
 * columns, 6 rows, from every kind of start): the count is of CHARACTERS and each takes two cells (a lead and a
 * trail cell); a character does not cross the end of a row: when one cell is left in the row it is blanked and the
 * character goes to the start of the next row; on the last row that cell is blanked and the fill ends; the count
 * returned is the number of characters written; the cells after the stop are untouched.
 *
 * The rows run the same fills from the buffer start, from the middle of a row, from the last columns of a row, so
 * that the fill stops at the start of a row, on the last row, and after the buffer has scrolled (the first row
 * of the buffer is then not the first row of the storage). Windows does not take buffers narrower than 15
 * columns; the narrow ones (2, 3 and 4 columns) are run where the console takes them, by the same rule.
 * Only the behaviour is checked, in a child process with a new console: it prints what failed and exits with the
 * number of failures.
 */
#define CHILD_TIMEOUT_MS 180000
#define HEIGHT 6

static int Fails, Printed;
static HANDLE hOut;

/* The cells a fill must leave: 'x' untouched, ' ' blanked, 'L' lead, 'T' trail (what is read there is not compared) */
static DWORD Model(char *Cells, int W, int H, int StartX, int StartY, DWORD Count)
{
    int X = StartX, Y = StartY;
    DWORD n = 0;

    while (n < Count && Y < H)
    {
        if (X + 1 >= W)
        {
            if (X == W - 1)
                Cells[Y * W + X] = ' ';
            X = 0;
            Y++;
            continue;
        }
        Cells[Y * W + X] = 'L';
        Cells[Y * W + X + 1] = 'T';
        X += 2;
        n++;
    }
    return n;
}

static BOOL SetBufferWidth(int W)
{
    COORD Size = { (SHORT)W, HEIGHT };
    SMALL_RECT View = { 0, 0, (SHORT)(W - 1), HEIGHT - 1 };
    CONSOLE_SCREEN_BUFFER_INFO Info;

    SetConsoleWindowInfo(hOut, TRUE, &View);
    SetConsoleScreenBufferSize(hOut, Size);
    SetConsoleWindowInfo(hOut, TRUE, &View);
    return GetConsoleScreenBufferInfo(hOut, &Info) && Info.dwSize.X == W && Info.dwSize.Y == HEIGHT;
}

static VOID Scroll(int Lines)
{
    COORD Bottom = { 0, HEIGHT - 1 };
    WCHAR Text[2] = { L'\n', 0 };
    DWORD Written;
    int i;

    SetConsoleCursorPosition(hOut, Bottom);
    for (i = 0; i < Lines; i++)
        WriteConsoleW(hOut, Text, 1, &Written, NULL);
}

static VOID RunCase(int W, int Phase, int StartX, int StartY, DWORD Count)
{
    static const WCHAR Wide = 0x3042;
    char Want[64 * 8];
    COORD Home = { 0, 0 }, At = { (SHORT)StartX, (SHORT)StartY };
    DWORD Got = 0xDEAD, Done, ExpectedCount, Cell;
    BOOL Ret, Bad = FALSE;
    int Y, X, BadX = -1, BadY = -1;
    DWORD BadCell = 0, BadAttr = 0;

    FillConsoleOutputCharacterW(hOut, L'x', W * HEIGHT, Home, &Done);
    memset(Want, 'x', sizeof(Want));
    ExpectedCount = Model(Want, W, HEIGHT, StartX, StartY, Count);
    Ret = FillConsoleOutputCharacterW(hOut, Wide, Count, At, &Got);
    if (!Ret || Got != ExpectedCount)
        Bad = TRUE;
    {
        CHAR_INFO Cells[64 * HEIGHT];
        COORD Size = { (SHORT)W, HEIGHT };
        SMALL_RECT Region = { 0, 0, (SHORT)(W - 1), HEIGHT - 1 };

        ZeroMemory(Cells, sizeof(Cells));
        if (!ReadConsoleOutputW(hOut, Cells, Size, Home, &Region))
            Bad = TRUE;
        for (Y = 0; Y < HEIGHT; Y++)
        {
            for (X = 0; X < W; X++)
            {
                char Expect = Want[Y * W + X];

                Cell = Cells[Y * W + X].Char.UnicodeChar;
                BOOL Wrong = FALSE;

                if (Expect == 'x' && Cell != L'x') Wrong = TRUE;
                if (Expect == ' ' && Cell != L' ') Wrong = TRUE;
                if (Expect == 'L' && Cell != Wide) Wrong = TRUE;
                /* the trail cell: the character again (Windows) or a blank */
                if (Expect == 'T' && Cell != Wide && Cell != L' ' && Cell != 0) Wrong = TRUE;
                if (Wrong && !Bad)
                {
                    BadX = X; BadY = Y; BadCell = Cell; BadAttr = Cells[Y * W + X].Attributes;
                }
                Bad |= Wrong;
            }
        }
    }
    if (Bad)
    {
        Fails++;
        if (Printed++ < 12)
            printf("  width %d phase %d from (%d,%d) count %lu: ret %d, count %lu (expected %lu), first wrong cell (%d,%d) holds %04lx attr %04lx, expected '%c' FAILED\n",
                   W, Phase, StartX, StartY, Count, Ret, Got, ExpectedCount, BadX, BadY, BadCell, BadAttr,
                   BadX >= 0 ? Want[BadY * W + BadX] : '?');
    }
}

static int Child(VOID)
{
    static const int Widths[] = { 15, 16, 17, 2, 3, 4 };
    static const int Scrolls[] = { 0, 1, 3, HEIGHT, HEIGHT + 2 };
    static const int Rows[] = { 0, 1, 4, HEIGHT - 1 };
    int w, p, sx, sy, c, Cases = 0;

    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, 0, NULL);
    if (hOut == INVALID_HANDLE_VALUE)
        return 100;

    for (w = 0; w < (int)_countof(Widths); w++)
    {
        int W = Widths[w];
        int Cols[6];
        DWORD Counts[12];

        if (!SetBufferWidth(W))
        {
            printf("  width %d: the console does not take it\n", W);
            continue;
        }
        Cols[0] = 0; Cols[1] = 1; Cols[2] = W / 2; Cols[3] = W - 3; Cols[4] = W - 2; Cols[5] = W - 1;
        Counts[0] = 1; Counts[1] = 2; Counts[2] = 3; Counts[3] = 5; Counts[4] = 7; Counts[5] = W - 1;
        Counts[6] = W; Counts[7] = W + 1; Counts[8] = 2 * W - 1; Counts[9] = 2 * W; Counts[10] = 2 * W + 1;
        Counts[11] = 100001;
        for (p = 0; p < (int)_countof(Scrolls); p++)
        {
            Scroll(Scrolls[p]);
            for (sy = 0; sy < (int)_countof(Rows); sy++)
                for (sx = 0; sx < 6; sx++)
                {
                    if (Cols[sx] < 0 || Cols[sx] >= W)
                        continue;
                    for (c = 0; c < 12; c++)
                    {
                        RunCase(W, p, Cols[sx], Rows[sy], Counts[c]);
                        Cases++;
                    }
                }
        }
    }
    printf("cases=%d fails=%d\n", Cases, Fails);
    fflush(stdout);
    return Fails > 99 ? 99 : Fails;
}

START_TEST(ConsoleFillWide)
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
        ExitProcess(Child());
    }

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0x10000))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleFillWide child", FileName);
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

    ok(ExitCode == 0, "%lu checks of the fill with a full-width character failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}
