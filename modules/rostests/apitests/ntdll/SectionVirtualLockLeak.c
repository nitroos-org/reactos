/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A page locked with VirtualLock in a view of a pagefile-backed section is released with the view
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Each cycle creates a section backed by the pagefile, maps a view, touches a few pages, locks them
   with VirtualLock and unmaps the view and closes the section without calling VirtualUnlock. Windows
   drops the lock when a page leaves the process; the available page count must come back.

   The count is the whole system's, and other processes move it by thousands of pages. So windows
   of cycles with and without VirtualLock take turns: what goes on steadily falls out of the
   difference of a pair, and the median of the pairs ignores the jumps. A lock that is not dropped
   keeps the locked pages of each cycle; half of that fails. */

#define CYCLES      100
#define ROUNDS      11
#define WARMUP      100
#define PAGES       16 /* Per cycle; the minimum working set still has room to lock them */

static VOID TouchPages(PVOID Base)
{
    ULONG i;

    for (i = 0; i < PAGES; i++)
        ((volatile UCHAR *)Base)[i * PAGE_SIZE] = 0x5A;
}

typedef enum _VARIANT
{
    PrivateLockedFree,
    LockedUnmapClose,
    LockedCloseUnmap,
    LockedUnlockUnmapClose,
} VARIANT;

static const char *VariantName[] =
{
    "private memory, locked, freed without VirtualUnlock (control)",
    "section view, locked, unmap then close",
    "section view, locked, close then unmap",
    "section view, locked, VirtualUnlock then unmap then close (control)",
};

static LONG_PTR AvailablePages(VOID)
{
    SYSTEM_PERFORMANCE_INFORMATION Info;
    NTSTATUS Status;

    Status = NtQuerySystemInformation(SystemPerformanceInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return NT_SUCCESS(Status) ? (LONG_PTR)Info.AvailablePages : 0;
}

/* Without Lock the cycle is the same, minus VirtualLock and VirtualUnlock */
static BOOLEAN Cycle(VARIANT Variant, BOOLEAN Lock)
{
    HANDLE Section;
    LARGE_INTEGER Size;
    PVOID Base = NULL;
    SIZE_T ViewSize = 0;
    NTSTATUS Status;

    if (Variant == PrivateLockedFree)
    {
        SIZE_T RegionSize = 16 << 20;

        Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &RegionSize,
                                         MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
        {
            ok(0, "NtAllocateVirtualMemory failed: 0x%lx\n", Status);
            return FALSE;
        }
        TouchPages(Base);
        if (Lock && !VirtualLock(Base, PAGES * PAGE_SIZE))
        {
            ok(0, "VirtualLock failed: %lu\n", GetLastError());
            RegionSize = 0;
            NtFreeVirtualMemory(NtCurrentProcess(), &Base, &RegionSize, MEM_RELEASE);
            return FALSE;
        }
        RegionSize = 0;
        NtFreeVirtualMemory(NtCurrentProcess(), &Base, &RegionSize, MEM_RELEASE);
        return TRUE;
    }

    /* The prototype PTEs of a section this size fill pages of their own, on every architecture */
    Size.QuadPart = 16 << 20;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &Size, PAGE_READWRITE,
                             SEC_COMMIT, NULL);
    if (!NT_SUCCESS(Status))
    {
        ok(0, "NtCreateSection failed: 0x%lx\n", Status);
        return FALSE;
    }

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &ViewSize,
                                ViewUnmap, 0, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        ok(0, "NtMapViewOfSection failed: 0x%lx\n", Status);
        NtClose(Section);
        return FALSE;
    }

    TouchPages(Base);
    if (Lock && !VirtualLock(Base, PAGES * PAGE_SIZE))
    {
        ok(0, "VirtualLock failed: %lu\n", GetLastError());
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
        NtClose(Section);
        return FALSE;
    }

    if (Lock && Variant == LockedUnlockUnmapClose)
        VirtualUnlock(Base, PAGES * PAGE_SIZE);

    if (Variant == LockedCloseUnmap)
    {
        NtClose(Section);
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
    }
    else
    {
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
        NtClose(Section);
    }

    return TRUE;
}

/* How far the available page count falls over one window of cycles */
static BOOLEAN Window(VARIANT Variant, BOOLEAN Lock, LONG_PTR *Lost)
{
    LONG_PTR Before;
    ULONG i;

    Sleep(10);
    Before = AvailablePages();
    for (i = 0; i < CYCLES; i++)
    {
        if (!Cycle(Variant, Lock))
            return FALSE;
    }
    *Lost = Before - AvailablePages();
    return TRUE;
}

static VOID TestVariant(VARIANT Variant)
{
    LONG_PTR Excess[ROUNDS], Unlocked, Locked, Value;
    ULONG Round, i;

    for (i = 0; i < WARMUP; i++)
    {
        if (!Cycle(Variant, TRUE))
            return;
    }

    for (Round = 0; Round < ROUNDS; Round++)
    {
        if (!Window(Variant, FALSE, &Unlocked) || !Window(Variant, TRUE, &Locked))
            return;

        /* Insert in order, for the median */
        Value = Locked - Unlocked;
        for (i = Round; i > 0 && Excess[i - 1] > Value; i--)
            Excess[i] = Excess[i - 1];
        Excess[i] = Value;
    }

    trace("%s: pages lost per %u locked cycles beyond unlocked ones: %ld .. %ld, median %ld\n", VariantName[Variant],
          CYCLES, (long)Excess[0], (long)Excess[ROUNDS - 1], (long)Excess[ROUNDS / 2]);
    ok(Excess[ROUNDS / 2] < CYCLES * PAGES / 2, "%s: median of %ld pages lost per %u cycles\n",
       VariantName[Variant], (long)Excess[ROUNDS / 2], CYCLES);
}

START_TEST(SectionVirtualLockLeak)
{
    TestVariant(PrivateLockedFree);
    TestVariant(LockedUnlockUnmapClose);
    TestVariant(LockedUnmapClose);
    TestVariant(LockedCloseUnmap);
}
