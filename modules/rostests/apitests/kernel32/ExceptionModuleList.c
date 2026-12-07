/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A breakpoint in a process whose loader module list does not come back to its head is delivered
 *              to the process's handler, and the process can be ended
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * When a kernel debugger is enabled, the kernel pages in the debug and exception directories of the
 * process's modules before a user mode breakpoint (amd64), walking the loader's module list, which is
 * the process's memory. A child process points the head of that list at an entry that points at itself
 * and raises a breakpoint that a vectored handler continues: the breakpoint must reach the handler. Only
 * a boot with a kernel debugger enabled runs that walk; without one the test passes on any kernel.
 */

#include "precomp.h"
#include <ndk/pstypes.h>
#include <ndk/ldrtypes.h>

static volatile LONG ExcModBreakpoints;

static LONG CALLBACK ExcModHandler(PEXCEPTION_POINTERS Info)
{
    if (Info->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&ExcModBreakpoints);
#if defined(_M_AMD64)
    if (Info->ContextRecord->Rip == (ULONG_PTR)Info->ExceptionRecord->ExceptionAddress) Info->ContextRecord->Rip++;
#elif defined(_M_IX86)
    if (Info->ContextRecord->Eip == (ULONG_PTR)Info->ExceptionRecord->ExceptionAddress) Info->ContextRecord->Eip++;
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* The child: one thread, nothing loads or looks up a module while the list is changed */
static void ExcModChild(void)
{
    static LDR_DATA_TABLE_ENTRY Entry;
    PLIST_ENTRY Head = &NtCurrentTeb()->ProcessEnvironmentBlock->Ldr->InLoadOrderModuleList, First;
    PVOID Handler = AddVectoredExceptionHandler(1, ExcModHandler);

    if (!Handler) ExitProcess(2);
    Entry.InLoadOrderLinks.Flink = Entry.InLoadOrderLinks.Blink = &Entry.InLoadOrderLinks;
    First = Head->Flink;
    Head->Flink = &Entry.InLoadOrderLinks;
    DebugBreak();
    Head->Flink = First;
    RemoveVectoredExceptionHandler(Handler);
    ExitProcess(ExcModBreakpoints == 1 ? 0 : 3);
}

START_TEST(ExceptionModuleList)
{
    SYSTEM_KERNEL_DEBUGGER_INFORMATION Kd = { 0 };
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Path[MAX_PATH], CommandLine[MAX_PATH + 64];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);
    DWORD Wait, ExitCode = 0;
    NTSTATUS Status;

    if (Argc >= 3 && !strcmp(Argv[2], "child"))
    {
        ExcModChild();
        return;
    }

    Status = NtQuerySystemInformation(SystemKernelDebuggerInformation, &Kd, sizeof(Kd), NULL);
    trace("kernel debugger: status %08lx, enabled %u, not present %u (the kernel walks the list only when one is enabled)\n",
          Status, Kd.KernelDebuggerEnabled, Kd.KernelDebuggerNotPresent);

    if (!GetModuleFileNameA(NULL, Path, sizeof(Path)))
    {
        ok(0, "GetModuleFileNameA failed %lu\n", GetLastError());
        return;
    }
    StringCbPrintfA(CommandLine, sizeof(CommandLine), "\"%s\" ExceptionModuleList child", Path);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    Wait = WaitForSingleObject(Process.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the breakpoint was not delivered in 60 s (wait %lu)\n", Wait);
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(Process.hProcess, &ExitCode);
        ok(ExitCode == 0, "the child ended with %lu (0: the handler saw the breakpoint once)\n", ExitCode);
    }
    else
    {
        TerminateProcess(Process.hProcess, 1);
        ok(WaitForSingleObject(Process.hProcess, 30000) == WAIT_OBJECT_0, "the child could not be ended\n");
    }
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}
