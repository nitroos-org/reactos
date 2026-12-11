/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtQueryInformationJobObject(JobObjectBasicProcessIdList) of a 32-bit caller: the list has 4-byte ids
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef struct
{
    ULONG NumberOfAssignedProcesses;
    ULONG NumberOfProcessIdsInList;
    ULONG ProcessIdList[8];
} ID_LIST32;

static BOOL
StartChild(PROCESS_INFORMATION *Info)
{
    WCHAR CommandLine[] = L"cmd.exe /c pause";
    STARTUPINFOW Startup = { sizeof(Startup) };

    return CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &Startup, Info);
}

START_TEST(Wow64JobProcessIdList)
{
    NTSTATUS Status;
    HANDLE Job;
    ID_LIST32 List;
    ULONG Length;
    PROCESS_INFORMATION Child[2] = { { 0 } };
    ULONG Lengths[] = { 0, 4, 8, 11 };
    ULONG i;
    BOOL Found[2];

    Job = CreateJobObjectW(NULL, NULL);
    ok(Job != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (!Job)
        return;

    /* Lengths below the fixed part (two counts and one id) */
    for (i = 0; i < RTL_NUMBER_OF(Lengths); i++)
    {
        Length = 0x55555555;
        Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, &List, Lengths[i], &Length);
        ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);
    }

    /* A job without processes: the counts are zero, only they are returned */
    memset(&List, 0x55, sizeof(List));
    Length = 0x55555555;
    Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, &List, 12, &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(List.NumberOfAssignedProcesses, 0);
    ok_long(List.NumberOfProcessIdsInList, 0);
    ok_long(Length, 8);

    /* Pointers that cannot be used */
    Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, (PVOID)(ULONG_PTR)0x10, sizeof(List), &Length);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);
    Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, &List, sizeof(List), (PULONG)(ULONG_PTR)0x10);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);

    /* Two processes */
    ok(StartChild(&Child[0]), "CreateProcess failed with %lu\n", GetLastError());
    ok(StartChild(&Child[1]), "CreateProcess failed with %lu\n", GetLastError());
    if (Child[0].hProcess && Child[1].hProcess)
    {
        ok(AssignProcessToJobObject(Job, Child[0].hProcess), "assign failed with %lu\n", GetLastError());
        ok(AssignProcessToJobObject(Job, Child[1].hProcess), "assign failed with %lu\n", GetLastError());

        memset(&List, 0x55, sizeof(List));
        Length = 0x55555555;
        Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, &List, sizeof(List), &Length);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(List.NumberOfAssignedProcesses, 2);
        ok_long(List.NumberOfProcessIdsInList, 2);
        ok_long(Length, 8 + 2 * sizeof(ULONG));
        Found[0] = Found[1] = FALSE;
        for (i = 0; i < 2 && i < List.NumberOfProcessIdsInList; i++)
        {
            Found[0] |= List.ProcessIdList[i] == Child[0].dwProcessId;
            Found[1] |= List.ProcessIdList[i] == Child[1].dwProcessId;
        }
        ok(Found[0] && Found[1], "ids %lu %lu, expected %lu %lu\n", List.ProcessIdList[0], List.ProcessIdList[1],
           Child[0].dwProcessId, Child[1].dwProcessId);

        /* Room for one id only: the list is cut, the counts say how many there are */
        memset(&List, 0x55, sizeof(List));
        Length = 0x55555555;
        Status = NtQueryInformationJobObject(Job, JobObjectBasicProcessIdList, &List, 12, &Length);
        ok_hex(Status, STATUS_BUFFER_OVERFLOW);
        ok_long(List.NumberOfAssignedProcesses, 2);
        ok_long(List.NumberOfProcessIdsInList, 1);
        ok_long(Length, 12);
        ok(List.ProcessIdList[0] == Child[0].dwProcessId || List.ProcessIdList[0] == Child[1].dwProcessId,
           "id %lu\n", List.ProcessIdList[0]);
    }

    for (i = 0; i < 2; i++)
    {
        if (Child[i].hProcess)
        {
            TerminateProcess(Child[i].hProcess, 0);
            CloseHandle(Child[i].hThread);
            CloseHandle(Child[i].hProcess);
        }
    }
    CloseHandle(Job);
}
