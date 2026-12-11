/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A read from the console input with a large buffer (64 KB or more) must not fail
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Bun (and so Claude Code 2.1.345's "claude install") reads the standard input with a 64 KB buffer.
 * With the input being a console, ReadFile and ReadConsole failed with ERROR_NOT_ENOUGH_MEMORY from
 * 64 KB up (the transfer buffer of the console request did not fit the 64 KB CSR section), and the
 * program reported "ENOMEM: not enough memory, recv". The documentation of ReadConsole names no
 * such limit; a read returns what is in the input buffer, not more than asked for.
 * The reads run in a child process with a new console, that has input to read.
 */
#define CHILD_TIMEOUT_MS 60000

static
VOID
WriteKeys(
    _In_ HANDLE hIn,
    _In_ PCSTR Keys)
{
    INPUT_RECORD Records[32];
    DWORD Count = 0, Written;

    for (; *Keys && Count + 2 <= _countof(Records); Keys++)
    {
        RtlZeroMemory(&Records[Count], sizeof(Records[Count]));
        Records[Count].EventType = KEY_EVENT;
        Records[Count].Event.KeyEvent.bKeyDown = TRUE;
        Records[Count].Event.KeyEvent.wRepeatCount = 1;
        Records[Count].Event.KeyEvent.uChar.UnicodeChar = (WCHAR)*Keys;
        Records[Count + 1] = Records[Count];
        Records[Count + 1].Event.KeyEvent.bKeyDown = FALSE;
        Count += 2;
    }
    WriteConsoleInputW(hIn, Records, Count, &Written);
}

static
ULONG
RunChild(VOID)
{
    static const ULONG Sizes[] = { 4096, 32768, 65535, 65536, 65537, 131072, 1048576 };
    HANDLE hIn;
    PVOID Buffer;
    ULONG i, Failures = 0;
    DWORD Read, Error;
    BOOL Ok;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE)
        return 100 + GetLastError();
    Buffer = HeapAlloc(GetProcessHeap(), 0, 2 * 1048576);
    if (!Buffer)
        return 99;

    for (i = 0; i < _countof(Sizes); i++)
    {
        FlushConsoleInputBuffer(hIn);
        WriteKeys(hIn, "ab\r");
        SetLastError(0);
        Read = 0;
        Ok = ReadFile(hIn, Buffer, Sizes[i], &Read, NULL);
        Error = GetLastError();
        printf("ReadFile %lu: ok %d, read %lu, error %lu\n", Sizes[i], Ok, Read, Error);
        if (!Ok || Read != 4)
            Failures++;

        FlushConsoleInputBuffer(hIn);
        WriteKeys(hIn, "ab\r");
        SetLastError(0);
        Read = 0;
        Ok = ReadConsoleW(hIn, Buffer, Sizes[i] / sizeof(WCHAR), &Read, NULL);
        Error = GetLastError();
        printf("ReadConsoleW %lu chars: ok %d, read %lu, error %lu\n", Sizes[i] / (ULONG)sizeof(WCHAR), Ok, Read, Error);
        if (!Ok || Read != 4)
            Failures++;
    }

    /* The same with the input records: a count of 2048 records (40 kB) and more failed the same way */
    {
        static const ULONG Counts[] = { 1024, 2048, 4096, 65536 };
        PINPUT_RECORD Records = Buffer;

        for (i = 0; i < _countof(Counts); i++)
        {
            FlushConsoleInputBuffer(hIn);
            WriteKeys(hIn, "a");
            SetLastError(0);
            Read = 0;
            Ok = PeekConsoleInputW(hIn, Records, Counts[i], &Read);
            Error = GetLastError();
            printf("PeekConsoleInputW %lu records: ok %d, read %lu, error %lu\n", Counts[i], Ok, Read, Error);
            if (!Ok || Read == 0)
                Failures++;

            SetLastError(0);
            Read = 0;
            Ok = ReadConsoleInputW(hIn, Records, Counts[i], &Read);
            Error = GetLastError();
            printf("ReadConsoleInputW %lu records: ok %d, read %lu, error %lu\n", Counts[i], Ok, Read, Error);
            if (!Ok || Read == 0)
                Failures++;
        }
    }
    return Failures;
}

START_TEST(ConsoleReadLargeBuffer)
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
        ExitProcess(RunChild());
    }

    if (!CreatePipe(&hRead, &hWrite, &Sa, 0x10000))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleReadLargeBuffer child", FileName);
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

    ok(ExitCode == 0, "%lu of the reads with a large buffer failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}
