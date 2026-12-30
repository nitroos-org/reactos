/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ProcessDebugObjectHandle gives a handle of its own and keeps no other reference to the debug object
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static ULONG
PointerCount(HANDLE Object)
{
    OBJECT_BASIC_INFORMATION Info;
    NTSTATUS Status;

    RtlZeroMemory(&Info, sizeof(Info));
    Status = NtQueryObject(Object, ObjectBasicInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return Info.PointerCount;
}

START_TEST(NtQueryInformationProcess_DebugObject)
{
    WCHAR FileName[MAX_PATH];
    PROCESS_INFORMATION Process;
    STARTUPINFOW StartupInfo;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Debug, Queried;
    ULONG Before, i;
    NTSTATUS Status;

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &Process))
    {
        skip("no child process, error %lu\n", GetLastError());
        return;
    }

    Queried = (HANDLE)(ULONG_PTR)1;
    Status = NtQueryInformationProcess(Process.hProcess, ProcessDebugObjectHandle, &Queried, sizeof(Queried), NULL);
    ok_ntstatus(Status, STATUS_PORT_NOT_SET);
    ok(Queried == NULL, "a handle %p without a debug object\n", Queried);

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtCreateDebugObject(&Debug, DEBUG_OBJECT_ALL_ACCESS, &ObjectAttributes, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtDebugActiveProcess(Process.hProcess, Debug);
        ok_ntstatus(Status, STATUS_SUCCESS);

        Before = PointerCount(Debug);
        for (i = 0; i < 20; i++)
        {
            Queried = NULL;
            Status = NtQueryInformationProcess(Process.hProcess, ProcessDebugObjectHandle,
                                               &Queried, sizeof(Queried), NULL);
            if (!NT_SUCCESS(Status) || Queried == NULL || !NT_SUCCESS(NtClose(Queried)))
                break;
        }
        ok(i == 20, "query %lu failed, Status = 0x%lx, handle %p\n", i, Status, Queried);

        /* Newer versions of Windows count references they keep ahead for a handle: only the own count is exact */
        if (is_reactos())
            ok_eq_ulong(PointerCount(Debug), Before);

        Status = NtRemoveProcessDebug(Process.hProcess, Debug);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtClose(Debug);
    }

    TerminateProcess(Process.hProcess, 0);
    WaitForSingleObject(Process.hProcess, 10000);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}
