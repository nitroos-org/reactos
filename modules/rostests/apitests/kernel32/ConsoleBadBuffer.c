/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A console read or write with a buffer the caller cannot use fails with ERROR_NOACCESS
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Windows returns FALSE with ERROR_NOACCESS (998) and raises no exception when the buffer of ReadFile,
 * ReadConsole, WriteFile, WriteConsole, the console input and output character calls is unmapped or
 * has no access, for 4 KB and for 64 KB (measured, 32-bit and 64-bit callers); a read buffer that is
 * read-only is refused the same way, a write buffer that is read-only is written. The console is
 * usable afterwards. The calls run in a child process with a new console, that has input to read.
 */
#define CHILD_TIMEOUT_MS 120000

static
VOID
WriteKeys(
    _In_ HANDLE hIn)
{
    static const char Keys[] = "abc\r";
    INPUT_RECORD Records[16];
    DWORD Count = 0, Written, i;

    for (i = 0; Keys[i]; i++)
    {
        RtlZeroMemory(&Records[Count], sizeof(Records[Count]));
        Records[Count].EventType = KEY_EVENT;
        Records[Count].Event.KeyEvent.bKeyDown = TRUE;
        Records[Count].Event.KeyEvent.wRepeatCount = 1;
        Records[Count].Event.KeyEvent.uChar.UnicodeChar = (WCHAR)Keys[i];
        Records[Count + 1] = Records[Count];
        Records[Count + 1].Event.KeyEvent.bKeyDown = FALSE;
        Count += 2;
    }
    WriteConsoleInputW(hIn, Records, Count, &Written);
}

typedef enum _CALL
{
    CallWriteFile,
    CallWriteConsoleA,
    CallWriteConsoleW,
    CallReadConsoleA,
    CallReadConsoleW,
    CallReadFile,
    CallReadOutputCharacter,
    CallWriteOutputCharacter,
    CallReadConsoleInput,
    CallPeekConsoleInput,
    CallWriteConsoleInput,
    CallCount
} CALL;

static const PCSTR CallNames[CallCount] =
{
    "WriteFile", "WriteConsoleA", "WriteConsoleW", "ReadConsoleA", "ReadConsoleW", "ReadFile",
    "ReadConsoleOutputCharacterA", "WriteConsoleOutputCharacterA", "ReadConsoleInputW", "PeekConsoleInputW",
    "WriteConsoleInputW"
};

/* what the call does with the buffer: 1 = reads it (a write), 0 = fills it (a read) */
static
BOOL
CallWritesFromBuffer(
    _In_ CALL Call)
{
    return Call == CallWriteFile || Call == CallWriteConsoleA || Call == CallWriteConsoleW ||
           Call == CallWriteOutputCharacter || Call == CallWriteConsoleInput;
}

/* Returns the result; *Exception is the code of an exception that came out of the call, or 0 */
static
BOOL
DoCall(
    _In_ CALL Call,
    _In_ HANDLE hIn,
    _In_ HANDLE hOut,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Exception)
{
    COORD Origin = { 0, 0 };
    DWORD Count = 0;
    BOOL Ok = TRUE;

    *Exception = 0;
    _SEH2_TRY
    {
        switch (Call)
        {
            case CallWriteFile:
                Ok = WriteFile(hOut, Buffer, Length, &Count, NULL);
                break;
            case CallWriteConsoleA:
                Ok = WriteConsoleA(hOut, Buffer, Length, &Count, NULL);
                break;
            case CallWriteConsoleW:
                Ok = WriteConsoleW(hOut, Buffer, Length / 2, &Count, NULL);
                break;
            case CallReadConsoleA:
                Ok = ReadConsoleA(hIn, Buffer, Length, &Count, NULL);
                break;
            case CallReadConsoleW:
                Ok = ReadConsoleW(hIn, Buffer, Length / 2, &Count, NULL);
                break;
            case CallReadFile:
                Ok = ReadFile(hIn, Buffer, Length, &Count, NULL);
                break;
            case CallReadOutputCharacter:
                Ok = ReadConsoleOutputCharacterA(hOut, Buffer, Length, Origin, &Count);
                break;
            case CallWriteOutputCharacter:
                Ok = WriteConsoleOutputCharacterA(hOut, Buffer, Length, Origin, &Count);
                break;
            case CallReadConsoleInput:
                Ok = ReadConsoleInputW(hIn, Buffer, Length / sizeof(INPUT_RECORD), &Count);
                break;
            case CallPeekConsoleInput:
                Ok = PeekConsoleInputW(hIn, Buffer, Length / sizeof(INPUT_RECORD), &Count);
                break;
            case CallWriteConsoleInput:
                Ok = WriteConsoleInputW(hIn, Buffer, Length / sizeof(INPUT_RECORD), &Count);
                break;
            default:
                break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        *Exception = _SEH2_GetExceptionCode();
        Ok = FALSE;
    }
    _SEH2_END;
    return Ok;
}

static
ULONG
RunChild(VOID)
{
    static const ULONG Lengths[] = { 4096, 65536 };
    static const PCSTR Kinds[] = { "unmapped", "no-access", "read-only" };
    HANDLE hIn, hOut;
    PUCHAR Buffers[3], Good;
    ULONG Kind, Index, Call, Failures = 0, Exception;
    DWORD Error, Read;
    BOOL Ok;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, 0, NULL);
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE)
        return 100 + GetLastError();

    Buffers[0] = VirtualAlloc(NULL, 0x200000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (Buffers[0]) VirtualFree(Buffers[0], 0, MEM_RELEASE);
    Buffers[1] = VirtualAlloc(NULL, 0x200000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
    Buffers[2] = VirtualAlloc(NULL, 0x200000, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
    Good = VirtualAlloc(NULL, 0x200000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Buffers[0] || !Buffers[1] || !Buffers[2] || !Good)
        return 99;

    for (Kind = 0; Kind < 3; Kind++)
    {
        for (Index = 0; Index < _countof(Lengths); Index++)
        {
            for (Call = 0; Call < CallCount; Call++)
            {
                /* A read-only buffer is read by the writes, and its zero bytes are no valid input records */
                BOOL ReadOnlyWrite = (Kind == 2 && CallWritesFromBuffer(Call));
                BOOL Expected = FALSE;

                if (ReadOnlyWrite && Call != CallWriteConsoleInput)
                {
                    /* A write of 64 KB of cells fails with ERROR_NOT_ENOUGH_MEMORY here (the request buffer is limited to the CSR heap): not this test */
                    if (Call == CallWriteOutputCharacter && Lengths[Index] > 32768)
                        continue;
                    Expected = TRUE;
                }
                else if (ReadOnlyWrite)
                    continue;

                WriteKeys(hIn);
                SetLastError(0);
                Ok = DoCall(Call, hIn, hOut, Buffers[Kind], Lengths[Index], &Exception);
                Error = GetLastError();
                if (Exception || Ok != Expected || (!Expected && Error != ERROR_NOACCESS))
                {
                    printf("%s, %s buffer of %lu bytes: exception %lx, result %d, error %lu\n",
                           CallNames[Call], Kinds[Kind], Lengths[Index], Exception, Ok, Error);
                    Failures++;
                }

                /* The console works afterwards, with a large buffer too */
                FlushConsoleInputBuffer(hIn);
                WriteKeys(hIn);
                Read = 0;
                Ok = ReadFile(hIn, Good, Lengths[Index], &Read, NULL);
                if (!Ok || Read == 0)
                {
                    printf("After %s, %s buffer of %lu bytes: ReadFile: ok %d, read %lu, error %lu\n",
                           CallNames[Call], Kinds[Kind], Lengths[Index], Ok, Read, GetLastError());
                    Failures++;
                }
                FlushConsoleInputBuffer(hIn);
            }
        }
    }
    return Failures;
}

START_TEST(ConsoleBadBuffer)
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
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleBadBuffer child", FileName);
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

    ok(ExitCode == 0, "%lu of the calls with a buffer the caller cannot use or the console afterwards failed (a value of 100 or more: the console was not reached)\n", ExitCode);
}
