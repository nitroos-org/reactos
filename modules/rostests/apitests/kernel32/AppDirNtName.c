/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The application directory of a program known by an NT image name is searched by its DOS name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A process that the session manager starts with RtlCreateUserProcess (winlogon, for example) knows its program by an
 * NT name ("\??\C:\dir\prog.exe"): the loader entry of the program holds that name. The directory of the program is
 * the first place of the search path and of the DLL path: it has to be searched as C:\dir, and a file found there is
 * named C:\dir\name (the search returns a DOS name).
 * The child (a copy of this program in a directory of its own) gives its loader entry such a name, as the session
 * manager's children have it, searches for its own file and reports through its exit code.
 */

#include "precomp.h"

#include <ndk/ldrfuncs.h>
#include <ndk/ldrtypes.h>

NTSTATUS NTAPI LdrFindEntryForAddress(_In_ PVOID Address, _Out_ PLDR_DATA_TABLE_ENTRY *Module);

#define CHILD_DONE      0x1000
#define CHILD_ENTRY     0x0008
#define CHILD_FOUND     0x0001
#define CHILD_DOS_NAME  0x0002
#define CHILD_SAME_FILE 0x0004

static DWORD RunChild(void)
{
    PLDR_DATA_TABLE_ENTRY Entry;
    UNICODE_STRING Saved;
    WCHAR NtName[MAX_PATH + 8], Expected[MAX_PATH], Found[MAX_PATH];
    PCWSTR Name;
    DWORD Length, Result = CHILD_DONE;

    if (!NT_SUCCESS(LdrFindEntryForAddress(NtCurrentPeb()->ImageBaseAddress, &Entry)))
        return Result;
    Result |= CHILD_ENTRY;

    /* The DOS name it has now, and the NT name a child of the session manager has */
    StringCchCopyNW(Expected, ARRAYSIZE(Expected), Entry->FullDllName.Buffer, Entry->FullDllName.Length / sizeof(WCHAR));
    StringCchPrintfW(NtName, ARRAYSIZE(NtName), L"\\??\\%s", Expected);
    Name = wcsrchr(Expected, L'\\');
    if (!Name)
        return Result;
    Name++;

    Saved = Entry->FullDllName;
    RtlInitUnicodeString(&Entry->FullDllName, NtName);

    Length = SearchPathW(NULL, Name, NULL, ARRAYSIZE(Found), Found, NULL);

    Entry->FullDllName = Saved;

    if (Length && Length < ARRAYSIZE(Found))
    {
        Result |= CHILD_FOUND;
        if (Found[0] && Found[1] == L':' && Found[2] == L'\\')
            Result |= CHILD_DOS_NAME;
        if (!_wcsicmp(Found, Expected))
            Result |= CHILD_SAME_FILE;
    }
    return Result;
}

START_TEST(AppDirNtName)
{
    WCHAR Self[MAX_PATH], Dir[MAX_PATH], Copy[MAX_PATH], Cmd[MAX_PATH * 2];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD ExitCode = 0;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(RunChild());

    /* A copy of this program in a directory that is in no search path but its own */
    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchCatW(Dir, ARRAYSIZE(Dir), L"appdirnt");
    CreateDirectoryW(Dir, NULL);
    StringCchPrintfW(Copy, ARRAYSIZE(Copy), L"%s\\appdirnt_child.exe", Dir);
    ok(CopyFileW(Self, Copy, FALSE), "CopyFileW failed: %lu\n", GetLastError());

    StringCchPrintfW(Cmd, ARRAYSIZE(Cmd), L"\"%s\" AppDirNtName child", Copy);
    if (!CreateProcessW(Copy, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
    }
    else
    {
        ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the child did not end\n");
        GetExitCodeProcess(pi.hProcess, &ExitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        ok(ExitCode & CHILD_DONE, "the child did not run: 0x%lx\n", ExitCode);
        ok(ExitCode & CHILD_ENTRY, "the child has no loader entry of its program: 0x%lx\n", ExitCode);
        ok(ExitCode & CHILD_FOUND, "the program was not found in its own directory: 0x%lx\n", ExitCode);
        ok(ExitCode & CHILD_DOS_NAME, "the search did not return a DOS name: 0x%lx\n", ExitCode);
        ok(ExitCode & CHILD_SAME_FILE, "the search did not return the program itself: 0x%lx\n", ExitCode);
    }
    DeleteFileW(Copy);
    RemoveDirectoryW(Dir);
}
