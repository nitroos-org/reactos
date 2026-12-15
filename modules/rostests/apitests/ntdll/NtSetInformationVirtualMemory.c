/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtSetInformationVirtualMemory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#ifdef _WIN64
#define KERNEL_TEST_PTR ((PVOID)0xFFFF800000000000ULL)
#else
#define KERNEL_TEST_PTR ((PVOID)0x80001000)
#endif

START_TEST(NtSetInformationVirtualMemory)
{
    NTSTATUS Status;
    PVOID Base = NULL;
    SIZE_T Size = 4 * PAGE_SIZE;
    MM_VM_RANGE_ENTRY Range;
    ULONG Flags = 0;
    HANDLE Event;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Range.VirtualAddress = Base;
    Range.NumberOfBytes = Size;

    /* A normal prefetch hint */
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Parameter checks, in the order of Windows 10 */
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 7, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 0, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_3);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, NULL, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_5);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, NULL, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_5);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_6);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, 8);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_6);
    Flags = 1;
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_5);
    Flags = 0;

    /* Classes other than prefetch are not supported; the size is checked per class */
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 3, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_NOT_SUPPORTED);

    /* Ranges */
    Range.NumberOfBytes = 0;
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_4);
    Range.VirtualAddress = (PVOID)(ULONG_PTR)-(LONG_PTR)PAGE_SIZE;
    Range.NumberOfBytes = 2 * PAGE_SIZE;
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_4);
    Range.VirtualAddress = KERNEL_TEST_PTR;
    Range.NumberOfBytes = PAGE_SIZE;
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_4);
    Range.VirtualAddress = Base;
    Range.NumberOfBytes = Size;

    /* Handles */
    Status = NtSetInformationVirtualMemory(NULL, 0, 1, &Range, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtSetInformationVirtualMemory(Event, 0, 1, &Range, &Flags, sizeof(Flags));
        ok_ntstatus(Status, STATUS_OBJECT_TYPE_MISMATCH);
        NtClose(Event);
    }

    /* Bad user pointers fail with an exception status, they do not crash */
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, NULL, &Flags, sizeof(Flags));
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, (PVOID)(ULONG_PTR)1, sizeof(Flags));
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    Status = NtSetInformationVirtualMemory(NtCurrentProcess(), 0, 1, &Range, KERNEL_TEST_PTR, sizeof(Flags));
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
}
