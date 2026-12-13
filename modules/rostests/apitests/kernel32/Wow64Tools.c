/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The command-line tools of SysWOW64 that a 32-bit cmd.exe starts by name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows has these programs in System32 and in SysWOW64; from a 32-bit process "System32" means SysWOW64, so a 32-bit cmd.exe
 * (and a 32-bit program that starts one of them by name) needs the 32-bit build. Each tool is started from the 32-bit cmd.exe and
 * from the 64-bit one with the same command line and must print the same, end with the same exit code, and not be "not found".
 */

#include "precomp.h"

static const PCSTR s_Commands[] =
{
    "chcp",
    "more /?",
    "tree /?",
    "mode /?",
    "format /?",
    "chkdsk /?",
    "diskpart /?",
    "fltmc help",
    "finger /?",
    "mountvol /?",
    "systeminfo /?",
    "typeperf /?",
    "sdbinst /?",
};

/* Runs "cmd.exe /c <command>" with no input; returns the output (up to Size - 1 characters) and the exit code */
static BOOL RunTool(PCWSTR Cmd, PCSTR Command, PSTR Output, DWORD Size, PDWORD ExitCode)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    WCHAR CommandLine[MAX_PATH + 128];
    HANDLE Read, Write, Nul;
    DWORD Total = 0, Bytes, Wait;

    *ExitCode = 0xdeadbeef;
    Output[0] = 0;
    if (!CreatePipe(&Read, &Write, &Sa, 0)) return FALSE;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    Nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &Sa, OPEN_EXISTING, 0, NULL);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = Nul;
    Startup.hStdOutput = Write;
    Startup.hStdError = Write;
    _snwprintf(CommandLine, _countof(CommandLine), L"\"%ls\" /c %S", Cmd, Command);
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Info))
    {
        CloseHandle(Read);
        CloseHandle(Write);
        if (Nul != INVALID_HANDLE_VALUE) CloseHandle(Nul);
        return FALSE;
    }
    CloseHandle(Write);
    if (Nul != INVALID_HANDLE_VALUE) CloseHandle(Nul);
    while (Total < Size - 1 && ReadFile(Read, Output + Total, Size - 1 - Total, &Bytes, NULL) && Bytes)
        Total += Bytes;
    Output[Total] = 0;
    Wait = WaitForSingleObject(Info.hProcess, 60000);
    if (Wait != WAIT_OBJECT_0) TerminateProcess(Info.hProcess, 99);
    GetExitCodeProcess(Info.hProcess, ExitCode);
    CloseHandle(Info.hProcess);
    CloseHandle(Info.hThread);
    CloseHandle(Read);
    return TRUE;
}

/* What may differ between the builds: the name of the architecture in a banner, and the list of file systems of format (the file system
 * providers of the 32-bit view are not part of SysWOW64: that list is empty there) */
static VOID Normalize(PSTR Text)
{
    PSTR Read = Text, Write = Text;

    while (*Read)
    {
        PSTR End = strchr(Read, '\n');
        SIZE_T Length = End ? (SIZE_T)(End - Read) + 1 : strlen(Read);
        CHAR Line[512];

        if (Length >= sizeof(Line)) Length = sizeof(Line) - 1;
        memcpy(Line, Read, Length);
        Line[Length] = 0;
        Read += Length;
        if (strstr(Line, "-FS:file-system"))
            continue;
        for (;;)
        {
            PSTR Arch = strstr(Line, "amd64");
            if (!Arch) Arch = strstr(Line, "x86");
            if (!Arch) break;
            memmove(Arch, Arch + (Arch[0] == 'a' ? 5 : 3), strlen(Arch + (Arch[0] == 'a' ? 5 : 3)) + 1);
        }
        Length = strlen(Line);
        memcpy(Write, Line, Length);
        Write += Length;
    }
    *Write = 0;
}

START_TEST(Wow64Tools)
{
    WCHAR Cmd32[MAX_PATH], Cmd64[MAX_PATH];
    static CHAR Out32[8192], Out64[8192];
    DWORD Exit32, Exit64;
    UINT i;

    GetWindowsDirectoryW(Cmd32, _countof(Cmd32));
    wcscat(Cmd32, L"\\SysWOW64\\cmd.exe");
    GetSystemDirectoryW(Cmd64, _countof(Cmd64));
    wcscat(Cmd64, L"\\cmd.exe");
    if (GetFileAttributesW(Cmd32) == INVALID_FILE_ATTRIBUTES)
    {
        skip("no SysWOW64\\cmd.exe: not a 64-bit system with the 32-bit view\n");
        return;
    }

    for (i = 0; i < _countof(s_Commands); i++)
    {
        BOOL Ok32 = RunTool(Cmd32, s_Commands[i], Out32, sizeof(Out32), &Exit32);
        BOOL Ok64 = RunTool(Cmd64, s_Commands[i], Out64, sizeof(Out64), &Exit64);

        ok(Ok32 && Ok64, "%s: cannot start cmd.exe\n", s_Commands[i]);
        if (!Ok32 || !Ok64) continue;
        trace("%s: 32-bit exit %lu, %lu characters; 64-bit exit %lu, %lu characters\n", s_Commands[i], Exit32, (DWORD)strlen(Out32), Exit64, (DWORD)strlen(Out64));
        ok(Out32[0] != 0, "%s: the 32-bit build prints nothing\n", s_Commands[i]);
        ok(!strstr(Out32, "not recognized") && !strstr(Out32, "Bad command or file name") && !strstr(Out32, "Bad command or filename"),
           "%s: the 32-bit cmd.exe does not find it: %.80s\n", s_Commands[i], Out32);
        Normalize(Out32);
        Normalize(Out64);
        ok(!strcmp(Out32, Out64), "%s: the 32-bit and the 64-bit output differ\n  32-bit: %.120s\n  64-bit: %.120s\n", s_Commands[i], Out32, Out64);
        ok(Exit32 == Exit64, "%s: exit code %lu, the 64-bit build %lu\n", s_Commands[i], Exit32, Exit64);
    }
}
