/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts optfeatures /need:<second argument> as its child, writes the child's process id to the file named on
 *              the command line and ends with the child's exit code; ends the child itself when the file cannot be
 *              written or the child is still running after 60 seconds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdio.h>
#include <windef.h>
#include <winbase.h>

int wmain(int argc, WCHAR **argv)
{
    WCHAR App[MAX_PATH], Cmd[MAX_PATH + 80];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD ExitCode = 100, Written;
    HANDLE File;
    char Pid[16];
    UINT Len;

    if (argc < 3)
        return 101;
    Len = GetSystemDirectoryW(App, MAX_PATH);
    if (!Len || Len >= MAX_PATH - 20)
        return 102;
    wcscpy(App + Len, L"\\optfeatures.exe");
    _snwprintf(Cmd, ARRAYSIZE(Cmd) - 1, L"\"%ls\" /need:%ls", App, argv[2]);
    Cmd[ARRAYSIZE(Cmd) - 1] = UNICODE_NULL;
    if (!CreateProcessW(App, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
        return 103;

    File = CreateFileW(argv[1], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        /* Nobody can find the child to close its box */
        TerminateProcess(Pi.hProcess, 1);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
        return 104;
    }
    _snprintf(Pid, sizeof(Pid) - 1, "%lu", Pi.dwProcessId);
    Pid[sizeof(Pid) - 1] = 0;
    if (!WriteFile(File, Pid, (DWORD)strlen(Pid), &Written, NULL) || Written != strlen(Pid))
    {
        CloseHandle(File);
        TerminateProcess(Pi.hProcess, 1);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
        return 104;
    }
    CloseHandle(File);

    if (WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(Pi.hProcess, &ExitCode);
    else
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return (int)ExitCode;
}
