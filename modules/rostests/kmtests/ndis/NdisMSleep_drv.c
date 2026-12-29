/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that NdisMSleep does not return before the interval has passed, kernel-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>
#include "NdisMSleep.h"

/* ndis.h does not go together with the headers of the test framework */
__declspec(dllimport)
VOID
NTAPI
NdisMSleep(
    _In_ ULONG MicrosecondsToSleep);

#define ITERATIONS 10
/* The performance counter is read before and after the call, not at the moments the wait begins and ends */
#define TOLERANCE_US 100

static
NTSTATUS
TestSleep(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    static const ULONG IntervalsUs[] = { 100, 1000, 10000, 20000, 50000, 500000 };
    LARGE_INTEGER Frequency, Start, End;
    LONGLONG Elapsed, Shortest;
    ULONG Index, Iteration, Early;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(ControlCode);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(InLength);
    UNREFERENCED_PARAMETER(OutLength);

    ok_irql(PASSIVE_LEVEL);
    for (Index = 0; Index < RTL_NUMBER_OF(IntervalsUs); Index++)
    {
        Early = 0;
        Shortest = MAXLONGLONG;
        for (Iteration = 0; Iteration < ITERATIONS; Iteration++)
        {
            /* Begin at different phases of the clock interval */
            KeStallExecutionProcessor(Iteration * 700);

            Start = KeQueryPerformanceCounter(&Frequency);
            NdisMSleep(IntervalsUs[Index]);
            End = KeQueryPerformanceCounter(NULL);

            Elapsed = (End.QuadPart - Start.QuadPart) * 1000000 / Frequency.QuadPart;
            if (Elapsed < Shortest)
                Shortest = Elapsed;
            if (Elapsed + TOLERANCE_US < (LONGLONG)IntervalsUs[Index])
                Early++;
        }
        trace("%lu us: shortest %I64d us\n", IntervalsUs[Index], Shortest);
        ok(Early == 0, "%lu of %d sleeps of %lu us ended early (shortest %I64d us)\n",
           Early, ITERATIONS, IntervalsUs[Index], Shortest);
    }
    ok_irql(PASSIVE_LEVEL);

    return STATUS_SUCCESS;
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    *DeviceName = L"NdisMSleep";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;

    KmtRegisterMessageHandler(IOCTL_TEST_SLEEP, NULL, TestSleep);
    return STATUS_SUCCESS;
}

VOID
TestUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
}
