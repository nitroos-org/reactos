/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The last close of a debug object releases, or ends, every process it debugs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CHILDREN    2
#define CHILD_EXIT  17

static
BOOL
StartChild(PPROCESS_INFORMATION Process)
{
    WCHAR FileName[MAX_PATH], CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" NtCloseDebugObject child", FileName);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    return CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, Process);
}

static
BOOL
HasDebugPort(HANDLE Process)
{
    DWORD_PTR Port = 0;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(Process, ProcessDebugPort, &Port, sizeof(Port), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return Port != 0;
}

static
void
TestClose(ULONG Flags)
{
    PROCESS_INFORMATION Child[CHILDREN];
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Debug, Second;
    NTSTATUS Status;
    DWORD Wait, Code;
    ULONG Count, i;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtCreateDebugObject(&Debug, DEBUG_OBJECT_ALL_ACCESS, &ObjectAttributes, Flags);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ok(DuplicateHandle(GetCurrentProcess(), Debug, GetCurrentProcess(), &Second, 0, FALSE, DUPLICATE_SAME_ACCESS),
       "no second handle, error %lu\n", GetLastError());

    for (Count = 0; Count < CHILDREN; Count++)
    {
        if (!StartChild(&Child[Count]))
        {
            ok(0, "no child process, error %lu\n", GetLastError());
            break;
        }
        Status = NtDebugActiveProcess(Child[Count].hProcess, Debug);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    /* Not the last handle: nothing happens */
    NtClose(Second);
    for (i = 0; i < Count; i++)
        ok(HasDebugPort(Child[i].hProcess), "flags %lu, child %lu: no debug port\n", Flags, i);

    Status = NtClose(Debug);
    ok_ntstatus(Status, STATUS_SUCCESS);

    for (i = 0; i < Count; i++)
    {
        if (Flags & DBGK_KILL_PROCESS_ON_EXIT)
        {
            Wait = WaitForSingleObject(Child[i].hProcess, 10000);
            ok(Wait == WAIT_OBJECT_0, "child %lu goes on, wait %lu\n", i, Wait);
            Code = 0;
            GetExitCodeProcess(Child[i].hProcess, &Code);
            ok(Code != CHILD_EXIT, "child %lu ended by itself\n", i);
            trace("child %lu: exit code 0x%lx\n", i, Code);
        }
        else
        {
            Wait = WaitForSingleObject(Child[i].hProcess, 300);
            ok(Wait == WAIT_TIMEOUT, "child %lu ended, wait %lu\n", i, Wait);
            ok(!HasDebugPort(Child[i].hProcess), "child %lu still has a debug port\n", i);

            /* Released: it runs to its end without a debugger */
            ResumeThread(Child[i].hThread);
            Wait = WaitForSingleObject(Child[i].hProcess, 10000);
            ok(Wait == WAIT_OBJECT_0, "child %lu does not end, wait %lu\n", i, Wait);
            Code = 0;
            GetExitCodeProcess(Child[i].hProcess, &Code);
            ok(Code == CHILD_EXIT, "child %lu: exit code 0x%lx\n", i, Code);
        }
        TerminateProcess(Child[i].hProcess, 0);
        CloseHandle(Child[i].hThread);
        CloseHandle(Child[i].hProcess);
    }
}

START_TEST(NtCloseDebugObject)
{
    char **Argv;

    if (winetest_get_mainargs(&Argv) >= 3)
        ExitProcess(CHILD_EXIT);

    TestClose(0);
    TestClose(DBGK_KILL_PROCESS_ON_EXIT);
}
