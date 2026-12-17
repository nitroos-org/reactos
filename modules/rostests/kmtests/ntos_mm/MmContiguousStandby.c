/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite: contiguous allocations while private pages wait on standby (kernel part)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * Run by MmContiguousStandby_user.c after it put many private pages of its own on standby. First page
 * MDLs from a physical range (MmAllocatePagesForMdl with a low limit), then non-cached contiguous blocks
 * (no nonpaged pool attempt: the physical page search at once) until the search fails or a size limit
 * is reached; the first word of each page is written, then everything is freed. A page
 * taken from standby would be a page its process can still fault back: the user part checks its data.
 */
#define BLOCK_SIZE (64 * 1024)
#define MDL_CHUNK  (32 * 1024 * 1024)

static
ULONG
AvailablePages(VOID)
{
    SYSTEM_PERFORMANCE_INFORMATION Perf;

    if (!NT_SUCCESS(ZwQuerySystemInformation(SystemPerformanceInformation, &Perf, sizeof(Perf), NULL)))
        return 0;
    return Perf.AvailablePages;
}

START_TEST(MmContiguousStandby)
{
    ULONG Available;
    PHYSICAL_ADDRESS Low, High, Boundary;
    SYSTEM_BASIC_INFORMATION Info;
    PVOID *Blocks;
    ULONG Count = 0, Max, i, MdlCount;
    PMDL Mdls[64];
    PHYSICAL_ADDRESS MdlLow;

    Low.QuadPart = 0;
    High.QuadPart = MAXLONGLONG;
    Boundary.QuadPart = 0;
    if (!NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &Info, sizeof(Info), NULL)))
    {
        skip(FALSE, "no basic information\n");
        return;
    }
    /* 60 percent of the memory, at most 256 MB on every architecture: the test must end within the 30 s the
       user part waits for it on a checked build. On 32-bit the system PTEs can run out first, and the
       allocation must then fail (NULL), which ends the loop below like a lack of pages */
    Max = (ULONG)(((ULONGLONG)Info.NumberOfPhysicalPages * PAGE_SIZE / BLOCK_SIZE) * 6 / 10);
    Max = min(Max, (ULONG)(256 * 1024 * 1024 / BLOCK_SIZE));
    Blocks = ExAllocatePoolWithTag(NonPagedPool, Max * sizeof(PVOID), 'tSCM');
    if (!Blocks)
    {
        skip(FALSE, "no pool for %lu block pointers\n", Max);
        return;
    }
    /*
     * The physical-range search of MmAllocatePagesForMdl (a low limit of 1 MB): chunks of 32 MB, the first
     * word of each page written through a mapping, up to 35 percent of the physical memory (with the third the
     * user part holds and the blocks below, about 80 percent: the range reaches the standby pages and a
     * reserve stays free), kept until the end
     */
    MdlCount = 0;
    MdlLow.QuadPart = 1024 * 1024;
    while (MdlCount < RTL_NUMBER_OF(Mdls) &&
           (ULONGLONG)(MdlCount + 1) * MDL_CHUNK <= (ULONGLONG)Info.NumberOfPhysicalPages * PAGE_SIZE * 35 / 100)
    {
        PMDL Mdl = MmAllocatePagesForMdl(MdlLow, High, Boundary, MDL_CHUNK);
        PUCHAR Va;
        ULONG Bytes;

        if (!Mdl)
            break;
        Bytes = MmGetMdlByteCount(Mdl);
        Va = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
        if (Va)
        {
            for (i = 0; i < Bytes / PAGE_SIZE; i++)
                *(volatile ULONG_PTR *)(Va + i * PAGE_SIZE) = (ULONG_PTR)0xDDDDDDDDDDDDDDDDULL;
            MmUnmapLockedPages(Va, Mdl);
        }
        Mdls[MdlCount++] = Mdl;
        if (Bytes < MDL_CHUNK)
            break;
    }
    trace("%lu page MDLs from a physical range\n", MdlCount);
    DbgPrint("MmContiguousStandby: %lu page MDLs of up to 32 MB from a physical range\n", MdlCount);

    Available = AvailablePages();
    while (Count < Max)
    {
        PVOID Block = MmAllocateContiguousMemorySpecifyCache(BLOCK_SIZE, Low, High, Boundary, MmNonCached);
        if (!Block)
            break;
        /* The first word of each page: the one the user part checks first (non-cached writes are slow) */
        for (i = 0; i < BLOCK_SIZE / PAGE_SIZE; i++)
            *(volatile ULONG_PTR *)((PUCHAR)Block + i * PAGE_SIZE) = (ULONG_PTR)0xCCCCCCCCCCCCCCCCULL;
        Blocks[Count++] = Block;
    }
    trace("%lu contiguous blocks of 64 KB (at most %lu)\n", Count, Max);
    DbgPrint("MmContiguousStandby: %lu contiguous blocks of 64 KB (at most %lu)\n", Count, Max);
    /* With little memory left (a 256 MB guest after the page MDLs above and what earlier tests left) there may be
       no run of 16 free pages: the allocator then rightly answers NULL at once */
    if (Count == 0)
        skip(FALSE, "no contiguous run of %u KB in %lu available pages\n", BLOCK_SIZE / 1024, Available);
    else
        ok(Count > 0, "no contiguous block at all\n");
    for (i = 0; i < Count; i++)
        MmFreeContiguousMemorySpecifyCache(Blocks[i], BLOCK_SIZE, MmNonCached);
    for (i = 0; i < MdlCount; i++)
    {
        MmFreePagesFromMdl(Mdls[i]);
        ExFreePool(Mdls[i]);
    }
    ExFreePoolWithTag(Blocks, 'tSCM');
}
