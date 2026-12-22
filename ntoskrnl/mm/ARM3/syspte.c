/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/syspte.c
 * PURPOSE:         ARM Memory Manager System PTE Allocator
 * PROGRAMMERS:     ReactOS Portable Systems Group
 *                  Roel Messiant (roel.messiant@reactos.org)
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* GLOBALS ********************************************************************/

PMMPTE MmSystemPteBase;
PMMPTE MmSystemPtesStart[MaximumPtePoolTypes];
PMMPTE MmSystemPtesEnd[MaximumPtePoolTypes];
MMPTE MmFirstFreeSystemPte[MaximumPtePoolTypes];
ULONG MmTotalFreeSystemPtes[MaximumPtePoolTypes];
ULONG MmTotalSystemPtes;
ULONG MiNumberOfExtraSystemPdes;
const ULONG MmSysPteIndex[5] = { 1, 2, 4, 8, 16 };
const UCHAR MmSysPteTables[] = { 0, // 1
                                 0, // 1
                                 1, // 2
                                 2, 2, // 4
                                 3, 3, 3, 3, // 8
                                 4, 4, 4, 4, 4, 4, 4, 4 // 16
                               };
LONG MmSysPteListBySizeCount[5];

/* Released PTEs wait here until one flush of every processor's TLB covers them */
#define MI_SYSTEM_PTE_FLUSH_ENTRIES 64
#define MI_SYSTEM_PTE_FLUSH_PTES 1024

typedef struct _MI_SYSTEM_PTE_FLUSH_ENTRY
{
    PMMPTE StartingPte;
    ULONG NumberOfPtes;
    MMSYSTEM_PTE_POOL_TYPE SystemPtePoolType;
} MI_SYSTEM_PTE_FLUSH_ENTRY;

static MI_SYSTEM_PTE_FLUSH_ENTRY MiSystemPteFlushList[MI_SYSTEM_PTE_FLUSH_ENTRIES];
static ULONG MiSystemPteFlushCount;
static ULONG MiSystemPteFlushPtes;

/*
 * PTEs set aside at boot at the start of SystemPteSpace for kernel MDL mappings
 * of high priority (MiReserveSystemPtesForMapping), which may only use them after
 * the free list has failed. A carved range and not a floor on the free count: the
 * free list can be split into pieces smaller than any transfer while many PTEs
 * are still free. Its own bitmap, under the System PTE lock.
 */
#define MI_MAPPING_RESERVE_PTES 4096
static RTL_BITMAP MiMappingReserveBitmap;
static ULONG MiMappingReserveBits[MI_MAPPING_RESERVE_PTES / 32];
static PMMPTE MiMappingReserveStart;
static ULONG MiMappingReservePtes;
static ULONG MiMappingReserveMaximum;
static ULONG MiMappingReserveHint;

/* Use of the reserve, for the debugger and the debug log: PTEs in use and their highest count,
   mappings served, and mappings refused (reserve full, or larger than one mapping may take) */
ULONG MiMappingReserveInUse;
ULONG MiMappingReserveHighWater;
ULONG MiMappingReserveServed;
ULONG MiMappingReserveRefused;
ULONG MiMappingReserveTooLarge;

#if DBG
static ULONGLONG MiMappingReserveLastLog;

/* One line of reserve use in the debug log, with the wall-clock time */
static
VOID
MiLogMappingReserve(
    _In_ PCSTR Event,
    _In_ ULONG NumberOfPtes)
{
    LARGE_INTEGER SystemTime;
    TIME_FIELDS Time;

    KeQuerySystemTime(&SystemTime);
    RtlTimeToTimeFields(&SystemTime, &Time);
    DPRINT1("MM: mapping reserve %s (%lu PTEs) at %02u:%02u:%02u.%03u: in use %lu, high water %lu of %lu, "
            "served %lu, refused %lu, too large %lu\n",
            Event, NumberOfPtes, Time.Hour, Time.Minute, Time.Second, Time.Milliseconds,
            MiMappingReserveInUse, MiMappingReserveHighWater, MiMappingReservePtes,
            MiMappingReserveServed, MiMappingReserveRefused, MiMappingReserveTooLarge);
}
#endif

/* PRIVATE FUNCTIONS **********************************************************/

static VOID MiFlushReleasedSystemPtes(VOID);

//
// The free System Page Table Entries are stored in a bunch of clusters,
// each consisting of one or more PTEs.  These PTE clusters are connected
// in a singly linked list, ordered by increasing cluster size.
//
// A cluster consisting of a single PTE is marked by having the OneEntry flag
// of its PTE set.  The forward link is contained in the NextEntry field.
//
// Clusters containing multiple PTEs have the OneEntry flag of their first PTE
// reset.  The NextEntry field of the first PTE contains the forward link, and
// the size of the cluster is stored in the NextEntry field of its second PTE.
//
// Reserving PTEs currently happens by walking the linked list until a cluster
// is found that contains the requested amount of PTEs or more.  This cluster
// is removed from the list, and the requested amount of PTEs is taken from the
// tail of this cluster.  If any PTEs remain in the cluster, the linked list is
// walked again until a second cluster is found that contains the same amount
// of PTEs or more.  The first cluster is then inserted in front of the second
// one.
//
// Releasing PTEs currently happens by walking the whole linked list, recording
// the first cluster that contains the amount of PTEs to release or more. When
// a cluster is found that is adjacent to the PTEs being released, this cluster
// is removed from the list and subsequently added to the PTEs being released.
// This ensures no two clusters are adjacent, which maximizes their size.
// After the walk is complete, a new cluster is created that contains the PTEs
// being released, which is then inserted in front of the recorded cluster.
//

FORCEINLINE
ULONG
MI_GET_CLUSTER_SIZE(IN PMMPTE Pte)
{
    //
    // First check for a single PTE
    //
    if (Pte->u.List.OneEntry)
        return 1;

    //
    // Then read the size from the trailing PTE
    //
    Pte++;
    return (ULONG)Pte->u.List.NextEntry;
}

PMMPTE
NTAPI
MiReserveAlignedSystemPtes(IN ULONG NumberOfPtes,
                           IN MMSYSTEM_PTE_POOL_TYPE SystemPtePoolType,
                           IN ULONG Alignment)
{
    KIRQL OldIrql;
    PMMPTE PreviousPte, NextPte, ReturnPte;
    ULONG ClusterSize;

    //
    // Sanity check
    //
    ASSERT(Alignment <= PAGE_SIZE);

    //
    // Acquire the System PTE lock
    //
    OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);

Retry:
    //
    // Find the last cluster in the list that doesn't contain enough PTEs
    //
    PreviousPte = &MmFirstFreeSystemPte[SystemPtePoolType];

    while (PreviousPte->u.List.NextEntry != MM_EMPTY_PTE_LIST)
    {
        //
        // Get the next cluster and its size
        //
        NextPte = MmSystemPteBase + PreviousPte->u.List.NextEntry;
        ClusterSize = MI_GET_CLUSTER_SIZE(NextPte);

        //
        // Check if this cluster contains enough PTEs
        //
        if (NumberOfPtes <= ClusterSize)
            break;

        //
        // On to the next cluster
        //
        PreviousPte = NextPte;
    }

    //
    // Make sure we didn't reach the end of the cluster list
    //
    if (PreviousPte->u.List.NextEntry == MM_EMPTY_PTE_LIST)
    {
        if (MiSystemPteFlushCount != 0)
        {
            MiFlushReleasedSystemPtes();
            goto Retry;
        }

        //
        // Release the System PTE lock and return failure
        //
        KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
        return NULL;
    }

    //
    // Unlink the cluster
    //
    PreviousPte->u.List.NextEntry = NextPte->u.List.NextEntry;

    //
    // Check if the reservation spans the whole cluster
    //
    if (ClusterSize == NumberOfPtes)
    {
        //
        // Return the first PTE of this cluster
        //
        ReturnPte = NextPte;

        //
        // Zero the cluster
        //
        if (NextPte->u.List.OneEntry == 0)
        {
            NextPte->u.Long = 0;
            NextPte++;
        }
        NextPte->u.Long = 0;
    }
    else
    {
        //
        // Divide the cluster into two parts
        //
        ClusterSize -= NumberOfPtes;
        ReturnPte = NextPte + ClusterSize;

        //
        // Set the size of the first cluster, zero the second if needed
        //
        if (ClusterSize == 1)
        {
            NextPte->u.List.OneEntry = 1;
            ReturnPte->u.Long = 0;
        }
        else
        {
            NextPte++;
            NextPte->u.List.NextEntry = ClusterSize;
        }

        //
        // Step through the cluster list to find out where to insert the first
        //
        PreviousPte = &MmFirstFreeSystemPte[SystemPtePoolType];

        while (PreviousPte->u.List.NextEntry != MM_EMPTY_PTE_LIST)
        {
            //
            // Get the next cluster
            //
            NextPte = MmSystemPteBase + PreviousPte->u.List.NextEntry;

            //
            // Check if the cluster to insert is smaller or of equal size
            //
            if (ClusterSize <= MI_GET_CLUSTER_SIZE(NextPte))
                break;

            //
            // On to the next cluster
            //
            PreviousPte = NextPte;
        }

        //
        // Retrieve the first cluster and link it back into the cluster list
        //
        NextPte = ReturnPte - ClusterSize;

        NextPte->u.List.NextEntry = PreviousPte->u.List.NextEntry;
        PreviousPte->u.List.NextEntry = NextPte - MmSystemPteBase;
    }

    //
    // Decrease availability
    //
    MmTotalFreeSystemPtes[SystemPtePoolType] -= NumberOfPtes;

    //
    // Release the System PTE lock
    //
    KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);

    //
    // Return the reserved PTEs
    //
    return ReturnPte;
}

PMMPTE
NTAPI
MiReserveSystemPtes(IN ULONG NumberOfPtes,
                    IN MMSYSTEM_PTE_POOL_TYPE SystemPtePoolType)
{
    PMMPTE PointerPte;

    //
    // Use the extended function
    //
    PointerPte = MiReserveAlignedSystemPtes(NumberOfPtes, SystemPtePoolType, 0);

    //
    // Return the PTE Pointer
    //
    return PointerPte;
}

/*
 * PTEs for a high-priority kernel MDL mapping, from the mapping reserve. Only for a
 * caller whose MiReserveSystemPtes(SystemPteSpace) has failed. Released through
 * MiReleaseSystemPtes like any system PTE.
 */
PMMPTE
NTAPI
MiReserveSystemPtesForMapping(IN ULONG NumberOfPtes)
{
    KIRQL OldIrql;
    ULONG Index;
#if DBG
    BOOLEAN Log;
#endif

    ASSERT(NumberOfPtes != 0);

    if (NumberOfPtes > MiMappingReserveMaximum)
    {
        Index = (ULONG)InterlockedIncrement((PLONG)&MiMappingReserveTooLarge);
#if DBG
        if (!(Index & (Index - 1)))
            MiLogMappingReserve("refused a mapping larger than the per-mapping cap", NumberOfPtes);
#endif
        return NULL;
    }

    OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);
    Index = RtlFindClearBitsAndSet(&MiMappingReserveBitmap, NumberOfPtes, MiMappingReserveHint);
    if (Index != MAXULONG)
    {
        MiMappingReserveHint = Index + NumberOfPtes;
        if (MiMappingReserveHint >= MiMappingReservePtes)
            MiMappingReserveHint = 0;

        MiMappingReserveServed++;
        MiMappingReserveInUse += NumberOfPtes;
#if DBG
        /* The first use, and each new high water mark in steps of 64 PTEs */
        Log = (MiMappingReserveServed == 1) ||
              ((MiMappingReserveInUse > MiMappingReserveHighWater) &&
               ((MiMappingReserveInUse / 64) != (MiMappingReserveHighWater / 64)));
#endif
        if (MiMappingReserveInUse > MiMappingReserveHighWater)
            MiMappingReserveHighWater = MiMappingReserveInUse;
    }
    else
    {
        MiMappingReserveRefused++;
#if DBG
        /* The 1st, 2nd, 4th, 8th, ... refusal */
        Log = !(MiMappingReserveRefused & (MiMappingReserveRefused - 1));
#endif
    }
    KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);

#if DBG
    if (Log)
        MiLogMappingReserve((Index == MAXULONG) ? "empty" : "used", NumberOfPtes);
#endif

    if (Index == MAXULONG)
        return NULL;

    return MiMappingReserveStart + Index;
}

static
VOID
MiInsertFreeSystemPtes(IN PMMPTE StartingPte,
                       IN ULONG NumberOfPtes,
                       IN MMSYSTEM_PTE_POOL_TYPE SystemPtePoolType)
{
    ULONG ClusterSize;
    PMMPTE PreviousPte, NextPte, InsertPte;

    //
    // Increase availability
    //
    MmTotalFreeSystemPtes[SystemPtePoolType] += NumberOfPtes;

    //
    // Step through the cluster list to find where to insert the PTEs
    //
    PreviousPte = &MmFirstFreeSystemPte[SystemPtePoolType];
    InsertPte = NULL;

    while (PreviousPte->u.List.NextEntry != MM_EMPTY_PTE_LIST)
    {
        //
        // Get the next cluster and its size
        //
        NextPte = MmSystemPteBase + PreviousPte->u.List.NextEntry;
        ClusterSize = MI_GET_CLUSTER_SIZE(NextPte);

        //
        // Check if this cluster is adjacent to the PTEs being released
        //
        if ((NextPte + ClusterSize == StartingPte) ||
            (StartingPte + NumberOfPtes == NextPte))
        {
            //
            // Add the PTEs in the cluster to the PTEs being released
            //
            NumberOfPtes += ClusterSize;

            if (NextPte < StartingPte)
                StartingPte = NextPte;

            //
            // Unlink this cluster and zero it
            //
            PreviousPte->u.List.NextEntry = NextPte->u.List.NextEntry;

            if (NextPte->u.List.OneEntry == 0)
            {
                NextPte->u.Long = 0;
                NextPte++;
            }
            NextPte->u.Long = 0;

            //
            // Invalidate the previously found insertion location, if any
            //
            InsertPte = NULL;
        }
        else
        {
            //
            // Check if the insertion location is right before this cluster
            //
            if ((InsertPte == NULL) && (NumberOfPtes <= ClusterSize))
                InsertPte = PreviousPte;

            //
            // On to the next cluster
            //
            PreviousPte = NextPte;
        }
    }

    //
    // If no insertion location was found, use the tail of the list
    //
    if (InsertPte == NULL)
        InsertPte = PreviousPte;

    //
    // Create a new cluster using the PTEs being released
    //
    if (NumberOfPtes != 1)
    {
        StartingPte->u.List.OneEntry = 0;

        NextPte = StartingPte + 1;
        NextPte->u.List.NextEntry = NumberOfPtes;
    }
    else
        StartingPte->u.List.OneEntry = 1;

    //
    // Link the new cluster into the cluster list at the insertion location
    //
    StartingPte->u.List.NextEntry = InsertPte->u.List.NextEntry;
    InsertPte->u.List.NextEntry = StartingPte - MmSystemPteBase;
}

/* Called with the System PTE lock held */
static
VOID
MiFlushReleasedSystemPtes(VOID)
{
    ULONG i;

    KeFlushEntireTb(TRUE, TRUE);

    for (i = 0; i < MiSystemPteFlushCount; i++)
    {
        MiInsertFreeSystemPtes(MiSystemPteFlushList[i].StartingPte,
                               MiSystemPteFlushList[i].NumberOfPtes,
                               MiSystemPteFlushList[i].SystemPtePoolType);
    }

    MiSystemPteFlushCount = 0;
    MiSystemPteFlushPtes = 0;
}

/*
 * PTEs that are free in SystemPteSpace, including those released but still waiting for
 * their TLB flush (they are not in MmTotalFreeSystemPtes until then).
 */
ULONG
NTAPI
MiQueryFreeSystemPtes(VOID)
{
    KIRQL OldIrql;
    ULONG i, Free;

    OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);
    Free = MmTotalFreeSystemPtes[SystemPteSpace];
    for (i = 0; i < MiSystemPteFlushCount; i++)
    {
        if (MiSystemPteFlushList[i].SystemPtePoolType == SystemPteSpace)
            Free += MiSystemPteFlushList[i].NumberOfPtes;
    }
    KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
    return Free;
}

/*
 * Called before a page is mapped uncached or write-combined. A page whose
 * write-back mapping was released into the pending batch can still be in
 * other processors' TLBs as write-back, and the same page must not be
 * reachable with two memory types.
 */
VOID
NTAPI
MiFlushReleasedSystemPtesBeforeUncachedMapping(VOID)
{
    KIRQL OldIrql;

    if (MiSystemPteFlushCount == 0)
        return;

    OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);
    if (MiSystemPteFlushCount != 0)
        MiFlushReleasedSystemPtes();
    KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
}

VOID
NTAPI
MiReleaseSystemPtes(IN PMMPTE StartingPte,
                    IN ULONG NumberOfPtes,
                    IN MMSYSTEM_PTE_POOL_TYPE SystemPtePoolType)
{
    KIRQL OldIrql;
    ULONG i;
    BOOLEAN WriteBack = TRUE;

    //
    // Check to make sure the PTE address is within bounds
    //
    ASSERT(NumberOfPtes != 0);
    ASSERT(StartingPte >= MmSystemPtesStart[SystemPtePoolType]);
    ASSERT(StartingPte + NumberOfPtes - 1 <= MmSystemPtesEnd[SystemPtePoolType]);

    /* PTEs of the mapping reserve go back to its bitmap, flushed now: the reserve is used when the
       system is out of PTEs, and its PTEs must be usable again as soon as they are released */
    if ((SystemPtePoolType == SystemPteSpace) &&
        (StartingPte < MiMappingReserveStart + MiMappingReservePtes))
    {
#if DBG
        BOOLEAN Log = FALSE;
#endif
        /* The reserve is the start of the space (MiInitializeSystemPtes), so nothing lies below it */
        ASSERT(StartingPte >= MiMappingReserveStart);
        ASSERT(StartingPte + NumberOfPtes <= MiMappingReserveStart + MiMappingReservePtes);

        RtlZeroMemory(StartingPte, NumberOfPtes * sizeof(MMPTE));
        KeFlushRangeTb(MiPteToAddress(StartingPte), NumberOfPtes, TRUE);

        OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);
        ASSERT(RtlAreBitsSet(&MiMappingReserveBitmap,
                             (ULONG)(StartingPte - MiMappingReserveStart),
                             NumberOfPtes));
        RtlClearBits(&MiMappingReserveBitmap, (ULONG)(StartingPte - MiMappingReserveStart), NumberOfPtes);
        ASSERT(MiMappingReserveInUse >= NumberOfPtes);
        MiMappingReserveInUse -= NumberOfPtes;
#if DBG
        /* Back to unused: at most one line a second */
        if ((MiMappingReserveInUse == 0) && (KeQueryInterruptTime() - MiMappingReserveLastLog >= 10000000))
        {
            MiMappingReserveLastLog = KeQueryInterruptTime();
            Log = TRUE;
        }
#endif
        KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
#if DBG
        if (Log)
            MiLogMappingReserve("unused again", NumberOfPtes);
#endif
        return;
    }

    /* A page must not stay cached in a TLB as uncached or write-combined while it is reused as write-back */
    for (i = 0; i < NumberOfPtes; i++)
    {
        if (StartingPte[i].u.Hard.Valid &&
            (StartingPte[i].u.Hard.CacheDisable ||
             StartingPte[i].u.Hard.WriteThrough ||
             StartingPte[i].u.Hard.LargePage))
        {
            WriteBack = FALSE;
            break;
        }
    }

    //
    // Zero PTEs
    //
    RtlZeroMemory(StartingPte, NumberOfPtes * sizeof(MMPTE));

    if (!WriteBack)
    {
        KeFlushRangeTb(MiPteToAddress(StartingPte), NumberOfPtes, TRUE);

        OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);
        MiInsertFreeSystemPtes(StartingPte, NumberOfPtes, SystemPtePoolType);
        KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
        return;
    }

    //
    // Acquire the System PTE lock
    //
    OldIrql = KeAcquireQueuedSpinLock(LockQueueSystemSpaceLock);

    //
    // The PTEs become free once every processor's TLB has been flushed
    //
    MiSystemPteFlushList[MiSystemPteFlushCount].StartingPte = StartingPte;
    MiSystemPteFlushList[MiSystemPteFlushCount].NumberOfPtes = NumberOfPtes;
    MiSystemPteFlushList[MiSystemPteFlushCount].SystemPtePoolType = SystemPtePoolType;
    MiSystemPteFlushCount++;
    MiSystemPteFlushPtes += NumberOfPtes;

    if ((MiSystemPteFlushCount == MI_SYSTEM_PTE_FLUSH_ENTRIES) ||
        (MiSystemPteFlushPtes >= MI_SYSTEM_PTE_FLUSH_PTES))
    {
        MiFlushReleasedSystemPtes();
    }

    //
    // Release the System PTE lock
    //
    KeReleaseQueuedSpinLock(LockQueueSystemSpaceLock, OldIrql);
}

CODE_SEG("INIT")
VOID
NTAPI
MiInitializeSystemPtes(IN PMMPTE StartingPte,
                       IN ULONG NumberOfPtes,
                       IN MMSYSTEM_PTE_POOL_TYPE PoolType)
{
    //
    // Sanity checks
    //
    ASSERT(NumberOfPtes >= 1);

    //
    // Set the starting and ending PTE addresses for this space
    //
    MmSystemPteBase = MI_SYSTEM_PTE_BASE;
    MmSystemPtesStart[PoolType] = StartingPte;
    MmSystemPtesEnd[PoolType] = StartingPte + NumberOfPtes - 1;
    DPRINT("System PTE space for %d starting at: %p and ending at: %p\n",
           PoolType, MmSystemPtesStart[PoolType], MmSystemPtesEnd[PoolType]);

    //
    // Clear all the PTEs to start with
    //
    RtlZeroMemory(StartingPte, NumberOfPtes * sizeof(MMPTE));

    /* Carve the mapping reserve from the start of the system PTE space: 1/16 of it, at most
       MI_MAPPING_RESERVE_PTES. One mapping may take 1/16 of the reserve, but at least 65 PTEs
       (a 256 KB transfer that does not start on a page boundary), as long as the reserve has them */
    if (PoolType == SystemPteSpace)
    {
        MiMappingReservePtes = min(NumberOfPtes / 16, MI_MAPPING_RESERVE_PTES);
        MiMappingReserveMaximum = min(MiMappingReservePtes, max(MiMappingReservePtes / 16, 65));
        MiMappingReserveStart = StartingPte;
        RtlInitializeBitMap(&MiMappingReserveBitmap, MiMappingReserveBits, MiMappingReservePtes);
        RtlClearAllBits(&MiMappingReserveBitmap);
        MiMappingReserveHint = 0;

        StartingPte += MiMappingReservePtes;
        NumberOfPtes -= MiMappingReservePtes;
#if DBG
        DPRINT1("MM: %lu system PTEs, mapping reserve %lu PTEs, at most %lu per mapping\n",
                NumberOfPtes + MiMappingReservePtes, MiMappingReservePtes, MiMappingReserveMaximum);
#endif
    }

    //
    // Make the first entry free and link it
    //
    StartingPte->u.List.NextEntry = MM_EMPTY_PTE_LIST;
    MmFirstFreeSystemPte[PoolType].u.Long = 0;
    MmFirstFreeSystemPte[PoolType].u.List.NextEntry = StartingPte -
                                                      MmSystemPteBase;

    //
    // The second entry stores the size of this PTE space
    //
    StartingPte++;
    StartingPte->u.Long = 0;
    StartingPte->u.List.NextEntry = NumberOfPtes;

    //
    // We also keep a global for it
    //
    MmTotalFreeSystemPtes[PoolType] = NumberOfPtes;

    //
    // Check if this is the system PTE space
    //
    if (PoolType == SystemPteSpace)
    {
        //
        // Remember how many PTEs we have, the reserve included
        //
        MmTotalSystemPtes = NumberOfPtes + MiMappingReservePtes;
    }
}

/* EOF */
