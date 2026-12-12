/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IsProcessInJob asks for no more than PROCESS_QUERY_LIMITED_INFORMATION
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Rows measured on Windows 10: a handle to another process opened with PROCESS_QUERY_LIMITED_INFORMATION, with
 * PROCESS_QUERY_INFORMATION, or with both, answers IsProcessInJob(handle, NULL) with success, whether the process is in a
 * job or not; a handle opened with a right that is neither (PROCESS_VM_READ alone) is refused with ERROR_ACCESS_DENIED.
 */

#include "precomp.h"

static void CheckHandle(DWORD Pid, DWORD Access, PCSTR Name, BOOL ExpectedInJob)
{
    HANDLE Process = OpenProcess(Access, FALSE, Pid);
    BOOL InJob = !ExpectedInJob, Ret;
    DWORD Error;

    ok(Process != NULL, "%s: OpenProcess failed, %lu\n", Name, GetLastError());
    if (!Process) return;
    SetLastError(0xdeadbeef);
    Ret = IsProcessInJob(Process, NULL, &InJob);
    Error = GetLastError();
    ok(Ret, "%s: IsProcessInJob failed, %lu\n", Name, Error);
    if (Ret)
        ok(InJob == ExpectedInJob, "%s: in job %d, expected %d\n", Name, InJob, ExpectedInJob);
    CloseHandle(Process);
}

static void Child(BOOL InJob, PROCESS_INFORMATION *Pi)
{
    STARTUPINFOW Si = { sizeof(Si) };
    WCHAR Cmd[] = L"cmd.exe /c pause";
    HANDLE Job = NULL;
    BOOL Ret;

    if (InJob) Job = CreateJobObjectW(NULL, NULL);
    ok(!InJob || Job != NULL, "CreateJobObject failed, %lu\n", GetLastError());
    Ret = CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NEW_CONSOLE, NULL, NULL, &Si, Pi);
    ok(Ret, "CreateProcess failed, %lu\n", GetLastError());
    if (!Ret) { memset(Pi, 0, sizeof(*Pi)); return; }
    if (Job)
    {
        Ret = AssignProcessToJobObject(Job, Pi->hProcess);
        ok(Ret, "AssignProcessToJobObject failed, %lu\n", GetLastError());
    }
    /* the job handle stays open for the life of the test: closing it would not end the job's membership */
}

START_TEST(IsProcessInJobRights)
{
    PROCESS_INFORMATION Pi;
    HANDLE Process;
    BOOL InJob, Ret;
    int Round;

    for (Round = 0; Round < 2; Round++)
    {
        BOOL Expected = Round == 1;

        Child(Expected, &Pi);
        if (!Pi.hProcess) continue;
        CheckHandle(Pi.dwProcessId, PROCESS_QUERY_LIMITED_INFORMATION, "limited", Expected);
        CheckHandle(Pi.dwProcessId, PROCESS_QUERY_INFORMATION, "query", Expected);
        CheckHandle(Pi.dwProcessId, PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, "both", Expected);

        Process = OpenProcess(PROCESS_VM_READ, FALSE, Pi.dwProcessId);
        ok(Process != NULL, "OpenProcess(VM_READ) failed, %lu\n", GetLastError());
        if (Process)
        {
            SetLastError(0xdeadbeef);
            InJob = FALSE;
            Ret = IsProcessInJob(Process, NULL, &InJob);
            ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "VM_READ only: %d, error %lu\n", Ret, GetLastError());
            CloseHandle(Process);
        }
        TerminateProcess(Pi.hProcess, 0);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
    }
}
