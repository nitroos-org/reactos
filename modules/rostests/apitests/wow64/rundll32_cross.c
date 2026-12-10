/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A 32-bit rundll32 given a 64-bit dll hands the work to the 64-bit rundll32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Starts the 32-bit rundll32 (the one in SysWOW64, or the file named by the first argument) with the 64-bit
 * registration dll of this directory (C:\harness\register64.dll, see registration_dll.c) and checks that the
 * entry point ran in a 64-bit process: the callback leaves its pointer size in C:\harness\reg-result.txt.
 * On Windows 10 the 32-bit rundll32 starts the native rundll32 with the same command line (measured);
 * without that a 32-bit rundll32 shows "LoadLibrary failed to load" and waits for a click.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

static unsigned Checks, Failures;
#define CHECK(x) do { ++Checks; if (!(x)) { ++Failures; printf("FAIL line %u: %s error=%lu\n", __LINE__, #x, GetLastError()); } } while (0)

static void Run(PCWSTR Rundll32, PCWSTR Entry, DWORD ExpectedValue)
{
    WCHAR Command[1024];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Process;
    HANDLE File;
    DWORD Code = 99, Value = 0, Bytes;

    _snwprintf(Command, 1024, L"\"%ls\" C:\\harness\\register64.dll,%ls", Rundll32, Entry);
    DeleteFileW(L"C:\\harness\\reg-result.txt");
    printf("RUNDLL32 %ls\n", Command);
    if (!CreateProcessW(Rundll32, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        CHECK(FALSE);
        return;
    }
    if (WaitForSingleObject(Process.hProcess, 20000) != WAIT_OBJECT_0)
    {
        /* the error box of a rundll32 that could not load the dll */
        CHECK(FALSE);
        TerminateProcess(Process.hProcess, 99);
    }
    CHECK(GetExitCodeProcess(Process.hProcess, &Code));
    CHECK(Code == 0);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    File = CreateFileW(L"C:\\harness\\reg-result.txt", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(File != INVALID_HANDLE_VALUE);
    if (File != INVALID_HANDLE_VALUE)
    {
        CHECK(ReadFile(File, &Value, sizeof(Value), &Bytes, NULL) && Bytes == sizeof(Value));
        CHECK(Value == ExpectedValue);
        CloseHandle(File);
    }
    DeleteFileW(L"C:\\harness\\reg-result.txt");
    printf("RUNDLL32 code=%lu marker=%lu\n", Code, Value);
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR Rundll32[MAX_PATH];

    if (argc > 1)
        lstrcpynW(Rundll32, argv[1], MAX_PATH);
    else
    {
        CHECK(GetWindowsDirectoryW(Rundll32, MAX_PATH));
        lstrcatW(Rundll32, L"\\SysWOW64\\rundll32.exe");
    }
    /* DllRegisterServer leaves 0 + sizeof(void *), DllUnregisterServer 100 + sizeof(void *) */
    Run(Rundll32, L"DllRegisterServer", 8);
    Run(Rundll32, L"DllUnregisterServer", 108);
    printf("RUNDLL32CROSS checks=%u failures=%u\n", Checks, Failures);
    return Failures ? 1 : 0;
}
