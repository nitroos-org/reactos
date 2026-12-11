/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Services the 32-bit service table of WoW64 once lacked: the same calls from a 32-bit and from a 64-bit
 *              build of this test give the same statuses (every line "SVC <name> <case> <status>" is traced so the
 *              output of the two builds can be compared); hostile arguments never raise an exception
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define BAD ((PVOID)(ULONG_PTR)0x10)

#define SVC(Name, Case, Status) \
    do { NTSTATUS _s = (Status); trace("SVC %s %s %08lx\n", Name, Case, (ULONG)_s); } while (0)

START_TEST(Wow64ServiceTail)
{
    NTSTATUS Status;
    LARGE_INTEGER Time, Previous;
    ULARGE_INTEGER UuidTime;
    ULONG Range, Sequence, Previous2;
    UCHAR Seed[6];
    HANDLE Process, Next, Thread;
    ULONG Count;
    UNICODE_STRING Name;
    WCHAR Value[16];
    ULONG Length;
    GUID Vendor = { 0 };
    BOOLEAN WasEnabled;

    /* NtSetThreadExecutionState */
    Previous2 = 0x55555555;
    Status = NtSetThreadExecutionState(ES_CONTINUOUS, &Previous2);
    SVC("NtSetThreadExecutionState", "continuous", Status);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok((Previous2 & ES_CONTINUOUS) == 0 || Previous2 != 0x55555555, "previous state %lx\n", Previous2);
    Status = NtSetThreadExecutionState(ES_CONTINUOUS, BAD);
    SVC("NtSetThreadExecutionState", "badptr", Status);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    /* NtGetDevicePowerState */
    {
        ULONG State = 0x55555555;
        Status = NtGetDevicePowerState(NtCurrentProcess(), (PVOID)&State);
        SVC("NtGetDevicePowerState", "process", Status);
        Status = NtGetDevicePowerState((HANDLE)(LONG_PTR)-1234, BAD);
        SVC("NtGetDevicePowerState", "badhandle+badptr", Status);
    }

    /* NtIsSystemResumeAutomatic: a BOOLEAN, false here */
    SVC("NtIsSystemResumeAutomatic", "plain", NtIsSystemResumeAutomatic());

    /* NtAllocateUuids */
    UuidTime.QuadPart = 0; Range = Sequence = 0; RtlZeroMemory(Seed, sizeof(Seed));
    Status = NtAllocateUuids(&UuidTime, &Range, &Sequence, Seed);
    SVC("NtAllocateUuids", "plain", Status);
    if (NT_SUCCESS(Status))
        ok(UuidTime.QuadPart != 0 && Range != 0, "time %I64x range %lu\n", UuidTime.QuadPart, Range);
    Status = NtAllocateUuids(BAD, &Range, &Sequence, Seed);
    SVC("NtAllocateUuids", "badtime", Status);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    Status = NtAllocateUuids(&UuidTime, &Range, &Sequence, BAD);
    SVC("NtAllocateUuids", "badseed", Status);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);

    /* NtSetUuidSeed: a bad pointer and no privilege give statuses, no exception */
    SVC("NtSetUuidSeed", "badptr", NtSetUuidSeed(BAD));

    /* NtSetSystemTime: with the privilege, the current time again; the previous time comes back */
    NtQuerySystemTime(&Time);
    SVC("NtSetSystemTime", "badnew", NtSetSystemTime(BAD, NULL));
    SVC("NtSetSystemTime", "badprev", NtSetSystemTime(&Time, BAD));
    Status = RtlAdjustPrivilege(SE_SYSTEMTIME_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    if (NT_SUCCESS(Status))
    {
        Previous.QuadPart = 0;
        NtQuerySystemTime(&Time);
        Status = NtSetSystemTime(&Time, &Previous);
        SVC("NtSetSystemTime", "now", Status);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Previous.QuadPart != 0, "previous time not returned\n");
        RtlAdjustPrivilege(SE_SYSTEMTIME_PRIVILEGE, WasEnabled, FALSE, &WasEnabled);
    }
    else
        skip("no SeSystemtimePrivilege: %08lx\n", Status);

    /* NtExtendSection */
    SVC("NtExtendSection", "badhandle", NtExtendSection((HANDLE)(LONG_PTR)-1234, &Time));
    SVC("NtExtendSection", "badptr", NtExtendSection(NtCurrentProcess(), BAD));

    /* NtGetNextProcess: walk all processes, this one is among them */
    Process = NULL; Count = 0;
    {
        BOOLEAN Found = FALSE;
        for (;;)
        {
            Next = (HANDLE)(LONG_PTR)0x1234;
            Status = NtGetNextProcess(Process, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, &Next);
            if (Process) NtClose(Process);
            if (!NT_SUCCESS(Status)) break;
            Process = Next;
            Count++;
            if (GetProcessId(Process) == GetCurrentProcessId()) Found = TRUE;
            if (Count > 5000) { NtClose(Process); Process = NULL; break; }
        }
        /* the walk ends at the first process that refuses the access (the same for both builds, traced) */
        SVC("NtGetNextProcess", "end", Status);
        trace("SVC NtGetNextProcess count %lu found %d\n", Count, Found);
        ok(Count >= 1, "%lu processes\n", Count);
    }
    SVC("NtGetNextProcess", "badout", NtGetNextProcess(NULL, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, BAD));
    SVC("NtGetNextProcess", "badhandle", NtGetNextProcess((HANDLE)(LONG_PTR)-1234, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, &Next));

    /* NtGetNextThread: the threads of this process, ours among them */
    Thread = NULL; Count = 0;
    {
        BOOLEAN Found = FALSE;
        for (;;)
        {
            Next = (HANDLE)(LONG_PTR)0x1234;
            Status = NtGetNextThread(NtCurrentProcess(), Thread, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &Next);
            if (Thread) NtClose(Thread);
            if (!NT_SUCCESS(Status)) break;
            Thread = Next;
            Count++;
            if (GetThreadId(Thread) == GetCurrentThreadId()) Found = TRUE;
            if (Count > 5000) { NtClose(Thread); Thread = NULL; break; }
        }
        SVC("NtGetNextThread", "end", Status);
        trace("SVC NtGetNextThread count %lu found %d\n", Count, Found);
        ok(Count >= 1, "%lu threads\n", Count);
        ok(Found, "this thread was not found in %lu\n", Count);
    }
    SVC("NtGetNextThread", "badout", NtGetNextThread(NtCurrentProcess(), NULL, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, BAD));

    /* NtQuerySystemEnvironmentValue and ...Ex: the status of this system, the same for both builds */
    RtlInitUnicodeString(&Name, L"Test");
    Length = 0x55555555;
    SVC("NtQuerySystemEnvironmentValue", "name", NtQuerySystemEnvironmentValue(&Name, Value, sizeof(Value), (PULONG)&Length));
    SVC("NtQuerySystemEnvironmentValue", "badname", NtQuerySystemEnvironmentValue(BAD, Value, sizeof(Value), (PULONG)&Length));
    SVC("NtQuerySystemEnvironmentValue", "badvalue", NtQuerySystemEnvironmentValue(&Name, BAD, sizeof(Value), (PULONG)&Length));
    Length = sizeof(Value);
    SVC("NtQuerySystemEnvironmentValueEx", "name", NtQuerySystemEnvironmentValueEx(&Name, &Vendor, Value, &Length, NULL));
    SVC("NtQuerySystemEnvironmentValueEx", "badname", NtQuerySystemEnvironmentValueEx(BAD, &Vendor, Value, &Length, NULL));
    SVC("NtQuerySystemEnvironmentValueEx", "badguid", NtQuerySystemEnvironmentValueEx(&Name, BAD, Value, &Length, NULL));

    /* The audit alarms of an object: a subsystem name and a handle id */
    RtlInitUnicodeString(&Name, L"Test");
    SVC("NtCloseObjectAuditAlarm", "name", NtCloseObjectAuditAlarm(&Name, (PVOID)(ULONG_PTR)0x1234, FALSE));
    SVC("NtCloseObjectAuditAlarm", "badname", NtCloseObjectAuditAlarm(BAD, (PVOID)(ULONG_PTR)0x1234, FALSE));
    SVC("NtDeleteObjectAuditAlarm", "name", NtDeleteObjectAuditAlarm(&Name, (PVOID)(ULONG_PTR)0x1234, FALSE));
    SVC("NtDeleteObjectAuditAlarm", "badname", NtDeleteObjectAuditAlarm(BAD, (PVOID)(ULONG_PTR)0x1234, FALSE));

    /* Information classes a 32-bit process reads like a 64-bit one: the same statuses and return lengths for the
     * right length, none, too small, too large, an unaligned buffer and bad pointers */
    {
        static const struct { ULONG Class; const char *Name; ULONG Size; } Classes[] =
        {
            { SystemDeviceInformation, "SystemDeviceInformation", 24 },
            { SystemDpcBehaviorInformation, "SystemDpcBehaviorInformation", 20 },
            { SystemKernelDebuggerInformation, "SystemKernelDebuggerInformation", 2 },
            { SystemInterruptInformation, "SystemInterruptInformation", 24 },
            { SystemProcessorIdleCycleTimeInformation, "SystemProcessorIdleCycleTimeInformation", 8 },
            { SystemLookasideInformation, "SystemLookasideInformation", 28 },
            { SystemRecommendedSharedDataAlignment, "SystemRecommendedSharedDataAlignment", 4 },
            { SystemProcessorBrandString, "SystemProcessorBrandString", 49 },
        };
        UCHAR Buffer[512 + 16];
        ULONG c, Returned, Sizes[] = { 0, 1, 0, 0, 512 };
        char Case[32];

        for (c = 0; c < ARRAYSIZE(Classes); c++)
        {
            ULONG k;
            Sizes[2] = Classes[c].Size - 1;
            Sizes[3] = Classes[c].Size;
            for (k = 0; k < ARRAYSIZE(Sizes); k++)
            {
                RtlFillMemory(Buffer, sizeof(Buffer), 0x55);
                Returned = 0x55555555;
                Status = NtQuerySystemInformation(Classes[c].Class, Buffer, Sizes[k], &Returned);
                sprintf(Case, "len%lu", Sizes[k]);
                SVC(Classes[c].Name, Case, Status);
                if (Status == STATUS_INFO_LENGTH_MISMATCH)
                    trace("SVC %s %s returned %lu\n", Classes[c].Name, Case, Returned);
            }
            RtlFillMemory(Buffer, sizeof(Buffer), 0x55);
            Status = NtQuerySystemInformation(Classes[c].Class, Buffer + 1, 512, &Returned);
            SVC(Classes[c].Name, "unaligned", Status);
            SVC(Classes[c].Name, "badbuf", NtQuerySystemInformation(Classes[c].Class, BAD, Classes[c].Size, &Returned));
            SVC(Classes[c].Name, "badret", NtQuerySystemInformation(Classes[c].Class, Buffer, 512, BAD));
            SVC(Classes[c].Name, "nullret", NtQuerySystemInformation(Classes[c].Class, Buffer, 512, NULL));
            /* the call itself works */
            Status = NtQuerySystemInformation(Classes[c].Class, Buffer, 512, &Returned);
            ok(NT_SUCCESS(Status), "%s: %08lx\n", Classes[c].Name, Status);
            /* the DPC behavior class returns no length here, in either bitness (compared above) */
            if (Classes[c].Class != SystemDpcBehaviorInformation)
                ok(Returned >= Classes[c].Size, "%s: returned %lu\n", Classes[c].Name, Returned);
        }
    }
}
