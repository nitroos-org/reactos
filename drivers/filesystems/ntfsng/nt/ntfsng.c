/*
 * PROJECT:     ReactOS NTFS-NG file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, dispatch, FCB lifetime
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ntfsng.h"
#include "../shim/include/ngos.h"

NG_GLOBAL NgGlobal;

#define NG_STACK_FILL 0x4e474e47UL
#define NG_STACK_MAX_SPAN (128 * 1024)

NTSTATUS NgErrnoToStatus(int Err)
{
    switch (-Err)
    {
        case 0: return STATUS_SUCCESS;
        case NGC_ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
        case NGC_ENOMEM: return STATUS_INSUFFICIENT_RESOURCES;
        case NGC_ENOTDIR: return STATUS_NOT_A_DIRECTORY;
        case NGC_EISDIR: return STATUS_FILE_IS_A_DIRECTORY;
        case NGC_EROFS: return STATUS_MEDIA_WRITE_PROTECTED;
        case NGC_ENAMETOOLONG: return STATUS_OBJECT_NAME_INVALID;
        case NGC_EOPNOTSUPP: return STATUS_NOT_SUPPORTED;
        case NGC_ENOSPC: return STATUS_DISK_FULL;
        case NGC_EEXIST: return STATUS_OBJECT_NAME_COLLISION;
        case NGC_ENOTEMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
        case NGC_EACCES:
        case NGC_EPERM: return STATUS_ACCESS_DENIED;
        case NGC_EFBIG: return STATUS_DISK_FULL;
        case NGC_EBUSY: return STATUS_SHARING_VIOLATION;
        case NGC_EINVAL:
        case NGC_EUCLEAN: return STATUS_FILE_CORRUPT_ERROR;
        default: return STATUS_UNEXPECTED_IO_ERROR;
    }
}

/* Lock timing uses the TSC (cheap to read), calibrated against the performance counter at load. */
#if DBG
static LONGLONG NgPerfFrequency;
#endif

#if DBG
static ULONGLONG NgTicksToUs(LONGLONG Ticks)
{
    return NgPerfFrequency ? (ULONGLONG)(Ticks * 1000000 / NgPerfFrequency) : 0;
}
#endif

#if DBG
/* Histogram of CoreLock hold times (log2 of microseconds) by the main reason of the hold, under CoreLock. */
#define NG_HOLD_BUCKETS 16
enum { NG_HR_COMMIT, NG_HR_ALLOC, NG_HR_WRITE, NG_HR_OTHER, NG_HR_COUNT };
static const char *const NgHoldReason[NG_HR_COUNT] = { "commit", "alloc+runlist", "locked write", "other" };
static ULONG NgHoldHist[NG_HR_COUNT][NG_HOLD_BUCKETS];
static ULONGLONG NgHoldSumUs[NG_HR_COUNT], NgHoldCompUs[NG_HR_COUNT][NG_HT_COUNT];
ULONGLONG NgHoldTicks[NG_HT_COUNT];

static VOID NgNoteHold(ULONGLONG Ticks)
{
    ULONGLONG Us = NgTicksToUs((LONGLONG)Ticks), C = NgHoldTicks[NG_HT_COMMIT], A, W, O;
    ULONG Reason = NG_HR_OTHER, B = 0, i;
    ULONGLONG Best;
    A = NgHoldTicks[NG_HT_SET_SIZE] > C ? NgHoldTicks[NG_HT_SET_SIZE] - C : 0;
    W = NgHoldTicks[NG_HT_WRITE] > C ? NgHoldTicks[NG_HT_WRITE] - C : 0;
    O = Ticks > C + A + W ? Ticks - C - A - W : 0;
    Best = O;
    if (C > Best) { Best = C; Reason = NG_HR_COMMIT; }
    if (A > Best) { Best = A; Reason = NG_HR_ALLOC; }
    if (W > Best) { Reason = NG_HR_WRITE; }
    while (B < NG_HOLD_BUCKETS - 1 && (1ULL << B) < Us)
        B++;
    NgHoldHist[Reason][B]++;
    NgHoldSumUs[Reason] += Us;
    for (i = 0; i < NG_HT_COUNT; i++)
        NgHoldCompUs[Reason][i] += NgTicksToUs((LONGLONG)NgHoldTicks[i]);
}
#endif

#if DBG
/* The request a CoreLock acquisition serves, from the top-level IRP of the thread. */
static UCHAR NgLockCategory(VOID)
{
    PIRP Top = IoGetTopLevelIrp();
    PIO_STACK_LOCATION Stack;
    /* The top-level pointer is not always an IRP: another file system (a CD file system reading a disc
     * image stored here) leaves a pointer to its own thread context */
    if ((ULONG_PTR)Top <= FSRTL_MAX_TOP_LEVEL_IRP_FLAG || Top->Type != IO_TYPE_IRP)
        return NG_LOCK_NO_IRP;
    Stack = IoGetCurrentIrpStackLocation(Top);
    if (Top->Flags & IRP_PAGING_IO)
    {
        if (Stack->MajorFunction == IRP_MJ_READ)
            return NG_LOCK_PAGING_READ;
        if (Stack->MajorFunction == IRP_MJ_WRITE)
            return NG_LOCK_PAGING_WRITE;
    }
    return Stack->MajorFunction <= IRP_MJ_MAXIMUM_FUNCTION ? Stack->MajorFunction : NG_LOCK_NO_IRP;
}
#endif

VOID NgAcquireCore(PNG_VCB Vcb)
{
#if DBG
    LARGE_INTEGER T0, T1;
#endif
    BOOLEAN Waited = FALSE;
    KeEnterCriticalRegion();
    if (ExIsResourceAcquiredExclusiveLite(&Vcb->CoreLock))
    {
        ExAcquireResourceExclusiveLite(&Vcb->CoreLock, TRUE);
        Vcb->CoreDepth++;
        return;
    }
#if DBG
    T0.QuadPart = (LONGLONG)__rdtsc();
#endif
    if (!ExAcquireResourceExclusiveLite(&Vcb->CoreLock, FALSE))
    {
        ExAcquireResourceExclusiveLite(&Vcb->CoreLock, TRUE);
        Waited = TRUE;
    }
    Vcb->CoreDepth = 1;
#if DBG
    T1.QuadPart = (LONGLONG)__rdtsc();
    Vcb->CoreCategory = NgLockCategory();
    Vcb->CoreSince = T1;
    RtlZeroMemory(NgHoldTicks, sizeof(NgHoldTicks));
    Vcb->LockStats.Stat[Vcb->CoreCategory].Acquired++;
    if (Waited)
    {
        Vcb->LockStats.Stat[Vcb->CoreCategory].Contended++;
        Vcb->LockStats.Stat[Vcb->CoreCategory].WaitUs += NgTicksToUs(T1.QuadPart - T0.QuadPart);
    }
#else
    (void)Waited;
#endif
}

VOID NgReleaseCore(PNG_VCB Vcb)
{
    if (Vcb->CoreDepth == 1 && Vcb->Core)
        ngc_icache_trim(Vcb->Core);
    NgReleaseCoreNoTrim(Vcb);
}

/* Releases CoreLock without the inode cache trim (whose evictions may free clusters, which drains the transfers on them). */
VOID NgReleaseCoreNoTrim(PNG_VCB Vcb)
{
    if (--Vcb->CoreDepth == 0)
    {
#if DBG
        LARGE_INTEGER T;
        T.QuadPart = (LONGLONG)__rdtsc();
        Vcb->LockStats.Stat[Vcb->CoreCategory].HeldUs += NgTicksToUs(T.QuadPart - Vcb->CoreSince.QuadPart);
        NgNoteHold((ULONGLONG)(T.QuadPart - Vcb->CoreSince.QuadPart));
#endif
    }
    ExReleaseResourceLite(&Vcb->CoreLock);
    KeLeaveCriticalRegion();
}

/*
 * The "shared" acquisitions (reads, listings, stat, lookups) take CoreLock exclusive.  Parts of the
 * shim were written for one caller at a time (inode reference drops racing lookups, page-cache
 * walks racing a shrink, FGP_NOWAIT not honoured), so the core runs serialised until they are
 * made safe for parallel callers.
 */
VOID NgAcquireCoreShared(PNG_VCB Vcb, NG_SHARED_HOLD *Hold)
{
    Hold->Nested = TRUE;
    NgAcquireCore(Vcb);
}

VOID NgReleaseCoreShared(PNG_VCB Vcb, NG_SHARED_HOLD *Hold)
{
    UNREFERENCED_PARAMETER(Hold);
    NgReleaseCore(Vcb);
}

/* Prints the request types that took CoreLock (at shutdown). */
VOID NgPrintLockStats(PNG_VCB Vcb)
{
    ULONG i;
    DPRINT1("ntfsng: FastIoQueryOpen: %ld answered, %ld left to the ordinary open\n", NgGlobal.FastQueryHits, NgGlobal.FastQueryMisses);
    DPRINT1("ntfsng: paging writes: %lu with the transfer outside CoreLock, %lu under it, %lu written again\n",
            Vcb->DioWrites, Vcb->DioFallbacks, Vcb->DioRedone);
    DPRINT1("ntfsng: deletes at the last close: %ld waits for a stream reference, %ld given up (the file stayed)\n",
            Vcb->DeleteWaits, Vcb->DeleteDropped);
    DPRINT1("ntfsng: gap zero fill: %lu pieces written outside CoreLock\n", Vcb->DioZeroPieces);
    DPRINT1("ntfsng: paging and non-cached reads: %lu with the transfer outside CoreLock, %lu under it\n",
            Vcb->DioReads, Vcb->DioReadFallbacks);
#if DBG
    DPRINT1("ntfsng: unlocked paging writes forced to be written again (DioFault): %lu\n", ngc_dio_forced);
#endif
#if DBG
    {
        ULONG r, b;
        for (r = 0; r < NG_HR_COUNT; r++)
        {
            ULONG N = 0;
            for (b = 0; b < NG_HOLD_BUCKETS; b++)
                N += NgHoldHist[r][b];
            if (!N)
                continue;
            DPRINT1("ntfsng: holds by reason '%s': %lu holds, %I64u us total (commit %I64u, set-size %I64u, write %I64u, writeback %I64u, journal %I64u us)\n",
                    NgHoldReason[r], N, NgHoldSumUs[r], NgHoldCompUs[r][NG_HT_COMMIT], NgHoldCompUs[r][NG_HT_SET_SIZE],
                    NgHoldCompUs[r][NG_HT_WRITE], NgHoldCompUs[r][NG_HT_WRITEBACK], NgHoldCompUs[r][NG_HT_JNL]);
            for (b = 0; b < NG_HOLD_BUCKETS; b++)
                if (NgHoldHist[r][b])
                    DPRINT1("ntfsng: hold %s <= %lu us: %lu\n", NgHoldReason[r], 1UL << b, NgHoldHist[r][b]);
        }
    }
#endif
    for (i = 0; i < NG_LOCK_CATEGORIES; i++)
    {
        NG_LOCK_STAT *S = &Vcb->LockStats.Stat[i];
        if (S->Acquired)
            DPRINT1("ntfsng: lock %02lx: %lu acquired, %lu contended, wait %I64u us, held %I64u us\n",
                    i, S->Acquired, S->Contended, S->WaitUs, S->HeldUs);
    }
}

/*
 * Stack measurement.  On entry to every dispatch routine the unused part of
 * the thread's kernel stack is filled with a pattern; on exit the lowest
 * overwritten word gives the deepest use by this request, including the
 * storage stack below us and any interrupt that nested on this stack.
 */
static ULONG_PTR NgStackFill(VOID)
{
#if DBG
    ULONG_PTR Low, High, Here = (ULONG_PTR)&Low, P;
    IoGetStackLimits(&Low, &High);
    /* A diagnostic must not trust limits that do not describe a kernel stack around us. */
    if (Here <= Low || Here > High || High - Low > NG_STACK_MAX_SPAN || (Low & (PAGE_SIZE - 1)))
        return 0;
    for (P = Low + 256; P + 512 < Here; P += sizeof(ULONG))
        *(volatile ULONG *)P = NG_STACK_FILL;
    return Low;
#else
    return 0;
#endif
}

static VOID NgStackScan(ULONG_PTR Low, UCHAR Major)
{
#if DBG
    ULONG_PTR High, L2, P;
    ULONG Used, Old;
    if (!Low)
        return;
    IoGetStackLimits(&L2, &High);
    if (L2 != Low)
        return;
    for (P = Low + 256; P < High; P += sizeof(ULONG))
        if (*(volatile ULONG *)P != NG_STACK_FILL)
            break;
    Used = (ULONG)(High - P);
    /* requests run on several threads at once: a deeper reading must not be overwritten by a shallower one */
    while (Used > (Old = NgGlobal.MaxStackUsed))
    {
        if (InterlockedCompareExchange((volatile LONG *)&NgGlobal.MaxStackUsed, (LONG)Used, (LONG)Old) == (LONG)Old)
        {
            NgGlobal.MaxStackMajor = Major;
            DPRINT1("ntfsng: stack: new max %lu bytes of %lu (IRP_MJ 0x%x)\n",
                    Used, (ULONG)(High - Low), Major);
            break;
        }
    }
#else
    UNREFERENCED_PARAMETER(Low);
    UNREFERENCED_PARAMETER(Major);
#endif
}

#if DBG
VOID NgStackSample(VOID)
{
    ULONG_PTR Low, High, Here = (ULONG_PTR)&Low;
    ULONG Depth, Old;
    IoGetStackLimits(&Low, &High);
    if (Here <= Low || Here > High)
        return;
    /* the device reads of unlocked transfers come from several threads at once: keep the deepest reading */
    Depth = (ULONG)(High - Here);
    while (Depth > (Old = NgGlobal.MaxStackAtIo))
    {
        if (InterlockedCompareExchange((volatile LONG *)&NgGlobal.MaxStackAtIo, (LONG)Depth, (LONG)Old) == (LONG)Old)
        {
            DPRINT1("ntfsng: stack: core at device read %lu bytes deep\n", Depth);
            break;
        }
    }
}
#endif

PNG_FCB NgAllocateFcb(PNG_VCB Vcb)
{
    PNG_FCB Fcb = ExAllocatePoolWithTag(NonPagedPool, sizeof(NG_FCB), TAG_NTFSNG);
    if (!Fcb)
        return NULL;
    RtlZeroMemory(Fcb, sizeof(*Fcb));
    Fcb->TailZeroFrom = MAXLONGLONG;
    Fcb->Header.NodeTypeCode = NG_NODE_FCB;
    Fcb->Header.NodeByteSize = sizeof(NG_FCB);
    Fcb->Header.Resource = &Fcb->MainResource;
    Fcb->Header.PagingIoResource = &Fcb->PagingIoResource;
    ExInitializeResourceLite(&Fcb->MainResource);
    ExInitializeResourceLite(&Fcb->PagingIoResource);
    ExInitializeResourceLite(&Fcb->PagingWriteLock);
    KeInitializeSpinLock(&Fcb->DioLock);
    KeInitializeEvent(&Fcb->DioEvent, NotificationEvent, FALSE);
    FsRtlInitializeFileLock(&Fcb->FileLock, NULL, NULL);
    KeInitializeSpinLock(&Fcb->RunLock);
    InitializeListHead(&Fcb->CcbList);
    Fcb->Header.IsFastIoPossible = FastIoIsQuestionable;
    Fcb->Vcb = Vcb;
    Fcb->RefCount = 1;
    NgPinVcb(Vcb);
    InterlockedIncrement(&NgGlobal.FcbLive);
    return Fcb;
}

VOID NgPinVcb(PNG_VCB Vcb)
{
    InterlockedIncrement(&Vcb->Pins);
}

/*
 * A dismounted volume with no pin left is deleted: its VPB (the one the storage device lost when the volume was
 * dismounted) and its volume device go.  No pin means that the last file object is closed and the last request is
 * out of the dispatch, and nothing can find the volume again: the storage device has another VPB, which new opens
 * use.  What can still reach it is an open that found the old VPB before the dismount and is on its way (it holds
 * a reference of the VPB, takes the volume device from it, and drops the reference after its create failed), or
 * is finishing.  The VPB's reference count says so: the volume's own reference (taken at the mount) is the only one
 * left when none is.  The volume device then goes with the VPB; until then NgTryReapVcb leaves the volume to
 * the zombie list.  Called by the one that holds Reaping, with none of the volume's locks held.
 */
static BOOLEAN NgReapVcb(PNG_VCB Vcb)
{
    PVPB Vpb = Vcb->Vpb;
    PDEVICE_OBJECT Vdo = Vcb->VolumeDevice;
    BOOLEAN Free;
    KIRQL Irql;

    IoAcquireVpbSpinLock(&Irql);
    Free = Vcb->VpbSwapped && !Vcb->Pins && Vpb->ReferenceCount == 1 && !(Vpb->Flags & VPB_PERSISTENT);
    if (Free)
        Vpb->ReferenceCount = 0;
    IoReleaseVpbSpinLock(Irql);
    if (!Free)
        return FALSE;
    /*
     * Without a tag: the VPB is the one the storage device had at the mount, which the I/O manager allocated, or
     * another file system that dismounted the device before swapped in with its own tag (FAT, CDFS, UDFS, btrfs).
     * IopDeleteDevice frees a VPB of unknown origin the same way.
     */
    ExFreePool(Vpb);
    if (Vcb->PagingReserveIrp)
        IoFreeIrp(Vcb->PagingReserveIrp);
    if (Vcb->PagingReserveMdl)
        IoFreeMdl(Vcb->PagingReserveMdl);
    FsRtlNotifyUninitializeSync(&Vcb->NotifySync);
    FsRtlDeleteTunnelCache(&Vcb->Tunnel);
    ExDeleteResourceLite(&Vcb->CoreLock);
    ExDeleteResourceLite(&Vcb->CreateGate);
    ExDeleteResourceLite(&Vcb->NotifyPathLock);
    ExDeleteNPagedLookasideList(&Vcb->DioBounce);
    /* The reference the I/O manager took on the storage device for the mount (IopMountVolume) goes with the volume. */
    ObDereferenceObject(Vcb->StorageDevice);
    IoDeleteDevice(Vdo);
    return TRUE;
}

/* Tries again for the volumes on the zombie list, until none is left or they stay for about 20 s (an open that never ends). */
static BOOLEAN NgReapZombies(VOID)
{
    LIST_ENTRY Local;
    PLIST_ENTRY Entry;
    BOOLEAN Left;

    InitializeListHead(&Local);
    ExAcquireFastMutex(&NgGlobal.VcbListLock);
    while (!IsListEmpty(&NgGlobal.Zombies))
        InsertTailList(&Local, RemoveHeadList(&NgGlobal.Zombies));
    ExReleaseFastMutex(&NgGlobal.VcbListLock);
    while (!IsListEmpty(&Local))
    {
        PNG_VCB Vcb;

        Entry = RemoveHeadList(&Local);
        Vcb = CONTAINING_RECORD(Entry, NG_VCB, GlobalLinks);
        if (InterlockedCompareExchange(&Vcb->Reaping, 1, 0) == 0)
        {
            if (NgReapVcb(Vcb))
                continue;
            InterlockedExchange(&Vcb->Reaping, 0);
        }
        ExAcquireFastMutex(&NgGlobal.VcbListLock);
        InsertTailList(&NgGlobal.Zombies, Entry);
        ExReleaseFastMutex(&NgGlobal.VcbListLock);
    }
    ExAcquireFastMutex(&NgGlobal.VcbListLock);
    Left = !IsListEmpty(&NgGlobal.Zombies);
    ExReleaseFastMutex(&NgGlobal.VcbListLock);
    return Left;
}

static VOID NTAPI NgZombieWork(PDEVICE_OBJECT DeviceObject, PVOID Context)
{
    LARGE_INTEGER Delay;
    ULONG Tries;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);
    Delay.QuadPart = -500000;           /* 50 ms */
    for (;;)
    {
        for (Tries = 0; Tries < 400; Tries++)
        {
            if (!NgReapZombies())
                break;
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
        InterlockedExchange(&NgGlobal.ZombieQueued, 0);
        /* One added meanwhile (it saw the item queued) is not lost; the ones that stayed for the whole time wait for the next. */
        if (Tries >= 400 || !NgReapZombies() || InterlockedCompareExchange(&NgGlobal.ZombieQueued, 1, 0) != 0)
            break;
    }
}

/* The last pin of a volume is gone (or the work item looks again): delete it if nothing reaches it, else leave it to the work item. */
static VOID NgTryReapVcb(PNG_VCB Vcb)
{
    BOOLEAN Add;

    if (InterlockedCompareExchange(&Vcb->Reaping, 1, 0) != 0)
        return;
    /* A volume on the zombie list (or taken off it by the work item for a look) is deleted by the work item only, which
     * holds it off every list then: deleted here, it would stay linked.  Zombie is read after Reaping is taken. */
    if (!Vcb->Zombie && NgReapVcb(Vcb))
        return;
    ExAcquireFastMutex(&NgGlobal.VcbListLock);
    Add = !Vcb->Zombie;
    if (Add)
    {
        Vcb->Zombie = TRUE;
        InsertTailList(&NgGlobal.Zombies, &Vcb->GlobalLinks);
    }
    ExReleaseFastMutex(&NgGlobal.VcbListLock);
    InterlockedExchange(&Vcb->Reaping, 0);
    if (NgGlobal.ZombieItem && InterlockedCompareExchange(&NgGlobal.ZombieQueued, 1, 0) == 0)
        IoQueueWorkItem(NgGlobal.ZombieItem, NgZombieWork, DelayedWorkQueue, NULL);
}

VOID NgUnpinVcb(PNG_VCB Vcb)
{
    if (InterlockedDecrement(&Vcb->Pins) == 0)
    {
        /* Pins reach 0 only once the mount's own pin is dropped, which the dismount does last. */
        ASSERT(Vcb->Dismounted && !Vcb->Core);
        NgTryReapVcb(Vcb);
    }
}

/*
 * Mm and Cc keep file objects (and so FCBs) of cached files alive long after
 * the last handle is closed.  An FCB without open handles therefore parks its
 * core inode and re-acquires it by MFT number on the next paging read.
 * Both run under the core lock, by a caller that holds a counted reference to
 * the FCB (NgDereferenceFcb relies on it).
 */
/* The node of a parked FCB's file or stream, got by record number: a counted reference for the caller. */
static int NgGetParkedNode(PNG_FCB Fcb, ngc_node **Out)
{
    ngc_node *Base, *Stream;
    int Err;
    if (Fcb->Deleted)
        return -NGC_ENOENT;
    Err = ngc_iget(Fcb->Vcb->Core, Fcb->MftNo, &Base);
    if (Err)
        return Err;
    if (Fcb->Stat.mft_ref >> 48)
    {
        /* The record number may have been reused since the node was parked: compare the sequence. */
        struct ngc_stat St;
        ngc_stat(Base, &St);
        if ((St.mft_ref >> 48) != (Fcb->Stat.mft_ref >> 48))
        {
            ngc_put(Base);
            return -NGC_ENOENT;
        }
    }
    if (Fcb->Stream.Length)
    {
        Err = ngc_open_stream(Fcb->Vcb->Core, Base, Fcb->Stream.Buffer, Fcb->Stream.Length / sizeof(WCHAR), &Stream);
        ngc_put(Base);
        if (Err)
            return Err;
        Base = Stream;
    }
    *Out = Base;
    return 0;
}

int NgEnsureNode(PNG_FCB Fcb)
{
    ngc_node *Base;
    int Err;
    if (Fcb->Node || !Fcb->HasNode)
        return Fcb->Node ? 0 : -NGC_EINVAL;
    Err = NgGetParkedNode(Fcb, &Base);
    if (Err)
        return Err;
    /* Two shared holders may get here at once: the first node stays. */
    if (InterlockedCompareExchangePointer((PVOID *)&Fcb->Node, Base, NULL) != NULL)
        ngc_put(Base);
    return 0;
}

/*
 * Only under an exclusive hold: a shared holder may be using the node.  The node may belong to a file that lost
 * its last name while this FCB held it (opens list their FCB in the hold of their walk, so no longer the open that
 * raced a delete; kept for any other path that unlinks a file this FCB does not know of): this put frees the record,
 * whose number a new file can then get, so the FCB is deleted and leaves the lookup list here, before a create of
 * that new file could find it by the number.
 */
VOID NgParkNode(PNG_FCB Fcb)
{
    if (Fcb->Node && !Fcb->IsRoot)
    {
        if (!Fcb->Deleted && NgNodeGone(Fcb->Node))
            NgUnlistFcb(Fcb);
        ngc_put(Fcb->Node);
        Fcb->Node = NULL;
    }
}

/* After an unlink (CoreLock held): TRUE when the node's record lost its last name and is free. */
BOOLEAN NgNodeGone(ngc_node *Node)
{
    return ngc_unlinked(Node) != 0;
}

/* Fills Fcb->Stat and the Cc file sizes from the core inode. */
static VOID NgFillStatLocked(PNG_FCB Fcb);

/*
 * Refreshes Fcb->Stat and the FCB header sizes from the core.  The main resource (shared) keeps
 * this away from size changes, which hold it exclusive: a size sampled before an extending write
 * and stored after it would make the next write shrink the file.
 */
VOID NgFillStat(PNG_FCB Fcb)
{
    ExAcquireResourceSharedLite(Fcb->Header.Resource, TRUE);
    NgFillStatLocked(Fcb);
    ExReleaseResourceLite(Fcb->Header.Resource);
}

static VOID NgFillStatLocked(PNG_FCB Fcb)
{
    NG_SHARED_HOLD Hold;
    struct ngc_stat St;
    if (!Fcb->HasNode)
        return;
    NgAcquireCoreShared(Fcb->Vcb, &Hold);
    if (Fcb->Node)
    {
        /* Filled in a local: another shared holder may be reading or filling Fcb->Stat. */
        ngc_stat(Fcb->Node, &St);
    }
    else
    {
        /*
         * A parked FCB (no handle had a use for the node yet): read through a node got and put back in this hold.
         * Keeping it would make the last cleanup of the handle take CoreLock again to park it.  CoreLock is held, so
         * nobody parks or attaches a node meanwhile (both run under it).
         */
        ngc_node *Tmp;
        if (!Fcb->HasNode || NgGetParkedNode(Fcb, &Tmp))
        {
            NgReleaseCoreShared(Fcb->Vcb, &Hold);
            return;
        }
        ngc_stat(Tmp, &St);
        ngc_put(Tmp);
    }
    NgReleaseCoreShared(Fcb->Vcb, &Hold);
    NgSetStat(Fcb, &St);
}

/* Takes @St as the file's state: Fcb->Stat and what the cache manager reads from the header.  No lock of the core. */
VOID NgSetStat(PNG_FCB Fcb, const struct ngc_stat *St)
{
    LONGLONG Alloc;
    Fcb->Stat = *St;
    if (Fcb->SectionObjectPointers.SharedCacheMap && Fcb->Header.FileSize.QuadPart != (LONGLONG)Fcb->Stat.size)
        DPRINT1("ntfsng: BUG: cached %I64x header size %I64d, core size %I64u\n", Fcb->MftNo,
                Fcb->Header.FileSize.QuadPart, Fcb->Stat.size);
    Fcb->MftNo = Fcb->Stat.mft_ref & 0xffffffffffffULL;
    Fcb->Header.FileSize.QuadPart = Fcb->Stat.size;
    Fcb->Header.ValidDataLength.QuadPart = Fcb->Stat.size;
    /* Cc needs AllocationSize >= FileSize; compressed and sparse streams report less on disk. */
    Alloc = (Fcb->Stat.size + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1);
    if ((LONGLONG)Fcb->Stat.alloc > Alloc)
        Alloc = Fcb->Stat.alloc;
    Fcb->Header.AllocationSize.QuadPart = Alloc;
    if (Alloc > Fcb->CachedEnd)
        Fcb->CachedEnd = Alloc;
}

VOID NgDereferenceFcb(PNG_FCB Fcb)
{
    PNG_VCB Vcb = Fcb->Vcb;
    BOOLEAN Free, Core = FALSE;

    /*
     * A last reference to an FCB with a node is dropped under CoreLock, held from before the FCB
     * leaves the list until its node is put: a dismount either finds the FCB in its snapshot or,
     * as it unmounts under CoreLock, waits for the put.  Every new reference is taken under
     * FcbListLock, and whoever attaches or parks a node holds a counted reference, so with
     * RefCount 1 seen under it nobody else can give the FCB a node meanwhile.
     */
    for (;;)
    {
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (Core || Fcb->RefCount != 1 || !Fcb->Node)
            break;
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        NgAcquireCore(Vcb);
        Core = TRUE;
    }
    Free = (InterlockedDecrement(&Fcb->RefCount) == 0);
    if (Free)
        NgFcbRemoveLocked(Fcb);
    if (Free && Fcb->IsPagingFile)
        Vcb->PagingFiles--;
    if (Free && Vcb->VolumeFcb == Fcb)
        Vcb->VolumeFcb = NULL;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (Free && Fcb->Node)
    {
        /* Unreachable without CoreLock (a node with RefCount 1 was seen above); never put into a
         * core a dismount has freed. */
        if (!Core)
        {
            NgAcquireCore(Vcb);
            Core = TRUE;
        }
        if (Vcb->Core)
            ngc_put(Fcb->Node);
        else
            DPRINT1("ntfsng: BUG: FCB %p for %I64x kept a node across the dismount\n", Fcb, Fcb->MftNo);
    }
    if (Core)
        NgReleaseCore(Vcb);
    if (!Free)
        return;
    FsRtlUninitializeFileLock(&Fcb->FileLock);
    ngc_home_free(Fcb->Home);
    if (Fcb->Runs)
        ExFreePoolWithTag(Fcb->Runs, TAG_NTFSNG);
    if (Fcb->DelPath.Buffer)
        ExFreePoolWithTag(Fcb->DelPath.Buffer, TAG_NTFSNG);
    ExDeleteResourceLite(&Fcb->MainResource);
    ExDeleteResourceLite(&Fcb->PagingIoResource);
    ExDeleteResourceLite(&Fcb->PagingWriteLock);
    InterlockedDecrement(&NgGlobal.FcbLive);
    ExFreePoolWithTag(Fcb, TAG_NTFSNG);
    /* After the free, the last thing of this function that touches the volume: the last pin deletes it. */
    NgUnpinVcb(Vcb);
}

/* EA writes are not implemented. */
static NTSTATUS NgRefuseWrite(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    UNREFERENCED_PARAMETER(Irp);
    return Vcb->ReadOnly ? STATUS_MEDIA_WRITE_PROTECTED : STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NgUnsupported(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    return STATUS_INVALID_DEVICE_REQUEST;
}

/* TRUE for an open of the volume itself (\\.\C:), whose requests go to the storage stack. */
static BOOLEAN NgIsVolumeOpen(PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject ? FileObject->FsContext : NULL;
    return Fcb && Fcb->IsVolume;
}

/*
 * Requests on a volume handle that may reach the core run under the create gate (shared), as creates
 * and cleanups do: a dismount, which takes it exclusive, then either runs before them (they see the
 * volume dismounted) or after them, never while they use the core it frees.  The lock holder can send
 * them on other threads of an asynchronous handle while its own dismount runs.  Lock, unlock and
 * dismount take the gate themselves, exclusive (an unlock may dismount, NgEndLock).
 */
static BOOLEAN NgVolumeRequestGated(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    UCHAR Major = Stack->MajorFunction;
    if (!NgIsVolumeOpen(Irp) || (Irp->Flags & IRP_PAGING_IO))
        return FALSE;
    if (Major == IRP_MJ_CREATE || Major == IRP_MJ_CLEANUP || Major == IRP_MJ_CLOSE ||
        Major == IRP_MJ_DEVICE_CONTROL || Major == IRP_MJ_LOCK_CONTROL)
        return FALSE;
    if (Major == IRP_MJ_FILE_SYSTEM_CONTROL)
    {
        ULONG Code = Stack->Parameters.FileSystemControl.FsControlCode;
        if (Stack->MinorFunction != IRP_MN_USER_FS_REQUEST && Stack->MinorFunction != IRP_MN_KERNEL_CALL)
            return FALSE;
        if (Code == FSCTL_LOCK_VOLUME || Code == FSCTL_UNLOCK_VOLUME || Code == FSCTL_DISMOUNT_VOLUME)
            return FALSE;
    }
    return TRUE;
}

/*
 * Volume handles pass storage IOCTLs (geometry, partition info, mount manager queries)
 * through.  Files and directories refuse device controls: kernel32 takes a
 * directory whose handle answers IOCTL_MOUNTDEV_QUERY_DEVICE_NAME for a volume root.
 */
static NTSTATUS NgPassToStorage(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    if (!NgIsVolumeOpen(Irp))
    {
        /* A device control on a file or directory handle is a bad parameter, not an unknown request: a program
         * that asks for the volume of such a handle (GetVolumeNameForVolumeMountPoint on a folder that is no
         * mount point) is expected to see ERROR_INVALID_PARAMETER (kernel32 volume test). */
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Vcb->StorageDevice, Irp);
}

/*
 * PnP requests for the storage device under a mounted volume come to the volume device: the I/O
 * manager sends them there through the VPB.  They go on to the storage device, which must see them
 * (a partition device deletes its links and interfaces at its removal).  A query for an orderly
 * removal is refused here when the volume is in use or cannot be written back (NgQueryRemove), and
 * then does not reach the device.  A removal is passed on after NgDismountForRemoval, which writes
 * nothing unless the removal was asked for first: a surprise-removed device is cut off before the
 * request goes down, so no write of this mount reaches it at any point.  Handled before the
 * dismounted and medium checks: a dismounted or fenced volume device still passes them on.
 */
static NTSTATUS NgPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    UCHAR Minor = IoGetCurrentIrpStackLocation(Irp)->MinorFunction;
    NTSTATUS Status = STATUS_SUCCESS;

    FsRtlEnterFileSystem();
    if (Minor == IRP_MN_QUERY_REMOVE_DEVICE)
        Status = NgQueryRemove(Vcb);
    else if (Minor == IRP_MN_CANCEL_REMOVE_DEVICE)
        NgCancelRemove(Vcb);
    else if (Minor == IRP_MN_SURPRISE_REMOVAL || Minor == IRP_MN_REMOVE_DEVICE)
        NgDismountForRemoval(Vcb, Minor == IRP_MN_SURPRISE_REMOVAL);
    FsRtlExitFileSystem();

    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Vcb->StorageDevice, Irp);
}

/* IRP_MJ_CLEANUP on a dismounted volume (from NgCleanup, which gave up the volume lock): only the handle's own state, the core is gone. */
NTSTATUS NgCleanupDismounted(PNG_VCB Vcb, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_CCB Ccb = FileObject->FsContext2;

    if (!Fcb)
        return STATUS_SUCCESS;
    if (Fcb->IsDirectory && Vcb->NotifySync && Ccb)
        FsRtlNotifyCleanup(Vcb->NotifySync, &Vcb->DirNotifyList, Ccb);
    if (!Fcb->IsDirectory && !Fcb->IsVolume)
    {
        FsRtlFastUnlockAll(&Fcb->FileLock, FileObject, IoGetRequestorProcess(Irp), NULL);
        CcUninitializeCacheMap(FileObject, NULL, NULL);
    }
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    IoRemoveShareAccess(FileObject, &Fcb->ShareAccess);
    Fcb->OpenHandles--;
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    FileObject->Flags |= FO_CLEANUP_COMPLETE;
    return STATUS_SUCCESS;
}

/*
 * Requests on a dismounted volume: closes and cleanups go on, the volume handle reads and writes the
 * disk directly while it still holds the lock and may unlock, device controls pass to the storage
 * device; everything else fails with STATUS_VOLUME_DISMOUNTED, also the handle's reads and writes
 * after the unlock, as on Windows (the volume may be mounted again under it by then).
 */
static NTSTATUS NgDismountedRequest(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    PNG_FCB Fcb = Stack->FileObject ? Stack->FileObject->FsContext : NULL;
    BOOLEAN Volume = Fcb && Fcb->IsVolume;

    switch (Stack->MajorFunction)
    {
        case IRP_MJ_CLOSE:
            return NgClose(DeviceObject, Irp);
        case IRP_MJ_CLEANUP:
            return NgCleanup(DeviceObject, Irp);
        case IRP_MJ_READ:
            return Volume && Vcb->LockedBy == Stack->FileObject ? NgRead(DeviceObject, Irp) : STATUS_VOLUME_DISMOUNTED;
        case IRP_MJ_WRITE:
            if (!Volume && Fcb && !Fcb->IsPagingFile && (Irp->Flags & IRP_PAGING_IO))
                return NgDropPagingWrite(Vcb, Fcb, Irp, Stack->Parameters.Write.Length);
            return Volume && Vcb->LockedBy == Stack->FileObject ? NgWrite(DeviceObject, Irp) : STATUS_VOLUME_DISMOUNTED;
        case IRP_MJ_FLUSH_BUFFERS:
            return Volume ? STATUS_SUCCESS : STATUS_VOLUME_DISMOUNTED;
        case IRP_MJ_FILE_SYSTEM_CONTROL:
            if (Volume && (Stack->MinorFunction == IRP_MN_USER_FS_REQUEST || Stack->MinorFunction == IRP_MN_KERNEL_CALL) &&
                Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_UNLOCK_VOLUME)
                return NgFileSystemControl(DeviceObject, Irp);
            return STATUS_VOLUME_DISMOUNTED;
        default:
            return STATUS_VOLUME_DISMOUNTED;
    }
}

/* Fast I/O: cached reads go straight to Cc (FsRtlCopyRead); everything else takes the IRP path. */
static BOOLEAN NTAPI NgFastIoCheckIfPossible(PFILE_OBJECT FileObject, PLARGE_INTEGER FileOffset, ULONG Length,
                                             BOOLEAN Wait, ULONG LockKey, BOOLEAN CheckForReadOperation,
                                             PIO_STATUS_BLOCK IoStatus, PDEVICE_OBJECT DeviceObject)
{
    PNG_FCB Fcb = FileObject ? FileObject->FsContext : NULL;
    LARGE_INTEGER Len;
    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(IoStatus);
    UNREFERENCED_PARAMETER(DeviceObject);
    if (!CheckForReadOperation || !Fcb || Fcb->IsVolume || Fcb->IsDirectory)
        return FALSE;
    /* Cached data of a medium that is gone, or may be: the IRP path verifies first. */
    if (Fcb->Vcb->WrongMedia || (Fcb->Vcb->Removable && (Fcb->Vcb->Vpb->RealDevice->Flags & DO_VERIFY_VOLUME)))
        return FALSE;
    Len.QuadPart = Length;
    return FsRtlFastCheckLockForRead(&Fcb->FileLock, FileOffset, &Len, LockKey, FileObject, PsGetCurrentProcess());
}

static BOOLEAN NTAPI NgFastIoWrite(PFILE_OBJECT FileObject, PLARGE_INTEGER FileOffset, ULONG Length,
                                   BOOLEAN Wait, ULONG LockKey, PVOID Buffer, PIO_STATUS_BLOCK IoStatus,
                                   PDEVICE_OBJECT DeviceObject)
{
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(FileOffset);
    UNREFERENCED_PARAMETER(Length);
    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(LockKey);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(IoStatus);
    UNREFERENCED_PARAMETER(DeviceObject);
    return FALSE;
}

static FAST_IO_DISPATCH NgFastIoDispatch;

typedef NTSTATUS (*NG_HANDLER)(PDEVICE_OBJECT, PIRP);
static NG_HANDLER NgHandlers[IRP_MJ_MAXIMUM_FUNCTION + 1];

/*
 * A request on a volume whose medium was replaced fails (cleanup and close aside).  On removable media
 * a pending media change is verified first, so requests on open handles notice it too, not only opens
 * (creates verify in NgCreate, where a new medium means a reparse).  Requests that cannot wait for a
 * verify (paging I/O, raised IRQL) fail while one is pending.
 */
static NTSTATUS NgMediumGone(PNG_VCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    UCHAR Major = Stack->MajorFunction;
    NTSTATUS Status;
    if (Major == IRP_MJ_CLEANUP || Major == IRP_MJ_CLOSE ||
        (Major == IRP_MJ_FILE_SYSTEM_CONTROL && Stack->MinorFunction == IRP_MN_VERIFY_VOLUME))
        return STATUS_SUCCESS;
    /* Locking the volume and ejecting the medium stay possible on a volume whose medium is gone. */
    if (Major == IRP_MJ_FILE_SYSTEM_CONTROL && Stack->MinorFunction == IRP_MN_USER_FS_REQUEST &&
        (Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_LOCK_VOLUME ||
         Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_UNLOCK_VOLUME ||
         Stack->Parameters.FileSystemControl.FsControlCode == FSCTL_DISMOUNT_VOLUME))
        return STATUS_SUCCESS;
    if (Major == IRP_MJ_DEVICE_CONTROL &&
        (Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_STORAGE_EJECT_MEDIA ||
         Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_EJECT_MEDIA ||
         Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_STORAGE_MEDIA_REMOVAL ||
         Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_MEDIA_REMOVAL))
        return STATUS_SUCCESS;
    if (Vcb->Removable && !Vcb->WrongMedia && Major != IRP_MJ_CREATE &&
        (Vcb->Vpb->RealDevice->Flags & DO_VERIFY_VOLUME))
    {
        if ((Irp->Flags & IRP_PAGING_IO) || KeGetCurrentIrql() != PASSIVE_LEVEL)
            return STATUS_VERIFY_REQUIRED;
        Status = NgCheckMedium(Vcb);
        if (!NT_SUCCESS(Status))
            return Vcb->WrongMedia ? STATUS_FILE_INVALID : Status;
    }
    return Vcb->WrongMedia ? STATUS_FILE_INVALID : STATUS_SUCCESS;
}

/*
 * The single dispatch entry: enters the file system, measures stack use and
 * completes the IRP with the handler's status (handlers never pend).
 */
static NTSTATUS NgDispatchRequest(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UCHAR Major = Stack->MajorFunction;
    BOOLEAN TopLevel = FALSE;
    PERESOURCE Gate = NULL;
    ULONG_PTR Low;
    NTSTATUS Status;
#if DBG
    ULONGLONG T0 = __rdtsc();
#endif

    /* Not a request of this file system: the storage device completes it (NgPnp). */
    if (DeviceObject != NgGlobal.ControlDevice && Major == IRP_MJ_PNP)
        return NgPnp(DeviceObject, Irp);

    Low = NgStackFill();
    FsRtlEnterFileSystem();
    if (!IoGetTopLevelIrp())
    {
        IoSetTopLevelIrp(Irp);
        TopLevel = TRUE;
    }
    Irp->IoStatus.Information = 0;
    if (DeviceObject != NgGlobal.ControlDevice && NgVolumeRequestGated(Irp, Stack))
    {
        Gate = &((PNG_VCB)DeviceObject->DeviceExtension)->CreateGate;
        ExAcquireResourceSharedLite(Gate, TRUE);
    }
    if (DeviceObject == NgGlobal.ControlDevice && Major != IRP_MJ_FILE_SYSTEM_CONTROL)
    {
        /* The control device only accepts opens/closes and mount requests. */
        if (Major == IRP_MJ_SHUTDOWN)
            Status = NgShutdown(DeviceObject, Irp);
        else
            Status = (Major == IRP_MJ_CREATE || Major == IRP_MJ_CLEANUP || Major == IRP_MJ_CLOSE)
                     ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
        if (Major == IRP_MJ_CREATE)
            Irp->IoStatus.Information = FILE_OPENED;
    }
    else if (DeviceObject != NgGlobal.ControlDevice && ((PNG_VCB)DeviceObject->DeviceExtension)->Dismounted &&
             !(Major == IRP_MJ_DEVICE_CONTROL && NgIsVolumeOpen(Irp)))
    {
        Status = NgDismountedRequest(DeviceObject, Irp);
    }
    else if (DeviceObject != NgGlobal.ControlDevice && Major == IRP_MJ_WRITE &&
             NgDropIfDiscardable((PNG_VCB)DeviceObject->DeviceExtension, Irp, &Status))
    {
        /* Before the medium checks: a refused page write is retried forever (see NgDropPagingWrite). */
    }
    else if (DeviceObject != NgGlobal.ControlDevice &&
             !NT_SUCCESS(Status = NgMediumGone((PNG_VCB)DeviceObject->DeviceExtension, Irp, Stack)))
    {
        /* Status says why */
    }
    else if (Major == IRP_MJ_DEVICE_CONTROL && DeviceObject != NgGlobal.ControlDevice)
    {
        /* Passed down: the storage stack completes it. */
        Status = NgPassToStorage(DeviceObject, Irp);
        goto out;
    }
    else if (Major == IRP_MJ_LOCK_CONTROL)
    {
        /* FsRtl completes lock IRPs itself. */
        Status = NgLockControl(DeviceObject, Irp);
        goto out;
    }
    else
    {
        Status = NgHandlers[Major](DeviceObject, Irp);
    }
    if (Gate)
    {
        /* Before completion: a completion routine may lock or dismount the volume, which takes the gate exclusive. */
        ExReleaseResourceLite(Gate);
        Gate = NULL;
    }
    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_DISK_INCREMENT : IO_NO_INCREMENT);
    }
out:
    if (Gate)
        ExReleaseResourceLite(Gate);
    if (TopLevel)
        IoSetTopLevelIrp(NULL);
    FsRtlExitFileSystem();
    NgStackScan(Low, Major);
#if DBG
    ngos_prof(NGP_IRP + Major, T0, 0);
#endif
    return Status;
}

/*
 * The request holds a pin on its volume from its start to after its last use of it: the last pin of a dismounted
 * volume deletes the volume (NgReapVcb), and the close of the last file object is such a request.
 */
static NTSTATUS NTAPI NgDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PNG_VCB Vcb;
    NTSTATUS Status;

    if (DeviceObject == NgGlobal.ControlDevice)
        return NgDispatchRequest(DeviceObject, Irp);
    Vcb = DeviceObject->DeviceExtension;
    NgPinVcb(Vcb);
    Status = NgDispatchRequest(DeviceObject, Irp);
    NgUnpinVcb(Vcb);
    return Status;
}

/* Reads a REG_DWORD from the service key; 0 if it is absent. */
ULONG NgReadDword(PUNICODE_STRING KeyPath, PCWSTR Name)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING ValueName;
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    HANDLE Key;
    ULONG Length, Value = 0;
    NTSTATUS Status;

    InitializeObjectAttributes(&Oa, KeyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_READ, &Oa);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ntfsng: cannot open %wZ (0x%08lx)\n", KeyPath, Status);
        return 0;
    }
    RtlInitUnicodeString(&ValueName, Name);
    Status = ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
    if (NT_SUCCESS(Status) && Info->Type == REG_DWORD && Info->DataLength == sizeof(ULONG))
        Value = *(PULONG)Info->Data;
    ZwClose(Key);
    return Value;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name;
    NTSTATUS Status;
    ULONG i;
    int Err;

    DPRINT1("ntfsng: NTFS on the Linux fs/ntfs core (v7.3-rc6), loading\n");
    /* Queried once here, at PASSIVE_LEVEL: later callers may hold a spin lock. */
    ngos_physical_pages();
    ngos_low_memory_init();
    ExInitializeFastMutex(&NgGlobal.VcbListLock);
    InitializeListHead(&NgGlobal.VcbList);
    InitializeListHead(&NgGlobal.Zombies);
#if DBG
    {
        LARGE_INTEGER F, P0, P1, Delay;
        ULONGLONG C0, C1;
        P0 = KeQueryPerformanceCounter(&F);
        C0 = __rdtsc();
        Delay.QuadPart = -20 * 10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        P1 = KeQueryPerformanceCounter(NULL);
        C1 = __rdtsc();
        if (P1.QuadPart > P0.QuadPart)
            NgPerfFrequency = (LONGLONG)((C1 - C0) * (ULONGLONG)F.QuadPart / (ULONGLONG)(P1.QuadPart - P0.QuadPart));
        NgProfile.TicksPerSecond = (ULONGLONG)NgPerfFrequency;
        DPRINT1("ntfsng: lock timing at %I64d ticks/s\n", NgPerfFrequency);
    }
#endif
#if DBG
    /* Test hooks, checked builds only: "PermissiveOpen", "ReadOnly", "MountCheck"=1 (the mount-time check at every mount). */
    NgGlobal.PermissiveOpen = NgReadDword(RegistryPath, L"PermissiveOpen");
    NgGlobal.ForceReadOnly = NgReadDword(RegistryPath, L"ReadOnly");
    ngc_check_always = NgReadDword(RegistryPath, L"MountCheck") == 1;
#endif
    {
        /* The system-wide NTFS switch for short names (0 = create them, as on Windows). */
        UNICODE_STRING Fs = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem");
        NgGlobal.Disable8dot3 = NgReadDword(&Fs, L"NtfsDisable8dot3NameCreation") == 1;
    }
#if DBG
    NgGlobal.RegPath.Buffer = NgGlobal.RegPathBuffer;
    NgGlobal.RegPath.MaximumLength = sizeof(NgGlobal.RegPathBuffer);
    RtlCopyUnicodeString(&NgGlobal.RegPath, RegistryPath);
    DPRINT1("ntfsng: ReadOnly=%lu\n", NgGlobal.ForceReadOnly);
    i = NgReadDword(RegistryPath, L"JournalFault");
    if (i)
    {
        /* Test only: stop the machine inside one commit between JournalFault and 2*JournalFault. */
        LARGE_INTEGER Now;
        ULONG Target;
        KeQuerySystemTime(&Now);
        Target = i + (ULONG)((ULONGLONG)Now.QuadPart / 10000 % i);
        ngc_set_journal_fault(Target);
        DPRINT1("ntfsng: JournalFault: the system stops in the middle of commit %lu\n", Target);
    }
#endif
#if DBG
    i = NgReadDword(RegistryPath, L"JournalFaultStage");
    if (i)
        ngc_set_journal_fault_stage(i);
    i = NgReadDword(RegistryPath, L"JournalHdrFail");
    if (i)
    {
        /* Test only: the next JournalHdrFail writes of a COMMITTED header, from commit JournalHdrFailAfter on, report a failure
         * (the write itself reached the medium). */
        ULONG After = NgReadDword(RegistryPath, L"JournalHdrFailAfter");
        ngc_set_journal_hdr_fail(i, After);
        DPRINT1("ntfsng: JournalHdrFail: the next %lu COMMITTED header writes after commit %lu report a failure\n", i, After);
    }
    i = NgReadDword(RegistryPath, L"JournalStall");
    if (i)
    {
        /* Test only: the unlocked journal I/O of a commit pauses this many ms between its phases. */
        ngc_set_journal_stall(i);
        DPRINT1("ntfsng: JournalStall: the journal I/O of a commit pauses %lu ms between its phases\n", i);
    }
    i = NgReadDword(RegistryPath, L"SparseFault");
    if (i)
    {
        /* Test only: every mark or clear of a sparse stream fails at site i (1 memory, 2 MFT allocator, 3 record room); 4 makes
         * every mark move the attribute to another record, without a failure. */
        ngc_set_sparse_fault(i);
        DPRINT1("ntfsng: SparseFault: site %lu\n", i);
    }
#endif
    {
        /* Idle FCBs with cached file data kept per volume: 1024 on a small machine; more with memory (about one per 256 KB of RAM, up to 32768). */
        ULONG Scaled = (ULONG)(ngos_physical_pages() / 64);
        NgGlobal.FcbCacheMax = Scaled > 32768 ? 32768 : Scaled < NG_FCB_CACHE_DEFAULT ? NG_FCB_CACHE_DEFAULT : Scaled;
    }
#if DBG
    /* Test only (checked builds): every name cache hit is checked against the directory. */
    if (NgReadDword(RegistryPath, L"NameCacheVerify"))
        ngc_set_namecache_verify();
    i = NgReadDword(RegistryPath, L"DioFault");
    if (i)
    {
        /* Test only: every DioFault'th unlocked paging write is reported as changed under the transfer and written again. */
        ngc_set_dio_fault(i);
        DPRINT1("ntfsng: DioFault: every %lu'th unlocked paging write is forced to be written again\n", i);
    }
#endif
    DPRINT1("ntfsng: service key %wZ\n", RegistryPath);
#if DBG
    if (NgGlobal.PermissiveOpen)
        DPRINT1("ntfsng: PermissiveOpen: opens with write access are granted, modifications are still refused\n");
#endif

    Err = ngc_init();
    if (Err)
    {
        DPRINT1("ntfsng: core init failed %d\n", Err);
        return STATUS_UNSUCCESSFUL;
    }

    RtlInitUnicodeString(&Name, L"\\NtfsNg");
    Status = IoCreateDevice(DriverObject, 0, &Name, FILE_DEVICE_DISK_FILE_SYSTEM, 0, FALSE,
                            &NgGlobal.ControlDevice);
    if (!NT_SUCCESS(Status))
        return Status;
    NgGlobal.DriverObject = DriverObject;
    /* Without the work item (no memory) a dismounted volume that an open on its way still reaches stays, as it did before. */
    NgGlobal.ZombieItem = IoAllocateWorkItem(NgGlobal.ControlDevice);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
    {
        NgHandlers[i] = NgUnsupported;
        DriverObject->MajorFunction[i] = NgDispatch;
    }
    NgHandlers[IRP_MJ_CREATE] = NgCreate;
    NgHandlers[IRP_MJ_CLEANUP] = NgCleanup;
    NgHandlers[IRP_MJ_CLOSE] = NgClose;
    NgHandlers[IRP_MJ_READ] = NgRead;
    NgHandlers[IRP_MJ_WRITE] = NgWrite;
    NgHandlers[IRP_MJ_QUERY_INFORMATION] = NgQueryInformation;
    NgHandlers[IRP_MJ_SET_INFORMATION] = NgSetInformation;
    NgHandlers[IRP_MJ_SET_EA] = NgRefuseWrite;
    NgHandlers[IRP_MJ_SET_VOLUME_INFORMATION] = NgSetVolumeInformation;
    NgHandlers[IRP_MJ_SET_SECURITY] = NgSetSecurity;
    NgHandlers[IRP_MJ_QUERY_SECURITY] = NgQuerySecurity;
    NgHandlers[IRP_MJ_FLUSH_BUFFERS] = NgFlushBuffers;
    NgHandlers[IRP_MJ_SHUTDOWN] = NgShutdown;
    NgHandlers[IRP_MJ_QUERY_VOLUME_INFORMATION] = NgQueryVolumeInformation;
    NgHandlers[IRP_MJ_DIRECTORY_CONTROL] = NgDirectoryControl;
    NgHandlers[IRP_MJ_FILE_SYSTEM_CONTROL] = NgFileSystemControl;
    DriverObject->DriverUnload = NULL;

    NgFastIoDispatch.SizeOfFastIoDispatch = sizeof(FAST_IO_DISPATCH);
    NgFastIoDispatch.FastIoCheckIfPossible = NgFastIoCheckIfPossible;
    NgFastIoDispatch.FastIoRead = FsRtlCopyRead;
    NgFastIoDispatch.FastIoWrite = NgFastIoWrite;
    NgFastIoDispatch.FastIoQueryOpen = NgFastQueryOpen;
    DriverObject->FastIoDispatch = &NgFastIoDispatch;

    NgGlobal.CacheCallbacks.AcquireForLazyWrite = NgAcquireForLazyWrite;
    NgGlobal.CacheCallbacks.ReleaseFromLazyWrite = NgReleaseFromLazyWrite;
    NgGlobal.CacheCallbacks.AcquireForReadAhead = NgAcquireForReadAhead;
    NgGlobal.CacheCallbacks.ReleaseFromReadAhead = NgReleaseFromReadAhead;

    NgGlobal.ControlDevice->Flags &= ~DO_DEVICE_INITIALIZING;
    IoRegisterFileSystem(NgGlobal.ControlDevice);
    DPRINT1("ntfsng: registered file system\n");
    return STATUS_SUCCESS;
}
