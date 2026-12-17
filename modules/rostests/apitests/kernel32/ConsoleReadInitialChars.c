/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ReadConsoleW with initial characters: a count that does not fit the buffer is not used
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static HANDLE hIn;

static VOID
Type(PCWSTR Text)
{
    INPUT_RECORD Records[64];
    DWORD Count = 0, Written;

    for (; ; Text++)
    {
        WCHAR Char = *Text ? *Text : L'\r';

        RtlZeroMemory(&Records[Count], sizeof(Records[Count]));
        Records[Count].EventType = KEY_EVENT;
        Records[Count].Event.KeyEvent.bKeyDown = TRUE;
        Records[Count].Event.KeyEvent.wRepeatCount = 1;
        Records[Count].Event.KeyEvent.uChar.UnicodeChar = Char;
        Records[Count + 1] = Records[Count];
        Records[Count + 1].Event.KeyEvent.bKeyDown = FALSE;
        Count += 2;
        if (!*Text || Count + 2 > _countof(Records))
            break;
    }
    WriteConsoleInputW(hIn, Records, Count, &Written);
}

START_TEST(ConsoleReadInitialChars)
{
    DWORD OldMode, Read;
    WCHAR Buffer[16];
    CONSOLE_READCONSOLE_CONTROL Control;
    BOOL Success;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || !GetConsoleMode(hIn, &OldMode))
    {
        skip("no console\n");
        return;
    }
    SetConsoleMode(hIn, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
    FlushConsoleInputBuffer(hIn);

    /* No initial characters: the typed line is read */
    ZeroMemory(&Control, sizeof(Control));
    Control.nLength = sizeof(Control);
    Control.nInitialChars = 0;
    RtlFillMemory(Buffer, sizeof(Buffer), 0xAA);
    Type(L"ab");
    Read = 0;
    Success = ReadConsoleW(hIn, Buffer, _countof(Buffer), &Read, &Control);
    ok(Success, "ReadConsoleW failed: %lu\n", GetLastError());
    ok(Read == 4 && Buffer[0] == L'a' && Buffer[1] == L'b' && Buffer[2] == L'\r' && Buffer[3] == L'\n',
       "read %lu characters, the first is 0x%x\n", Read, Buffer[0]);

    /*
     * More initial characters than the buffer holds: the read control is not used (the client library looks at the
     * count before it sends the request), the typed line is read as it is.
     */
    Control.nInitialChars = _countof(Buffer) + 1;
    Type(L"cd");
    Read = 0;
    Success = ReadConsoleW(hIn, Buffer, _countof(Buffer), &Read, &Control);
    ok(Success, "the read with %u initial characters in a buffer of %u failed: %lu\n",
       (UINT)Control.nInitialChars, (UINT)_countof(Buffer), GetLastError());
    ok(Read == 4 && Buffer[0] == L'c' && Buffer[1] == L'd', "read %lu characters, the first is 0x%x\n", Read, Buffer[0]);

    Control.nInitialChars = 0xFFFFFFFF;
    Type(L"ef");
    Read = 0;
    Success = ReadConsoleW(hIn, Buffer, _countof(Buffer), &Read, &Control);
    ok(Success, "the read with 0xFFFFFFFF initial characters failed: %lu\n", GetLastError());
    ok(Read == 4 && Buffer[0] == L'e' && Buffer[1] == L'f', "read %lu characters, the first is 0x%x\n", Read, Buffer[0]);

    FlushConsoleInputBuffer(hIn);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
}
