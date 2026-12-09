/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PsExitCallback test, user-mode part: no user-mode callback from inside the exit of a thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The driver calls KeUserModeCallback from its thread notify routine for the GUI threads of a child
 * (psexitcallback_child.exe) that has a callback routine of its own:
 * - when a thread of the child creates a thread, in the creating thread: the call reaches the child's routine
 *   and comes back with its answer (the callback works in this process at all);
 * - when a thread of the child exits, from inside its exit, for a thread that ends itself and for a thread
 *   that another thread terminates: the call is refused with STATUS_THREAD_IS_TERMINATING and no user code
 *   runs. Code called back there could end the thread or its process once more, which the exit refuses, and
 *   then never get out of the exit.
 */

#include <kmt_test.h>
#include "PsExitCallback.h"

#define WAIT_MS 10000

static
VOID
RunChild(
    _In_ PCWSTR ChildPath)
{
    WCHAR CommandLine[MAX_PATH + 8];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    PSEXITCB_ARM Arm;
    PSEXITCB_RESULTS Results;
    DWORD Error, Length, Wait, ExitCode;
    ULONG i;

    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\"", ChildPath);
    if (!CreateProcessW(ChildPath, CommandLine, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcess(%ls) failed with %lu\n", ChildPath, GetLastError());
        return;
    }

    Arm.ProcessId = ProcessInfo.dwProcessId;
    Arm.SkipThreadId = ProcessInfo.dwThreadId;
    Length = 0;
    Error = KmtSendBufferToDriver(IOCTL_PSEXITCB_ARM, &Arm, sizeof(Arm), &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    ResumeThread(ProcessInfo.hThread);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, WAIT_MS);
    ok_eq_ulong(Wait, WAIT_OBJECT_0);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 0xdead);
        WaitForSingleObject(ProcessInfo.hProcess, WAIT_MS);
    }

    RtlZeroMemory(&Results, sizeof(Results));
    Length = sizeof(Results);
    Error = KmtSendBufferToDriver(IOCTL_PSEXITCB_RESULT, &Results, 0, &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    ok_eq_ulong(Length, (DWORD)sizeof(Results));

    /* In a thread that is not exiting the callback reaches the child */
    ok(Results.CreateCalls >= 2, "%lu calls from thread creation, expected 2\n", Results.CreateCalls);
    for (i = 0; i < min(Results.CreateCalls, PSEXITCB_MAX_CALLS); i++)
    {
        ok(Results.Create[i].Status == STATUS_SUCCESS, "create %lu (thread %lu): status 0x%lx\n",
           i, Results.Create[i].ThreadId, Results.Create[i].Status);
        ok(Results.Create[i].Answer == (Results.Create[i].Argument ^ PSEXITCB_XOR),
           "create %lu (thread %lu): answer 0x%lx, argument 0x%lx\n",
           i, Results.Create[i].ThreadId, Results.Create[i].Answer, Results.Create[i].Argument);
    }

    /* From inside the exit of a thread it is refused */
    ok(Results.ExitCalls >= 2, "%lu calls from thread exits, expected 2\n", Results.ExitCalls);
    for (i = 0; i < min(Results.ExitCalls, PSEXITCB_MAX_CALLS); i++)
    {
        ok(Results.Exit[i].Status == STATUS_THREAD_IS_TERMINATING, "exit %lu (thread %lu): status 0x%lx\n",
           i, Results.Exit[i].ThreadId, Results.Exit[i].Status);
        ok(Results.Exit[i].Answer == 0, "exit %lu (thread %lu): user code ran, answer 0x%lx\n",
           i, Results.Exit[i].ThreadId, Results.Exit[i].Answer);
    }

    /* The child counted the calls of its routine: only the ones from thread creation */
    ExitCode = 0xdeadbeef;
    ok(GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode), "GetExitCodeProcess failed with %lu\n", GetLastError());
    ok(ExitCode == Results.CreateCalls, "the child's routine ran %lu times, expected %lu\n",
       ExitCode, Results.CreateCalls);

    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(PsExitCallback)
{
    WCHAR Path[MAX_PATH];
    PWCHAR Name;
    DWORD Error;

    if (!GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path)) || !(Name = wcsrchr(Path, L'\\')))
        return;
    StringCchCopyW(Name + 1, RTL_NUMBER_OF(Path) - (Name + 1 - Path), L"psexitcallback_child.exe");
    if (skip(GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES, "%ls is not there\n", Path))
        return;

    Error = KmtLoadAndOpenDriver(L"PsExitCallback", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    RunChild(Path);

    KmtCloseDriver();
    KmtUnloadDriver();
}
