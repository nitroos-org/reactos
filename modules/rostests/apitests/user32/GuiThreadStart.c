/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A thread becomes a GUI thread whatever the image header and the environment of its process look like
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The first USER call of a thread makes it a GUI thread. The kernel then reads the header of the image of the process
 * (the version its windows are made for) and, in a debug build, the environment (the debug channels). Both are memory
 * of the process. The rows with a header that cannot be read were not measured on Windows.
 */

#include "precomp.h"
#include <strsafe.h>

#define THREADS 50

/* A thread with a message queue: it gets back what it posts to itself */
static BOOL
CheckGuiThread(VOID)
{
    MSG Msg;
    ULONG i;

    if (!IsGUIThread(TRUE))
        return FALSE;
    if (!GetThreadDesktop(GetCurrentThreadId()))
        return FALSE;
    if (!PostThreadMessageW(GetCurrentThreadId(), WM_APP + 7, 11, 13))
        return FALSE;
    for (i = 0; i < 10; i++)
    {
        if (!PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            return FALSE;
        if (Msg.message == WM_APP + 7)
            return Msg.wParam == 11 && Msg.lParam == 13;
    }
    return FALSE;
}

static DWORD WINAPI
GuiThread(PVOID Parameter)
{
    return CheckGuiThread() ? 1 : 0;
}

static VOID
TestHeader(DWORD Protect, const char *Name)
{
    PVOID Header = GetModuleHandleW(NULL);
    HANDLE Threads[THREADS];
    DWORD Old, Dummy, ExitCode;
    ULONG i, Count, Good = 0;

    /* The threads exist before the header changes: CreateThread reads the stack sizes from it */
    for (Count = 0; Count < THREADS; Count++)
    {
        Threads[Count] = CreateThread(NULL, 0, GuiThread, NULL, CREATE_SUSPENDED, NULL);
        if (!Threads[Count])
            break;
    }
    ok(Count == THREADS, "%s: %lu of %u threads were created\n", Name, Count, THREADS);

    if (!VirtualProtect(Header, 0x1000, Protect, &Old))
    {
        skip("%s: the header cannot be protected: %lu\n", Name, GetLastError());
        Protect = 0;
    }
    for (i = 0; i < Count; i++)
        ResumeThread(Threads[i]);
    for (i = 0; i < Count; i++)
    {
        ExitCode = 0;
        if (WaitForSingleObject(Threads[i], 10000) == WAIT_OBJECT_0 && GetExitCodeThread(Threads[i], &ExitCode) &&
            ExitCode == 1)
        {
            Good++;
        }
        CloseHandle(Threads[i]);
    }
    if (Protect)
        ok(VirtualProtect(Header, 0x1000, Old, &Dummy), "%s: VirtualProtect failed: %lu\n", Name, GetLastError());
    ok(Good == THREADS, "%s: %lu of %u threads became GUI threads\n", Name, Good, THREADS);
}

/* A child process whose environment has a DEBUGCHANNEL of Length characters (-1: none) */
static VOID
TestEnvironment(int Length)
{
    static WCHAR Value[32001];
    WCHAR Path[MAX_PATH], CommandLine[MAX_PATH + 32];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0xDEAD;
    int i;

    for (i = 0; i < Length; i++)
        Value[i] = L"warn+nothing,"[i % 13];
    Value[max(Length, 0)] = UNICODE_NULL;
    ok(SetEnvironmentVariableW(L"DEBUGCHANNEL", Length >= 0 ? Value : NULL) || Length < 0,
       "SetEnvironmentVariable failed: %lu\n", GetLastError());

    GetModuleFileNameW(NULL, Path, _countof(Path));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%s\" GuiThreadStart child", Path);
    if (!CreateProcessW(Path, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(FALSE, "%d characters: CreateProcess failed: %lu\n", Length, GetLastError());
        return;
    }
    ok(WaitForSingleObject(ProcessInfo.hProcess, 20000) == WAIT_OBJECT_0, "%d characters: no end\n", Length);
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    ok(ExitCode == 1, "%d characters: the child returned 0x%lx\n", Length, ExitCode);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(GuiThreadStart)
{
    static const int Lengths[] = { -1, 0, 1, 97, 98, 150, 32000 };
    char **argv;
    WCHAR Saved[1024];
    DWORD SavedLength;
    ULONG i;

    if (winetest_get_mainargs(&argv) >= 3)
    {
        ExitProcess(CheckGuiThread() ? 1 : 0);
    }

    ok(CheckGuiThread(), "the first thread is not a GUI thread\n");

    TestHeader(PAGE_READONLY, "read-only header");
    TestHeader(PAGE_NOACCESS, "header without access");
    TestHeader(PAGE_READWRITE, "writable header");

    SavedLength = GetEnvironmentVariableW(L"DEBUGCHANNEL", Saved, _countof(Saved));
    for (i = 0; i < _countof(Lengths); i++)
        TestEnvironment(Lengths[i]);
    SetEnvironmentVariableW(L"DEBUGCHANNEL", (SavedLength && SavedLength < _countof(Saved)) ? Saved : NULL);
}
