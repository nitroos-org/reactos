/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test which children of a debugged process the debugger gets
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A process created with DEBUG_PROCESS passes its debugger on to the processes
 * it creates; one created with DEBUG_ONLY_THIS_PROCESS (alone or with
 * DEBUG_PROCESS) does not, and neither does a process a debugger attached to
 * with DebugActiveProcess. The Wine debugger test (kernel32_winetest debugger,
 * test_debug_children) expects these four cases.
 *
 * Before the fix the kernel looked for the "no inherit" mark on the new child
 * instead of on its parent, so every child of a debugged process was debugged.
 */

#define EVENT_TIMEOUT   20000

/* Run the debug loop until the child exits; count the processes that reported */
static ULONG DebugLoop(DWORD ChildId, const char *What)
{
    DEBUG_EVENT Event;
    ULONG Processes = 0;

    for (;;)
    {
        if (!WaitForDebugEvent(&Event, EVENT_TIMEOUT))
        {
            ok(0, "%s: no exit-process event of the child\n", What);
            return Processes;
        }
        switch (Event.dwDebugEventCode)
        {
        case CREATE_PROCESS_DEBUG_EVENT:
            Processes++;
            if (Event.u.CreateProcessInfo.hFile) CloseHandle(Event.u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            if (Event.u.LoadDll.hFile) CloseHandle(Event.u.LoadDll.hFile);
            break;
        default:
            break;
        }
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        if (Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT && Event.dwProcessId == ChildId)
            return Processes;
    }
}

static void TestChildInherit(const WCHAR *FileName, DWORD Flags, BOOL Attach, ULONG Expected, const char *What)
{
    WCHAR CommandLine[MAX_PATH + 96], ReadyName[64], GoName[64];
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    DEBUG_EVENT Event;
    HANDLE Ready, Go;
    ULONG Processes = 0;
    DWORD ExitCode = 0;

    StringCbPrintfW(ReadyName, sizeof(ReadyName), L"DebugChildInherit_r_%lu", GetCurrentProcessId());
    StringCbPrintfW(GoName, sizeof(GoName), L"DebugChildInherit_g_%lu", GetCurrentProcessId());
    Ready = CreateEventW(NULL, TRUE, FALSE, ReadyName);
    Go = CreateEventW(NULL, TRUE, !Attach, GoName);
    ok(Ready && Go, "%s: CreateEvent failed: %lu\n", What, GetLastError());
    if (!Ready || !Go) goto events;

    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" DebugChildInherit child %ls %ls",
                    FileName, ReadyName, GoName);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, Flags, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "%s: CreateProcess failed: %lu\n", What, GetLastError());
        goto events;
    }

    if (Attach)
    {
        ok(WaitForSingleObject(Ready, EVENT_TIMEOUT) == WAIT_OBJECT_0, "%s: the child did not start\n", What);
        if (!DebugActiveProcess(ProcessInfo.dwProcessId))
        {
            ok(0, "%s: DebugActiveProcess failed: %lu\n", What, GetLastError());
            SetEvent(Go);
            WaitForSingleObject(ProcessInfo.hProcess, EVENT_TIMEOUT);
            goto cleanup;
        }
        /* The attach events up to the break-in breakpoint */
        for (;;)
        {
            if (!WaitForDebugEvent(&Event, EVENT_TIMEOUT))
            {
                ok(0, "%s: no attach breakpoint\n", What);
                break;
            }
            if (Event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT)
            {
                Processes++;
                if (Event.u.CreateProcessInfo.hFile) CloseHandle(Event.u.CreateProcessInfo.hFile);
            }
            else if (Event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && Event.u.LoadDll.hFile)
            {
                CloseHandle(Event.u.LoadDll.hFile);
            }
            ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
            if (Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) break;
        }
        /* Now the child creates its own child */
        SetEvent(Go);
    }

    Processes += DebugLoop(ProcessInfo.dwProcessId, What);
    ok(Processes == Expected, "%s: %lu processes reported, expected %lu\n", What, Processes, Expected);
    ok(WaitForSingleObject(ProcessInfo.hProcess, EVENT_TIMEOUT) == WAIT_OBJECT_0, "%s: the child did not end\n", What);
    ok(GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode) && ExitCode == 0,
       "%s: child exit code %lx (1: its child could not be created or did not end)\n", What, ExitCode);

cleanup:
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
events:
    if (Ready) CloseHandle(Ready);
    if (Go) CloseHandle(Go);
}

/* The debuggee: signal, wait for the go, then create a child with no flags and wait for it */
static int Child(const char *ReadyName, const char *GoName)
{
    WCHAR FileName[MAX_PATH], CommandLine[MAX_PATH + 64];
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    HANDLE Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, ReadyName);
    HANDLE Go = OpenEventA(SYNCHRONIZE, FALSE, GoName);
    DWORD Wait;

    if (!Ready || !Go) return 1;
    SetEvent(Ready);
    if (WaitForSingleObject(Go, EVENT_TIMEOUT) != WAIT_OBJECT_0) return 1;
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" DebugChildInherit grandchild", FileName);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
        return 1;
    Wait = WaitForSingleObject(ProcessInfo.hProcess, EVENT_TIMEOUT);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return Wait == WAIT_OBJECT_0 ? 0 : 1;
}

START_TEST(DebugChildInherit)
{
    WCHAR FileName[MAX_PATH];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 3 && !strcmp(Argv[2], "grandchild"))
        ExitProcess(0);
    if (Argc >= 5 && !strcmp(Argv[2], "child"))
        ExitProcess(Child(Argv[3], Argv[4]));

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    TestChildInherit(FileName, DEBUG_PROCESS, FALSE, 2, "DEBUG_PROCESS");
    TestChildInherit(FileName, DEBUG_ONLY_THIS_PROCESS, FALSE, 1, "DEBUG_ONLY_THIS_PROCESS");
    TestChildInherit(FileName, DEBUG_PROCESS | DEBUG_ONLY_THIS_PROCESS, FALSE, 1, "both flags");
    TestChildInherit(FileName, 0, TRUE, 1, "DebugActiveProcess");
}
