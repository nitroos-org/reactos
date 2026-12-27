/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The process id and thread id that are asked of a console window are those of the process that owns the console
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The child creates a console of its own and asks about its console window with GetWindowThreadProcessId and with the
 * win32u system calls themselves, whose result is pointer sized: it must be the process id and the thread id alone. How
 * Windows stores these two values is not asserted here, only what is asked.
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>

typedef ULONG_PTR (NTAPI *PFN_QUERYWINDOW)(HWND, DWORD);

#define QUERY_PROCESS_ID 0
#define QUERY_THREAD_ID  1

/* The child writes the answers to a file: the process id and the thread id asked of the console window (twice: the call of user32
   and the system call), the process id and the thread id of the child itself, and 1 if the system call could be found */
static DWORD
ChildMain(PCWSTR Path)
{
    HWND hWnd = GetConsoleWindow();
    DWORD Pid = 0, Tid, Out[7];
    HMODULE Win32u;
    PFN_QUERYWINDOW Query;
    ULONG_PTR QueryPid = 0, QueryTid = 0;
    HANDLE hFile;
    DWORD Written;

    if (!hWnd)
        return 100;

    /* The very first thing asked: the ids must be there as soon as the handle of the window is */
    Tid = GetWindowThreadProcessId(hWnd, &Pid);
    Win32u = LoadLibraryW(L"win32u.dll");
    Query = Win32u ? (PFN_QUERYWINDOW)GetProcAddress(Win32u, "NtUserQueryWindow") : NULL;
    if (Query)
    {
        QueryPid = Query(hWnd, QUERY_PROCESS_ID);
        QueryTid = Query(hWnd, QUERY_THREAD_ID);
    }
    Out[0] = Pid;
    Out[1] = Tid;
    Out[2] = (DWORD)QueryPid;
    Out[3] = (DWORD)(QueryPid >> (sizeof(QueryPid) > 4 ? 32 : 0)) * (sizeof(QueryPid) > 4);
    Out[4] = (DWORD)QueryTid;
    Out[5] = (DWORD)(QueryTid >> (sizeof(QueryTid) > 4 ? 32 : 0)) * (sizeof(QueryTid) > 4);
    Out[6] = Query != NULL;
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return 101;
    WriteFile(hFile, Out, sizeof(Out), &Written, NULL);
    CloseHandle(hFile);
    return 0;
}

START_TEST(ConsoleWindowLeader)
{
    WCHAR FileName[MAX_PATH], Temp[MAX_PATH], Path[MAX_PATH], CommandLine[2 * MAX_PATH + 64];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0, Wait, Out[7], Read = 0;
    HANDLE hFile;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Path, _countof(Path));
        ExitProcess(ChildMain(Path));
    }
    GetTempPathW(_countof(Temp), Temp);
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(Path, sizeof(Path), L"%lsConsoleWindowLeader-%lu.bin", Temp, GetCurrentProcessId());

    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleWindowLeader child \"%ls\"", FileName, Path);
    DeleteFileW(Path);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcessW failed with %lu\n", GetLastError());
        return;
    }
    Wait = WaitForSingleObject(ProcessInfo.hProcess, 30000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end\n");
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 1);
        goto Done;
    }
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    if (ExitCode == 100)
    {
        skip("the console has no window\n");
        goto Done;
    }
    ok(ExitCode == 0, "the child ended with %lu\n", ExitCode);
    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE || !ReadFile(hFile, Out, sizeof(Out), &Read, NULL) || Read != sizeof(Out))
    {
        ok(0, "the answers of the child could not be read\n");
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        goto Done;
    }
    CloseHandle(hFile);

    ok(Out[0] == ProcessInfo.dwProcessId, "GetWindowThreadProcessId gives process %lu, expected %lu\n", Out[0], ProcessInfo.dwProcessId);
    ok(Out[1] == ProcessInfo.dwThreadId, "GetWindowThreadProcessId gives thread %lu, expected %lu\n", Out[1], ProcessInfo.dwThreadId);
    if (!Out[6])
    {
        skip("NtUserQueryWindow is not exported by win32u.dll\n");
        goto Done;
    }
    /* The whole pointer sized result is the id: nothing in the upper half */
    ok(Out[2] == ProcessInfo.dwProcessId && Out[3] == 0, "the system call gives process 0x%08lx%08lx, expected %lu\n", Out[3], Out[2],
       ProcessInfo.dwProcessId);
    ok(Out[4] == ProcessInfo.dwThreadId && Out[5] == 0, "the system call gives thread 0x%08lx%08lx, expected %lu\n", Out[5], Out[4],
       ProcessInfo.dwThreadId);

Done:
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    DeleteFileW(Path);
}
