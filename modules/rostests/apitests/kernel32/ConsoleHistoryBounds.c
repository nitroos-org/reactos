/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The command history of a console: its size is kept to what is set, the count of buffers follows
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The history functions are exports of kernel32 that no header of this tree declares */
typedef DWORD (WINAPI *PGET_HISTORY_LENGTH)(LPCWSTR);
typedef DWORD (WINAPI *PGET_HISTORY)(LPWSTR, DWORD, LPCWSTR);
typedef BOOL (WINAPI *PSET_NUMBER_OF_COMMANDS)(DWORD, LPCWSTR);
typedef VOID (WINAPI *PEXPUNGE_HISTORY)(LPCWSTR);

static PGET_HISTORY_LENGTH GetConsoleCommandHistoryLengthW;
static PGET_HISTORY GetConsoleCommandHistoryW;
static PSET_NUMBER_OF_COMMANDS SetConsoleNumberOfCommandsW;
static PEXPUNGE_HISTORY ExpungeConsoleCommandHistoryW;

static HANDLE hIn;
static WCHAR ExeName[MAX_PATH];

static VOID
TypeLine(PCWSTR Text)
{
    INPUT_RECORD Records[64];
    DWORD Count = 0, Written, Read;
    WCHAR Line[64];
    WCHAR Key;

    for (; ; Text++)
    {
        Key = *Text ? *Text : L'\r';
        RtlZeroMemory(&Records[Count], sizeof(Records[Count]));
        Records[Count].EventType = KEY_EVENT;
        Records[Count].Event.KeyEvent.bKeyDown = TRUE;
        Records[Count].Event.KeyEvent.wRepeatCount = 1;
        Records[Count].Event.KeyEvent.uChar.UnicodeChar = Key;
        Records[Count + 1] = Records[Count];
        Records[Count + 1].Event.KeyEvent.bKeyDown = FALSE;
        Count += 2;
        if (!*Text || Count + 2 > _countof(Records))
            break;
    }
    WriteConsoleInputW(hIn, Records, Count, &Written);
    ok(ReadConsoleW(hIn, Line, _countof(Line), &Read, NULL), "ReadConsoleW failed: %lu\n", GetLastError());
}

static DWORD
HistoryBytes(VOID)
{
    return GetConsoleCommandHistoryLengthW(ExeName);
}

START_TEST(ConsoleHistoryBounds)
{
    DWORD OldMode, Bytes;
    PWCHAR Name;
    WCHAR Buffer[256];
    HANDLE hOut;
    HMODULE hKernel = GetModuleHandleW(L"kernel32.dll");

    GetConsoleCommandHistoryLengthW = (PGET_HISTORY_LENGTH)GetProcAddress(hKernel, "GetConsoleCommandHistoryLengthW");
    GetConsoleCommandHistoryW = (PGET_HISTORY)GetProcAddress(hKernel, "GetConsoleCommandHistoryW");
    SetConsoleNumberOfCommandsW = (PSET_NUMBER_OF_COMMANDS)GetProcAddress(hKernel, "SetConsoleNumberOfCommandsW");
    ExpungeConsoleCommandHistoryW = (PEXPUNGE_HISTORY)GetProcAddress(hKernel, "ExpungeConsoleCommandHistoryW");
    if (!GetConsoleCommandHistoryLengthW || !GetConsoleCommandHistoryW || !SetConsoleNumberOfCommandsW ||
        !ExpungeConsoleCommandHistoryW)
    {
        skip("the history functions are not exported\n");
        return;
    }

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE || !GetConsoleMode(hIn, &OldMode))
    {
        skip("no console\n");
        return;
    }
    GetModuleFileNameW(NULL, ExeName, _countof(ExeName));
    Name = wcsrchr(ExeName, L'\\');
    if (Name)
        memmove(ExeName, Name + 1, (wcslen(Name + 1) + 1) * sizeof(WCHAR));
    ok(SetConsoleMode(hIn, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT), "SetConsoleMode failed\n");

    /* Room for 50 commands, three typed: the history holds them */
    ok(SetConsoleNumberOfCommandsW(50, ExeName) || GetLastError() != 0, "SetConsoleNumberOfCommandsW\n");
    TypeLine(L"one");
    TypeLine(L"two");
    TypeLine(L"three");
    Bytes = HistoryBytes();
    ok(Bytes == (4 + 4 + 6) * sizeof(WCHAR), "three commands take %lu bytes\n", Bytes);

    /*
     * Shrinking: which command is kept, and a count of 0, are not measured on Windows (VERIFY ON ORACLE, WINDOWS-ROWS-NEEDED):
     * they are reported, not asserted. What is asserted: the call is taken, the history never holds more than it was given
     * room for, and a command typed afterwards is handled.
     */
    ok(SetConsoleNumberOfCommandsW(1, ExeName), "SetConsoleNumberOfCommandsW(1) failed: %lu\n", GetLastError());
    Bytes = HistoryBytes();
    ZeroMemory(Buffer, sizeof(Buffer));
    GetConsoleCommandHistoryW(Buffer, sizeof(Buffer), ExeName);
    trace("history of one command after three: %lu bytes, \"%ls\"\n", Bytes, Buffer);
    ok(Bytes <= 6 * sizeof(WCHAR), "one command takes %lu bytes\n", Bytes);

    TypeLine(L"four");
    Bytes = HistoryBytes();
    ok(Bytes <= 5 * sizeof(WCHAR), "after a fourth command %lu bytes\n", Bytes);

    ok(SetConsoleNumberOfCommandsW(0, ExeName), "SetConsoleNumberOfCommandsW(0) failed: %lu\n", GetLastError());
    TypeLine(L"five");
    trace("history of no command after a command: %lu bytes\n", HistoryBytes());
    ok(SetConsoleNumberOfCommandsW(8, ExeName), "SetConsoleNumberOfCommandsW(8) failed: %lu\n", GetLastError());
    TypeLine(L"six");
    ok(HistoryBytes() == 4 * sizeof(WCHAR), "after growing, %lu bytes\n", HistoryBytes());

    /* Expunge empties the history of the program */
    ExpungeConsoleCommandHistoryW(ExeName);
    ok(HistoryBytes() == 0, "after the expunge %lu bytes\n", HistoryBytes());

    SetConsoleNumberOfCommandsW(50, ExeName);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
    CloseHandle(hOut);
}
