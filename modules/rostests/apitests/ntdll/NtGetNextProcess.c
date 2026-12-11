/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtGetNextProcess passing over a process the caller may not open
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "precomp.h"
#include <tlhelp32.h>

typedef NTSTATUS (NTAPI *PFN_NtGetNextProcess)(HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);

static ULONG
WalkProcesses(PFN_NtGetNextProcess pNtGetNextProcess, ACCESS_MASK Access, NTSTATUS *FinalStatus, BOOLEAN *SawSelf)
{
    HANDLE Current = NULL, Next;
    ULONG Count = 0;
    NTSTATUS Status;

    *SawSelf = FALSE;
    for (;;)
    {
        Next = NULL;
        Status = pNtGetNextProcess(Current, Access, 0, 0, &Next);
        if (!NT_SUCCESS(Status))
            break;
        Count++;
        if (GetProcessId(Next) == GetCurrentProcessId())
            *SawSelf = TRUE;
        if (Current)
            NtClose(Current);
        Current = Next;
        if (Count > 4096)
        {
            Status = STATUS_UNSUCCESSFUL;
            break;
        }
    }
    if (Current)
        NtClose(Current);
    *FinalStatus = Status;
    return Count;
}

START_TEST(NtGetNextProcess)
{
    PFN_NtGetNextProcess pNtGetNextProcess;
    NTSTATUS Status;
    BOOLEAN SawSelf;
    ULONG Count, Openable = 0, Total = 0;
    HANDLE Snap;
    PROCESSENTRY32W Entry;
    static const ACCESS_MASK Masks[] = { PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_VM_READ, PROCESS_ALL_ACCESS };
    ULONG i;

    pNtGetNextProcess = (PFN_NtGetNextProcess)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextProcess");
    if (!pNtGetNextProcess)
    {
        skip("NtGetNextProcess is not available\n");
        return;
    }

    /*
     * A process the caller cannot open with the asked access is passed over: the walk returns the
     * ones it can open and ends with STATUS_NO_MORE_ENTRIES, never with STATUS_ACCESS_DENIED.
     */
    for (i = 0; i < RTL_NUMBER_OF(Masks); i++)
    {
        Count = WalkProcesses(pNtGetNextProcess, Masks[i], &Status, &SawSelf);
        ok(Status == STATUS_NO_MORE_ENTRIES, "access 0x%lx: the walk ended with 0x%lx after %lu handles\n", Masks[i], Status, Count);
        /* the process id of a handle needs PROCESS_QUERY_LIMITED_INFORMATION, so the own process is only recognised then */
        if (Masks[i] != PROCESS_VM_READ)
            ok(SawSelf, "access 0x%lx: our own process was not returned (%lu handles)\n", Masks[i], Count);
    }

    /* the walk returns at least the processes OpenProcess opens with the same access (a process may exit meanwhile) */
    Count = WalkProcesses(pNtGetNextProcess, PROCESS_VM_READ, &Status, &SawSelf);
    Snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    Entry.dwSize = sizeof(Entry);
    if (Snap != INVALID_HANDLE_VALUE && Process32FirstW(Snap, &Entry))
    {
        do
        {
            HANDLE h = OpenProcess(PROCESS_VM_READ, FALSE, Entry.th32ProcessID);
            Total++;
            if (h)
            {
                Openable++;
                CloseHandle(h);
            }
        } while (Process32NextW(Snap, &Entry));
    }
    if (Snap != INVALID_HANDLE_VALUE)
        CloseHandle(Snap);
    ok(Count + 2 >= Openable, "the walk returned %lu handles, OpenProcess opens %lu of %lu\n", Count, Openable, Total);
}
