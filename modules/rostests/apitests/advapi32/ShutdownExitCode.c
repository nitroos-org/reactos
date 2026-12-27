/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The exit code of shutdown.exe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* No command here asks for a shutdown: each one is an abort, or has nothing to do. So none can be left behind */

static
DWORD
RunShutdown(
    _In_ PCWSTR Arguments)
{
    WCHAR Command[1200];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Code = 0xdeadbeef;
    UINT Length;

    Command[0] = L'"';
    Length = GetSystemDirectoryW(Command + 1, MAX_PATH);
    StringCchPrintfW(Command + 1 + Length, _countof(Command) - 1 - Length, L"\\shutdown.exe\" %s", Arguments);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
    {
        ok(FALSE, "shutdown.exe %S did not start, error %lu\n", Arguments, GetLastError());
        return Code;
    }
    if (WaitForSingleObject(Process.hProcess, 10000) != WAIT_OBJECT_0)
    {
        ok(FALSE, "shutdown.exe %S does not end\n", Arguments);
        TerminateProcess(Process.hProcess, Code);
        WaitForSingleObject(Process.hProcess, 5000);
    }
    GetExitCodeProcess(Process.hProcess, &Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Code;
}

START_TEST(ShutdownExitCode)
{
    static WCHAR Long[600];
    WCHAR *At;
    DWORD Code;

    Code = RunShutdown(L"/a");
    ok(Code == ERROR_NO_SHUTDOWN_IN_PROGRESS, "Nothing to abort: exit code %lu\n", Code);

    if (!is_reactos())
    {
        skip("The other exit codes are those of ReactOS\n");
        return;
    }

    Code = RunShutdown(L"/m");
    ok(Code == EXIT_FAILURE, "/m without a name: exit code %lu\n", Code);

    wcscpy(Long, L"/a /c ");
    for (At = Long + wcslen(Long); At < Long + 6 + 513; At++)
        *At = L'x';
    Code = RunShutdown(Long);
    ok(Code == EXIT_FAILURE, "A comment of 513 characters: exit code %lu\n", Code);

    Code = RunShutdown(L"/?");
    ok(Code == EXIT_SUCCESS, "/?: exit code %lu\n", Code);
}
