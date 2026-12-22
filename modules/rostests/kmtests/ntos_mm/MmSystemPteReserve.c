/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite: a high-priority MDL mapping succeeds when the system PTEs are gone
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * MmMapLockedPagesSpecifyCache documents HighPagePriority as "must not fail unless the system is
 * completely out of resources" (the paging path). The test takes every free system PTE with
 * MmAllocateMappingAddress (pieces of 3 PTEs and up, so free pieces of 1-2 PTEs can stay), then:
 * - a 16-page mapping with NormalPagePriority fails;
 * - the same mapping with HighPagePriority succeeds, and a Normal one still fails after it;
 * - a High mapping of 65 pages (a 256 KB transfer that does not start on a page boundary) succeeds;
 * - High mappings given back are usable again at once (64 rounds), and a reserve slot given back
 *   shows the pages of the next mapping placed there, not the old ones (bits cleared, TB flushed);
 * - a High mapping of 1024 pages fails: one request cannot take the reserve.
 * Then everything is given back, and the free count must be back within SLACK_PTES.
 * The PTEs are held only for the few checks above. While they are held, other threads cannot
 * create threads or GUI threads or map I/O space: run the test on an idle system, with nothing
 * else starting threads. PTEs that other processors give back meanwhile are taken again before
 * each check of an empty pool and before each round of the slot check; a normal mapping that still
 * succeeds after that is reported, not counted as a failure, and a 1024-page high mapping counts
 * as a failure only if a normal one of the same size fails right after it.
 */
#define HOLD_MAX    16384
#define SLACK_PTES  64
#define POOL_TAG    'rPSM'

static PVOID *Held;
static ULONG HeldCount;

static
ULONG
FreeSystemPtes(VOID)
{
    SYSTEM_PERFORMANCE_INFORMATION Perf;

    if (!NT_SUCCESS(ZwQuerySystemInformation(SystemPerformanceInformation, &Perf, sizeof(Perf), NULL)))
        return 0;
    return Perf.FreeSystemPtes;
}

/* Take free system PTEs in pieces of 65536, 4096, 256, 16 and 1 pages; FALSE if the array filled up */
static
BOOLEAN
HoldAllSystemPtes(VOID)
{
    static const ULONG Pages[] = { 65536, 4096, 256, 16, 1 };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Pages); i++)
    {
        for (;;)
        {
            PVOID Va;

            if (HeldCount == HOLD_MAX)
                return FALSE;
            Va = MmAllocateMappingAddress((SIZE_T)Pages[i] * PAGE_SIZE, POOL_TAG);
            if (!Va)
                break;
            Held[HeldCount++] = Va;
        }
    }
    return TRUE;
}

static
VOID
ReleaseAllSystemPtes(VOID)
{
    while (HeldCount != 0)
        MmFreeMappingAddress(Held[--HeldCount], POOL_TAG);
}

static
PMDL
AllocateMdl(
    _In_ ULONG PageCount,
    _In_ ULONG ByteOffset)
{
    PHYSICAL_ADDRESS Low, High, Skip;
    PMDL Mdl;

    Low.QuadPart = 0;
    High.QuadPart = -1;
    Skip.QuadPart = 0;
    Mdl = MmAllocatePagesForMdl(Low, High, Skip, (SIZE_T)PageCount * PAGE_SIZE);
    if (Mdl && (MmGetMdlByteCount(Mdl) != PageCount * PAGE_SIZE))
    {
        MmFreePagesFromMdl(Mdl);
        ExFreePoolWithTag(Mdl, 0);
        return NULL;
    }
    if (Mdl && ByteOffset)
    {
        /* A buffer of PageCount - 1 pages that starts ByteOffset into the first page spans PageCount pages */
        Mdl->ByteOffset = ByteOffset;
        Mdl->ByteCount = (PageCount - 1) * PAGE_SIZE;
    }
    return Mdl;
}

static
VOID
FreeMdl(
    _In_opt_ PMDL Mdl,
    _In_ ULONG PageCount)
{
    if (!Mdl)
        return;
    Mdl->ByteOffset = 0;
    Mdl->ByteCount = PageCount * PAGE_SIZE;
    MmFreePagesFromMdl(Mdl);
    ExFreePoolWithTag(Mdl, 0);
}

static
PVOID
Map(
    _In_ PMDL Mdl,
    _In_ ULONG Priority)
{
    return MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmCached, NULL, FALSE, Priority);
}

START_TEST(MmSystemPteReserve)
{
    PMDL Mdl16, Mdl65, Mdl1024, MdlB;
    PVOID Va, VaHigh, VaHigh65;
    ULONG Before, After, Try, Round, HighOk, Page;
    BOOLEAN Held16 = FALSE, Reused = FALSE;

    Before = FreeSystemPtes();
    if (skip(Before != 0, "this kernel does not report free system PTEs\n"))
        return;

    Held = ExAllocatePoolWithTag(NonPagedPool, HOLD_MAX * sizeof(PVOID), POOL_TAG);
    Mdl16 = AllocateMdl(16, 0);
    Mdl65 = AllocateMdl(65, 0x200);
    Mdl1024 = AllocateMdl(1024, 0);
    MdlB = AllocateMdl(16, 0);
    if (skip(Held && Mdl16 && Mdl65 && Mdl1024 && MdlB, "no memory for the test\n"))
        goto Cleanup;

    /* MdlB's pages carry their own pattern, written while the pool still has PTEs */
    Va = Map(MdlB, NormalPagePriority);
    if (skip(Va != NULL, "cannot map the second buffer\n"))
        goto Cleanup;
    for (Page = 0; Page < 16; Page++)
        *(PULONG)((PUCHAR)Va + Page * PAGE_SIZE) = 0x42420000 + Page;
    MmUnmapLockedPages(Va, MdlB);
    ok_eq_ulong(ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(Mdl65), MmGetMdlByteCount(Mdl65)), 65UL);

    /* Hold every free PTE; another thread can give some back meanwhile, so take them again before each try */
    for (Try = 0; Try < 8; Try++)
    {
        if (!HoldAllSystemPtes())
            break;
        Va = Map(Mdl16, NormalPagePriority);
        if (!Va)
        {
            Held16 = TRUE;
            break;
        }
        MmUnmapLockedPages(Va, Mdl16);
    }
    if (skip(Held16, "could not take every system PTE (%lu pieces held)\n", HeldCount))
        goto Cleanup;

    /* The pool is empty: a high-priority mapping still succeeds, and does not refill the pool */
    VaHigh = Map(Mdl16, HighPagePriority);
    ok(VaHigh != NULL, "16-page HighPagePriority mapping failed with no system PTEs left\n");
    if (VaHigh)
    {
        ok(MmIsAddressValid(VaHigh), "mapping %p not valid\n", VaHigh);
        ok(MmIsAddressValid((PUCHAR)VaHigh + 15 * PAGE_SIZE), "last page of mapping %p not valid\n", VaHigh);
        *(volatile ULONG *)((PUCHAR)VaHigh + 15 * PAGE_SIZE) = 0x52455345;
        ok_eq_ulong(*(volatile ULONG *)((PUCHAR)VaHigh + 15 * PAGE_SIZE), 0x52455345UL);
    }

    VaHigh65 = Map(Mdl65, HighPagePriority);
    ok(VaHigh65 != NULL, "65-page HighPagePriority mapping (256 KB, unaligned) failed\n");

    /* A normal request sees the empty pool as before (MdlB: Mdl16 is still mapped) */
    (void)HoldAllSystemPtes();
    Va = Map(MdlB, NormalPagePriority);
    if (Va)
    {
        trace("16-page NormalPagePriority mapping succeeded after the high ones (PTEs given back meanwhile?)\n");
        MmUnmapLockedPages(Va, MdlB);
    }

    /* One request cannot take the reserve. A success counts only if a normal mapping of the same size
       fails right after it, so the PTEs came from the reserve and not from what another processor
       gave back to the pool meanwhile; otherwise take them again and retry */
    for (Try = 0; Try < 8; Try++)
    {
        PVOID Normal;

        (void)HoldAllSystemPtes();
        Va = Map(Mdl1024, HighPagePriority);
        if (!Va)
            break;
        MmUnmapLockedPages(Va, Mdl1024);
        Normal = Map(Mdl1024, NormalPagePriority);
        if (!Normal)
            break;
        MmUnmapLockedPages(Normal, Mdl1024);
        trace("1024-page mapping served by the pool on try %lu (PTEs given back meanwhile?)\n", Try);
    }
    if (Try < 8)
        ok(Va == NULL, "1024-page HighPagePriority mapping succeeded with no system PTEs left (%p)\n", Va);
    else
        skip(FALSE, "the pool kept getting PTEs back; the 1024-page check was not made\n");

    if (VaHigh65)
        MmUnmapLockedPages(VaHigh65, Mdl65);
    if (VaHigh)
        MmUnmapLockedPages(VaHigh, Mdl16);

    /* What a high mapping gives back is usable again at once */
    for (Round = 0, HighOk = 0; Round < 64; Round++)
    {
        Va = Map(Mdl65, HighPagePriority);
        if (!Va)
            break;
        HighOk++;
        MmUnmapLockedPages(Va, Mdl65);
    }
    ok_eq_ulong(HighOk, 64UL);

    /* A slot given back shows the next mapping's pages: map Mdl16, write, unmap, then map MdlB until it
       covers some of the same addresses (the reserve hands out slots in turn, so one pass over the
       reserve gets there) and read MdlB's pattern in each page that overlaps */
    (void)HoldAllSystemPtes();
    VaHigh = Map(Mdl16, HighPagePriority);
    ok(VaHigh != NULL, "16-page HighPagePriority mapping failed\n");
    if (VaHigh)
    {
        for (Page = 0; Page < 16; Page++)
            *(volatile ULONG *)((PUCHAR)VaHigh + Page * PAGE_SIZE) = 0x41410000 + Page;
        MmUnmapLockedPages(VaHigh, Mdl16);

        for (Round = 0; Round < 1024 && !Reused; Round++)
        {
            /* PTEs given back to the pool meanwhile would serve the mapping outside the reserve */
            if (!HoldAllSystemPtes())
                break;
            Va = Map(MdlB, HighPagePriority);
            if (!Va)
                break;
            for (Page = 0; Page < 16; Page++)
            {
                PUCHAR Address = (PUCHAR)Va + Page * PAGE_SIZE;

                if ((Address >= (PUCHAR)VaHigh) && (Address < (PUCHAR)VaHigh + 16 * PAGE_SIZE))
                {
                    Reused = TRUE;
                    ok_eq_ulong(*(volatile ULONG *)Address, 0x42420000UL + Page);
                }
            }
            MmUnmapLockedPages(Va, MdlB);
        }
        ok(Reused, "the reserve slot was not handed out again in %lu rounds\n", Round);
    }

Cleanup:
    if (Held)
    {
        ReleaseAllSystemPtes();
        ExFreePoolWithTag(Held, POOL_TAG);
    }
    FreeMdl(Mdl1024, 1024);
    FreeMdl(Mdl65, 65);
    FreeMdl(Mdl16, 16);
    FreeMdl(MdlB, 16);

    After = FreeSystemPtes();
    trace("free system PTEs %lu -> %lu\n", Before, After);
    ok((LONG)Before - (LONG)After <= SLACK_PTES, "lost %ld system PTEs\n", (LONG)Before - (LONG)After);
}
