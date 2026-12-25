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
     * left as it was); a number of history buffers of 0 to 32767 is taken and 32768, 65535, 65536, 0x7FFFFFFF and
     * 0xFFFFFFFF are refused with error 87 (also 32767 with 65535 buffers: the settings stay as they were). Flags other than
     * 0 and 1 are refused with error 87 and reported by the next GetConsoleHistoryInfo (see below). Between the measured
     * points nothing is asserted.
     */
    {
        TEST_HISTORY_INFO Info, Check, Saved;
        static const DWORD SizesTaken[] = { 0, 1, 2, 50, 500, 32767 };
        static const DWORD SizesRefused[] = { 32768, 65535, 65536, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF };
        static const DWORD BuffersRefused[] = { 32768, 65535, 65536, 0x7FFFFFFF, 0xFFFFFFFF };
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
            ZeroMemory(&Check, sizeof(Check));
            Check.cbSize = sizeof(Check);
            ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 32767,
               "buffers 0x%lx: size %lu and %lu buffers afterwards, expected 50 and 32767\n", BuffersRefused[i],
               Check.HistoryBufferSize, Check.NumberOfHistoryBuffers);
        }

        /* The refused pair keeps the settings as they were (each case from 50 history size and 4 buffers) */
        Info.HistoryBufferSize = 50;
        Info.NumberOfHistoryBuffers = 4;
        ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4) failed: %lu\n", GetLastError());
        Info.HistoryBufferSize = 32767;
        Info.NumberOfHistoryBuffers = 65535;
        SetLastError(0xDEADBEEF);
        ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
           "size 32767 with 65535 buffers: not refused with 87 (error %lu)\n", GetLastError());
        ZeroMemory(&Check, sizeof(Check));
        Check.cbSize = sizeof(Check);
        ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 4,
           "size 32767 with 65535 buffers: size %lu and %lu buffers afterwards, expected 50 and 4\n",
           Check.HistoryBufferSize, Check.NumberOfHistoryBuffers);
        Info.HistoryBufferSize = 32767;
        Info.NumberOfHistoryBuffers = 32767;
        ok(pSetHistoryInfo(&Info), "size 32767 with 32767 buffers: SetConsoleHistoryInfo failed: %lu\n", GetLastError());

        /*
         * Flags (Windows 10 22H2 measured, each case from 50 history size, 4 buffers and flags 0): 0 and 1 are taken; 2, 3, 4,
         * 0x80000000, 0x80000001, 0xFFFFFFFE and 0xFFFFFFFF are refused with error 87 and the next GetConsoleHistoryInfo reports
         * the refused value (size and buffers as they were). The flags are reported also when the call is refused for its size or
         * its number of buffers. A call that is taken puts the reported flags back to its own.
         */
        {
            static const DWORD FlagsRefused[] = { 2, 3, 4, 0x80000000, 0x80000001, 0xFFFFFFFE, 0xFFFFFFFF };
            UINT j;

            for (i = 0; i < 2; i++)
            {
                Info.HistoryBufferSize = 50;
                Info.NumberOfHistoryBuffers = 4;
                Info.dwFlags = 0;
                ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
                Info.dwFlags = i;
                ok(pSetHistoryInfo(&Info), "flags %lu: SetConsoleHistoryInfo failed: %lu\n", i, GetLastError());
                ZeroMemory(&Check, sizeof(Check));
                Check.cbSize = sizeof(Check);
                ok(pGetHistoryInfo(&Check) && Check.dwFlags == i, "flags %lu: reads back 0x%lx\n", i, Check.dwFlags);
            }
            for (i = 0; i < _countof(FlagsRefused); i++)
            {
                Info.HistoryBufferSize = 50;
                Info.NumberOfHistoryBuffers = 4;
                Info.dwFlags = 0;
                ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
                Info.dwFlags = FlagsRefused[i];
                SetLastError(0xDEADBEEF);
                ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
                   "flags 0x%lx: not refused with 87 (error %lu)\n", FlagsRefused[i], GetLastError());
                ZeroMemory(&Check, sizeof(Check));
                Check.cbSize = sizeof(Check);
                ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 4 &&
                   Check.dwFlags == FlagsRefused[i],
                   "flags 0x%lx: size %lu, %lu buffers and flags 0x%lx afterwards, expected 50, 4 and the flags\n",
                   FlagsRefused[i], Check.HistoryBufferSize, Check.NumberOfHistoryBuffers, Check.dwFlags);
            }

            /* A refused size or number of buffers with flags: the flags are reported, size and buffers are as they were */
            for (j = 0; j < 2; j++)
            {
                static const DWORD WithRefused[] = { 2, 1, 0xFFFFFFFE, 0x80000000 };

                for (i = 0; i < _countof(WithRefused); i++)
                {
                    if (j && (WithRefused[i] == 1 || WithRefused[i] == 0x80000000))
                        continue;
                    Info.HistoryBufferSize = 50;
                    Info.NumberOfHistoryBuffers = 4;
                    Info.dwFlags = 0;
                    ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
                    if (j)
                        Info.NumberOfHistoryBuffers = 32768;
                    else
                        Info.HistoryBufferSize = 32768;
                    Info.dwFlags = WithRefused[i];
                    SetLastError(0xDEADBEEF);
                    ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
                       "refused %s with flags 0x%lx: not refused with 87 (error %lu)\n", j ? "buffers" : "size", WithRefused[i], GetLastError());
                    ZeroMemory(&Check, sizeof(Check));
                    Check.cbSize = sizeof(Check);
                    ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 4 &&
                       Check.dwFlags == WithRefused[i],
                       "refused %s with flags 0x%lx: size %lu, %lu buffers and flags 0x%lx afterwards\n", j ? "buffers" : "size",
                       WithRefused[i], Check.HistoryBufferSize, Check.NumberOfHistoryBuffers, Check.dwFlags);
                }
            }

            /*
             * Two refused calls in a row: the flags of the last one are reported (not both), together with the flags of the last
             * call that was taken. A refused size together with a refused number of buffers is refused with 87 as well and
             * leaves its flags. None of the numbers of buffers 32768 to 65535 below is taken.
             */
            {
                static const struct { DWORD Taken, First, Second, Expect; } Pairs[] =
                {
                    { 0, 2, 4, 4 }, { 0, 0x80000000, 2, 2 }
                };
                static const DWORD Together[] = { 2, 0, 1 };
                static const DWORD Buffers[] = { 32768, 32769, 40000, 65534, 65535 };

                for (i = 0; i < _countof(Pairs); i++)
                {
                    Info.HistoryBufferSize = 50;
                    Info.NumberOfHistoryBuffers = 4;
                    Info.dwFlags = Pairs[i].Taken;
                    ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, %lu) failed: %lu\n", Pairs[i].Taken, GetLastError());
                    Info.dwFlags = Pairs[i].First;
                    ok(!pSetHistoryInfo(&Info), "flags 0x%lx not refused\n", Pairs[i].First);
                    Info.dwFlags = Pairs[i].Second;
                    SetLastError(0xDEADBEEF);
                    ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
                       "flags 0x%lx after 0x%lx: not refused with 87 (error %lu)\n", Pairs[i].Second, Pairs[i].First, GetLastError());
                    ZeroMemory(&Check, sizeof(Check));
                    Check.cbSize = sizeof(Check);
                    ok(pGetHistoryInfo(&Check) && Check.dwFlags == Pairs[i].Expect,
                       "refused 0x%lx then refused 0x%lx: reports 0x%lx, expected 0x%lx\n", Pairs[i].First, Pairs[i].Second,
                       Check.dwFlags, Pairs[i].Expect);
                }
                /* flags 1 taken, then refused 2 reports 3, then refused 4 reports 5 */
                Info.HistoryBufferSize = 50;
                Info.NumberOfHistoryBuffers = 4;
                Info.dwFlags = 1;
                ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 1) failed: %lu\n", GetLastError());
                Info.dwFlags = 2;
                ok(!pSetHistoryInfo(&Info), "flags 2 not refused\n");
                ZeroMemory(&Check, sizeof(Check));
                Check.cbSize = sizeof(Check);
                ok(pGetHistoryInfo(&Check) && Check.dwFlags == 3, "flags 1 then refused 2: reports 0x%lx, expected 0x3\n", Check.dwFlags);
                Info.dwFlags = 4;
                ok(!pSetHistoryInfo(&Info), "flags 4 not refused\n");
                ZeroMemory(&Check, sizeof(Check));
                Check.cbSize = sizeof(Check);
                ok(pGetHistoryInfo(&Check) && Check.dwFlags == 5, "flags 1, refused 2, refused 4: reports 0x%lx, expected 0x5\n", Check.dwFlags);

                for (i = 0; i < _countof(Together); i++)
                {
                    Info.HistoryBufferSize = 50;
                    Info.NumberOfHistoryBuffers = 4;
                    Info.dwFlags = 0;
                    ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
                    Info.HistoryBufferSize = 32768;
                    Info.NumberOfHistoryBuffers = 32768;
                    Info.dwFlags = Together[i];
                    SetLastError(0xDEADBEEF);
                    ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
                       "refused size and buffers with flags %lu: not refused with 87 (error %lu)\n", Together[i], GetLastError());
                    ZeroMemory(&Check, sizeof(Check));
                    Check.cbSize = sizeof(Check);
                    ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 4 &&
                       Check.dwFlags == Together[i],
                       "refused size and buffers with flags %lu: size %lu, %lu buffers, flags 0x%lx afterwards\n", Together[i],
                       Check.HistoryBufferSize, Check.NumberOfHistoryBuffers, Check.dwFlags);
                }
                for (i = 0; i < _countof(Buffers); i++)
                {
                    Info.HistoryBufferSize = 50;
                    Info.NumberOfHistoryBuffers = 4;
                    Info.dwFlags = 0;
                    ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
                    Info.NumberOfHistoryBuffers = Buffers[i];
                    SetLastError(0xDEADBEEF);
                    ok(!pSetHistoryInfo(&Info) && GetLastError() == ERROR_INVALID_PARAMETER,
                       "buffers %lu: not refused with 87 (error %lu)\n", Buffers[i], GetLastError());
                    ZeroMemory(&Check, sizeof(Check));
                    Check.cbSize = sizeof(Check);
                    ok(pGetHistoryInfo(&Check) && Check.HistoryBufferSize == 50 && Check.NumberOfHistoryBuffers == 4 && Check.dwFlags == 0,
                       "buffers %lu: size %lu, %lu buffers, flags 0x%lx afterwards\n", Buffers[i],
                       Check.HistoryBufferSize, Check.NumberOfHistoryBuffers, Check.dwFlags);
                }
            }

            /* The next call that is taken puts the flags back */
            Info.HistoryBufferSize = 50;
            Info.NumberOfHistoryBuffers = 4;
            Info.dwFlags = 0;
            ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
            ZeroMemory(&Check, sizeof(Check));
            Check.cbSize = sizeof(Check);
            ok(pGetHistoryInfo(&Check) && Check.dwFlags == 0, "flags after a taken call: 0x%lx, expected 0\n", Check.dwFlags);

            /* Flags 1 taken, then 0xFFFFFFFE refused: what is reported is both together */
            Info.dwFlags = 1;
            ok(pSetHistoryInfo(&Info), "flags 1: SetConsoleHistoryInfo failed: %lu\n", GetLastError());
            Info.dwFlags = 0xFFFFFFFE;
            ok(!pSetHistoryInfo(&Info), "flags 0xFFFFFFFE after 1 not refused\n");
            ZeroMemory(&Check, sizeof(Check));
            Check.cbSize = sizeof(Check);
            ok(pGetHistoryInfo(&Check) && Check.dwFlags == 0xFFFFFFFF, "flags 1 then refused 0xFFFFFFFE: reports 0x%lx, expected 0xFFFFFFFF\n", Check.dwFlags);

            /*
             * Whether duplicates are removed stays as the last call that was taken set it: a refused call with bit 0 does not
             * switch it on (A, B, A leave three entries, 12 bytes), a refused call without bit 0 does not switch it off (two
             * entries, 8 bytes).
             */
            Info.dwFlags = 0;
            ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4, 0) failed: %lu\n", GetLastError());
            Info.dwFlags = 0xFFFFFFFF;
            ok(!pSetHistoryInfo(&Info), "flags 0xFFFFFFFF not refused\n");
            ExpungeConsoleCommandHistoryW(ExeName);
            TypeLine(L"A");
            TypeLine(L"B");
            TypeLine(L"A");
            Bytes = HistoryBytes();
            ok(Bytes == 6 * sizeof(WCHAR), "after a refused call with bit 0, A B A take %lu bytes, expected 12\n", Bytes);

            Info.dwFlags = 1;
            ok(pSetHistoryInfo(&Info), "flags 1: SetConsoleHistoryInfo failed: %lu\n", GetLastError());
            Info.dwFlags = 0xFFFFFFFE;
            ok(!pSetHistoryInfo(&Info), "flags 0xFFFFFFFE not refused\n");
            ExpungeConsoleCommandHistoryW(ExeName);
            TypeLine(L"A");
            TypeLine(L"B");
            TypeLine(L"A");
            Bytes = HistoryBytes();
            ok(Bytes == 4 * sizeof(WCHAR), "after flags 1 and a refused call without bit 0, A B A take %lu bytes, expected 8\n", Bytes);

            Info.dwFlags = Saved.dwFlags;
            ok(pSetHistoryInfo(&Info), "pSetHistoryInfo(50, 4) failed: %lu\n", GetLastError());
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
