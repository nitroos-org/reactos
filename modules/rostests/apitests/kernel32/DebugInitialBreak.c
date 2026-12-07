/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test the loader's initial breakpoint as a debugger sees it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * A process created under a debugger takes a breakpoint in its loader before
 * its entry point. The Wine debugger test (kernel32_winetest debugger,
 * test_debug_children) expects it at an address other than DbgBreakPoint and,
 * when the debugger continues it with DBG_EXCEPTION_NOT_HANDLED, no further
 * exception event: the loader handles it and the process starts as usual.
 *
 * Before the fix the loader called DbgBreakPoint without a handler: passed as
 * not handled, the breakpoint came back as a second-chance exception, and a
 * debugger that continued that ran it again.
 */

#define EVENT_TIMEOUT   20000
#define CHILD_EXIT_CODE 0x7b

static PVOID pDbgBreakPoint;

/* Wait for the next event; DLL, thread and debug string events are continued here */
static BOOL NextEvent(DEBUG_EVENT *Event, DWORD Timeout)
{
    for (;;)
    {
        if (!WaitForDebugEvent(Event, Timeout))
            return FALSE;
        switch (Event->dwDebugEventCode)
        {
        case LOAD_DLL_DEBUG_EVENT:
            if (Event->u.LoadDll.hFile) CloseHandle(Event->u.LoadDll.hFile);
            break;
        case CREATE_PROCESS_DEBUG_EVENT:
            if (Event->u.CreateProcessInfo.hFile) CloseHandle(Event->u.CreateProcessInfo.hFile);
            break;
        case UNLOAD_DLL_DEBUG_EVENT:
        case OUTPUT_DEBUG_STRING_EVENT:
        case CREATE_THREAD_DEBUG_EVENT:
        case EXIT_THREAD_DEBUG_EVENT:
            break;
        default:
            return TRUE;
        }
        ContinueDebugEvent(Event->dwProcessId, Event->dwThreadId, DBG_CONTINUE);
    }
}

static void TestInitialBreak(const WCHAR *FileName, DWORD Continue, const char *What)
{
    WCHAR CommandLine[MAX_PATH + 64];
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    DEBUG_EVENT Event;
    BYTE Byte = 0;
    DWORD ExitCode = 0, Exceptions = 0;
    BOOL Got, Ended = FALSE;

    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" DebugInitialBreak child", FileName);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        ok(0, "%s: CreateProcess failed: %lu\n", What, GetLastError());
        return;
    }

    /* The first exception of the new process is the initial breakpoint */
    Got = NextEvent(&Event, EVENT_TIMEOUT);
    ok(Got, "%s: no initial breakpoint\n", What);
    if (!Got) goto kill;
    ok(Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT, "%s: event %lu, expected the initial breakpoint\n",
       What, Event.dwDebugEventCode);
    if (Event.dwDebugEventCode != EXCEPTION_DEBUG_EVENT)
    {
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        goto kill;
    }
    ok(Event.dwThreadId == ProcessInfo.dwThreadId, "%s: breakpoint in thread %lu, the initial thread is %lu\n",
       What, Event.dwThreadId, ProcessInfo.dwThreadId);
    ok(Event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT, "%s: exception %lx\n",
       What, Event.u.Exception.ExceptionRecord.ExceptionCode);
    ok(Event.u.Exception.dwFirstChance, "%s: the initial breakpoint is not a first chance\n", What);
    ok(Event.u.Exception.ExceptionRecord.ExceptionAddress != pDbgBreakPoint,
       "%s: the initial breakpoint is at DbgBreakPoint %p\n", What, pDbgBreakPoint);
    ok(ReadProcessMemory(ProcessInfo.hProcess, Event.u.Exception.ExceptionRecord.ExceptionAddress, &Byte, 1, NULL),
       "%s: ReadProcessMemory failed: %lu\n", What, GetLastError());
    ok(Byte == 0xcc, "%s: byte %02x at the initial breakpoint %p\n", What, Byte,
       Event.u.Exception.ExceptionRecord.ExceptionAddress);
    ok(ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, Continue),
       "%s: ContinueDebugEvent failed: %lu\n", What, GetLastError());

    /* Then no exception may come: the process runs to its own exit */
    while (NextEvent(&Event, EVENT_TIMEOUT))
    {
        if (Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT)
        {
            ExitCode = Event.u.ExitProcess.dwExitCode;
            ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
            Ended = TRUE;
            break;
        }
        if (Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
        {
            ok(0, "%s: exception %lx at %p (first chance %lu) after the initial breakpoint\n", What,
               Event.u.Exception.ExceptionRecord.ExceptionCode, Event.u.Exception.ExceptionRecord.ExceptionAddress,
               Event.u.Exception.dwFirstChance);
            ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
            /* Do not loop on a breakpoint that runs again */
            if (++Exceptions >= 3) break;
            continue;
        }
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
    }
    if (Ended)
    {
        ok(ExitCode == CHILD_EXIT_CODE, "%s: exit code %lx, expected %x\n", What, ExitCode, CHILD_EXIT_CODE);
        goto cleanup;
    }
    ok(Exceptions != 0, "%s: no exit-process event\n", What);

kill:
    /* End the debuggee and take its events up to its exit */
    TerminateProcess(ProcessInfo.hProcess, 1);
    while (NextEvent(&Event, EVENT_TIMEOUT))
    {
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, DBG_CONTINUE);
        if (Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
    }
    ok(Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT, "%s: no exit-process event after terminate\n", What);
cleanup:
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(DebugInitialBreak)
{
    WCHAR FileName[MAX_PATH];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 3 && !strcmp(Argv[2], "child"))
        ExitProcess(CHILD_EXIT_CODE);

    pDbgBreakPoint = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "DbgBreakPoint");
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    TestInitialBreak(FileName, DBG_CONTINUE, "continued");
    TestInitialBreak(FileName, DBG_EXCEPTION_NOT_HANDLED, "passed");
}
