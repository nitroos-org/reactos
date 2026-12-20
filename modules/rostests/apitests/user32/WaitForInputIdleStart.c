/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     WaitForInputIdle on a process just created by CreateProcess
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The child is our own user32_wfii_child.exe (a GUI image that loads user32 when it wants to) and, as the console
 * image, this program itself. The shell starts a program and calls WaitForInputIdle at once before it opens a DDE
 * conversation with it; a GUI child that is still starting must be waited for, not refused.
 *
 * The expected values were measured on Windows 10 22H2 (a 64-bit parent): a GUI child whose first window
 * comes late returns 0 once it is idle (after the delay, not before), a GUI child that never becomes idle returns
 * WAIT_TIMEOUT, a console child (cmd.exe, still running) returns WAIT_FAILED with ERROR_NOT_GUI_PROCESS, a GUI child
 * that has exited before it became a GUI process returns 0 at once.
 */

#include "precomp.h"
#include <strsafe.h>

/* measured on Windows */
#define EXPECT_LATE_RESULT          0               /* idle after its window exists and it asks for a message */
#define EXPECT_NOPUMP_RESULT        WAIT_TIMEOUT    /* never becomes idle */
#define EXPECT_NOCONNECT_RESULT     WAIT_TIMEOUT    /* never becomes idle (here: not even a GUI process) */
#define EXPECT_CONSOLE_RESULT       WAIT_FAILED     /* a console image */
#define EXPECT_CONSOLE_ERROR        ERROR_NOT_GUI_PROCESS
#define EXPECT_EXITED_RESULT        0               /* a GUI image that has exited before it became a GUI process */
/* not measured: no value is asserted */
#define EXPECT_ANY                  0xfffffffe

static BOOL StartChild(LPCWSTR Exe, LPCWSTR Mode, PROCESS_INFORMATION *pi)
{
    WCHAR Cmd[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };

    StringCchPrintfW(Cmd, ARRAYSIZE(Cmd), L"\"%s\" %s", Exe, Mode);
    return CreateProcessW(Exe, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi);
}

static void TestMode(LPCWSTR Exe, LPCWSTR Mode, DWORD Timeout, DWORD Expected, DWORD ExpectedError, DWORD MinMs, DWORD MaxMs)
{
    PROCESS_INFORMATION pi;
    DWORD Start, Elapsed, Result, Error;

    if (!StartChild(Exe, Mode, &pi))
    {
        ok(0, "%ls: CreateProcess failed: %lu\n", Mode, GetLastError());
        return;
    }
    SetLastError(0xdeadbeef);
    Start = GetTickCount();
    Result = WaitForInputIdle(pi.hProcess, Timeout);
    Error = GetLastError();
    Elapsed = GetTickCount() - Start;
    if (Expected != EXPECT_ANY)
        ok(Result == Expected, "%ls: WaitForInputIdle returned %lu (error %lu) after %lu ms, expected %lu\n", Mode, Result,
           Error, Elapsed, Expected);
    else
        trace("%ls: WaitForInputIdle returned %lu (error %lu) after %lu ms (not measured on Windows)\n", Mode, Result,
              Error, Elapsed);
    if (Expected == WAIT_FAILED)
        ok(Error == ExpectedError, "%ls: error %lu, expected %lu\n", Mode, Error, ExpectedError);
    ok(Elapsed >= MinMs && Elapsed <= MaxMs, "%ls: returned after %lu ms, expected %lu..%lu\n", Mode, Elapsed, MinMs, MaxMs);

    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

START_TEST(WaitForInputIdleStart)
{
    WCHAR Exe[MAX_PATH], Self[MAX_PATH];
    char **argv;
    LPWSTR p;

    if (winetest_get_mainargs(&argv) >= 3 && !strcmp(argv[2], "console"))
    {
        Sleep(3000);
        return;
    }

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    StringCchCopyW(Exe, ARRAYSIZE(Exe), Self);
    p = wcsrchr(Exe, L'\\');
    if (!p)
        return;
    StringCchCopyW(p + 1, ARRAYSIZE(Exe) - (p + 1 - Exe), L"user32_wfii_child.exe");
    if (GetFileAttributesW(Exe) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls is missing\n", Exe);
        return;
    }

    /* Windows: a GUI child that creates its window 1 s after its start: returns once it is idle, not at once */
    TestMode(Exe, L"late", 10000, EXPECT_LATE_RESULT, 0, 800, 9000);
    /* Windows: a GUI child that connects and never asks for a message: WAIT_TIMEOUT */
    TestMode(Exe, L"nopump", 1500, EXPECT_NOPUMP_RESULT, 0, 1300, 2900);
    /* Windows (never idle): a GUI child that does not even become a GUI process within the timeout: WAIT_TIMEOUT */
    TestMode(Exe, L"noconnect", 1500, EXPECT_NOCONNECT_RESULT, 0, 1300, 2900);
    /* Windows: a GUI child that has exited before it became a GUI process: 0 at once */
    {
        PROCESS_INFORMATION pi;
        DWORD Start, Result;

        if (StartChild(Exe, L"exit", &pi))
        {
            ok(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0, "the exit child did not end\n");
            Start = GetTickCount();
            Result = WaitForInputIdle(pi.hProcess, 3000);
            ok(Result == EXPECT_EXITED_RESULT, "exited: WaitForInputIdle returned %lu (error %lu), expected %lu\n",
               Result, GetLastError(), (DWORD)EXPECT_EXITED_RESULT);
            ok(GetTickCount() - Start <= 1000, "exited: returned after %lu ms, expected at once\n", GetTickCount() - Start);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    /* the same child, waited for right after CreateProcess: it exits during the wait or before it (not measured as
       such; the answer is that of an exited child) */
    TestMode(Exe, L"exit", 10000, EXPECT_EXITED_RESULT, 0, 0, 3000);
    /* Windows: a console child (this program, which also becomes a GUI process through user32) */
    {
        WCHAR Mode[] = L"WaitForInputIdleStart console";
        TestMode(Self, Mode, 3000, EXPECT_CONSOLE_RESULT, EXPECT_CONSOLE_ERROR, 0, 1000);
    }
}
