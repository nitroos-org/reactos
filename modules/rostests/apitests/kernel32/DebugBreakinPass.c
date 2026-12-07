/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test that a break-in breakpoint passed back as not handled ends quietly
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A debugger that attaches to a running process (DebugActiveProcess) or
 * breaks into it (DebugBreakProcess) gets a new thread of the debuggee that
 * executes DbgBreakPoint (DbgUiRemoteBreakin). The Wine debugger test
 * (kernel32_winetest debugger, test_debug_children with pass_exception)
 * continues that breakpoint with DBG_EXCEPTION_NOT_HANDLED and then expects
 * no further exception event: the break-in thread handles it and exits.
 *
 * Before the fix the break-in thread had no handler: the breakpoint came back
 * as a second-chance exception, and continuing that ran the breakpoint again,
 * so a later DebugBreakProcess saw the old thread's breakpoint before (or
 * instead of) the new thread's.
 */

#define EVENT_TIMEOUT   20000
#define QUIET_TIMEOUT   1000

static PVOID pDbgBreakPoint;

/* Wait for the next event; DLL and debug string events are continued here */
static BOOL NextEvent(DEBUG_EVENT *Event, DWORD Timeout)
{
    for (;;)
    {
        if (!WaitForDebugEvent(Event, Timeout))
            return FALSE;
        if (Event->dwDebugEventCode == LOAD_DLL_DEBUG_EVENT)
        {
            if (Event->u.LoadDll.hFile) CloseHandle(Event->u.LoadDll.hFile);
        }
        else if (Event->dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT)
        {
            if (Event->u.CreateProcessInfo.hFile) CloseHandle(Event->u.CreateProcessInfo.hFile);
            return TRUE;
        }
        else if (Event->dwDebugEventCode != OUTPUT_DEBUG_STRING_EVENT &&
                 Event->dwDebugEventCode != UNLOAD_DLL_DEBUG_EVENT)
            return TRUE;
        ContinueDebugEvent(Event->dwProcessId, Event->dwThreadId, DBG_CONTINUE);
    }
}

/* Pass the break-in breakpoint back as not handled; then no exception may follow, only
   the break-in thread's exit (other events are continued) */
static void PassAndExpectQuiet(const DEBUG_EVENT *Breakpoint, const char *What)
{
    DEBUG_EVENT Event;
    BOOL Exited = FALSE;

    ok(ContinueDebugEvent(Breakpoint->dwProcessId, Breakpoint->dwThreadId, DBG_EXCEPTION_NOT_HANDLED),
       "%s: ContinueDebugEvent failed: %lu\n", What, GetLastError());
    while (NextEvent(&Event, QUIET_TIMEOUT))
    {
        if (Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
        {
            ok(0, "%s: exception %lx at %p in thread %lu (first chance %lu) after the breakpoint was passed\n", What,
               Event.u.Exception.ExceptionRecord.ExceptionCode, Event.u.Exception.ExceptionRecord.ExceptionAddress,
               Event.dwThreadId, Event.u.Exception.dwFirstChance);
        }
        else if (Event.dwDebugEventCode == EXIT_THREAD_DEBUG_EVENT && Event.dwThreadId == Breakpoint->dwThreadId)
        {
            Exited = TRUE;
        }
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
    }
    ok(Exited, "%s: no exit-thread event of the break-in thread %lu\n", What, Breakpoint->dwThreadId);
}

static void TestBreakinPass(const WCHAR *FileName)
{
    WCHAR CommandLine[MAX_PATH + 64], EventName[64];
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    DEBUG_EVENT Event;
    HANDLE Ready;
    DWORD NewThread = 0;
    BOOL Got;

    StringCbPrintfW(EventName, sizeof(EventName), L"DebugBreakinPass_%lu", GetCurrentProcessId());
    Ready = CreateEventW(NULL, TRUE, FALSE, EventName);
    ok(Ready != NULL, "CreateEvent failed: %lu\n", GetLastError());
    if (!Ready) return;
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" DebugBreakinPass child %ls", FileName, EventName);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        CloseHandle(Ready);
        return;
    }
    ok(WaitForSingleObject(Ready, EVENT_TIMEOUT) == WAIT_OBJECT_0, "the child did not start\n");

    /* Attach: the initial events, then the break-in thread's breakpoint */
    if (!DebugActiveProcess(ProcessInfo.dwProcessId))
    {
        ok(0, "DebugActiveProcess failed: %lu\n", GetLastError());
        goto cleanup;
    }
    for (;;)
    {
        Got = NextEvent(&Event, EVENT_TIMEOUT);
        ok(Got, "no attach breakpoint\n");
        if (!Got) goto kill;
        if (Event.dwDebugEventCode == CREATE_THREAD_DEBUG_EVENT) NewThread = Event.dwThreadId;
        if (Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) break;
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
    }
    ok(Event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT, "attach: exception %lx\n",
       Event.u.Exception.ExceptionRecord.ExceptionCode);
    ok(Event.dwThreadId == NewThread, "attach: breakpoint in thread %lu, the last new thread is %lu\n",
       Event.dwThreadId, NewThread);
    ok(Event.u.Exception.ExceptionRecord.ExceptionAddress == pDbgBreakPoint, "attach: breakpoint at %p, DbgBreakPoint %p\n",
       Event.u.Exception.ExceptionRecord.ExceptionAddress, pDbgBreakPoint);
    PassAndExpectQuiet(&Event, "attach");

    /* Break in: a new thread, then its breakpoint, and nothing from an older thread */
    ok(DebugBreakProcess(ProcessInfo.hProcess), "DebugBreakProcess failed: %lu\n", GetLastError());
    Got = NextEvent(&Event, EVENT_TIMEOUT);
    ok(Got && Event.dwDebugEventCode == CREATE_THREAD_DEBUG_EVENT, "break-in: first event %lu, expected a new thread\n",
       Got ? Event.dwDebugEventCode : 0);
    if (!Got) goto kill;
    if (Event.dwDebugEventCode == CREATE_THREAD_DEBUG_EVENT)
    {
        NewThread = Event.dwThreadId;
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        Got = NextEvent(&Event, EVENT_TIMEOUT);
        if (!Got) { ok(0, "break-in: no breakpoint\n"); goto kill; }
    }
    ok(Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT, "break-in: event %lu, expected the breakpoint\n",
       Event.dwDebugEventCode);
    if (Event.dwDebugEventCode != EXCEPTION_DEBUG_EVENT)
    {
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        goto kill;
    }
    ok(Event.dwThreadId == NewThread, "break-in: breakpoint in thread %lu, the new thread is %lu\n",
       Event.dwThreadId, NewThread);
    ok(Event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT, "break-in: exception %lx\n",
       Event.u.Exception.ExceptionRecord.ExceptionCode);
    ok(Event.u.Exception.ExceptionRecord.ExceptionAddress == pDbgBreakPoint, "break-in: breakpoint at %p, DbgBreakPoint %p\n",
       Event.u.Exception.ExceptionRecord.ExceptionAddress, pDbgBreakPoint);
    PassAndExpectQuiet(&Event, "break-in");

kill:
    /* End the debuggee and take its events up to its exit */
    TerminateProcess(ProcessInfo.hProcess, 1);
    while (NextEvent(&Event, EVENT_TIMEOUT))
    {
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        if (Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
    }
    ok(Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT, "no exit-process event\n");
cleanup:
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    CloseHandle(Ready);
}

START_TEST(DebugBreakinPass)
{
    WCHAR FileName[MAX_PATH];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 4 && !strcmp(Argv[2], "child"))
    {
        HANDLE Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, Argv[3]);
        if (Ready) SetEvent(Ready);
        Sleep(60000);
        ExitProcess(0);
    }
    pDbgBreakPoint = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "DbgBreakPoint");
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    TestBreakinPass(FileName);
}
