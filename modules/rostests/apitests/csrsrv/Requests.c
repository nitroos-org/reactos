/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ordinary requests of the clients of the subsystem server still work: console requests, a process
 *              start and its exit code, and a child that starts in turn
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <wincon.h>
#include <stdio.h>
#include <string.h>

static void test_console(void)
{
    HANDLE Out, In;
    CONSOLE_SCREEN_BUFFER_INFO Info;
    WCHAR Title[128], Back[128];
    DWORD Mode, Written, Events;

    Out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    In = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                     OPEN_EXISTING, 0, NULL);
    if (Out == INVALID_HANDLE_VALUE || In == INVALID_HANDLE_VALUE)
    {
        skip("the program has no console (%lu)\n", GetLastError());
        if (Out != INVALID_HANDLE_VALUE) CloseHandle(Out);
        if (In != INVALID_HANDLE_VALUE) CloseHandle(In);
        return;
    }

    ok(GetConsoleScreenBufferInfo(Out, &Info), "GetConsoleScreenBufferInfo failed: %lu\n", GetLastError());
    ok(Info.dwSize.X > 0 && Info.dwSize.Y > 0, "the buffer is %dx%d\n", Info.dwSize.X, Info.dwSize.Y);
    ok(GetConsoleMode(In, &Mode), "GetConsoleMode(input) failed: %lu\n", GetLastError());
    ok(GetConsoleMode(Out, &Mode), "GetConsoleMode(output) failed: %lu\n", GetLastError());
    ok(GetConsoleCP() != 0, "GetConsoleCP returned 0\n");
    ok(GetNumberOfConsoleInputEvents(In, &Events), "GetNumberOfConsoleInputEvents failed: %lu\n", GetLastError());
    ok(SetConsoleTextAttribute(Out, Info.wAttributes), "SetConsoleTextAttribute failed: %lu\n", GetLastError());
    ok(WriteConsoleW(Out, L"", 0, &Written, NULL) || GetLastError() != 0, "WriteConsoleW\n");
    ok(WriteConsoleW(Out, L"csrsrv\r", 7, &Written, NULL), "WriteConsoleW failed: %lu\n", GetLastError());
    ok(Written == 7, "wrote %lu characters\n", Written);

    if (GetConsoleTitleW(Back, ARRAYSIZE(Back)))
    {
        wcscpy(Title, L"csrsrv-requests");
        ok(SetConsoleTitleW(Title), "SetConsoleTitleW failed: %lu\n", GetLastError());
        memset(Back, 0, sizeof(Back));
        ok(GetConsoleTitleW(Back, ARRAYSIZE(Back)) == wcslen(Title), "GetConsoleTitleW returned another length\n");
        ok(!wcscmp(Back, Title), "the title is %ls\n", Back);
    }
    CloseHandle(In);
    CloseHandle(Out);
}

static DWORD run_child(const char *Cmd)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char Line[MAX_PATH + 64];
    DWORD Code = 0xdead, Wait;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(Line, sizeof(Line), "%s", Cmd);
    if (!CreateProcessA(NULL, Line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess(%s) failed: %lu\n", Cmd, GetLastError());
        return Code;
    }
    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end: %lu\n", Wait);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &Code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return Code;
}

START_TEST(Requests)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    char Cmd[MAX_PATH + 64];

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        /* a process that is itself started by a client of the server and starts one in turn */
        ExitProcess(run_child("cmd.exe /c exit 5") == 5 ? 3 : 4);
    }

    test_console();

    ok(run_child("cmd.exe /c exit 7") == 7, "the exit code of cmd.exe is not 7\n");
    if (argc >= 2)
    {
        snprintf(Cmd, sizeof(Cmd), "\"%s\" %s child", argv[0], argv[1]);
        ok(run_child(Cmd) == 3, "the child that starts a child did not end with 3\n");
    }
}
