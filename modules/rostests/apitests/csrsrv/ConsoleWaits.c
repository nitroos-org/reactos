/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console requests that wait in the subsystem server and are completed later: a ReadConsole that waits
 *              for a line (Unicode and ANSI) and a WriteConsole that waits behind a paused output
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <wincon.h>
#include <stdio.h>
#include <string.h>

#define VK_RETURN 0x0D
#define VK_PAUSE  0x13
#define VK_SPACE  0x20

typedef struct _CALL
{
    HANDLE Handle;
    BOOL Ansi;
    WCHAR WBuffer[64];
    char ABuffer[64];
    DWORD Count;
    DWORD Length;
    BOOL Result;
    DWORD Error;
} CALL;

static DWORD WINAPI ReadThread(PVOID Param)
{
    CALL *Call = Param;

    if (Call->Ansi)
        Call->Result = ReadConsoleA(Call->Handle, Call->ABuffer, sizeof(Call->ABuffer), &Call->Count, NULL);
    else
        Call->Result = ReadConsoleW(Call->Handle, Call->WBuffer, ARRAYSIZE(Call->WBuffer), &Call->Count, NULL);
    Call->Error = GetLastError();
    return 0;
}

static DWORD WINAPI WriteThread(PVOID Param)
{
    CALL *Call = Param;

    if (Call->Ansi)
        Call->Result = WriteConsoleA(Call->Handle, Call->ABuffer, Call->Length, &Call->Count, NULL);
    else
        Call->Result = WriteConsoleW(Call->Handle, Call->WBuffer, Call->Length, &Call->Count, NULL);
    Call->Error = GetLastError();
    return 0;
}

static void KeyEvents(HANDLE In, const WCHAR *Text)
{
    INPUT_RECORD Records[32];
    DWORD i, n = 0, Written;

    for (i = 0; Text[i] && n + 2 <= ARRAYSIZE(Records); i++)
    {
        WORD vk = Text[i] == L'\r' ? VK_RETURN : (Text[i] >= L'a' && Text[i] <= L'z') ? (WORD)(Text[i] - L'a' + L'A') : (WORD)Text[i];

        memset(&Records[n], 0, 2 * sizeof(Records[0]));
        Records[n].EventType = KEY_EVENT;
        Records[n].Event.KeyEvent.bKeyDown = TRUE;
        Records[n].Event.KeyEvent.wRepeatCount = 1;
        Records[n].Event.KeyEvent.wVirtualKeyCode = vk;
        Records[n].Event.KeyEvent.wVirtualScanCode = 0;
        Records[n].Event.KeyEvent.uChar.UnicodeChar = Text[i];
        Records[n + 1] = Records[n];
        Records[n + 1].Event.KeyEvent.bKeyDown = FALSE;
        n += 2;
    }
    ok(WriteConsoleInputW(In, Records, n, &Written), "WriteConsoleInputW failed: %lu\n", GetLastError());
    ok(Written == n, "wrote %lu of %lu events\n", Written, n);
}

static void Key(HANDLE In, WORD Vk)
{
    INPUT_RECORD Record[2];
    DWORD Written;

    memset(Record, 0, sizeof(Record));
    Record[0].EventType = KEY_EVENT;
    Record[0].Event.KeyEvent.bKeyDown = TRUE;
    Record[0].Event.KeyEvent.wRepeatCount = 1;
    Record[0].Event.KeyEvent.wVirtualKeyCode = Vk;
    Record[0].Event.KeyEvent.wVirtualScanCode = 0;
    Record[1] = Record[0];
    Record[1].Event.KeyEvent.bKeyDown = FALSE;
    ok(WriteConsoleInputW(In, Record, 2, &Written), "WriteConsoleInputW failed: %lu\n", GetLastError());
}

static void TestRead(HANDLE In, BOOL Ansi)
{
    static const WCHAR Typed[] = L"wait line\r";
    CALL Call;
    HANDLE Thread;
    DWORD Wait;

    memset(&Call, 0, sizeof(Call));
    Call.Handle = In;
    Call.Ansi = Ansi;
    FlushConsoleInputBuffer(In);
    Thread = CreateThread(NULL, 0, ReadThread, &Call, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;

    /* the read waits: no input yet */
    Wait = WaitForSingleObject(Thread, 500);
    ok(Wait == WAIT_TIMEOUT, "%s read returned without input: %lu\n", Ansi ? "ANSI" : "Unicode", Wait);

    KeyEvents(In, Typed);
    Wait = WaitForSingleObject(Thread, 15000);
    ok(Wait == WAIT_OBJECT_0, "%s read did not complete: %lu\n", Ansi ? "ANSI" : "Unicode", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        /* complete it so that the thread ends */
        Key(In, VK_RETURN);
        WaitForSingleObject(Thread, 5000);
    }
    else
    {
        ok(Call.Result, "%s ReadConsole failed: %lu\n", Ansi ? "ANSI" : "Unicode", Call.Error);
        ok(Call.Count == 11, "%s read returned %lu characters, expected 11\n", Ansi ? "ANSI" : "Unicode", Call.Count);
        if (Ansi)
            ok(Call.Count <= sizeof(Call.ABuffer) && !memcmp(Call.ABuffer, "wait line\r\n", 11),
               "ANSI read returned %.*s\n", (int)min(Call.Count, 11), Call.ABuffer);
        else
            ok(Call.Count <= ARRAYSIZE(Call.WBuffer) && !memcmp(Call.WBuffer, L"wait line\r\n", 11 * sizeof(WCHAR)),
               "Unicode read returned another text\n");
    }
    CloseHandle(Thread);
    FlushConsoleInputBuffer(In);
}

static void TestWrite(HANDLE In, HANDLE Out, BOOL Ansi)
{
    CALL Call;
    HANDLE Thread;
    DWORD Wait;

    memset(&Call, 0, sizeof(Call));
    Call.Handle = Out;
    Call.Ansi = Ansi;
    Call.Length = 14;
    wcscpy(Call.WBuffer, L"paused write\r\n");
    strcpy(Call.ABuffer, "paused write\r\n");

    FlushConsoleInputBuffer(In);
    Key(In, VK_PAUSE);
    Sleep(200);
    Thread = CreateThread(NULL, 0, WriteThread, &Call, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
    {
        Key(In, VK_SPACE);
        return;
    }

    Wait = WaitForSingleObject(Thread, 500);
    if (Wait != WAIT_TIMEOUT)
    {
        skip("the output is not paused by a key event (wait returned %lu)\n", Wait);
        CloseHandle(Thread);
        Key(In, VK_SPACE);
        FlushConsoleInputBuffer(In);
        return;
    }

    Key(In, VK_SPACE);
    Wait = WaitForSingleObject(Thread, 15000);
    ok(Wait == WAIT_OBJECT_0, "%s write did not complete: %lu\n", Ansi ? "ANSI" : "Unicode", Wait);
    if (Wait == WAIT_OBJECT_0)
    {
        ok(Call.Result, "%s WriteConsole failed: %lu\n", Ansi ? "ANSI" : "Unicode", Call.Error);
        ok(Call.Count == 14, "%s write returned %lu characters, expected 14\n", Ansi ? "ANSI" : "Unicode", Call.Count);
    }
    CloseHandle(Thread);
    FlushConsoleInputBuffer(In);
}

START_TEST(ConsoleWaits)
{
    HANDLE In, Out;
    DWORD OldMode;

    In = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                     OPEN_EXISTING, 0, NULL);
    Out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    if (In == INVALID_HANDLE_VALUE || Out == INVALID_HANDLE_VALUE)
    {
        skip("the program has no console (%lu)\n", GetLastError());
        if (In != INVALID_HANDLE_VALUE) CloseHandle(In);
        if (Out != INVALID_HANDLE_VALUE) CloseHandle(Out);
        return;
    }

    ok(GetConsoleMode(In, &OldMode), "GetConsoleMode failed: %lu\n", GetLastError());
    ok(SetConsoleMode(In, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT),
       "SetConsoleMode failed: %lu\n", GetLastError());

    TestRead(In, FALSE);
    TestRead(In, TRUE);
    TestWrite(In, Out, FALSE);
    TestWrite(In, Out, TRUE);

    SetConsoleMode(In, OldMode);
    CloseHandle(In);
    CloseHandle(Out);
}
