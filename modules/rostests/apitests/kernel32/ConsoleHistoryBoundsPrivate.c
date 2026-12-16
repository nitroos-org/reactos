/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The position in a command history stays on an entry; the buffer count follows an expunge; a count the allocation cannot hold is refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define TEST_VK_RETURN 0x0D
#define TEST_VK_F5     0x74
#define TEST_VK_F8     0x77
#define TEST_VK_UP     0x26
#define TEST_VK_F7     0x76

/* Exports of kernel32 that no header of this tree declares */
typedef struct
{
    UINT cbSize;
    UINT HistoryBufferSize;
    UINT NumberOfHistoryBuffers;
    DWORD dwFlags;
} HISTORY_INFO;
typedef BOOL (WINAPI *PSET_NUMBER_OF_COMMANDS)(DWORD, LPCWSTR);
typedef VOID (WINAPI *PEXPUNGE_HISTORY)(LPCWSTR);
typedef BOOL (WINAPI *PHISTORY_INFO)(HISTORY_INFO *);
typedef DWORD (WINAPI *PGET_HISTORY_LENGTH)(LPCWSTR);

static PSET_NUMBER_OF_COMMANDS SetConsoleNumberOfCommandsW;
static PEXPUNGE_HISTORY ExpungeConsoleCommandHistoryW;
static PHISTORY_INFO GetConsoleHistoryInfo, SetConsoleHistoryInfo;
static PGET_HISTORY_LENGTH GetConsoleCommandHistoryLengthW;

static HANDLE hIn;
static WCHAR ExeName[MAX_PATH];

static VOID
Key(WORD Vk, WCHAR Char, DWORD Ctrl)
{
    INPUT_RECORD Records[2];
    DWORD Written;

    RtlZeroMemory(Records, sizeof(Records));
    Records[0].EventType = KEY_EVENT;
    Records[0].Event.KeyEvent.bKeyDown = TRUE;
    Records[0].Event.KeyEvent.wRepeatCount = 1;
    Records[0].Event.KeyEvent.wVirtualKeyCode = Vk;
    Records[0].Event.KeyEvent.uChar.UnicodeChar = Char;
    Records[0].Event.KeyEvent.dwControlKeyState = Ctrl;
    Records[1] = Records[0];
    Records[1].Event.KeyEvent.bKeyDown = FALSE;
    WriteConsoleInputW(hIn, Records, 2, &Written);
}

static VOID
ReadLine(WORD FinalVk, DWORD Ctrl, PCWSTR Typed)
{
    WCHAR Line[64];
    DWORD Read;

    for (; *Typed; Typed++)
        Key(0, *Typed, 0);
    if (FinalVk)
        Key(FinalVk, 0, Ctrl);
    Key(TEST_VK_RETURN, L'\r', 0);
    ok(ReadConsoleW(hIn, Line, _countof(Line), &Read, NULL), "ReadConsoleW failed: %lu\n", GetLastError());
}

START_TEST(ConsoleHistoryBoundsPrivate)
{
    DWORD OldMode;
    PWCHAR Name;
    HISTORY_INFO Info, Saved;
    HMODULE hKernel = GetModuleHandleW(L"kernel32.dll");
    BOOL Success;

    SetConsoleNumberOfCommandsW = (PSET_NUMBER_OF_COMMANDS)GetProcAddress(hKernel, "SetConsoleNumberOfCommandsW");
    ExpungeConsoleCommandHistoryW = (PEXPUNGE_HISTORY)GetProcAddress(hKernel, "ExpungeConsoleCommandHistoryW");
    GetConsoleHistoryInfo = (PHISTORY_INFO)GetProcAddress(hKernel, "GetConsoleHistoryInfo");
    SetConsoleHistoryInfo = (PHISTORY_INFO)GetProcAddress(hKernel, "SetConsoleHistoryInfo");
    GetConsoleCommandHistoryLengthW = (PGET_HISTORY_LENGTH)GetProcAddress(hKernel, "GetConsoleCommandHistoryLengthW");
    if (!SetConsoleNumberOfCommandsW || !ExpungeConsoleCommandHistoryW || !GetConsoleHistoryInfo || !SetConsoleHistoryInfo ||
        !GetConsoleCommandHistoryLengthW)
    {
        skip("the history functions are not exported\n");
        return;
    }

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || !GetConsoleMode(hIn, &OldMode))
    {
        skip("no console\n");
        return;
    }
    GetModuleFileNameW(NULL, ExeName, _countof(ExeName));
    Name = wcsrchr(ExeName, L'\\');
    if (Name)
        memmove(ExeName, Name + 1, (wcslen(Name + 1) + 1) * sizeof(WCHAR));
    SetConsoleMode(hIn, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
    Saved.cbSize = sizeof(Saved);
    ok(GetConsoleHistoryInfo(&Saved), "GetConsoleHistoryInfo failed: %lu\n", GetLastError());

    /* Three commands, the history cut to one, then the search of a command by its beginning (F8) must come back */
    SetConsoleNumberOfCommandsW(50, ExeName);
    ReadLine(0, 0, L"aa");
    ReadLine(0, 0, L"ab");
    ReadLine(0, 0, L"ac");
    ok(SetConsoleNumberOfCommandsW(1, ExeName), "SetConsoleNumberOfCommandsW(1) failed: %lu\n", GetLastError());
    ReadLine(TEST_VK_F8, 0, L"x");
    ReadLine(TEST_VK_F8, 0, L"");
    ReadLine(TEST_VK_UP, 0, L"");
    ReadLine(TEST_VK_F5, 0, L"");

    /* The buffer of the program expunged, then no buffer allowed: both succeed, and the count agrees */
    ExpungeConsoleCommandHistoryW(ExeName);
    Info.cbSize = sizeof(Info);
    ok(GetConsoleHistoryInfo(&Info), "GetConsoleHistoryInfo failed: %lu\n", GetLastError());
    Info.NumberOfHistoryBuffers = 0;
    Success = SetConsoleHistoryInfo(&Info);
    ok(Success, "SetConsoleHistoryInfo failed: %lu\n", GetLastError());
    ok(GetConsoleHistoryInfo(&Info) && Info.NumberOfHistoryBuffers == 0, "the number of buffers is %u\n", Info.NumberOfHistoryBuffers);
    Info.NumberOfHistoryBuffers = 4;
    Info.HistoryBufferSize = 50;
    ok(SetConsoleHistoryInfo(&Info), "SetConsoleHistoryInfo(4) failed: %lu\n", GetLastError());

    /*
     * Alt+F7 clears the history of the program: its buffer goes, and the count of buffers goes down with it. With
     * one buffer allowed, the command typed afterwards is kept (a buffer that is still counted would use up the one),
     * and no buffer can then be allowed.
     */
    Info.NumberOfHistoryBuffers = 1;
    Info.HistoryBufferSize = 50;
    ok(SetConsoleHistoryInfo(&Info), "SetConsoleHistoryInfo(1) failed: %lu\n", GetLastError());
    ReadLine(0, 0, L"x");
    ReadLine(TEST_VK_F7, LEFT_ALT_PRESSED, L"");
    ReadLine(0, 0, L"y");
    ok(GetConsoleCommandHistoryLengthW(ExeName) == 2 * sizeof(WCHAR), "after Alt+F7 and a command, %lu bytes\n",
       GetConsoleCommandHistoryLengthW(ExeName));
    ExpungeConsoleCommandHistoryW(ExeName);
    Info.NumberOfHistoryBuffers = 0;
    ok(SetConsoleHistoryInfo(&Info), "SetConsoleHistoryInfo(0) failed: %lu\n", GetLastError());
    ok(GetConsoleHistoryInfo(&Info) && Info.NumberOfHistoryBuffers == 0, "the number of buffers is %u\n", Info.NumberOfHistoryBuffers);
    Info.NumberOfHistoryBuffers = 4;
    ok(SetConsoleHistoryInfo(&Info), "SetConsoleHistoryInfo(4) failed: %lu\n", GetLastError());

    /* A count whose list of entries cannot be held in the address space of the server is refused or allocated, never wrapped */
    SetLastError(0xdeadbeef);
    Success = SetConsoleNumberOfCommandsW(0x20000001, ExeName);
    if (Success)
    {
        /* Taken: then the history really has room for that many, one command still fits */
        ReadLine(0, 0, L"zz");
    }
    SetConsoleNumberOfCommandsW(50, ExeName);

    SetConsoleHistoryInfo(&Saved);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
}
