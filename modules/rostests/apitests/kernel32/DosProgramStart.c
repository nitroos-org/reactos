/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that a DOS program started from cmd gets its environment and its current directory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define START_LIMIT_MS 30000

/* Writes the first character of its variable QZ into the file QZOUT.TXT of its current directory; '-' without it */
static const BYTE Program[] =
{
    0xa1, 0x2c, 0x00,               /*        mov  ax, [2Ch]          the environment */
    0x8e, 0xc0,                     /*        mov  es, ax */
    0x31, 0xff,                     /*        xor  di, di */
    0x26, 0x80, 0x3d, 0x00,         /* next:  cmp  byte [es:di], 0 */
    0x74, 0x1e,                     /*        je   none */
    0x26, 0x81, 0x3d, 0x51, 0x5a,   /*        cmp  word [es:di], 'QZ' */
    0x75, 0x0d,                     /*        jne  skip */
    0x26, 0x80, 0x7d, 0x02, 0x3d,   /*        cmp  byte [es:di+2], '=' */
    0x75, 0x06,                     /*        jne  skip */
    0x26, 0x8a, 0x45, 0x03,         /*        mov  al, [es:di+3] */
    0xeb, 0x0c,                     /*        jmp  write */
    0x47,                           /* skip:  inc  di */
    0x26, 0x80, 0x7d, 0xff, 0x00,   /*        cmp  byte [es:di-1], 0 */
    0x75, 0xf8,                     /*        jne  skip */
    0xeb, 0xdc,                     /*        jmp  next */
    0xb0, 0x2d,                     /* none:  mov  al, '-' */
    0xa2, 0x58, 0x01,               /* write: mov  [value], al */
    0xb4, 0x3c,                     /*        mov  ah, 3Ch            create */
    0x31, 0xc9,                     /*        xor  cx, cx */
    0xba, 0x4e, 0x01,               /*        mov  dx, name */
    0xcd, 0x21,                     /*        int  21h */
    0x89, 0xc3,                     /*        mov  bx, ax */
    0xb4, 0x40,                     /*        mov  ah, 40h            write */
    0xb9, 0x01, 0x00,               /*        mov  cx, 1 */
    0xba, 0x58, 0x01,               /*        mov  dx, value */
    0xcd, 0x21,                     /*        int  21h */
    0xb4, 0x3e,                     /*        mov  ah, 3Eh            close */
    0xcd, 0x21,                     /*        int  21h */
    0xb8, 0x00, 0x4c,               /*        mov  ax, 4C00h          exit */
    0xcd, 0x21,                     /*        int  21h */
    'Q', 'Z', 'O', 'U', 'T', '.', 'T', 'X', 'T', 0, /* name */
    0                               /* value */
};

static
VOID
Start(
    _In_ PCWSTR Directory,
    _In_opt_ PCWSTR Value,
    _In_ CHAR Expected)
{
    WCHAR CommandLine[] = L"cmd.exe /c qzenv.com", FileName[MAX_PATH];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
    CHAR Result = 0;
    HANDLE hJob, hFile;
    DWORD Wait, Read = 0;

    StringCbPrintfW(FileName, sizeof(FileName), L"%lsQZOUT.TXT", Directory);
    DeleteFileW(FileName);

    /* The DOS box outlives the program: the job ends it */
    hJob = CreateJobObjectW(NULL, NULL);
    RtlZeroMemory(&Limits, sizeof(Limits));
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
       "SetInformationJobObject failed with %lu\n", GetLastError());

    SetEnvironmentVariableW(L"QZ", Value);
    StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
    StartupInfo.wShowWindow = 4; /* SW_SHOWNOACTIVATE */
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE | CREATE_SUSPENDED, NULL, Directory,
                        &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcess failed with %lu\n", GetLastError());
        CloseHandle(hJob);
        return;
    }
    ok(AssignProcessToJobObject(hJob, ProcessInfo.hProcess), "AssignProcessToJobObject failed with %lu\n", GetLastError());
    ResumeThread(ProcessInfo.hThread);

    /* cmd waits for the program */
    Wait = WaitForSingleObject(ProcessInfo.hProcess, START_LIMIT_MS);
    ok(Wait == WAIT_OBJECT_0, "The DOS program did not end: %lu\n", Wait);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);

    hFile = CreateFileW(FileName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "The DOS program made no file: %lu\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        ok(ReadFile(hFile, &Result, 1, &Read, NULL) && Read == 1, "The file of the DOS program is empty\n");
        ok(Result == Expected, "The DOS program saw '%c', expected '%c'\n", Result, Expected);
        CloseHandle(hFile);
    }
    CloseHandle(hJob);
    ok(DeleteFileW(FileName) || hFile == INVALID_HANDLE_VALUE, "DeleteFile failed with %lu\n", GetLastError());
}

START_TEST(DosProgramStart)
{
    WCHAR Directory[MAX_PATH], FileName[MAX_PATH], NtVdm[MAX_PATH];
    BOOL IsWow64 = FALSE;
    HANDLE hFile;
    DWORD Written;

    GetSystemDirectoryW(NtVdm, _countof(NtVdm));
    StringCbCatW(NtVdm, sizeof(NtVdm), L"\\ntvdm.exe");
    IsWow64Process(GetCurrentProcess(), &IsWow64);
    if (IsWow64 || GetFileAttributesW(NtVdm) == INVALID_FILE_ATTRIBUTES)
    {
        skip("DOS programs do not start here\n");
        return;
    }

    GetTempPathW(_countof(Directory), Directory);
    StringCbPrintfW(FileName, sizeof(FileName), L"%lsqzenv.com", Directory);
    hFile = CreateFileW(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "Cannot make %ls: %lu\n", FileName, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    ok(WriteFile(hFile, Program, sizeof(Program), &Written, NULL) && Written == sizeof(Program), "WriteFile failed\n");
    CloseHandle(hFile);

    Start(Directory, L"7", '7');
    Start(Directory, L"abc", 'a');
    Start(Directory, NULL, '-');

    ok(DeleteFileW(FileName), "DeleteFile failed with %lu\n", GetLastError());
}
