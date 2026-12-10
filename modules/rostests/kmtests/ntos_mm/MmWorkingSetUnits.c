/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite: the working set counters of a process are pages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * WorkingSetSize and PeakWorkingSetSize of the process MMSUPPORT are counted in pages, like
 * MinimumWorkingSetSize and MaximumWorkingSetSize; the process and system information classes
 * return them in bytes. The test runs in the context of the calling process: it reads the four
 * members of its own process and compares them with ProcessQuotaLimits and ProcessVmCounters,
 * then maps a view of a file into the process, reads some pages of it and checks that the
 * counter grows by that number of pages.
 *
 * The members are read through the structure layout of this tree. When the minimum and maximum
 * do not match ProcessQuotaLimits, the layout is not the one of the running kernel and the test
 * is skipped.
 */

#define WSU_TOUCH_PAGES 64
#define WSU_TRIES 20

/* The counter and the information class, read while the counter does not move */
static
BOOLEAN
WsuSample(
    _In_ PMMSUPPORT Vm,
    _Out_ PULONG Pages,
    _Out_ PULONG PeakPages,
    _Out_ PVM_COUNTERS Counters)
{
    ULONG Try, Before, After;
    NTSTATUS Status;

    for (Try = 0; Try < WSU_TRIES; Try++)
    {
        Before = *(volatile ULONG *)&Vm->WorkingSetSize;
        Status = ZwQueryInformationProcess(ZwCurrentProcess(), ProcessVmCounters, Counters, sizeof(*Counters), NULL);
        if (!NT_SUCCESS(Status))
        {
            ok_eq_hex(Status, STATUS_SUCCESS);
            return FALSE;
        }
        After = *(volatile ULONG *)&Vm->WorkingSetSize;
        if (Before == After)
        {
            *Pages = After;
            *PeakPages = *(volatile ULONG *)&Vm->PeakWorkingSetSize;
            return TRUE;
        }
    }
    trace("The working set kept changing during %u samples\n", WSU_TRIES);
    return FALSE;
}

START_TEST(MmWorkingSetUnits)
{
    UNICODE_STRING FileName = RTL_CONSTANT_STRING(L"\\SystemRoot\\system32\\ntoskrnl.exe");
    PEPROCESS Process = PsGetCurrentProcess();
    PMMSUPPORT Vm = &Process->Vm;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    QUOTA_LIMITS Limits;
    VM_COUNTERS Counters0, Counters1, Counters2;
    ULONG Pages0, Pages1, Pages2, Peak0, Peak1, Peak2, Touched = 0, i;
    HANDLE File = NULL, Section = NULL;
    PVOID Base = NULL;
    SIZE_T ViewSize = 0;
    NTSTATUS Status;
    volatile UCHAR Sink = 0;

    if (Process == PsInitialSystemProcess)
    {
        skip(FALSE, "The test needs a user process\n");
        return;
    }

    Status = ZwQueryInformationProcess(ZwCurrentProcess(), ProcessQuotaLimits, &Limits, sizeof(Limits), NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    trace("Vm %p: WorkingSetSize %lu Peak %lu Minimum %lu Maximum %lu; limits %Iu/%Iu bytes\n",
          Vm, Vm->WorkingSetSize, Vm->PeakWorkingSetSize, Vm->MinimumWorkingSetSize, Vm->MaximumWorkingSetSize,
          Limits.MinimumWorkingSetSize, Limits.MaximumWorkingSetSize);

    /* The minimum and maximum are pages: they also prove that the layout is the kernel's */
    if (((SIZE_T)Vm->MinimumWorkingSetSize << PAGE_SHIFT) != Limits.MinimumWorkingSetSize ||
        ((SIZE_T)Vm->MaximumWorkingSetSize << PAGE_SHIFT) != Limits.MaximumWorkingSetSize)
    {
        skip(FALSE, "MMSUPPORT layout differs from the running kernel\n");
        return;
    }

    /* The counters are pages, the information class gives bytes */
    if (!WsuSample(Vm, &Pages0, &Peak0, &Counters0))
        return;
    ok(Pages0 != 0, "The working set is empty\n");
    ok(Peak0 >= Pages0, "Peak %lu below the working set %lu\n", Peak0, Pages0);
    ok(Counters0.WorkingSetSize == ((SIZE_T)Pages0 << PAGE_SHIFT),
       "ProcessVmCounters WorkingSetSize %Iu, counter %lu: not the counter in bytes\n", Counters0.WorkingSetSize, Pages0);
    ok(Counters0.PeakWorkingSetSize == ((SIZE_T)Peak0 << PAGE_SHIFT),
       "ProcessVmCounters PeakWorkingSetSize %Iu, counter %lu: not the counter in bytes\n", Counters0.PeakWorkingSetSize, Peak0);

    /* A view of a file: each page read is one page more in the working set */
    InitializeObjectAttributes(&Attributes, &FileName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenFile(&File, GENERIC_READ | SYNCHRONIZE, &Attributes, &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateSection(&Section, SECTION_MAP_READ | SECTION_QUERY, &Attributes, NULL, PAGE_READONLY, SEC_COMMIT, File);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = ZwMapViewOfSection(Section, ZwCurrentProcess(), &Base, 0, 0, NULL, &ViewSize, ViewUnmap, 0, PAGE_READONLY);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    ok(ViewSize >= WSU_TOUCH_PAGES * PAGE_SIZE, "View of %Iu bytes is too small\n", ViewSize);

    if (!WsuSample(Vm, &Pages0, &Peak0, &Counters0))
        goto Cleanup;
    _SEH2_TRY
    {
        for (i = 0; (i < WSU_TOUCH_PAGES) && ((SIZE_T)i * PAGE_SIZE < ViewSize); i++)
        {
            Sink += ((volatile UCHAR *)Base)[(SIZE_T)i * PAGE_SIZE];
            Touched++;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(FALSE, "Exception 0x%lx reading the view\n", _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!WsuSample(Vm, &Pages1, &Peak1, &Counters1))
        goto Cleanup;
    trace("Read %lu pages: working set %lu -> %lu pages, %Iu -> %Iu bytes\n",
          Touched, Pages0, Pages1, Counters0.WorkingSetSize, Counters1.WorkingSetSize);

    /* The pager may take some of them back meanwhile; a few more may come from the process itself */
    ok(Pages1 >= Pages0 + Touched / 2 && Pages1 <= Pages0 + Touched + 8,
       "Reading %lu pages moved the counter from %lu to %lu\n", Touched, Pages0, Pages1);
    ok(Counters1.WorkingSetSize == ((SIZE_T)Pages1 << PAGE_SHIFT),
       "ProcessVmCounters WorkingSetSize %Iu, counter %lu\n", Counters1.WorkingSetSize, Pages1);
    ok(Peak1 >= Pages1, "Peak %lu below the working set %lu\n", Peak1, Pages1);
    ok(Counters1.PeakWorkingSetSize == ((SIZE_T)Peak1 << PAGE_SHIFT),
       "ProcessVmCounters PeakWorkingSetSize %Iu, counter %lu\n", Counters1.PeakWorkingSetSize, Peak1);

    /* Unmapping gives the pages back; the peak stays */
    Status = ZwUnmapViewOfSection(ZwCurrentProcess(), Base);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Base = NULL;
        if (WsuSample(Vm, &Pages2, &Peak2, &Counters2))
        {
            ok(Pages2 <= Pages1 - Touched / 2, "Unmapping moved the counter from %lu to %lu\n", Pages1, Pages2);
            ok(Peak2 >= Peak1, "Peak went down from %lu to %lu\n", Peak1, Peak2);
            ok(Counters2.WorkingSetSize == ((SIZE_T)Pages2 << PAGE_SHIFT),
               "ProcessVmCounters WorkingSetSize %Iu, counter %lu\n", Counters2.WorkingSetSize, Pages2);
        }
    }

Cleanup:
    if (Base)
        ZwUnmapViewOfSection(ZwCurrentProcess(), Base);
    if (Section)
        ZwClose(Section);
    if (File)
        ZwClose(File);
}
