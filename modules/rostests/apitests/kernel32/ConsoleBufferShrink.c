/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A screen buffer made smaller while its window is painted and a selection is copied
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winuser.h>

/*
 * Mode "shrink": a program in a new console fills 100 rows with text, then makes the buffer smaller and larger again,
 * 300 times, while its window is painted. Afterwards it writes a line in a known size and reads it back: the console
 * still works and the text is where it was put. Six consoles run at the same time, so that painting and resizing of
 * several windows run in parallel.
 * Mode "copy": the child selects everything (the system menu command), makes the buffer smaller in height, copies the
 * selection, and the clipboard text holds only lines the buffer had, no more rows than the buffer has now.
 * The child exits with 0, or a number that says which step failed.
 */
#define CONSOLES 6
#define LOOPS 300
#define BURNERS 3
#define ROWS 100
#define CHILD_TIMEOUT_MS 120000
#define SKIPPED_CHILD 77

/* The values of the system menu commands of the console window */
#define SC_CONSOLE_COPY      0xFFF1
#define SC_CONSOLE_SELECTALL 0xFFF3

static volatile LONG StopBurn;

static DWORD WINAPI Burn(PVOID Unused)
{
    volatile DWORD x = 0;

    while (!StopBurn)
        x++;
    return x;
}

static BOOL FillRows(HANDLE hOut, SHORT Rows)
{
    SHORT y;

    for (y = 0; y < Rows; y++)
    {
        WCHAR Line[16];
        COORD At = { 0, y };
        DWORD Done;

        StringCbPrintfW(Line, sizeof(Line), L"LINE%03d", y);
        if (!WriteConsoleOutputCharacterW(hOut, Line, 7, At, &Done) || Done != 7)
            return FALSE;
    }
    return TRUE;
}

static int ChildShrink(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Size;
    SMALL_RECT View;
    WCHAR Want[16], Got[16] = L"";
    COORD At = { 0, 0 };
    DWORD Done = 0;
    int i;

    if (hOut == INVALID_HANDLE_VALUE) return 100;
    /* As a program that narrows its console at once does: 15 columns at the start, while the window comes up */
    if (!GetConsoleScreenBufferInfo(hOut, &Info)) return 98;
    View.Left = 0; View.Top = 0; View.Right = 14; View.Bottom = Info.srWindow.Bottom - Info.srWindow.Top;
    SetConsoleWindowInfo(hOut, TRUE, &View);
    Size.X = 15; Size.Y = Info.dwSize.Y;
    SetConsoleScreenBufferSize(hOut, Size);
    Sleep(50);

    /* A buffer may not be smaller than the view: the view first */
    View.Left = 0; View.Top = 0; View.Right = 79; View.Bottom = 24;
    SetConsoleWindowInfo(hOut, TRUE, &View);
    Size.X = 80; Size.Y = ROWS;
    if (!SetConsoleScreenBufferSize(hOut, Size)) return 101;
    if (!FillRows(hOut, ROWS)) return 102;

    for (i = 0; i < LOOPS; i++)
    {
        SHORT Cols = (SHORT)(80 - (i % 4) * 20);   /* 80, 60, 40, 20 */
        if (Cols == 20) Cols = 15;
        SHORT Rows = (SHORT)(ROWS - (i % 5) * 15); /* 100 .. 40 */
        if (i % 5 == 4) Rows = 6;

        /* A buffer may not be smaller than the view: the view first */
        View.Left = 0; View.Top = 0; View.Right = Cols - 1; View.Bottom = Rows < 25 ? Rows - 1 : 24;
        SetConsoleWindowInfo(hOut, TRUE, &View);
        Size.X = Cols; Size.Y = Rows;
        SetConsoleScreenBufferSize(hOut, Size);
        Sleep(1);
        Size.X = 80; Size.Y = ROWS;
        SetConsoleScreenBufferSize(hOut, Size);
        Sleep(1);
    }

    /* The console still works, and the text is where it was put */
    Size.X = 40; Size.Y = 30;
    if (!SetConsoleScreenBufferSize(hOut, Size)) return 103;
    StringCbPrintfW(Want, sizeof(Want), L"AFTER%02d", (int)(LOOPS % 100));
    if (!WriteConsoleOutputCharacterW(hOut, Want, 7, At, &Done) || Done != 7) return 104;
    if (!ReadConsoleOutputCharacterW(hOut, Got, 7, At, &Done) || Done != 7) return 105;
    Got[7] = 0;
    if (wcscmp(Got, Want)) return 106;
    if (!GetConsoleScreenBufferInfo(hOut, &Info) || Info.dwSize.X != 40 || Info.dwSize.Y != 30) return 107;
    return 0;
}

/* The text on the clipboard: -1 when there is none, else the number of lines of the buffer, and in Bad those that are not */
static int ReadClip(int *Bad)
{
    HANDLE hData;
    LPCWSTR Text, p;
    int Lines = 0;

    *Bad = 0;
    if (!OpenClipboard(NULL)) return -1;
    hData = GetClipboardData(CF_UNICODETEXT);
    if (!hData || !(Text = GlobalLock(hData)))
    {
        CloseClipboard();
        return -1;
    }
    for (p = Text; *p; )
    {
        int Row = -1, n = 0;

        if (swscanf(p, L"LINE%3d%n", &Row, &n) < 1 || Row < 0 || Row >= ROWS)
        {
            /* an empty line (blank rows) is fine */
            if (*p != L'\r' && *p != L'\n') (*Bad)++;
        }
        else
            Lines++;
        while (*p && *p != L'\n') p++;
        if (*p) p++;
    }
    GlobalUnlock(hData);
    CloseClipboard();
    return Lines;
}

static int ChildCopy(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    HWND hWnd = GetConsoleWindow();
    COORD Size = { 80, ROWS };
    COORD Cursor = { 0, ROWS - 1 };
    SMALL_RECT View = { 0, 0, 79, 24 };
    int Lines, Bad;
    DWORD_PTR Res;

    if (hOut == INVALID_HANDLE_VALUE) return 100;
    if (!hWnd) return 108;
    SetConsoleWindowInfo(hOut, TRUE, &View);
    if (!SetConsoleScreenBufferSize(hOut, Size)) return 101;
    if (!FillRows(hOut, ROWS)) return 102;
    SetConsoleCursorPosition(hOut, Cursor);
    Sleep(300);

    SendMessageTimeoutW(hWnd, WM_SYSCOMMAND, SC_CONSOLE_SELECTALL, 0, SMTO_NORMAL, 5000, &Res);
    Sleep(200);
    SendMessageTimeoutW(hWnd, WM_SYSCOMMAND, SC_CONSOLE_COPY, 0, SMTO_NORMAL, 5000, &Res);
    Sleep(1500);
    Lines = ReadClip(&Bad);
    if (Lines < 0) return SKIPPED_CHILD;  /* the copy of a selection cannot be done here */
    if (Bad || Lines != ROWS) return 113;

    /* Now the buffer gets smaller in height, and the selection reaches over its end */
    if (OpenClipboard(NULL)) { EmptyClipboard(); CloseClipboard(); }
    SetConsoleWindowInfo(hOut, TRUE, &View);
    Size.Y = 30;
    if (!SetConsoleScreenBufferSize(hOut, Size)) return 103;
    SendMessageTimeoutW(hWnd, WM_SYSCOMMAND, SC_CONSOLE_COPY, 0, SMTO_NORMAL, 5000, &Res);
    Sleep(1500);

    /* Only lines the buffer has, and not more of them than its rows (a selection dropped by the resize copies nothing) */
    Lines = ReadClip(&Bad);
    if (Bad) return 110;
    if (Lines > 30) return 111;
    return 0;
}

static VOID RunMode(PCWSTR Mode, PCWSTR What)
{
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];
    PROCESS_INFORMATION Pi[CONSOLES];
    BOOL Started[CONSOLES];
    HANDLE Burners[BURNERS];
    int b, i, Count = !wcscmp(Mode, L"copy") ? 1 : CONSOLES;

    /* Busy threads keep the processors occupied, so that the window thread of the console server runs late */
    StopBurn = 0;
    for (b = 0; b < BURNERS; b++)
        Burners[b] = CreateThread(NULL, 0, Burn, NULL, 0, NULL);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBufferShrink %ls", FileName, Mode);

    for (i = 0; i < Count; i++)
    {
        STARTUPINFOW Si;

        RtlZeroMemory(&Si, sizeof(Si));
        Si.cb = sizeof(Si);
        Started[i] = CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &Si, &Pi[i]);
        if (Started[i]) CloseHandle(Pi[i].hThread);
    }
    for (i = 0; i < Count; i++)
    {
        DWORD Wait, ExitCode = 1;

        if (!Started[i]) { skip("CreateProcess failed with %lu\n", GetLastError()); continue; }
        Wait = WaitForSingleObject(Pi[i].hProcess, CHILD_TIMEOUT_MS);
        ok(Wait == WAIT_OBJECT_0, "%ls console %d: the child did not exit: %lu\n", What, i, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Pi[i].hProcess, 1);
        else
            GetExitCodeProcess(Pi[i].hProcess, &ExitCode);
        if (ExitCode == SKIPPED_CHILD)
            skip("%ls: no copy of a selection to the clipboard here\n", What);
        else
            ok(ExitCode == 0, "%ls console %d: step %lu failed\n", What, i, ExitCode);
        CloseHandle(Pi[i].hProcess);
    }
    StopBurn = 1;
    for (b = 0; b < BURNERS; b++)
    {
        if (Burners[b])
        {
            WaitForSingleObject(Burners[b], INFINITE);
            CloseHandle(Burners[b]);
        }
    }
}

START_TEST(ConsoleBufferShrink)
{
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "shrink"))
        ExitProcess(ChildShrink());
    if (argc >= 3 && !strcmp(argv[2], "copy"))
        ExitProcess(ChildCopy());

    RunMode(L"shrink", L"Resizing while painted");
    RunMode(L"copy", L"Copy after the buffer got smaller");
}
