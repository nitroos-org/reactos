/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A purge that meets a page being written goes on when the write is over
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A purge of a file's pages (the cache manager's CcPurgeCacheSection, which
 * a file system calls when a file is deleted or truncated and before a
 * non-cached write) waits for a page that another thread is writing to the
 * file: the page is held by the write until it is on the disk. That wait used
 * to be a sleep of one clock tick at a time, so the purge went on up to a
 * whole tick (10-16 ms) after the write had ended, although such a write takes
 * a fraction of that.
 *
 * The test maps a file into the calling process (no cache map: the flush and
 * the purge of the file go straight to the memory manager), dirties its pages
 * through the view and has a system thread flush them (CcFlushCache) while the
 * calling thread purges them (CcPurgeCacheSection), started a little later each
 * round so that it meets the flush at different points. In a round where the
 * purge started before the flush ended and ended after it, the purge waited
 * for the flush's writes: it must return soon after the flush did. The pages
 * stay mapped, so the purge keeps them and returns FALSE; what is checked is
 * only when it returns.
 */

#include <kmt_test.h>

#define TEST_PAGES      256
#define TEST_ROUNDS     160
#define MIN_OVERLAPS    8
/* A purge that waited for the flush returns within this much of it (a tick is 10-16 ms) */
#define MAX_MEDIAN_LAG_US 2000

static const UNICODE_STRING FileName = RTL_CONSTANT_STRING(L"\\SystemRoot\\kmtest-mmpurgewritewait.tmp");

typedef struct _FLUSH_CONTEXT
{
    PSECTION_OBJECT_POINTERS SectionObjectPointers;
    KEVENT Go;
    KEVENT Started;
    KEVENT Done;
    volatile BOOLEAN Quit;
    LARGE_INTEGER FlushEnd;
} FLUSH_CONTEXT, *PFLUSH_CONTEXT;

static
VOID
NTAPI
FlushThread(
    _In_ PVOID Parameter)
{
    PFLUSH_CONTEXT Context = Parameter;
    IO_STATUS_BLOCK IoStatus;

    for (;;)
    {
        KeWaitForSingleObject(&Context->Go, Executive, KernelMode, FALSE, NULL);
        if (Context->Quit)
            break;
        KeSetEvent(&Context->Started, IO_NO_INCREMENT, FALSE);
        CcFlushCache(Context->SectionObjectPointers, NULL, 0, &IoStatus);
        Context->FlushEnd = KeQueryPerformanceCounter(NULL);
        KeSetEvent(&Context->Done, IO_NO_INCREMENT, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
SortLags(
    _Inout_updates_(Count) LONGLONG *Lags,
    _In_ ULONG Count)
{
    ULONG i, j;

    for (i = 1; i < Count; i++)
    {
        LONGLONG Value = Lags[i];
        for (j = i; j > 0 && Lags[j - 1] > Value; j--)
            Lags[j] = Lags[j - 1];
        Lags[j] = Value;
    }
}

START_TEST(MmPurgeWriteWait)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE File = NULL, Section = NULL, Thread = NULL;
    PFILE_OBJECT FileObject = NULL;
    PVOID ThreadObject = NULL;
    PUCHAR View = NULL;
    SIZE_T ViewSize = 0;
    LARGE_INTEGER SectionSize, Frequency;
    PFLUSH_CONTEXT Context;
    LONGLONG *Lags;
    ULONG Round, Page, Overlaps = 0, Waited = 0;

    if (skip(KeNumberProcessors >= 2, "Needs two processors (the flush and the purge run at once)\n"))
        return;

    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Context), 'WPmK');
    Lags = ExAllocatePoolWithTag(NonPagedPool, TEST_ROUNDS * sizeof(LONGLONG), 'WPmK');
    if (skip(Context != NULL && Lags != NULL, "No memory\n"))
        goto Free;
    RtlZeroMemory(Context, sizeof(*Context));
    KeInitializeEvent(&Context->Go, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Context->Started, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Context->Done, SynchronizationEvent, FALSE);

    /* Non-cached handle: no cache map, so the flush and the purge are the memory manager's own */
    InitializeObjectAttributes(&Attributes, (PUNICODE_STRING)&FileName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_READ | GENERIC_WRITE | DELETE | SYNCHRONIZE, &Attributes, &IoStatus, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OVERWRITE_IF,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NO_INTERMEDIATE_BUFFERING |
                          FILE_DELETE_ON_CLOSE,
                          NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "Cannot create %wZ\n", &FileName))
        goto Free;

    {
        FILE_END_OF_FILE_INFORMATION Eof;
        Eof.EndOfFile.QuadPart = TEST_PAGES * PAGE_SIZE;
        Status = ZwSetInformationFile(File, &IoStatus, &Eof, sizeof(Eof), FileEndOfFileInformation);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (skip(NT_SUCCESS(Status), "Cannot size the file\n"))
            goto Close;
    }

    Status = ObReferenceObjectByHandle(File, 0, *IoFileObjectType, KernelMode, (PVOID *)&FileObject, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No file object\n"))
        goto Close;
    Context->SectionObjectPointers = FileObject->SectionObjectPointer;

    SectionSize.QuadPart = TEST_PAGES * PAGE_SIZE;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateSection(&Section, SECTION_ALL_ACCESS, &Attributes, &SectionSize, PAGE_READWRITE, SEC_COMMIT, File);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "Cannot create the section\n"))
        goto Close;

    /* A view in the calling process: its dirty bits are what the flush writes */
    Status = ZwMapViewOfSection(Section, ZwCurrentProcess(), (PVOID *)&View, 0, 0, NULL, &ViewSize, ViewUnmap, 0,
                                PAGE_READWRITE);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "Cannot map the section\n"))
        goto Close;
    if (skip(Context->SectionObjectPointers->SharedCacheMap == NULL, "The file is cached; the test needs it not to be\n"))
        goto Unmap;

    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, FlushThread, Context);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status), "No flush thread\n"))
        goto Unmap;
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObject, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);

    KeQueryPerformanceCounter(&Frequency);
    for (Round = 0; Round < TEST_ROUNDS; Round++)
    {
        LARGE_INTEGER PurgeStart, PurgeEnd;
        BOOLEAN Purged;

        /* Dirty every page through the view */
        _SEH2_TRY
        {
            for (Page = 0; Page < TEST_PAGES; Page++)
                View[Page * PAGE_SIZE + (Round % 64)] = (UCHAR)(Round + Page);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ok(FALSE, "Writing the view raised 0x%lx\n", _SEH2_GetExceptionCode());
            break;
        }
        _SEH2_END;

        /* The flush starts, the purge follows it after 0 to 3.1 ms */
        KeSetEvent(&Context->Go, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Context->Started, Executive, KernelMode, FALSE, NULL);
        KeStallExecutionProcessor((Round % 32) * 100);
        PurgeStart = KeQueryPerformanceCounter(NULL);
        Purged = CcPurgeCacheSection(Context->SectionObjectPointers, NULL, 0, FALSE);
        PurgeEnd = KeQueryPerformanceCounter(NULL);
        KeWaitForSingleObject(&Context->Done, Executive, KernelMode, FALSE, NULL);
        (void)Purged;

        /* Started while the flush wrote, and ended after it: it waited for the flush's writes */
        if (PurgeStart.QuadPart < Context->FlushEnd.QuadPart)
        {
            Overlaps++;
            if (PurgeEnd.QuadPart > Context->FlushEnd.QuadPart)
            {
                Lags[Waited++] = (PurgeEnd.QuadPart - Context->FlushEnd.QuadPart) * 1000000 / Frequency.QuadPart;
            }
        }
    }

    Context->Quit = TRUE;
    KeSetEvent(&Context->Go, IO_NO_INCREMENT, FALSE);
    if (ThreadObject)
    {
        KeWaitForSingleObject(ThreadObject, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ThreadObject);
    }
    ZwClose(Thread);

    trace("%lu rounds, %lu purges started during the flush, %lu of them waited for it\n", Round, Overlaps, Waited);
    if (!skip(Waited >= MIN_OVERLAPS, "Only %lu purges waited for the flush\n", Waited))
    {
        LONGLONG Median;

        SortLags(Lags, Waited);
        Median = Lags[Waited / 2];
        trace("Purge end after the flush end: min %I64d us, median %I64d us, max %I64d us\n",
              Lags[0], Median, Lags[Waited - 1]);
        ok(Median <= MAX_MEDIAN_LAG_US, "A purge that waited for the flush returned %I64d us after it (median of %lu)\n",
           Median, Waited);
    }

Unmap:
    ZwUnmapViewOfSection(ZwCurrentProcess(), View);
Close:
    if (Section)
        ZwClose(Section);
    if (FileObject)
        ObDereferenceObject(FileObject);
    if (File)
        ZwClose(File);
Free:
    if (Lags)
        ExFreePoolWithTag(Lags, 'WPmK');
    if (Context)
        ExFreePoolWithTag(Context, 'WPmK');
}
