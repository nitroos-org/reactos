/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Esc on an empty input line: one space is written at the cursor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), legacy console host: after Esc on a
 * pending, empty input line exactly one cell of the window differs from a fill
 * of '.': the cell at the cursor is a space with the default attribute, and the
 * cursor has not moved.
 */

#include "precomp.h"

#define FILL L'.'

/* kernel32_apitest does not include winuser.h */
#define KEY_ESCAPE 0x1B
#define KEY_RETURN 0x0D

static HANDLE hIn, hOut;

static DWORD WINAPI
ReadThread(PVOID Param)
{
    WCHAR Line[32];
    DWORD Read = 0;

    if (!ReadConsoleW(hIn, Line, _countof(Line) - 1, &Read, NULL))
        Read = 0;
    return Read;
}

static VOID
Key(WORD VirtualKey, WCHAR Char)
{
    INPUT_RECORD Records[2];
    DWORD Written;

    RtlZeroMemory(Records, sizeof(Records));
    Records[0].EventType = KEY_EVENT;
    Records[0].Event.KeyEvent.bKeyDown = TRUE;
    Records[0].Event.KeyEvent.wRepeatCount = 1;
    Records[0].Event.KeyEvent.wVirtualKeyCode = VirtualKey;
    Records[0].Event.KeyEvent.uChar.UnicodeChar = Char;
    Records[1] = Records[0];
    Records[1].Event.KeyEvent.bKeyDown = FALSE;
    WriteConsoleInputW(hIn, Records, 2, &Written);
}

/* The number of cells of the first rows of the buffer that are not the fill, and the first of them */
static DWORD
CountNonFill(SHORT Rows, COORD *First)
{
    DWORD Count = 0, Done;
    COORD Pos;
    WCHAR Row[512];
    CONSOLE_SCREEN_BUFFER_INFO Info;
    DWORD Width, i;

    GetConsoleScreenBufferInfo(hOut, &Info);
    Width = min((DWORD)Info.dwSize.X, _countof(Row));
    First->X = First->Y = -1;
    for (Pos.Y = 0; Pos.Y < Rows; Pos.Y++)
    {
        Pos.X = 0;
        if (!ReadConsoleOutputCharacterW(hOut, Row, Width, Pos, &Done))
            continue;
        for (i = 0; i < Done; i++)
        {
            if (Row[i] == FILL)
                continue;
            if (!Count)
            {
                First->X = (SHORT)i;
                First->Y = Pos.Y;
            }
            Count++;
        }
    }
    return Count;
}

START_TEST(ConsoleEscapeEmptyLine)
{
    DWORD OldMode, Count, Done, Exit;
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Zero = { 0, 0 }, First;
    WORD Attribute = 0;
    WCHAR Char = 0;
    HANDLE hThread;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE || !GetConsoleMode(hIn, &OldMode) ||
        !GetConsoleScreenBufferInfo(hOut, &Info))
    {
        skip("no console\n");
        return;
    }
    SetConsoleMode(hIn, ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
    FlushConsoleInputBuffer(hIn);

    FillConsoleOutputCharacterW(hOut, FILL, Info.dwSize.X * 4, Zero, &Done);
    SetConsoleCursorPosition(hOut, Zero);

    hThread = CreateThread(NULL, 0, ReadThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!hThread)
        goto Done;
    Sleep(300);

    /* Esc on the empty line: one space at the start of the line, the cursor stays */
    Key(KEY_ESCAPE, 27);
    Sleep(500);
    Count = CountNonFill(4, &First);
    ok(Count == 1, "%lu cells differ from the fill, expected 1\n", Count);
    ok(First.X == 0 && First.Y == 0, "the cell is at (%d,%d), expected (0,0)\n", First.X, First.Y);
    ReadConsoleOutputCharacterW(hOut, &Char, 1, Zero, &Done);
    ok(Char == L' ', "the cell holds 0x%x, expected a space\n", Char);
    GetConsoleScreenBufferInfo(hOut, &Info);
    ReadConsoleOutputAttribute(hOut, &Attribute, 1, Zero, &Done);
    ok(Attribute == Info.wAttributes, "the attribute of the cell is 0x%x, expected 0x%x\n", Attribute, Info.wAttributes);
    ok(Info.dwCursorPosition.X == 0 && Info.dwCursorPosition.Y == 0, "the cursor is at (%d,%d), expected (0,0)\n",
       Info.dwCursorPosition.X, Info.dwCursorPosition.Y);

    /* The line is still being read: Enter ends it with the line end only */
    Key(KEY_RETURN, L'\r');
    ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "the read did not end\n");
    GetExitCodeThread(hThread, &Exit);
    ok(Exit == 2, "the read returned %lu characters, expected 2\n", Exit);
    CloseHandle(hThread);

Done:
    FlushConsoleInputBuffer(hIn);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
    CloseHandle(hOut);
}
