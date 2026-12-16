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

/* CONSOLE_HISTORY_INFO and its functions are not declared for the Windows version these tests are built for */
typedef struct _TEST_HISTORY_INFO
{
    ULONG cbSize;
    UINT HistoryBufferSize;
    UINT NumberOfHistoryBuffers;
    DWORD dwFlags;
} TEST_HISTORY_INFO;
typedef BOOL (WINAPI *PHISTORY_INFO)(TEST_HISTORY_INFO *);
static PHISTORY_INFO pGetHistoryInfo, pSetHistoryInfo;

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

static VOID
SetHistorySize(DWORD Size)
{
    TEST_HISTORY_INFO Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    ok(pGetHistoryInfo(&Info), "GetConsoleHistoryInfo failed: %lu\n", GetLastError());
    Info.dwFlags &= 1;
    Info.HistoryBufferSize = Size;
    ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(%lu) failed: %lu\n", Size, GetLastError());
}

#define TEST_VK_RETURN 0x0D
#define TEST_VK_PRIOR 0x21
#define TEST_VK_NEXT  0x22
#define TEST_VK_UP    0x26
#define TEST_VK_DOWN  0x28

/* Five commands c1..c5 are in the history; the keys are pressed, then Enter, and the line that comes back is checked */
static VOID
RecallCase(const WORD *Keys, UINT Count, PCWSTR Expected, PCSTR What)
{
    INPUT_RECORD Records[32];
    DWORD Written, Read = 0;
    WCHAR Line[64];
    UINT i;

    ExpungeConsoleCommandHistoryW(ExeName);
    TypeLine(L"c1");
    TypeLine(L"c2");
    TypeLine(L"c3");
    TypeLine(L"c4");
    TypeLine(L"c5");

    RtlZeroMemory(Records, sizeof(Records));
    for (i = 0; i < Count; i++)
    {
        Records[2 * i].EventType = KEY_EVENT;
        Records[2 * i].Event.KeyEvent.bKeyDown = TRUE;
        Records[2 * i].Event.KeyEvent.wRepeatCount = 1;
        Records[2 * i].Event.KeyEvent.wVirtualKeyCode = Keys[i];
        Records[2 * i + 1] = Records[2 * i];
        Records[2 * i + 1].Event.KeyEvent.bKeyDown = FALSE;
    }
    Records[2 * Count].EventType = KEY_EVENT;
    Records[2 * Count].Event.KeyEvent.bKeyDown = TRUE;
    Records[2 * Count].Event.KeyEvent.wRepeatCount = 1;
    Records[2 * Count].Event.KeyEvent.wVirtualKeyCode = TEST_VK_RETURN;
    Records[2 * Count].Event.KeyEvent.uChar.UnicodeChar = L'\r';
    Records[2 * Count + 1] = Records[2 * Count];
    Records[2 * Count + 1].Event.KeyEvent.bKeyDown = FALSE;
    WriteConsoleInputW(hIn, Records, 2 * Count + 2, &Written);
    ZeroMemory(Line, sizeof(Line));
    ok(ReadConsoleW(hIn, Line, _countof(Line), &Read, NULL), "%s: ReadConsoleW failed: %lu\n", What, GetLastError());
    ok(Read == 4 && !wcsncmp(Line, Expected, 2), "%s: read %lu characters \"%.2ls\", expected \"%ls\"\n", What, Read, Line, Expected);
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
    pGetHistoryInfo = (PHISTORY_INFO)GetProcAddress(hKernel, "GetConsoleHistoryInfo");
    pSetHistoryInfo = (PHISTORY_INFO)GetProcAddress(hKernel, "SetConsoleHistoryInfo");
    if (!GetConsoleCommandHistoryLengthW || !GetConsoleCommandHistoryW || !SetConsoleNumberOfCommandsW ||
        !ExpungeConsoleCommandHistoryW || !pGetHistoryInfo || !pSetHistoryInfo)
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
     * Shrinking to one command keeps the first command that was entered (Windows 10 22H2 measured, SetConsoleHistoryInfo with a
     * size of 1 after three commands: the list holds the first one; after a fourth command, only the fourth).
     */
    SetHistorySize(1);
    Bytes = HistoryBytes();
    ZeroMemory(Buffer, sizeof(Buffer));
    GetConsoleCommandHistoryW(Buffer, sizeof(Buffer), ExeName);
    ok(Bytes == 4 * sizeof(WCHAR) && !wcscmp(Buffer, L"one"),
       "history of one command after three: %lu bytes, \"%ls\"\n", Bytes, Buffer);

    TypeLine(L"four");
    Bytes = HistoryBytes();
    ZeroMemory(Buffer, sizeof(Buffer));
    GetConsoleCommandHistoryW(Buffer, sizeof(Buffer), ExeName);
    ok(Bytes == 5 * sizeof(WCHAR) && !wcscmp(Buffer, L"four"), "after a fourth command %lu bytes, \"%ls\"\n", Bytes, Buffer);

    /* A history size of 0 holds nothing, also after a command is entered (Windows 10 22H2 measured) */
    SetHistorySize(0);
    ok(HistoryBytes() == 0, "history of size 0 holds %lu bytes\n", HistoryBytes());
    TypeLine(L"five");
    ok(HistoryBytes() == 0, "history of size 0 holds %lu bytes after a command\n", HistoryBytes());
    ok(SetConsoleNumberOfCommandsW(8, ExeName), "SetConsoleNumberOfCommandsW(8) failed: %lu\n", GetLastError());
    TypeLine(L"six");
    ok(HistoryBytes() == 4 * sizeof(WCHAR), "after growing, %lu bytes\n", HistoryBytes());

    /* Expunge empties the history of the program */
    ExpungeConsoleCommandHistoryW(ExeName);
    ok(HistoryBytes() == 0, "after the expunge %lu bytes\n", HistoryBytes());

    /*
     * The limits of SetConsoleHistoryInfo. Windows 10 22H2 measured: a history size of 0 to 32767 is taken and
     * 32768, 65535, 65536, 0x7FFFFFFF, 0x80000000 and 0xFFFFFFFF are refused with error 87 (the history is
     * left as it was); a number of history buffers of 0 to 32767 is taken and 65536, 0x7FFFFFFF and 0xFFFFFFFF are
     * refused with error 87. A number of buffers from 32768 to 65535 was not measured and is not asserted.
     */
    {
        TEST_HISTORY_INFO Info, Check, Saved;
        static const DWORD SizesTaken[] = { 0, 1, 2, 50, 500, 32767 };
        static const DWORD SizesRefused[] = { 32768, 65535, 65536, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF };
        static const DWORD BuffersRefused[] = { 65536, 0x7FFFFFFF, 0xFFFFFFFF };
        UINT i;

        ZeroMemory(&Info, sizeof(Info));
        Info.cbSize = sizeof(Info);
        ok(pGetHistoryInfo(&Info), "GetConsoleHistoryInfo failed: %lu\n", GetLastError());
        Info.dwFlags &= 1;
        Saved = Info;
        Info.HistoryBufferSize = 50;
        Info.NumberOfHistoryBuffers = 4;
        ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4) failed: %lu\n", GetLastError());

        for (i = 0; i < _countof(SizesTaken); i++)
        {
            Info.HistoryBufferSize = SizesTaken[i];
            ok(pSetHistoryInfo(&Info), "size %lu: SetConsoleHistoryInfo failed: %lu\n", SizesTaken[i], GetLastError());
            ZeroMemory(&Check, sizeof(Check));
            Check.cbSize = sizeof(Check);
            ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == SizesTaken[i],
               "size %lu: reads back %lu\n", SizesTaken[i], Check.HistoryBufferSize);
        }
        Info.HistoryBufferSize = 50;
        ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4) failed: %lu\n", GetLastError());
        for (i = 0; i < _countof(SizesRefused); i++)
        {
            Info.HistoryBufferSize = SizesRefused[i];
            SetLastError(0xDEADBEEF);
            ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
               "size 0x%lx: not refused with 87 (error %lu)\n", SizesRefused[i], GetLastError());
            ZeroMemory(&Check, sizeof(Check));
            Check.cbSize = sizeof(Check);
            ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50,
               "size 0x%lx: the history size is %lu afterwards\n", SizesRefused[i], Check.HistoryBufferSize);
        }
        Info.HistoryBufferSize = 50;
        Info.NumberOfHistoryBuffers = 32767;
        ok(pSetHistoryInfo(&Info), "32767 history buffers: SetConsoleHistoryInfo failed: %lu\n", GetLastError());
        for (i = 0; i < _countof(BuffersRefused); i++)
        {
            Info.NumberOfHistoryBuffers = BuffersRefused[i];
            SetLastError(0xDEADBEEF);
            ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
               "buffers 0x%lx: not refused with 87 (error %lu)\n", BuffersRefused[i], GetLastError());
        }
        ok(pSetHistoryInfo(&Saved), "restoring the history settings failed: %lu\n", GetLastError());
    }

    /*
     * Recalling a command (Windows 10 22H2 measured, five commands c1..c5): Page Up goes to the oldest command whatever
     * the position was, Page Down to the newest; Up stops at the oldest command and does not wrap.
     */
    SetHistorySize(50);
    {
        static const WORD PgUp[] = { TEST_VK_PRIOR };
        static const WORD UpUpUpPgUp[] = { TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_PRIOR };
        static const WORD UpX5[] = { TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP };
        static const WORD UpX6[] = { TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP };
        static const WORD PgUpPgDn[] = { TEST_VK_PRIOR, TEST_VK_NEXT };
        static const WORD PgUpUp[] = { TEST_VK_PRIOR, TEST_VK_UP };
        static const WORD PgUpDown[] = { TEST_VK_PRIOR, TEST_VK_DOWN };
        static const WORD PgDn[] = { TEST_VK_NEXT };
        static const WORD UpUpPgUpUp[] = { TEST_VK_UP, TEST_VK_UP, TEST_VK_PRIOR, TEST_VK_UP };
        static const WORD UpX4PgUpDown[] = { TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_UP, TEST_VK_PRIOR, TEST_VK_DOWN };

        RecallCase(PgUp, _countof(PgUp), L"c1", "PgUp");
        RecallCase(UpUpUpPgUp, _countof(UpUpUpPgUp), L"c1", "Up Up Up PgUp");
        RecallCase(UpX5, _countof(UpX5), L"c1", "Up x5");
        RecallCase(UpX6, _countof(UpX6), L"c1", "Up x6");
        RecallCase(PgUpPgDn, _countof(PgUpPgDn), L"c5", "PgUp PgDn");
        RecallCase(PgUpUp, _countof(PgUpUp), L"c1", "PgUp Up");
        RecallCase(PgUpDown, _countof(PgUpDown), L"c2", "PgUp Down");
        RecallCase(PgDn, _countof(PgDn), L"c5", "PgDn");
        RecallCase(UpUpPgUpUp, _countof(UpUpPgUpUp), L"c1", "Up Up PgUp Up");
        RecallCase(UpX4PgUpDown, _countof(UpX4PgUpDown), L"c2", "Up x4 PgUp Down");
    }

    SetConsoleNumberOfCommandsW(50, ExeName);
    SetConsoleMode(hIn, OldMode);
    CloseHandle(hIn);
    CloseHandle(hOut);
}
