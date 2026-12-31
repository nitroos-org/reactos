/*
 * PROJECT:     NitroOS PowerShell launcher
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hands a command line for powershell.exe to PowerShell 7
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Programs start powershell.exe by its name. This system has PowerShell 7, whose program is pwsh.exe. The
 * arguments, the console, the standard handles and the exit code go through as they are: no argument is read here.
 */

#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wincon.h>
#include <winreg.h>
#include <strsafe.h>

/* The longest command line that CreateProcess() takes, with its terminator */
#define MAX_COMMAND_LINE 32767

/* The directory of the programs of this system: the 32-bit launcher needs the 64-bit one as well */
static BOOL GetPwshPath(PWSTR Path, SIZE_T Count)
{
    WCHAR ProgramFiles[MAX_PATH];
    DWORD Size = sizeof(ProgramFiles);
    LSTATUS Error;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        return FALSE;
    Error = RegGetValueW(Key, NULL, L"ProgramFilesDir", RRF_RT_REG_SZ, NULL, ProgramFiles, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    return SUCCEEDED(StringCchPrintfW(Path, Count, L"%s\\PowerShell\\7\\pwsh.exe", ProgramFiles));
}

/* What is behind the name of the program, with the blanks in front of it */
static PCWSTR GetArguments(PCWSTR CommandLine)
{
    BOOL Quoted = FALSE;

    for (; *CommandLine && (Quoted || (*CommandLine != L' ' && *CommandLine != L'\t')); CommandLine++)
    {
        if (*CommandLine == L'"')
            Quoted = !Quoted;
    }
    return CommandLine;
}

/* Ctrl+C is for PowerShell, which has the same console. This program waits for its end */
static BOOL WINAPI ConsoleHandler(DWORD Event)
{
    return Event == CTRL_C_EVENT || Event == CTRL_BREAK_EVENT;
}

int wmain(void)
{
    static WCHAR CommandLine[MAX_COMMAND_LINE];
    WCHAR Path[MAX_PATH + 32];
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    DWORD Flags, Error, ExitCode = EXIT_FAILURE;

    if (!GetPwshPath(Path, _countof(Path)))
    {
        fputs("powershell: the directory of the programs is not known.\n", stderr);
        return EXIT_FAILURE;
    }

    if (FAILED(StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%s\"%s", Path, GetArguments(GetCommandLineW()))))
    {
        fputs("powershell: the command line is too long.\n", stderr);
        return EXIT_FAILURE;
    }

    /* The title and the state of the window are the ones that the caller asked for */
    GetStartupInfoW(&Startup);
    Startup.lpReserved = NULL;
    Startup.cbReserved2 = 0;
    Startup.lpReserved2 = NULL;
    Startup.dwFlags |= STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    /* Without a console PowerShell gets none either. It would open a window with a new one */
    Flags = GetConsoleCP() ? 0 : DETACHED_PROCESS;

    SetConsoleCtrlHandler(ConsoleHandler, TRUE);
    if (!CreateProcessW(Path, CommandLine, NULL, NULL, TRUE, Flags, NULL, NULL, &Startup, &Process))
    {
        Error = GetLastError();
        if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
            fprintf(stderr, "powershell: PowerShell 7 is not installed. It can be added in Features.\n");
        else
            fprintf(stderr, "powershell: PowerShell 7 cannot be started, error %lu.\n", Error);
        return EXIT_FAILURE;
    }
    CloseHandle(Process.hThread);

    WaitForSingleObject(Process.hProcess, INFINITE);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hProcess);
    return ExitCode;
}
