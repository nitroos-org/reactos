/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-Mode Test Suite: contiguous and MDL range allocations under churn after boot
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

/*
 * After boot a freed page is pushed on the head of the free lists (global and colored) and the next
 * allocation takes it again. Contiguous blocks and MDL range allocations do not take pages from the head of a
 * list: they search the page database for a run or a range and unlink the pages from wherever they sit. This
 * test runs both under churn (blocks of many sizes allocated and freed in a shuffled order, every round
 * freeing part of them and allocating again at once, so freed pages are reused straight away) and checks that
 *  - every request that fits is served and a contiguous block is physically contiguous and below its limit,
 *  - no physical page is handed out twice while both owners hold it (a bit per page frame),
 *  - every page keeps the pattern its owner wrote (a page on a list while it is in use would be overwritten
 *    by a neighbour or by the zero page thread).
 * Checked builds also verify, in the zero page thread, that the counts of the colored free lists add up to the
 * global count: the test ends with a pause so that the thread runs on the settled lists.
 */
#define MAX_LIVE        48
#define ROUNDS          24
#define MAX_BLOCK_PAGES 16
#define MAX_MDL_PAGES   64

typedef struct _LIVE
{
    PVOID Block;        /* contiguous block, or NULL */
    PMDL Mdl;           /* MDL of an allocation, or NULL */
    ULONG Pages;
    ULONG Id;
} LIVE;

static ULONG Seed = 0x2545F491;

static
ULONG
Next(VOID)
{
    Seed = Seed * 1664525 + 1013904223;
    return Seed >> 8;
}

static
ULONG
PagePattern(ULONG Id, ULONG Page)
{
    return (Id * 0x9E3779B1) ^ (Page * 0x85EBCA6B) ^ 0xA5A5A5A5;
}

static
PUCHAR
MapMdl(PMDL Mdl)
{
    return MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
}

/* Write the pattern; returns FALSE when a mapping could not be made */
static
BOOLEAN
Fill(LIVE *Live)
{
    ULONG Page;
    PUCHAR Va = Live->Block;

    if (Live->Mdl)
    {
        Va = MapMdl(Live->Mdl);
        if (!Va)
            return FALSE;
    }
    for (Page = 0; Page < Live->Pages; Page++)
        *(volatile ULONG *)(Va + Page * PAGE_SIZE) = PagePattern(Live->Id, Page);
    if (Live->Mdl)
        MmUnmapLockedPages(Va, Live->Mdl);
    return TRUE;
}

/* Returns the number of pages that lost their pattern; -1 when a mapping could not be made */
static
LONG
Check(LIVE *Live)
{
    ULONG Page;
    LONG Bad = 0;
    PUCHAR Va = Live->Block;

    if (Live->Mdl)
    {
        Va = MapMdl(Live->Mdl);
        if (!Va)
            return -1;
    }
    for (Page = 0; Page < Live->Pages; Page++)
        if (*(volatile ULONG *)(Va + Page * PAGE_SIZE) != PagePattern(Live->Id, Page))
            Bad++;
    if (Live->Mdl)
        MmUnmapLockedPages(Va, Live->Mdl);
    return Bad;
}

START_TEST(MmFreeListChurn)
{
    PHYSICAL_ADDRESS Low, High, Boundary, Limit;
    SYSTEM_BASIC_INFORMATION Info;
    RTL_BITMAP Owned;
    PULONG BitmapBuffer;
    LIVE Live[MAX_LIVE];
    ULONG Round, i, Next_Id = 1, NumBits;
    ULONG ContigFailed = 0, MdlFailed = 0, ContigWrong = 0, Duplicates = 0, Corrupt = 0, Allocs = 0;
    LARGE_INTEGER Delay;

    if (!NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &Info, sizeof(Info), NULL)))
    {
        skip(FALSE, "no basic information\n");
        return;
    }
    NumBits = (ULONG)Info.HighestPhysicalPageNumber + 1;
    BitmapBuffer = ExAllocatePoolWithTag(NonPagedPool, ((NumBits + 31) / 32) * sizeof(ULONG), 'cFmM');
    if (!BitmapBuffer)
    {
        skip(FALSE, "no pool for the page bitmap\n");
        return;
    }
    RtlInitializeBitMap(&Owned, BitmapBuffer, NumBits);
    RtlClearAllBits(&Owned);
    RtlZeroMemory(Live, sizeof(Live));

    Low.QuadPart = 0;
    Limit.QuadPart = MAXULONG;          /* contiguous blocks below 4 GB */
    High.QuadPart = MAXLONGLONG;        /* MDL ranges anywhere */
    Boundary.QuadPart = 0;

    for (Round = 0; Round < ROUNDS; Round++)
    {
        /* every round: fill the free slots, then free a shuffled part of the slots and refill them at once */
        ULONG Pass;

        for (Pass = 0; Pass < 2; Pass++)
        {
            if (Pass == 1)
            {
                /* free about a third of the slots now (the draw may pick a slot twice): those pages are on the heads of the lists when the next requests come */
                for (i = 0; i < MAX_LIVE; i += 2)
                {
                    ULONG Slot = Next() % MAX_LIVE;
                    LIVE *L = &Live[Slot];
                    LONG Bad;
                    ULONG Page;

                    if (!L->Block && !L->Mdl)
                        continue;
                    if (L->Id)
                    {
                        Bad = Check(L);
                        if (Bad > 0)
                            Corrupt += Bad;
                    }
                    if (L->Block)
                    {
                        for (Page = 0; Page < L->Pages; Page++)
                            RtlClearBit(&Owned, (ULONG)(MmGetPhysicalAddress((PUCHAR)L->Block + Page * PAGE_SIZE).QuadPart >> PAGE_SHIFT));
                        MmFreeContiguousMemory(L->Block);
                    }
                    else
                    {
                        PPFN_NUMBER Pfns = MmGetMdlPfnArray(L->Mdl);

                        for (Page = 0; Page < L->Pages; Page++)
                            RtlClearBit(&Owned, (ULONG)Pfns[Page]);
                        MmFreePagesFromMdl(L->Mdl);
                        ExFreePool(L->Mdl);
                    }
                    RtlZeroMemory(L, sizeof(*L));
                }
            }

            for (i = 0; i < MAX_LIVE; i++)
            {
                LIVE *L = &Live[i];
                ULONG Page;

                if (L->Block || L->Mdl)
                    continue;
                L->Id = Next_Id++;
                if (Next() & 1)
                {
                    L->Pages = 1 + Next() % MAX_BLOCK_PAGES;
                    L->Block = MmAllocateContiguousMemory(L->Pages * PAGE_SIZE, Limit);
                    if (!L->Block)
                    {
                        ContigFailed++;
                        continue;
                    }
                    Allocs++;
                    {
                        PHYSICAL_ADDRESS Base = MmGetPhysicalAddress(L->Block);

                        if ((ULONGLONG)Base.QuadPart + L->Pages * PAGE_SIZE - 1 > MAXULONG)
                            ContigWrong++;
                        for (Page = 0; Page < L->Pages; Page++)
                        {
                            PHYSICAL_ADDRESS P = MmGetPhysicalAddress((PUCHAR)L->Block + Page * PAGE_SIZE);
                            ULONG Pfn = (ULONG)(P.QuadPart >> PAGE_SHIFT);

                            if (P.QuadPart != Base.QuadPart + (LONGLONG)Page * PAGE_SIZE)
                                ContigWrong++;
                            if (Pfn < NumBits)
                            {
                                if (RtlTestBit(&Owned, Pfn))
                                    Duplicates++;
                                RtlSetBit(&Owned, Pfn);
                            }
                        }
                    }
                }
                else
                {
                    PPFN_NUMBER Pfns;

                    L->Mdl = MmAllocatePagesForMdl(Low, High, Boundary, (SIZE_T)(1 + Next() % MAX_MDL_PAGES) * PAGE_SIZE);
                    if (!L->Mdl)
                    {
                        MdlFailed++;
                        continue;
                    }
                    Allocs++;
                    L->Pages = MmGetMdlByteCount(L->Mdl) / PAGE_SIZE;
                    Pfns = MmGetMdlPfnArray(L->Mdl);
                    for (Page = 0; Page < L->Pages; Page++)
                    {
                        if (Pfns[Page] < NumBits)
                        {
                            if (RtlTestBit(&Owned, (ULONG)Pfns[Page]))
                                Duplicates++;
                            RtlSetBit(&Owned, (ULONG)Pfns[Page]);
                        }
                    }
                }
                if (!Fill(L))
                {
                    /* no mapping (system PTEs short on 32-bit): the pages stay owned, unwritten and unchecked */
                    L->Id = 0;
                }
            }
        }

        /* check everything that is held, then keep going with the next round */
        for (i = 0; i < MAX_LIVE; i++)
        {
            LONG Bad;

            if (!Live[i].Id || (!Live[i].Block && !Live[i].Mdl))
                continue;
            Bad = Check(&Live[i]);
            if (Bad > 0)
                Corrupt += Bad;
        }
    }

    /* free the rest */
    for (i = 0; i < MAX_LIVE; i++)
    {
        LIVE *L = &Live[i];
        LONG Bad;

        if (!L->Block && !L->Mdl)
            continue;
        if (L->Id)
        {
            Bad = Check(L);
            if (Bad > 0)
                Corrupt += Bad;
        }
        if (L->Block)
            MmFreeContiguousMemory(L->Block);
        else
        {
            MmFreePagesFromMdl(L->Mdl);
            ExFreePool(L->Mdl);
        }
    }
    ExFreePoolWithTag(BitmapBuffer, 'cFmM');

    trace("%lu allocations in %d rounds, contiguous failures %lu, MDL failures %lu\n",
          Allocs, ROUNDS, ContigFailed, MdlFailed);
    ok(Allocs > 4 * MAX_LIVE,"only %lu allocations were served\n", Allocs);
    ok_eq_ulong(ContigWrong, 0);
    ok_eq_ulong(Duplicates, 0);
    ok_eq_ulong(Corrupt, 0);

    /* let the zero page thread see the settled lists (checked builds compare the colored counts with the total) */
    Delay.QuadPart = -30 * 1000 * 1000;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}
