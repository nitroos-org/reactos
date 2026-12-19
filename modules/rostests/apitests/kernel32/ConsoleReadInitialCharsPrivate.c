/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A console read request for ANSI characters that carries initial characters reads the typed line only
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

/*
 * An ANSI read has no initial characters (ReadConsole: "This parameter requires Unicode input by default. For ANSI
 * mode, set this parameter to NULL."): a request that carries some reads the typed line only. The request is sent by
 * hand (ReadConsoleA has no read control), in the 32-bit layout: 120 bytes of data after 40 bytes of header, as in
 * ConsoleReadLargeBuffer. Run by a 32-bit program only (i386, or WoW64 where the request is translated).
 */
#define RAW_HEADER      0x28
#define RAW_DATA        120
#define RAW_API(Index)  ((2 << 16) | (Index))
#define RAW_READCONSOLE 541

typedef LONG (NTAPI *PRAWCALL)(PVOID Message, PVOID Capture, ULONG Api, ULONG Length);

static VOID
AnsiInitialBytes(VOID)
{
    PRAWCALL pCall = (PRAWCALL)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "CsrClientCallServer");
    BYTE Message[RAW_HEADER + RAW_DATA];
    PBYTE Data = Message + RAW_HEADER;
    ULONG ConsoleHandle;
    LONG Status;

    if (sizeof(PVOID) != 4 || !pCall)
        return;
    ConsoleHandle = HandleToUlong(NtCurrentTeb()->ProcessEnvironmentBlock->ProcessParameters->ConsoleHandle);

    FlushConsoleInputBuffer(hIn);
    Type(L"ab");
    RtlZeroMemory(Message, sizeof(Message));
    *(PULONG)(Data + 0) = ConsoleHandle;
    *(PULONG)(Data + 4) = HandleToUlong(hIn);
    *(PULONG)(Data + 96) = 40;       /* NumBytes */
    *(PULONG)(Data + 100) = 40;      /* CaptureBufferSize */
    *(PULONG)(Data + 104) = 20;      /* InitialNumBytes */
    Data[116] = FALSE;               /* Unicode */
    Status = pCall(Message, NULL, RAW_API(RAW_READCONSOLE), RAW_DATA);
    ok(Status == 0, "the ANSI read with initial bytes returned %08lx\n", Status);
    ok(*(PULONG)(Data + 96) == 4 && !memcmp(Data + 10, "ab\r\n", 4),
       "the ANSI read returned %lu bytes, starting with 0x%02x\n", *(PULONG)(Data + 96), Data[10]);
}

START_TEST(ConsoleReadInitialCharsPrivate)
{
    DWORD OldMode;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || !GetConsoleMode(hIn, &OldMode))
    {
        skip("no console\n");
        return;
    }
    SetConsoleMode(hIn, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
    FlushConsoleInputBuffer(hIn);

    AnsiInitialBytes();

    FlushConsoleInputBuffer(hIn);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
}
