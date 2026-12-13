/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A read from the console input with a large buffer (64 KB or more) must not fail
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/pstypes.h>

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

/*
 * The programs that read their standard input from the console with a 64 KB buffer: findstr and sort of the system directory the
 * program runs against (SysWOW64 for a 32-bit program on a 64-bit system). Lines are typed, then Ctrl+Z and Enter; the output is
 * read through a pipe. Returns 0 when the program printed what it was given.
 */
static
ULONG
RunProgram(
    _In_ HANDLE hIn,
    _In_ PCWSTR Name,
    _In_ PCWSTR Arguments,
    _In_ PCSTR Keys,
    _In_ PCSTR Expected)
{
    WCHAR Dir[MAX_PATH], CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    CHAR Output[512];
    DWORD Count = 0, Total = 0, Wait;
    ULONG Failures = 0;

    if (!GetSystemDirectoryW(Dir, _countof(Dir)) || !CreatePipe(&hRead, &hWrite, &Sa, 0x1000))
        return 1;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hIn, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\\%ls\" %ls", Dir, Name, Arguments);
    FlushConsoleInputBuffer(hIn);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    StartupInfo.hStdInput = hIn;
    StartupInfo.hStdOutput = hWrite;
    StartupInfo.hStdError = hWrite;
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        printf("%ls: CreateProcess failed: %lu\n", Name, GetLastError());
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return 1;
    }
    CloseHandle(hWrite);
    CloseHandle(ProcessInfo.hThread);
    Sleep(1000);
    WriteKeys(hIn, Keys);
    Wait = WaitForSingleObject(ProcessInfo.hProcess, 20000);
    if (Wait != WAIT_OBJECT_0)
    {
        printf("%ls: did not end\n", Name);
        TerminateProcess(ProcessInfo.hProcess, 1);
        Failures++;
    }
    while (Total < sizeof(Output) - 1 && ReadFile(hRead, Output + Total, sizeof(Output) - 1 - Total, &Count, NULL) && Count)
        Total += Count;
    Output[Total] = 0;
    printf("%ls: output [%s]\n", Name, Output);
    if (!strstr(Output, Expected))
        Failures++;
    CloseHandle(hRead);
    CloseHandle(ProcessInfo.hProcess);
    return Failures;
}

/*
 * A 32-bit program can send the console requests of reads and of input records itself, with a length that its buffer does not have:
 * the WoW64 thunk allocates the transfer buffer in the 64 kB CSR heap and then probes the buffer of the caller. When the probe faults
 * the transfer buffer must be given back, or a few such requests leave every console read of the process with error 8. Under WoW64 only.
 * The raw request is the 32-bit layout (120 bytes of data after the 40 bytes of header).
 */
#define RAW_HEADER      0x28
#define RAW_DATA        120
#define RAW_API(Index)  ((2 << 16) | (Index))
#define RAW_GETINPUT    513
#define RAW_WRITEINPUT  514
#define RAW_READCONSOLE 541
#define RAW_ROUNDS      200

typedef LONG (NTAPI *PRAWCALL)(PVOID Message, PVOID Capture, ULONG Api, ULONG Length);

static
ULONG
BadBufferRows(
    _In_ HANDLE hIn)
{
    PRAWCALL pCall = (PRAWCALL)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "CsrClientCallServer");
    PBYTE Region = VirtualAlloc(NULL, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD OldProtect;
    BYTE Message[RAW_HEADER + RAW_DATA];
    ULONG ConsoleHandle, Bad, Kind, Round, Wrong[3] = { 0, 0, 0 }, Failures = 0, LastBad[3] = { 0, 0, 0 };
    LONG Status;
    static const PCSTR Names[3] = { "ReadConsole", "ReadConsoleInput", "WriteConsoleInput" };

    if (!pCall || !Region || !VirtualProtect(Region + 0x1000, 0x1000, PAGE_NOACCESS, &OldProtect))
        return 1;
    ConsoleHandle = HandleToUlong(NtCurrentTeb()->ProcessEnvironmentBlock->ProcessParameters->ConsoleHandle);
    Bad = (ULONG)(ULONG_PTR)(Region + 0x1000 - 64);

    for (Kind = 0; Kind < 3; Kind++)
    {
        for (Round = 0; Round < RAW_ROUNDS; Round++)
        {
            ULONG Api = Kind == 0 ? RAW_READCONSOLE : (Kind == 1 ? RAW_GETINPUT : RAW_WRITEINPUT);
            PBYTE Data = Message + RAW_HEADER;

            RtlZeroMemory(Message, sizeof(Message));
            *(PULONG)(Data + 0) = ConsoleHandle;
            *(PULONG)(Data + 4) = HandleToUlong(hIn);
            if (Kind == 0)
            {
                *(PULONG)(Data + 92) = Bad;         /* Buffer */
                *(PULONG)(Data + 96) = 60000;       /* NumBytes */
                *(PULONG)(Data + 100) = 60000;      /* CaptureBufferSize */
            }
            else
            {
                *(PULONG)(Data + 108) = Bad;        /* RecordBufPtr */
                /* NumRecords: 60000 bytes for a read (the thunk gives the most that fits); a write needs all of it, so 20000 */
                *(PULONG)(Data + 112) = (Kind == 1) ? 3000 : 1000;
                if (Kind == 1)
                    *(PUSHORT)(Data + 116) = 3;     /* Flags: peek, do not wait */
            }
            Status = pCall(Message, NULL, RAW_API(Api), RAW_DATA);
            if (Status != (LONG)0xC0000005)
            {
                Wrong[Kind]++;
                LastBad[Kind] = (ULONG)Status;
            }
        }
        printf("raw %s with an unreachable buffer: %lu of %u calls did not return the fault (last status %08lx)\n",
               Names[Kind], Wrong[Kind], RAW_ROUNDS, LastBad[Kind]);
        if (Wrong[Kind])
            Failures++;
    }

    /* the transfer buffers were given back: reads of 4 kB and 64 kB still work */
    for (Kind = 0; Kind < 2; Kind++)
    {
        PBYTE Big = HeapAlloc(GetProcessHeap(), 0, 65536);
        DWORD Read = 0;
        BOOL Ok;

        FlushConsoleInputBuffer(hIn);
        WriteKeys(hIn, "ab\r");
        Ok = Big && ReadFile(hIn, Big, Kind ? 65536 : 4096, &Read, NULL);
        printf("after the raw requests: ReadFile %u: ok %d, read %lu, error %lu\n", Kind ? 65536 : 4096, Ok, Read, GetLastError());
        if (!Ok || Read != 4)
            Failures++;
        if (Big)
            HeapFree(GetProcessHeap(), 0, Big);
    }
    VirtualFree(Region, 0, MEM_RELEASE);
    return Failures;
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
    /* A 32-bit program's own requests with a bad buffer */
    {
        BOOL Wow64 = FALSE;

        IsWow64Process(GetCurrentProcess(), &Wow64);
        if (Wow64)
            Failures += BadBufferRows(hIn);
    }

    /* The programs: they ask ReadFile for 64 KB (findstr) and for more than fits (sort) */
    Failures += RunProgram(hIn, L"findstr.exe", L"/n .", "abc\r\x1a\r", "1:abc");
    Failures += RunProgram(hIn, L"sort.exe", L"", "b\ra\r\x1a\r", "a");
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
