/*
 * Copyright (C) 1998-2005 ReactOS Team (and the authors from the programmers section)
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 *
 *
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/mm/marea.c
 * PURPOSE:         Implements memory areas
 *
 * PROGRAMMERS:     Rex Jolliff
 *                  David Welch
 *                  Eric Kohl
 *                  Philip Susi
 *                  Casper Hornstrup
 *                  Eric Kohl
 *                  Ge van Geldorp
 *                  Royce Mitchell III
 *                  Aleksey Bragin
 *                  Jason Filby
 *                  Thomas Weidenmueller
 *                  Gunnar Andre' Dalsnes
 *                  Mike Nordell
 *                  Alex Ionescu
 *                  Filip Navara
 *                  Herve Poussineau
 *                  Steven Edwards
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <cache/section/newmm.h>
#include <debug.h>

#include "ARM3/miarm.h"

/* Pages of a system view released per TB flush; under KxFlushIndividualGlobalPagesMaximum, so the flush stays ranged */
#define MM_SYSTEM_VIEW_FLUSH_PAGES 64

MEMORY_AREA MiStaticMemoryAreas[MI_STATIC_MEMORY_AREAS];
ULONG MiStaticMemoryAreaCount;

MM_AVL_TABLE MiRosKernelVadRoot;
BOOLEAN MiRosKernelVadRootInitialized;

/* FUNCTIONS *****************************************************************/

PMEMORY_AREA
NTAPI
MmLocateMemoryAreaByAddress(
    PMMSUPPORT AddressSpace,
    PVOID Address)
{
    /* Do it the simple way */
    return MmLocateMemoryAreaByRegion(AddressSpace, Address, 1);
}

PMEMORY_AREA
NTAPI
MmLocateMemoryAreaByRegion(
    PMMSUPPORT AddressSpace,
    PVOID Address_,
    ULONG_PTR Length)
{
    ULONG_PTR StartVpn = (ULONG_PTR)Address_ / PAGE_SIZE;
    ULONG_PTR EndVpn = ((ULONG_PTR)Address_ + Length - 1) / PAGE_SIZE;
    PEPROCESS Process;
    PMM_AVL_TABLE Table;
    PMMADDRESS_NODE Node;
    PMEMORY_AREA MemoryArea;
    TABLE_SEARCH_RESULT Result;
    PMMVAD_LONG Vad;

    Process = MmGetAddressSpaceOwner(AddressSpace);
    Table = (Process != NULL) ? &Process->VadRoot : &MiRosKernelVadRoot;

    Result = MiCheckForConflictingNode(StartVpn, EndVpn, Table, &Node);
    if (Result != TableFoundNode)
    {
        return NULL;
    }

    Vad = (PMMVAD_LONG)Node;
    if (!MI_IS_MEMORY_AREA_VAD(Vad))
    {
        /* This is an ARM3 VAD, we don't return it. */
        return NULL;
    }
    else
    {
        MemoryArea = (PMEMORY_AREA)Node;
    }

    ASSERT(MemoryArea != NULL);
    return MemoryArea;
}

BOOLEAN
NTAPI
MmIsAddressRangeFree(
    _In_ PMMSUPPORT AddressSpace,
    _In_ PVOID Address,
    _In_ ULONG_PTR Length)
{
    ULONG_PTR StartVpn = (ULONG_PTR)Address / PAGE_SIZE;
    ULONG_PTR EndVpn = ((ULONG_PTR)Address + Length - 1) / PAGE_SIZE;
    PEPROCESS Process;
    PMM_AVL_TABLE Table;
    PMMADDRESS_NODE Node;
    TABLE_SEARCH_RESULT Result;

    Process = MmGetAddressSpaceOwner(AddressSpace);
    Table = (Process != NULL) ? &Process->VadRoot : &MiRosKernelVadRoot;

    Result = MiCheckForConflictingNode(StartVpn, EndVpn, Table, &Node);

    return (Result != TableFoundNode);
}

VOID
NTAPI
MiInsertVad(IN PMMVAD Vad,
            IN PMM_AVL_TABLE VadRoot);

ULONG
NTAPI
MiMakeProtectionMask(
    IN ULONG Protect
);


static VOID
MmInsertMemoryArea(
    PMMSUPPORT AddressSpace,
    PMEMORY_AREA marea,
    ULONG Protect)
{
    PEPROCESS Process = MmGetAddressSpaceOwner(AddressSpace);

    marea->VadNode.u.VadFlags.Protection = MiMakeProtectionMask(Protect);

    /* Build a lame VAD if this is a user-space allocation */
    if (marea->VadNode.EndingVpn + 1 < (ULONG_PTR)MmSystemRangeStart >> PAGE_SHIFT)
    {
        ASSERT(Process != NULL);
        if (marea->Type != MEMORY_AREA_OWNED_BY_ARM3)
        {
#ifdef NEWCC
            ASSERT(marea->Type == MEMORY_AREA_SECTION_VIEW || marea->Type == MEMORY_AREA_CACHE);
#else
            ASSERT(marea->Type == MEMORY_AREA_SECTION_VIEW);
#endif

            /* Insert the VAD */
            MiLockProcessWorkingSetUnsafe(PsGetCurrentProcess(), PsGetCurrentThread());
            MiInsertVad(&marea->VadNode, &Process->VadRoot);
            MiUnlockProcessWorkingSetUnsafe(PsGetCurrentProcess(), PsGetCurrentThread());
        }
    }
    else
    {
        ASSERT(Process == NULL);

        if (!MiRosKernelVadRootInitialized)
        {
            MiRosKernelVadRoot.BalancedRoot.u1.Parent = &MiRosKernelVadRoot.BalancedRoot;
            MiRosKernelVadRoot.Unused = 1;
            MiRosKernelVadRootInitialized = TRUE;
        }

        /* Insert the VAD */
        MiLockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);
        MiInsertVad(&marea->VadNode, &MiRosKernelVadRoot);
        MiUnlockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);
    }
}

/* A gap of Length bytes with its first byte at or above LowestAddress and its last at or below HighestAddress */
PVOID NTAPI
MmFindGapInRangeEx(
    PMMSUPPORT AddressSpace,
    ULONG_PTR Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown,
    ULONG_PTR LowestAddress,
    ULONG_PTR HighestAddress)
{
    PEPROCESS Process;
    PMM_AVL_TABLE VadRoot;
    TABLE_SEARCH_RESULT Result;
    PMMADDRESS_NODE Parent;
    ULONG_PTR StartingAddress = 0;

    Process = MmGetAddressSpaceOwner(AddressSpace);
    VadRoot = Process ? &Process->VadRoot : &MiRosKernelVadRoot;
    if (!Length || Length - 1 > HighestAddress ||
        (Process && (HighestAddress < (ULONG_PTR)MM_LOWEST_USER_ADDRESS ||
                     Length - 1 > HighestAddress - (ULONG_PTR)MM_LOWEST_USER_ADDRESS)))
        return NULL;
    if (TopDown)
    {
        /* Find an address top-down */
        Result = MiFindEmptyAddressRangeDownTree(Length,
                                                 HighestAddress,
                                                 Granularity,
                                                 VadRoot,
                                                 &StartingAddress,
                                                 &Parent);
    }
    else
    {
        Result = MiFindEmptyAddressRangeInTreeEx(Length,
                                                 LowestAddress,
                                                 Granularity,
                                                 VadRoot,
                                                 &Parent,
                                                 &StartingAddress);
    }

    /* Length - 1 <= HighestAddress was checked above; repeated so that the subtraction can never wrap */
    if (Result == TableFoundNode || Length - 1 > HighestAddress ||
        StartingAddress > HighestAddress - (Length - 1) || StartingAddress < LowestAddress)
    {
        return NULL;
    }

    return (PVOID)StartingAddress;
}

PVOID NTAPI
MmFindGapInRange(
    PMMSUPPORT AddressSpace,
    ULONG_PTR Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown,
    ULONG_PTR HighestAddress)
{
    return MmFindGapInRangeEx(AddressSpace, Length, Granularity, TopDown, 0, HighestAddress);
}

PVOID NTAPI
MmFindGap(
    PMMSUPPORT AddressSpace,
    ULONG_PTR Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown)
{
    ULONG_PTR HighestAddress = MmGetAddressSpaceOwner(AddressSpace) ?
                              (ULONG_PTR)MM_HIGHEST_VAD_ADDRESS : MAXULONG_PTR;
    return MmFindGapInRange(AddressSpace, Length, Granularity, TopDown, HighestAddress);
}

VOID
NTAPI
MiRemoveNode(IN PMMADDRESS_NODE Node,
             IN PMM_AVL_TABLE Table);


#if (_MI_PAGING_LEVELS == 4)
/*
 * RosMm memory areas in system space (Cc's VACB views, MmMapViewInSystemSpace)
 * take the first free gap of the kernel address space, above KUSER_SHARED_DATA.
 * Their page tables are made on demand by the page fault handler when
 * MmCreateVirtualMapping writes a PTE, but only under a valid page directory
 * pointer (PPE), and nothing but the loader's KUSER_SHARED_DATA mapping makes
 * one there: once views went past the first 1 GB of that range, which plenty
 * of RAM makes Cc do, the next mapping took bugcheck 0x50. Make the PPEs an
 * area needs valid when it is created, as paged pool expansion does for its
 * page tables. The page directories stay for good, like those of the pools.
 */
static
BOOLEAN
MiMakeSystemPpesValid(
    _In_ PVOID Address,
    _In_ ULONG_PTR Length)
{
    PMMPDE PointerPpe, LastPpe;
    MMPDE TempPpe;
    PFN_NUMBER PageFrameIndex;
    KIRQL OldIrql;

    PointerPpe = MiAddressToPpe(Address);
    LastPpe = MiAddressToPpe((PVOID)((ULONG_PTR)Address + Length - 1));
    for (; PointerPpe <= LastPpe; PointerPpe++)
    {
        if (PointerPpe->u.Hard.Valid) continue;

        /* All PXEs of system space exist (MiInitializePageTable) */
        ASSERT(MiAddressToPte(PointerPpe)->u.Hard.Valid);

        OldIrql = MiAcquirePfnLock();
        if (!PointerPpe->u.Hard.Valid)
        {
            /* Like other kernel page allocations, fail instead of taking page 0 */
            if (MiGetUsablePageCount() == 0)
            {
                MiReleasePfnLock(OldIrql);
                DPRINT1("No page for the page directory of system VA %p\n", MiPpeToAddress(PointerPpe));
                return FALSE;
            }

            MI_SET_USAGE(MI_USAGE_PAGE_DIRECTORY);
            MI_SET_PROCESS2("Kernel");
            PageFrameIndex = MiRemoveZeroPageGated(MI_GET_NEXT_COLOR());
            MiInitializePfnForOtherProcess(PageFrameIndex,
                                           (PMMPTE)PointerPpe,
                                           PFN_FROM_PTE(MiAddressToPte(PointerPpe)));
            TempPpe = ValidKernelPde;
            TempPpe.u.Hard.PageFrameNumber = PageFrameIndex;
            MI_WRITE_VALID_PDE(PointerPpe, TempPpe);
        }
        MiReleasePfnLock(OldIrql);
    }

    return TRUE;
}
#endif

/**
 * @name MmFreeMemoryArea
 *
 * Free an existing memory area.
 *
 * @param AddressSpace
 *        Address space to free the area from.
 * @param MemoryArea
 *        Memory area we're about to free.
 * @param FreePage
 *        Callback function for each freed page.
 * @param FreePageContext
 *        Context passed to the callback function.
 *
 * @return Status
 *
 * @remarks Lock the address space before calling this function.
 */

NTSTATUS NTAPI
MmFreeMemoryArea(
    PMMSUPPORT AddressSpace,
    PMEMORY_AREA MemoryArea,
    PMM_FREE_PAGE_FUNC FreePage,
    PVOID FreePageContext)
{
    ULONG_PTR Address;
    PVOID EndAddress;
    MI_DEFERRED_RELEASE Deferred;
    ULONG Pending;
    ULONG BatchPages;
    struct _MM_PENDING_FREE
    {
        PVOID Address;
        PFN_NUMBER Page;
        SWAPENTRY SwapEntry;
        BOOLEAN Dirty;
    } PendingInline[16], *PendingFree, *PendingBig;

    /* Make sure we own the address space lock! */
    ASSERT(CONTAINING_RECORD(AddressSpace, EPROCESS, Vm)->AddressCreationLock.Owner == KeGetCurrentThread());

    /* Check magic */
    ASSERT(MemoryArea->Magic == 'erAM');

    if (MemoryArea->Type != MEMORY_AREA_OWNED_BY_ARM3)
    {
        PEPROCESS CurrentProcess = PsGetCurrentProcess();
        PEPROCESS Process = MmGetAddressSpaceOwner(AddressSpace);

        if ((Process != NULL) && (Process != CurrentProcess))
        {
            KeAttachProcess(&Process->Pcb);
        }

        /*
         * A system view (a Cache Manager view is 64 pages) is released with one TB flush per
         * MM_SYSTEM_VIEW_FLUSH_PAGES pages instead of one per 16: one request to every processor
         * and one invalidation loop per view. The batch stays below the KeFlushRangeTb threshold
         * for global ranges, so it is still a ranged flush (for a Cache Manager view). User views
         * are unchanged. When the larger array cannot be had, the 16-page batch is used.
         * A system view puts only its TB flush on the deferred list (the share releases and the page
         * table frees are for a process), so that list needs no room of its own.
         */
        PendingFree = PendingInline;
        PendingBig = NULL;
        BatchPages = RTL_NUMBER_OF(PendingInline);
        if ((Process == NULL) && (FreePage != NULL))
        {
            PendingBig = ExAllocatePoolWithTag(NonPagedPool,
                                               MM_SYSTEM_VIEW_FLUSH_PAGES * sizeof(*PendingBig),
                                               TAG_MAREA);
            if (PendingBig != NULL)
            {
                PendingFree = PendingBig;
                BatchPages = MM_SYSTEM_VIEW_FLUSH_PAGES;
            }
        }

        /* The address space lock keeps faults off the view until the batch is flushed */
        MiInitializeDeferredRelease(&Deferred, Process == NULL, 0);
        Pending = 0;
        EndAddress = MM_ROUND_UP(MA_GetEndingAddress(MemoryArea), PAGE_SIZE);
        for (Address = MA_GetStartingAddress(MemoryArea);
                Address < (ULONG_PTR)EndAddress;
                Address += PAGE_SIZE)
        {
            BOOLEAN Dirty = FALSE;
            SWAPENTRY SwapEntry = 0;
            PFN_NUMBER Page = 0;
            BOOLEAN DoFree;

            if (MmIsPageSwapEntry(Process, (PVOID)Address))
            {
                MmDeletePageFileMapping(Process, (PVOID)Address, &SwapEntry);
                /* MmUnmapViewOfSegment waits for paging file I/O on the view first */
                ASSERT(SwapEntry != MM_WAIT_ENTRY);
                /* We'll have to do some cleanup when we're on the page file */
                DoFree = TRUE;
            }
            else
            {
                DoFree = MmDeleteVirtualMappingDeferFlush(Process, (PVOID)Address, &Dirty, &Page,
                                                          FreePage == NULL, &Deferred);
            }
            if (DoFree && (FreePage != NULL))
            {
                PendingFree[Pending].Address = (PVOID)Address;
                PendingFree[Pending].Page = Page;
                PendingFree[Pending].SwapEntry = SwapEntry;
                PendingFree[Pending].Dirty = Dirty;
                Pending++;
            }

            /* Freeing a page needs every processor's stale translation of it gone */
            if ((Pending == BatchPages) ||
                (MiDeferredReleaseRoom(&Deferred) < 1 + MI_DEFERRED_PDE_ENTRIES) ||
                (Address + PAGE_SIZE >= (ULONG_PTR)EndAddress))
            {
                ULONG i;

                /* Flush, then drop the mapping counts and free the page tables */
                MiCompleteDeferredRelease(&Deferred);
                for (i = 0; i < Pending; i++)
                {
                    FreePage(FreePageContext, MemoryArea, PendingFree[i].Address,
                             PendingFree[i].Page, PendingFree[i].SwapEntry,
                             PendingFree[i].Dirty);
                }
                Pending = 0;
            }
        }
        MiCleanupDeferredRelease(&Deferred);
        if (PendingBig != NULL)
            ExFreePoolWithTag(PendingBig, TAG_MAREA);

        if (MemoryArea->VadNode.StartingVpn < (ULONG_PTR)MmSystemRangeStart >> PAGE_SHIFT)
        {
            ASSERT(MemoryArea->VadNode.EndingVpn + 1 < (ULONG_PTR)MmSystemRangeStart >> PAGE_SHIFT);
#ifdef NEWCC
            ASSERT(MemoryArea->Type == MEMORY_AREA_SECTION_VIEW || MemoryArea->Type == MEMORY_AREA_CACHE);
#else
            ASSERT(MemoryArea->Type == MEMORY_AREA_SECTION_VIEW);
#endif

            /* We do not have fake ARM3 memory areas anymore. */
            ASSERT(MI_IS_MEMORY_AREA_VAD(&MemoryArea->VadNode));
            MiLockProcessWorkingSet(PsGetCurrentProcess(), PsGetCurrentThread());
            MiRemoveNode((PMMADDRESS_NODE)&MemoryArea->VadNode, &Process->VadRoot);
            MiUnlockProcessWorkingSet(PsGetCurrentProcess(), PsGetCurrentThread());
        }
        else
        {
            MiLockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);
            MiRemoveNode((PMMADDRESS_NODE)&MemoryArea->VadNode, &MiRosKernelVadRoot);
            MiUnlockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);
        }

        if ((Process != NULL) && (Process != CurrentProcess))
        {
            KeDetachProcess();
        }
    }

#if DBG
    MemoryArea->Magic = 'daeD';
#endif
    ExFreePoolWithTag(MemoryArea, TAG_MAREA);

    DPRINT("MmFreeMemoryArea() succeeded\n");

    return STATUS_SUCCESS;
}

/*
 * Removes an area of system space whose PTEs were all cleared and whose TB flush is done (a view unmapped lazily,
 * MmUnmapViewInSystemSpaceLazy): MmFreeMemoryArea would only flush the TB again.  Kernel address space lock held.
 */
VOID
NTAPI
MmFreeUnmappedSystemMemoryArea(
    _In_ PMEMORY_AREA MemoryArea)
{
    ASSERT(CONTAINING_RECORD(MmGetKernelAddressSpace(), EPROCESS, Vm)->AddressCreationLock.Owner == KeGetCurrentThread());
    ASSERT(MemoryArea->Magic == 'erAM');
    ASSERT(MemoryArea->Type == MEMORY_AREA_SECTION_VIEW);
    ASSERT(MA_GetStartingAddress(MemoryArea) >= (ULONG_PTR)MmSystemRangeStart);

    MiLockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);
    MiRemoveNode((PMMADDRESS_NODE)&MemoryArea->VadNode, &MiRosKernelVadRoot);
    MiUnlockWorkingSet(PsGetCurrentThread(), &MmSystemCacheWs);

#if DBG
    MemoryArea->Magic = 'daeD';
#endif
    ExFreePoolWithTag(MemoryArea, TAG_MAREA);
}

/**
 * @name MmCreateMemoryArea
 *
 * Create a memory area.
 *
 * @param AddressSpace
 *        Address space to create the area in.
 * @param Type
 *        Type of the memory area.
 * @param BaseAddress
 *        Base address for the memory area we're about the create. On
 *        input it contains either 0 (auto-assign address) or preferred
 *        address. On output it contains the starting address of the
 *        newly created area.
 * @param Length
 *        Length of the area to allocate.
 * @param Attributes
 *        Protection attributes for the memory area.
 * @param Result
 *        Receives a pointer to the memory area on successful exit.
 *
 * @return Status
 *
 * @remarks Lock the address space before calling this function.
 */

NTSTATUS NTAPI
MmCreateMemoryArea(PMMSUPPORT AddressSpace,
                   ULONG Type,
                   PVOID *BaseAddress,
                   ULONG_PTR Length,
                   ULONG Protect,
                   PMEMORY_AREA *Result,
                   ULONG AllocationFlags,
                   ULONG Granularity)
{
    ULONG_PTR tmpLength;
    PMEMORY_AREA MemoryArea;
    ULONG_PTR EndingAddress;
    /* Restored on failure: callers such as CcRosCreateVacb retry with the same pointer */
    PVOID OriginalBaseAddress = *BaseAddress;

    DPRINT("MmCreateMemoryArea(Type 0x%lx, BaseAddress %p, "
           "*BaseAddress %p, Length %p, AllocationFlags %x, "
           "Result %p)\n",
           Type, BaseAddress, *BaseAddress, Length, AllocationFlags,
           Result);

    /* Is this a static memory area? */
    if (Type & MEMORY_AREA_STATIC)
    {
        /* Use the static array instead of the pool */
        ASSERT(MiStaticMemoryAreaCount < MI_STATIC_MEMORY_AREAS);
        MemoryArea = &MiStaticMemoryAreas[MiStaticMemoryAreaCount++];
    }
    else
    {
        /* Allocate the memory area from nonpaged pool */
        MemoryArea = ExAllocatePoolWithTag(NonPagedPool,
                                           sizeof(MEMORY_AREA),
                                           TAG_MAREA);
    }

    if (!MemoryArea)
    {
        DPRINT1("Not enough memory.\n");
        return STATUS_NO_MEMORY;
    }

    RtlZeroMemory(MemoryArea, sizeof(MEMORY_AREA));
    MemoryArea->Type = Type & ~MEMORY_AREA_STATIC;
    MemoryArea->Flags = AllocationFlags;
    MemoryArea->Magic = 'erAM';
    MemoryArea->DeleteInProgress = FALSE;
    MI_SET_MEMORY_AREA_VAD(&MemoryArea->VadNode);
    if (MemoryArea->Type != MEMORY_AREA_OWNED_BY_ARM3)
    {
        MI_SET_ROSMM_VAD(&MemoryArea->VadNode);
    }

    if (*BaseAddress == 0)
    {
        tmpLength = (ULONG_PTR)MM_ROUND_UP(Length, PAGE_SIZE);
        *BaseAddress = MmFindGap(AddressSpace,
                                 tmpLength,
                                 Granularity,
                                 (AllocationFlags & MEM_TOP_DOWN) == MEM_TOP_DOWN);
        /* The ranges of views unmapped lazily are free once their TB flush is done (MmReleaseLazyViewRanges) */
        if (((*BaseAddress) == 0) && (AddressSpace == MmGetKernelAddressSpace()) && MmReleaseLazyViewRanges())
        {
            *BaseAddress = MmFindGap(AddressSpace,
                                     tmpLength,
                                     Granularity,
                                     (AllocationFlags & MEM_TOP_DOWN) == MEM_TOP_DOWN);
        }
        if ((*BaseAddress) == 0)
        {
            DPRINT("No suitable gap\n");
            if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
            *BaseAddress = OriginalBaseAddress;
            return STATUS_NO_MEMORY;
        }

#if (_MI_PAGING_LEVELS == 4)
        if (!MmGetAddressSpaceOwner(AddressSpace) &&
            (MemoryArea->Type != MEMORY_AREA_OWNED_BY_ARM3) &&
            !MiMakeSystemPpesValid(*BaseAddress, tmpLength))
        {
            if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
            *BaseAddress = OriginalBaseAddress;
            return STATUS_NO_MEMORY;
        }
#endif

        MemoryArea->VadNode.StartingVpn = (ULONG_PTR)*BaseAddress >> PAGE_SHIFT;
        MemoryArea->VadNode.EndingVpn = ((ULONG_PTR)*BaseAddress + tmpLength - 1) >> PAGE_SHIFT;
        MmInsertMemoryArea(AddressSpace, MemoryArea, Protect);
    }
    else
    {
        EndingAddress = ((ULONG_PTR)*BaseAddress + Length - 1) | (PAGE_SIZE - 1);
        *BaseAddress = ALIGN_DOWN_POINTER_BY(*BaseAddress, Granularity);
        tmpLength = EndingAddress + 1 - (ULONG_PTR)*BaseAddress;

        if (!MmGetAddressSpaceOwner(AddressSpace) && *BaseAddress < MmSystemRangeStart)
        {
            ASSERT(FALSE);
            if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
            *BaseAddress = OriginalBaseAddress;
            return STATUS_ACCESS_VIOLATION;
        }

        if (MmGetAddressSpaceOwner(AddressSpace) &&
                (ULONG_PTR)(*BaseAddress) + tmpLength > (ULONG_PTR)MmSystemRangeStart)
        {
            DPRINT("Memory area for user mode address space exceeds MmSystemRangeStart\n");
            if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
            *BaseAddress = OriginalBaseAddress;
            return STATUS_ACCESS_VIOLATION;
        }

        /* No need to check ARM3 owned memory areas, the range MUST be free */
        if (MemoryArea->Type != MEMORY_AREA_OWNED_BY_ARM3)
        {
            if (!MmIsAddressRangeFree(AddressSpace, *BaseAddress, tmpLength) &&
                !((AddressSpace == MmGetKernelAddressSpace()) && MmReleaseLazyViewRanges() &&
                  MmIsAddressRangeFree(AddressSpace, *BaseAddress, tmpLength)))
            {
                DPRINT("Memory area already occupied\n");
                if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
                *BaseAddress = OriginalBaseAddress;
                return STATUS_CONFLICTING_ADDRESSES;
            }

#if (_MI_PAGING_LEVELS == 4)
            if (!MmGetAddressSpaceOwner(AddressSpace) &&
                !MiMakeSystemPpesValid(*BaseAddress, tmpLength))
            {
                if (!(Type & MEMORY_AREA_STATIC)) ExFreePoolWithTag(MemoryArea, TAG_MAREA);
                *BaseAddress = OriginalBaseAddress;
                return STATUS_NO_MEMORY;
            }
#endif
        }

        MemoryArea->VadNode.StartingVpn = (ULONG_PTR)*BaseAddress >> PAGE_SHIFT;
        MemoryArea->VadNode.EndingVpn = ((ULONG_PTR)*BaseAddress + tmpLength - 1) >> PAGE_SHIFT;
        MmInsertMemoryArea(AddressSpace, MemoryArea, Protect);
    }

    *Result = MemoryArea;

    DPRINT("MmCreateMemoryArea() succeeded (%p)\n", *BaseAddress);
    return STATUS_SUCCESS;
}

VOID
NTAPI
MiRosCleanupMemoryArea(
    PEPROCESS Process,
    PMMVAD Vad)
{
    PMEMORY_AREA MemoryArea;
    PVOID BaseAddress;
    NTSTATUS Status;

    /* We must be called from MmCleanupAddressSpace and nowhere else!
       Make sure things are as expected... */
    ASSERT(Process == PsGetCurrentProcess());
    ASSERT(Process->VmDeleted == TRUE);
    ASSERT(((PsGetCurrentThread()->ThreadsProcess == Process) &&
            (Process->ActiveThreads == 1)) ||
           (Process->ActiveThreads == 0));

    MemoryArea = (PMEMORY_AREA)Vad;
    BaseAddress = (PVOID)MA_GetStartingAddress(MemoryArea);

    /* Another thread is unmapping this view and waits for paging file I/O on it: let it finish */
    if (MemoryArea->DeleteInProgress)
    {
        LARGE_INTEGER Delay;

        Delay.QuadPart = -10 * 1000;
        MmUnlockAddressSpace(&Process->Vm);
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        MmLockAddressSpace(&Process->Vm);
        return;
    }

    if (MemoryArea->Type == MEMORY_AREA_SECTION_VIEW)
    {
        Status = MiRosUnmapViewOfSection(Process, MemoryArea, BaseAddress, Process->ProcessExiting);
    }
#ifdef NEWCC
    else if (MemoryArea->Type == MEMORY_AREA_CACHE)
    {
        Status = MmUnmapViewOfCacheSegment(&Process->Vm, BaseAddress);
    }
#endif
    else
    {
        /* There shouldn't be anything else! */
        ASSERT(FALSE);
    }

    /* Make sure this worked! */
    ASSERT(NT_SUCCESS(Status));
}
/* EOF */
