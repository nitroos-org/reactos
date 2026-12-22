/*
 * COPYRIGHT:       See COPYING in the top directory
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/mm/rmap.c
 * PURPOSE:         Kernel memory management functions
 *
 * PROGRAMMERS:     David Welch (welch@cwcom.net)
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#include <cache/section/newmm.h>
#define NDEBUG
#include <debug.h>

/* TYPES ********************************************************************/

/* GLOBALS ******************************************************************/

static NPAGED_LOOKASIDE_LIST RmapLookasideList;

/*
 * Entries for MmInsertRmap, whose callers cannot fail: the association of a page with its section segment when the
 * page becomes part of it (MmSetPageEntrySectionSegment, for example a page the cache makes resident for a write),
 * the mappings of the older fault paths. When the lookaside list cannot give an entry (nonpaged pool is short),
 * one is taken from here instead of stopping the system; a freed entry refills the reserve first. The section
 * fault path takes its entry before it changes anything and fails on its own instead (MiReserveFaultRmap).
 */
#define RMAP_RESERVE_DEPTH 256
static SLIST_HEADER RmapReserve;
static volatile LONG RmapReserveCount;

/*
 * Freed entries kept for reuse, up to one per 16 physical pages. The unmap of a large view frees one entry per page
 * in one burst, far more than the lookaside list holds, and the next mapping of that many pages would take them all
 * from the pool again. The count is a bound, not exact (a race can pass it by one entry per processor); the cap keeps
 * the list depth inside the 16-bit depth field of the SLIST header with room for that.
 */
#define RMAP_CACHE_MAX_DEPTH 65280
static SLIST_HEADER RmapCache;
static volatile LONG RmapCacheCount;
static LONG RmapCacheLimit;

/* FUNCTIONS ****************************************************************/

_IRQL_requires_max_(DISPATCH_LEVEL)
static
VOID
NTAPI
RmapListFree(
    _In_ __drv_freesMem(Mem) PVOID P)
{
    ExFreePoolWithTag(P, TAG_RMAP);
}

CODE_SEG("INIT")
VOID
NTAPI
MmInitializeRmapList(VOID)
{
    ULONG i;
    PVOID Entry;

    ExInitializeNPagedLookasideList (&RmapLookasideList,
                                     NULL,
                                     RmapListFree,
                                     0,
                                     sizeof(MM_RMAP_ENTRY),
                                     TAG_RMAP,
                                     50);

    InitializeSListHead(&RmapCache);
    RmapCacheLimit = (LONG)min(MmNumberOfPhysicalPages / 16, RMAP_CACHE_MAX_DEPTH);

    InitializeSListHead(&RmapReserve);
    for (i = 0; i < RMAP_RESERVE_DEPTH; i++)
    {
        Entry = ExAllocatePoolWithTag(NonPagedPool, sizeof(MM_RMAP_ENTRY), TAG_RMAP);
        if (!Entry)
            break;
        InterlockedPushEntrySList(&RmapReserve, Entry);
        RmapReserveCount++;
    }
}

static
PVOID
MiTakeReservedRmapEntry(VOID)
{
    PSLIST_ENTRY Entry = InterlockedPopEntrySList(&RmapReserve);

    if (Entry)
        InterlockedDecrement(&RmapReserveCount);
    return Entry;
}

/* Every rmap entry is freed here: the reserve is refilled first, then the entries kept for reuse */
static
VOID
MiFreeRmapEntry(PVOID Entry)
{
    if (RmapReserveCount < RMAP_RESERVE_DEPTH)
    {
        InterlockedIncrement(&RmapReserveCount);
        InterlockedPushEntrySList(&RmapReserve, Entry);
        return;
    }
    if (RmapCacheCount < RmapCacheLimit)
    {
        InterlockedIncrement(&RmapCacheCount);
        InterlockedPushEntrySList(&RmapCache, Entry);
        return;
    }
    ExFreeToNPagedLookasideList(&RmapLookasideList, Entry);
}

/* Pages written back (MiWritePage) or paged out (MmPageOutPhysicalAddress): an activity count */
volatile LONG MiReclaimProgress;

/*
 * Map a private page back that could not be written to the paging file, with the protection of its region.
 * A guard or no-access page gets its entry as MmSetPageProtect makes it (the frame kept, not valid):
 * MmCreateVirtualMapping does not take those protections. It is mapped read-only first, as the fault does after a
 * relock: the page needs no write access here, the caller marks it dirty (MmSetDirtyPage) in the entry itself.
 */
static
VOID
MiMapPageBack(PEPROCESS Process, PVOID Address, ULONG Protect, PFN_NUMBER Page)
{
    if (Protect & (PAGE_NOACCESS | PAGE_GUARD))
    {
        MmCreateVirtualMapping(Process, Address, PAGE_READONLY, Page);
        MmSetPageProtect(Process, Address, Protect);
    }
    else
    {
        MmCreateVirtualMapping(Process, Address, Protect, Page);
    }
}

NTSTATUS
NTAPI
MmPageOutPhysicalAddress(PFN_NUMBER Page)
{
    PMM_RMAP_ENTRY entry;
    PMEMORY_AREA MemoryArea;
    PMMSUPPORT AddressSpace;
    PVOID Address = NULL;
    PEPROCESS Process = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    PMM_SECTION_SEGMENT Segment;
    LARGE_INTEGER SegmentOffset;
    KIRQL OldIrql;

GetEntry:
    OldIrql = MiAcquirePfnLock();

    entry = MmGetRmapListHeadPage(Page);

    while (entry && RMAP_IS_SEGMENT(entry->Address))
        entry = entry->Next;

    if (entry == NULL)
    {
        MiReleasePfnLock(OldIrql);
        goto WriteSegment;
    }

    Process = entry->Process;
    Address = entry->Address;

    if ((((ULONG_PTR)Address) & 0xFFF) != 0)
    {
        KeBugCheck(MEMORY_MANAGEMENT);
    }

    /* This is for user-mode address only */
    ASSERT(Address < MmSystemRangeStart);

    if (!ExAcquireRundownProtection(&Process->RundownProtect))
    {
        MiReleasePfnLock(OldIrql);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    Status = ObReferenceObjectByPointer(Process, PROCESS_ALL_ACCESS, NULL, KernelMode);
    MiReleasePfnLock(OldIrql);
    if (!NT_SUCCESS(Status))
    {
        ExReleaseRundownProtection(&Process->RundownProtect);
        return Status;
    }
    AddressSpace = &Process->Vm;

    /*
     * The callers (the balancer, the cache's trim) reclaim memory for threads that wait for it,
     * and such a thread may hold this lock, or wait for one whose owner does, across that wait:
     * blocking here can stop reclaim for good with no page available. A busy address space is
     * left for a later pass; the pages of other processes are taken meanwhile.
     */
    if (!KeTryToAcquireGuardedMutex(&CONTAINING_RECORD(AddressSpace, EPROCESS, Vm)->AddressCreationLock))
    {
        ExReleaseRundownProtection(&Process->RundownProtect);
        ObDereferenceObject(Process);
        return STATUS_UNSUCCESSFUL;
    }

    MemoryArea = MmLocateMemoryAreaByAddress(AddressSpace, Address);
    if (MemoryArea == NULL || MemoryArea->DeleteInProgress)
    {
        /*
         * The view is being unmapped, which drops this mapping, or it is
         * gone: leave the page for a later pass. Retrying here spins the
         * balancer, which runs at a real-time priority, for as long as the
         * unmap takes.
         */
        MmUnlockAddressSpace(AddressSpace);
        ExReleaseRundownProtection(&Process->RundownProtect);
        ObDereferenceObject(Process);
        return STATUS_UNSUCCESSFUL;
    }


    /* Attach to it, if needed */
    ASSERT(PsGetCurrentProcess() == PsInitialSystemProcess);
    if (Process != PsInitialSystemProcess)
        KeAttachProcess(&Process->Pcb);

    if (MmGetPfnForProcess(Process, Address) != Page)
    {
        /* This changed in the short window where we didn't have any locks */
        if (Process != PsInitialSystemProcess)
            KeDetachProcess();
        MmUnlockAddressSpace(AddressSpace);
        ExReleaseRundownProtection(&Process->RundownProtect);
        ObDereferenceObject(Process);
        goto GetEntry;
    }

    if (MemoryArea->Type == MEMORY_AREA_SECTION_VIEW)
    {
        ULONG_PTR Entry;
        BOOLEAN Dirty;
        PFN_NUMBER MapPage;
        LARGE_INTEGER Offset;
        BOOLEAN Released;
        BOOLEAN Unmapped;

        Offset.QuadPart = MemoryArea->SectionData.ViewOffset +
                 ((ULONG_PTR)Address - MA_GetStartingAddress(MemoryArea));

        Segment = MemoryArea->SectionData.Segment;

        MmLockSectionSegment(Segment);

        Entry = MmGetPageEntrySectionSegment(Segment, &Offset);
        if (Entry && MM_IS_WAIT_PTE(Entry))
        {
            /* The segment is being read or something. Give up */
            MmUnlockSectionSegment(Segment);
            if (Process != PsInitialSystemProcess)
                KeDetachProcess();
            MmUnlockAddressSpace(AddressSpace);
            ExReleaseRundownProtection(&Process->RundownProtect);
            ObDereferenceObject(Process);
            return(STATUS_UNSUCCESSFUL);
        }

        /* Delete this virtual mapping in the process */
        MmDeleteRmap(Page, Process, Address);
        Unmapped = MmDeleteVirtualMapping(Process, Address, &Dirty, &MapPage);
        if (!Unmapped || (MapPage != Page))
        {
            /*
             * Something's corrupted, we got there because this process is
             * supposed to be mapping this page there.
             */
            KeBugCheckEx(MEMORY_MANAGEMENT,
                         (ULONG_PTR)Process,
                         (ULONG_PTR)Address,
                         (ULONG_PTR)__FILE__,
                         __LINE__);
        }

        if (Page != PFN_FROM_SSE(Entry))
        {
            SWAPENTRY SwapEntry;

            /* This page is private to the process */
            MmUnlockSectionSegment(Segment);

            /* Check if we should write it back to the page file */
            SwapEntry = MmGetSavedSwapEntryPage(Page);

            /*
             * Without a paging file entry the page is the only copy of its data: write it even when the entry was
             * clean. A copy-on-write copy is mapped clean, and stays so when it was only written through another
             * mapping of the page or the write did not run again yet; letting it go would make the next fault map
             * the shared page of the section with the protection of the copy.
             */
            if (SwapEntry == 0)
                Dirty = TRUE;

            if ((SwapEntry == 0) && Dirty)
            {
                /* We don't have a Swap entry, yet the page is dirty. Get one */
                SwapEntry = MmAllocSwapPage();
                if (!SwapEntry)
                {
                    PMM_REGION Region = MmFindRegion((PVOID)MA_GetStartingAddress(MemoryArea),
                            &MemoryArea->SectionData.RegionListHead,
                            Address, NULL);

                    /* We can't, so let this page in the Process VM */
                    MiMapPageBack(Process, Address, Region->Protect, Page);
                    MmInsertRmap(Page, Process, Address);
                    MmSetDirtyPage(Process, Address);

                    MmUnlockAddressSpace(AddressSpace);
                    if (Process != PsInitialSystemProcess)
                        KeDetachProcess();
                    ExReleaseRundownProtection(&Process->RundownProtect);
                    ObDereferenceObject(Process);

                    return STATUS_UNSUCCESSFUL;
                }
            }

            if (Dirty)
            {
                SWAPENTRY Dummy;

                /* Put a wait entry into the process and unlock */
                MmCreatePageFileMapping(Process, Address, MM_WAIT_ENTRY);
                MmUnlockAddressSpace(AddressSpace);

                Status = MmWriteToSwapPage(SwapEntry, Page);

                MmLockAddressSpace(AddressSpace);
                MmDeletePageFileMapping(Process, Address, &Dummy);
                ASSERT(Dummy == MM_WAIT_ENTRY);
                /* The write is over: a waiter for this PTE checks again once it has the address space lock */
                MiWakePageWaiters(AddressSpace, MI_VA_WAIT_PAGE(Address));

                if (!NT_SUCCESS(Status))
                {
                    /* We failed at saving the content of this page. Keep it in */
                    PMM_REGION Region = MmFindRegion((PVOID)MA_GetStartingAddress(MemoryArea),
                            &MemoryArea->SectionData.RegionListHead,
                            Address, NULL);

                    /* This Swap Entry is useless to us */
                    MmSetSavedSwapEntryPage(Page, 0);
                    MmFreeSwapPage(SwapEntry);

                    /* We can't, so let this page in the Process VM */
                    MiMapPageBack(Process, Address, Region->Protect, Page);
                    MmInsertRmap(Page, Process, Address);
                    MmSetDirtyPage(Process, Address);

                    MmUnlockAddressSpace(AddressSpace);
                    if (Process != PsInitialSystemProcess)
                        KeDetachProcess();
                    ExReleaseRundownProtection(&Process->RundownProtect);
                    ObDereferenceObject(Process);

                    return STATUS_UNSUCCESSFUL;
                }
            }

            if (SwapEntry)
            {
                /* Keep this in the process VM */
                MmCreatePageFileMapping(Process, Address, SwapEntry);
                MmSetSavedSwapEntryPage(Page, 0);
            }

            /* We can finally let this page go */
            MmUnlockAddressSpace(AddressSpace);
            if (Process != PsInitialSystemProcess)
                KeDetachProcess();
#if DBG
            OldIrql = MiAcquirePfnLock();
            ASSERT(MmGetRmapListHeadPage(Page) == NULL);
            MiReleasePfnLock(OldIrql);
#endif
            MmReleasePageMemoryConsumer(MC_USER, Page);

            ExReleaseRundownProtection(&Process->RundownProtect);
            ObDereferenceObject(Process);

            InterlockedIncrement(&MiReclaimProgress);
            return STATUS_SUCCESS;
        }

        /* One less mapping referencing this segment */
        Released = MmUnsharePageEntrySectionSegment(MemoryArea, Segment, &Offset, Dirty, TRUE, NULL);

        MmUnlockSectionSegment(Segment);
        if (Process != PsInitialSystemProcess)
            KeDetachProcess();
        MmUnlockAddressSpace(AddressSpace);

        ExReleaseRundownProtection(&Process->RundownProtect);
        ObDereferenceObject(Process);

        if (Released)
        {
            InterlockedIncrement(&MiReclaimProgress);
            return STATUS_SUCCESS;
        }
    }
#ifdef NEWCC
    else if (Type == MEMORY_AREA_CACHE)
    {
        /* NEWCC does locking itself */
        MmUnlockAddressSpace(AddressSpace);
        Status = MmpPageOutPhysicalAddress(Page);
    }
#endif
    else
    {
        KeBugCheck(MEMORY_MANAGEMENT);
    }

WriteSegment:
    /* Now write this page to file, if needed */
    Segment = MmGetSectionAssociation(Page, &SegmentOffset);
    if (Segment)
    {
        BOOLEAN Released;

        MmLockSectionSegment(Segment);

        Released = MmCheckDirtySegment(Segment, &SegmentOffset, FALSE, TRUE);

        MmUnlockSectionSegment(Segment);
        MmDereferenceSegment(Segment);

        if (Released)
        {
            InterlockedIncrement(&MiReclaimProgress);
            return STATUS_SUCCESS;
        }
    }

    /* If we are here, then we didn't release the page */
    return STATUS_UNSUCCESSFUL;
}

#if DBG
/* Debug builds only, for the tests (kernel32_apitest RmapEntryFailure): while it is the current thread, the rmap
   entries that thread asks for are not given, as when nonpaged pool is short (see MmMakeDataSectionResident) */
PKTHREAD MiDbgRmapFailThread;
#endif

PVOID
NTAPI
MmAllocateRmapEntry(VOID)
{
#if DBG
    if (MiDbgRmapFailThread != NULL && MiDbgRmapFailThread == KeGetCurrentThread())
        return NULL;
#endif
    if (RmapCacheCount > 0)
    {
        PSLIST_ENTRY Entry = InterlockedPopEntrySList(&RmapCache);

        if (Entry)
        {
            InterlockedDecrement(&RmapCacheCount);
            return Entry;
        }
    }
    return ExAllocateFromNPagedLookasideList(&RmapLookasideList);
}

VOID
NTAPI
MmFreeRmapEntry(PVOID Entry)
{
    MiFreeRmapEntry(Entry);
}

static
VOID
MiInsertRmapEntry(PFN_NUMBER Page, PEPROCESS Process,
                  PVOID Address, PVOID Entry, PVOID Caller)
{
    PMM_RMAP_ENTRY current_entry;
    PMM_RMAP_ENTRY new_entry = Entry;
    ULONG PrevSize;
    KIRQL OldIrql;

    if (!RMAP_IS_SEGMENT(Address))
        Address = (PVOID)PAGE_ROUND_DOWN(Address);

    new_entry->Address = Address;
    new_entry->Process = (PEPROCESS)Process;
#if DBG
    new_entry->Caller = Caller;
#else
    UNREFERENCED_PARAMETER(Caller);
#endif

    if (
        !RMAP_IS_SEGMENT(Address) &&
        MmGetPfnForProcess(Process, Address) != Page)
    {
        DPRINT1("Insert rmap (%d, 0x%.8X) 0x%.8X which doesn't match physical "
                "address 0x%.8X\n", Process ? Process->UniqueProcessId : 0,
                Address,
                MmGetPfnForProcess(Process, Address) << PAGE_SHIFT,
                Page << PAGE_SHIFT);
        KeBugCheck(MEMORY_MANAGEMENT);
    }

    OldIrql = MiAcquirePfnLock();
    current_entry = MmGetRmapListHeadPage(Page);

    PMM_RMAP_ENTRY previous_entry = NULL;
    /* Keep the list sorted */
    while (current_entry && (current_entry->Address < Address))
    {
        previous_entry = current_entry;
        current_entry = current_entry->Next;
    }

    /* In case of clash in the address, sort by process */
    if (current_entry && (current_entry->Address == Address))
    {
        while (current_entry && (current_entry->Process < Process))
        {
            previous_entry = current_entry;
            current_entry = current_entry->Next;
        }
    }

    if (current_entry && (current_entry->Address == Address) && (current_entry->Process == Process))
    {
#if DBG
        DbgPrint("MmInsertRmap tries to add a second rmap entry for address %p\n", current_entry->Address);
        DbgPrint("    current caller  %p\n", new_entry->Caller);
        DbgPrint("    previous caller %p\n", current_entry->Caller);
#endif
        KeBugCheck(MEMORY_MANAGEMENT);
    }

    new_entry->Next = current_entry;
    if (previous_entry)
        previous_entry->Next = new_entry;
    else
        MmSetRmapListHeadPage(Page, new_entry);

    MiReleasePfnLock(OldIrql);

    if (!RMAP_IS_SEGMENT(Address))
    {
        ASSERT(Process != NULL);
        /* The working set counters are in pages, like the minimum and maximum */
        PrevSize = InterlockedExchangeAddUL(&Process->Vm.WorkingSetSize, 1);
        if (PrevSize >= Process->Vm.PeakWorkingSetSize)
        {
            Process->Vm.PeakWorkingSetSize = PrevSize + 1;
        }
    }
}

ULONG
NTAPI
MmCountPageMappers(PFN_NUMBER Page)
{
    PMM_RMAP_ENTRY Entry;
    PMMPFN Pfn;
    KIRQL OldIrql;
    ULONG Count = 0;

    /* The number of process mappings of the page (the segment association is not one) */
    OldIrql = MiAcquirePfnLock();
    Pfn = MiGetPfnEntry(Page);
    if (!Pfn)
    {
        /* Not RAM (a view of \Device\PhysicalMemory over a device range): no rmap list, no share count */
        MiReleasePfnLock(OldIrql);
        return 1;
    }
    for (Entry = MmGetRmapListHeadPage(Page); Entry; Entry = Entry->Next)
    {
        if (!RMAP_IS_SEGMENT(Entry->Address) && Entry->Process) Count++;
    }
    if (Count == 0)
    {
        /* A page of a section that is not backed by a file has no rmap entries: the PFN counts its mappings */
        Count = Pfn->u2.ShareCount;
    }
    MiReleasePfnLock(OldIrql);
    return Count;
}

VOID
NTAPI
MmInsertRmapEntry(PFN_NUMBER Page, PEPROCESS Process,
                  PVOID Address, PVOID Entry)
{
    MiInsertRmapEntry(Page, Process, Address, Entry, _ReturnAddress());
}

VOID
NTAPI
MmInsertRmap(PFN_NUMBER Page, PEPROCESS Process,
             PVOID Address)
{
    PVOID Entry = MmAllocateRmapEntry();

    /* The caller cannot fail: take a reserved entry; the system stops only when the reserve is empty too */
    if (Entry == NULL)
        Entry = MiTakeReservedRmapEntry();
    if (Entry == NULL)
    {
        KeBugCheck(MEMORY_MANAGEMENT);
    }
    MiInsertRmapEntry(Page, Process, Address, Entry, _ReturnAddress());
}

VOID
NTAPI
MmDeleteRmap(PFN_NUMBER Page, PEPROCESS Process,
             PVOID Address)
{
    PMM_RMAP_ENTRY current_entry, previous_entry;
    KIRQL OldIrql;

    OldIrql = MiAcquirePfnLock();
    previous_entry = NULL;
    current_entry = MmGetRmapListHeadPage(Page);

    while (current_entry != NULL)
    {
        if (current_entry->Process == (PEPROCESS)Process &&
                current_entry->Address == Address)
        {
            if (previous_entry == NULL)
            {
                MmSetRmapListHeadPage(Page, current_entry->Next);
            }
            else
            {
                previous_entry->Next = current_entry->Next;
            }
            MiReleasePfnLock(OldIrql);

            MiFreeRmapEntry(current_entry);
            if (!RMAP_IS_SEGMENT(Address))
            {
                ASSERT(Process != NULL);
                (void)InterlockedExchangeAddUL(&Process->Vm.WorkingSetSize, -1);
            }
            return;
        }
        previous_entry = current_entry;
        current_entry = current_entry->Next;
    }
    KeBugCheck(MEMORY_MANAGEMENT);
}

/*

Return the process pointer given when a previous call to MmInsertRmap was
called with a process and address pointer that conform to the segment rmap
schema.  In short, this requires the address part to be 0xffffff00 + n
where n is between 0 and 255.  When such an rmap exists, it specifies a
segment rmap in which the process part is a pointer to a slice of a section
page table, and the low 8 bits of the address represent a page index in the
page table slice.  Together, this information is used by
MmGetSectionAssociation to determine which page entry points to this page in
the segment page table.

*/

PVOID
NTAPI
MmGetSegmentRmap(PFN_NUMBER Page, PULONG RawOffset)
{
    PCACHE_SECTION_PAGE_TABLE Result = NULL;
    PMM_RMAP_ENTRY current_entry;//, previous_entry;

    /* Must hold the PFN lock */
    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    //previous_entry = NULL;
    current_entry = MmGetRmapListHeadPage(Page);
    while (current_entry != NULL)
    {
        if (RMAP_IS_SEGMENT(current_entry->Address))
        {
            Result = (PCACHE_SECTION_PAGE_TABLE)current_entry->Process;
            *RawOffset = (ULONG_PTR)current_entry->Address & ~RMAP_SEGMENT_MASK;
            if (*Result->Segment->Flags & MM_SEGMENT_INDELETE)
            {
                return NULL;
            }

            return Result;
        }
        //previous_entry = current_entry;
        current_entry = current_entry->Next;
    }

    return NULL;
}

/*

Remove the section rmap associated with the indicated page, if it exists.

*/

VOID
NTAPI
MmDeleteSectionAssociation(PFN_NUMBER Page)
{
    PMM_RMAP_ENTRY current_entry, previous_entry;
    KIRQL OldIrql = MiAcquirePfnLock();

    previous_entry = NULL;
    current_entry = MmGetRmapListHeadPage(Page);
    while (current_entry != NULL)
    {
        if (RMAP_IS_SEGMENT(current_entry->Address))
        {
            if (previous_entry == NULL)
            {
                MmSetRmapListHeadPage(Page, current_entry->Next);
            }
            else
            {
                previous_entry->Next = current_entry->Next;
            }
            MiReleasePfnLock(OldIrql);
            MiFreeRmapEntry(current_entry);
            return;
        }
        previous_entry = current_entry;
        current_entry = current_entry->Next;
    }
    MiReleasePfnLock(OldIrql);
}
