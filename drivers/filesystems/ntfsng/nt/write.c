/*
 * PROJECT:     ReactOS NTFS-NG file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IRP_MJ_WRITE (cached, non-cached, paging), size changes, flush, shutdown,
 *              Cc callbacks and the per-volume metadata flusher
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ntfsng.h"
#include "../shim/include/ngos.h"

/* ngos_nt.c */
int ngos_dev_read(void *dev, unsigned long long off, void *buf, unsigned int len);
int ngos_dev_write(void *dev, unsigned long long off, void *buf, unsigned int len);
int ngos_dev_write_v(void *dev, const struct ngos_iov *iov, unsigned int n);

/* Cc maps files in views of this size (VACB_MAPPING_GRANULARITY). */
#define NG_VACB_SIZE (256 * 1024)

/*
 * Lock order: FCB MainResource -> FCB PagingIoResource -> Vcb->CoreLock -> core mutexes, and
 * FCB MainResource -> FCB PagingWriteLock -> Vcb->CoreLock -> Vcb->DioRegLock (a spin lock).  PagingWriteLock covers the START of a paging
 * write (see the comment above NgDioSlotBegin): the transfers of one stream overlap, the initialized size is raised in order.
 * CoreLock is never held across a Cc or Mm call or while touching unlocked user memory.  Paging writes
 * take PagingWriteLock (the lazy writer comes with PagingIoResource shared), then PagingIoResource only
 * by a try that never waits, then CoreLock; nobody holding PagingWriteLock waits for PagingIoResource or
 * MainResource, and nobody holding CoreLock waits for PagingWriteLock, so Cc's lazy writer and Mm's
 * writers cannot deadlock with a user thread that holds FCB resources while it waits inside Cc.
 * DioRegLock / DioRegList (the transfers in flight and their device ranges): see NgDrainDataIo and NgPagingWrite.  The zero fill below a write past the initialized size (NgZeroGap) takes no new lock: it runs
 * under the same PagingWriteLock (and PagingIoResource shared / MainResource) as the write it belongs to, and takes CoreLock
 * per 1 MB piece like an unlocked paging write.
 *
 * The lazy writer's order differs: Cc takes PagingIoResource shared (NgAcquireForLazyWrite) before it calls in,
 * and the write then takes PagingWriteLock, so it holds PagingIoResource(shared) -> PagingWriteLock, the reverse of
 * the line above.  That is safe only under this rule: nobody blocks on PagingIoResource EXCLUSIVE while holding
 * PagingWriteLock.  The takers are NgSetFileSize (its callers: the cached branch of NgWrite, set-information,
 * create's overwrite and supersede; they hold MainResource and no PagingWriteLock) and NgWaitStreamWrites
 * (read.c, a non-cached read; it holds nothing).  A paging write only ever tries PagingIoResource, never waits
 * for it.  Keep it so: a path that waits for PagingIoResource exclusive with PagingWriteLock held would deadlock
 * against a lazy write of the same stream.
 *
 * Allocation ahead of the size (ngc_set_size, core/ngcore.c) adds no lock and no order.  Growth takes clusters
 * up to the next multiple of 4 MB for a stream that is already 1 MB long and grows by at most 1 MB at a time; the
 * slack is hidden from NT (ngc_stat) and freed by ngc_trim_alloc at the last cleanup, under MainResource and CoreLock
 * like any shrink (the cluster free waits for the transfers on its clusters; a transfer in flight never waits for MainResource or CoreLock).
 * Nothing but the stream's own growth uses the slack: reads stop at the size and the initialized size, paging writes
 * are clipped to the size, and a cluster another stream freed before this one took it is committed first
 * (ngc_before_alloc, which a growth inside the allocation does not need).
 *
 * The journal commit (NgCommit, below) runs its journal I/O without CoreLock.  The thread that commits seals the metadata
 * overlay under CoreLock (after the writeback), drops CoreLock, writes the journal, the COMMITTED header, the pages in
 * place and the ACTIVE header (with three device flushes), and takes CoreLock again to release the sealed overlay.  A commit
 * of few pages stops after the COMMITTED header and its flush (the transaction is durable and replayable): its pages stay
 * in memory as the retained transaction and go in place later, with the next checkpoint (kshim_jnl_settle: the quiet flusher
 * pass, an allocation after a free, a commit too large to retain, a file flush whose file is not complete in place yet
 * (NgFlushBuffers), a clean unmount).  New
 * lock rules, none of them a new lock:
 *   - NgCommit drops CoreLock only at CoreDepth 1 and not once a dismount began.  It is called between core operations
 *     (the flusher, FlushFileBuffers and write-through, and NgSetFileSize before a growth), never from inside one.
 *   - While it is dropped the thread counts in DioActive (not in DioRegList: a cluster free must not wait for a commit),
 *     so a dismount, which waits for DioActive 0 under CoreLock, cannot free the core under the I/O.  The flusher is
 *     stopped before that wait, so it is never inside NgCommit then.
 *   - The journal I/O takes no lock and needs nothing a CoreLock holder owns, so a CoreLock holder may wait for it
 *     (kshim_jnl_settle / _wait in the shim, from ngc_before_alloc, the old synchronous commit, retire, a resize, deactivate):
 *     the I/O ends without CoreLock.  Only one commit's I/O runs at a time; a second committer waits at the glue
 *     (NGC_COMMIT_BUSY: CoreLock dropped while it waits) and commits afterwards.
 *   - ngc_before_alloc: a free (the watched free-cluster count) that no complete commit covers makes the allocation wait
 *     for it: the glue commits before a growth (NgSetFileSize), else the core waits for the commit in flight and commits
 *     synchronously whatever is still not covered.  A cluster freed by an uncommitted transaction is therefore never
 *     reused before that transaction is in place.
 *   - ngc_mark_dirty (inside core operations) no longer commits at the overlay threshold: it kicks the flusher
 *     (CommitKick) and commits itself only past a hard limit (twice the threshold, at most 3/4 of the journal).
 * Overlay rules (readers see the live overlay, then the sealed one, then the device) are at the top of shim/kshim_jnl.c.
 */

/* At mount, before the core exists. */
VOID NgInitDataIo(PNG_VCB Vcb)
{
    KeInitializeSpinLock(&Vcb->DioRegLock);
    InitializeListHead(&Vcb->DioRegList);
    KeInitializeEvent(&Vcb->DioRegEvent, NotificationEvent, TRUE);
    KeInitializeEvent(&Vcb->DioIdle, NotificationEvent, TRUE);
    KeInitializeEvent(&Vcb->CommitKick, SynchronizationEvent, FALSE);
    ExInitializeNPagedLookasideList(&Vcb->DioBounce, NULL, NULL, 0, NG_DIO_BOUNCE, TAG_NTFSNG, 0);
}

/*
 * Does a transfer in flight touch the device bytes [Off, Off + Len)?  (DioRegLock held.)  All: every transfer counts.
 * A run is taken up to the next 4 KB boundary: a transfer reads or writes whole sectors, never fewer bytes than its run
 * says, and a cluster is at least a sector, so rounding up only widens the overlap (the wait is never narrower than the
 * clusters the transfer can reach).
 */
static BOOLEAN NgDioRegConflict(PNG_VCB Vcb, ULONGLONG Off, ULONGLONG Len, BOOLEAN All)
{
    PLIST_ENTRY Entry;
    ULONGLONG End = Off + Len;

    if (End < Off)
        End = ((ULONGLONG)-1);
    if (All)
        return !IsListEmpty(&Vcb->DioRegList);
    for (Entry = Vcb->DioRegList.Flink; Entry != &Vcb->DioRegList; Entry = Entry->Flink)
    {
        const struct ngc_dio *Dio = CONTAINING_RECORD(Entry, NG_DIO_REG, Link)->Dio;
        ULONG r;

        for (r = 0; r < Dio->nruns; r++)
        {
            ULONGLONG Start = Dio->run[r].dev, RunEnd;

            if (Start == NGC_DIO_ZERO)
                continue;
            RunEnd = Start + (((ULONGLONG)Dio->run[r].len + 4095) & ~4095ULL);
            if (Start < End && Off < RunEnd)
                return TRUE;
        }
    }
    return FALSE;
}

static VOID NgDrainDataIo(PNG_VCB Vcb, ULONGLONG Off, ULONGLONG Len, BOOLEAN All)
{
    KIRQL Irql;
    BOOLEAN Busy;

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Vcb->CoreLock));
    KeEnterCriticalRegion();
    for (;;)
    {
        KeAcquireSpinLock(&Vcb->DioRegLock, &Irql);
        Busy = NgDioRegConflict(Vcb, Off, Len, All);
        if (Busy)
            KeResetEvent(&Vcb->DioRegEvent);
        KeReleaseSpinLock(&Vcb->DioRegLock, Irql);
        if (!Busy)
            break;
        KeWaitForSingleObject(&Vcb->DioRegEvent, Executive, KernelMode, FALSE, NULL);
    }
    KeLeaveCriticalRegion();
}

/*
 * Waits until no unlocked data transfer (paging write, gap zero fill, paging or non-cached read) is in flight at all
 * (CoreLock held).  Called by the core before it marks the medium gone or stops writing, before a resize and at
 * unmount (kshim_dio_drain), and by the glue before a direct volume write and a sync.  A transfer is registered only under
 * CoreLock, so none can start while this waits, and it needs nothing a CoreLock holder has to finish.
 */
VOID NgDrainDataIoCallback(PVOID Context)
{
    NgDrainDataIo(Context, 0, ((ULONGLONG)-1), TRUE);
}

/*
 * The same for a cluster free (kshim_dio_drain_range): waits only for the transfers that touch the device bytes
 * [Off, Off + Len), the clusters being freed.  Called under CoreLock and the volume bitmap lock, so the clusters cannot be
 * allocated again until it returns, and no new transfer can be registered meanwhile: one that starts later maps the
 * stream as it is then, which no longer holds these clusters.  A transfer elsewhere on the volume cannot hurt them: the
 * device ranges of a transfer are the clusters its stream held when it was mapped (ngc_dio_begin / ngc_rdio_begin, in the
 * same CoreLock hold as the registration), and a cluster belongs to one stream.
 */
VOID NgDrainDataIoRangeCallback(PVOID Context, ULONGLONG Off, ULONGLONG Len)
{
    NgDrainDataIo(Context, Off, Len, FALSE);
}

/*
 * Dismount: returns with CoreLock held once no unlocked paging write is between its start and its end
 * (they pin core nodes).  Vcb->Dismounted is set already, so none starts once this holds CoreLock.
 */
VOID NgWaitDataIoIdle(PNG_VCB Vcb)
{
    for (;;)
    {
        NgAcquireCore(Vcb);
        if (Vcb->DioActive == 0)
            return;
        NgReleaseCore(Vcb);
        KeWaitForSingleObject(&Vcb->DioIdle, Executive, KernelMode, FALSE, NULL);
    }
}

/*
 * The three steps around an unlocked data transfer (paging writes here, paging and non-cached reads in read.c).
 * The caller holds CoreLock once (CoreDepth 1) and has pinned a core node (ngc_dio_begin / ngc_rdio_begin):
 *   NgDataIoBegin:        counts the transfer (DioActive), registers it with its device ranges (Dio, which must stay unchanged
 *                         until it is unregistered) and releases CoreLock; the inode cache trim comes before the
 *                         registration (its evictions may free clusters, which drains)
 *   (the transfer, no CoreLock)
 *   NgDataIoTransferred:  unregisters it and takes CoreLock again
 *   (ngc_dio_end / ngc_rdio_end, which unpin the node)
 *   NgDataIoDone:         the transfer is over (DioActive), still under CoreLock
 */
VOID NgDataIoBegin(PNG_VCB Vcb, const struct ngc_dio *Dio, PNG_DIO_REG Reg)
{
    KIRQL Irql;

    ngc_icache_trim(Vcb->Core);
    if (Vcb->DioActive++ == 0)
        KeClearEvent(&Vcb->DioIdle);
    Reg->Dio = Dio;
    KeAcquireSpinLock(&Vcb->DioRegLock, &Irql);
    InsertTailList(&Vcb->DioRegList, &Reg->Link);
    KeReleaseSpinLock(&Vcb->DioRegLock, Irql);
    NgReleaseCoreNoTrim(Vcb);
}

/* The device transfer is over: a drain waiting for these ranges may go on.  No lock needed (or held). */
VOID NgDataIoUnregister(PNG_VCB Vcb, PNG_DIO_REG Reg)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Vcb->DioRegLock, &Irql);
    RemoveEntryList(&Reg->Link);
    KeSetEvent(&Vcb->DioRegEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Vcb->DioRegLock, Irql);
}

VOID NgDataIoTransferred(PNG_VCB Vcb, PNG_DIO_REG Reg)
{
    NgDataIoUnregister(Vcb, Reg);
    NgAcquireCore(Vcb);
}

VOID NgDataIoDone(PNG_VCB Vcb)
{
    if (--Vcb->DioActive == 0)
        KeSetEvent(&Vcb->DioIdle, IO_NO_INCREMENT, FALSE);
}

/*
 * A commit with its journal I/O outside CoreLock (ngc_commit_begin, core/ngcore.c).  CoreLock is held on entry and on
 * return; the commit is complete when it returns 0.  Between the seal and the end of the I/O, which is most of a commit's
 * time, other threads take CoreLock and run: their metadata writes go to a new overlay and their reads see the sealed
 * pages (shim/kshim_jnl.c).  CoreLock is dropped only at depth 1 (nobody up the stack depends on what it protects), not
 * once a dismount started, and the thread counts as an unlocked I/O (DioActive, not DioRegList: a cluster free does not
 * wait for a commit) so that no dismount frees the core under it.  It also waits like that for another commit's I/O, which
 * needs no lock, so waiting for it with CoreLock held (inside a core operation: ngc_before_alloc) cannot deadlock.
 * Lock order: whatever the caller holds (FCB resources) -> CoreLock; the I/O takes nothing.
 */
/* ngc_set_commit_kick: under CoreLock, must not block. */
VOID NgCommitKickCallback(PVOID Context)
{
    KeSetEvent(&((PNG_VCB)Context)->CommitKick, IO_NO_INCREMENT, FALSE);
}

static VOID NgPinUnlocked(PNG_VCB Vcb)
{
    if (Vcb->DioActive++ == 0)
        KeClearEvent(&Vcb->DioIdle);
}

/*
 * Under CoreLock, after a commit that began (sealed) when GroupSeq was @Seq and GroupBytes @Bytes completed: the writes of a
 * group commit up to @Seq are durable.  Writes made while its I/O ran without the lock are not, and stay counted.
 */
static VOID NgGroupCommitted(PNG_VCB Vcb, ULONG Seq, ULONGLONG Bytes)
{
    if ((LONG)(Seq - Vcb->GroupDone) > 0)
        Vcb->GroupDone = Seq;
    Vcb->GroupBytes = Vcb->GroupBytes > Bytes ? Vcb->GroupBytes - Bytes : 0;
    /*
     * What is left was written while the commit's I/O ran: its batch opens now.  GroupSince still naming the batch that was just
     * committed would make the flusher commit again at once, and again after that for as long as writers overlap commits.
     */
    if (Vcb->GroupBytes)
        Vcb->GroupSince = (LONGLONG)KeQueryInterruptTime();
}

int NgCommitEx(PNG_VCB Vcb, BOOLEAN Retain)
{
    for (;;)
    {
        BOOLEAN Unlock = Vcb->CoreDepth == 1 && !Vcb->Dismounted;
        ULONG Seq = Vcb->GroupSeq;
        ULONGLONG Bytes = Vcb->GroupBytes;
        int R = ngc_commit_begin(Vcb->Core, Retain);
        if (R == NGC_COMMIT_IO)
        {
            /* The slot writes go out now, in flight with the file data of the write-through write that is committed; both are waited for before the lock goes. */
            ngc_commit_prestart(Vcb->Core);
            if (Unlock)
            {
                NgPinUnlocked(Vcb);
                NgReleaseCoreNoTrim(Vcb);
                R = ngc_commit_io(Vcb->Core);
                NgAcquireCore(Vcb);
                NgDataIoDone(Vcb);
            }
            else
                R = ngc_commit_io(Vcb->Core);
            ngc_commit_end(Vcb->Core);
            if (R == 0)
                NgGroupCommitted(Vcb, Seq, Bytes);
            return R;
        }
        if (R == 0)
            NgGroupCommitted(Vcb, Seq, Bytes);
        if (R != NGC_COMMIT_BUSY)
            return R;
        /* The lock is let go: file data this thread sent must be on its way done first (readers take the lock). */
        if (ngc_drain_data(Vcb->Core))
            return -NGC_EIO;
        if (Unlock)
        {
            NgPinUnlocked(Vcb);
            NgReleaseCoreNoTrim(Vcb);
            ngc_commit_wait(Vcb->Core);
            NgAcquireCore(Vcb);
            NgDataIoDone(Vcb);
        }
        else
            ngc_commit_wait(Vcb->Core);
    }
}

/* The flusher and the size changes: nobody waits for the transaction to be durable. */
int NgCommit(PNG_VCB Vcb)
{
    return NgCommitEx(Vcb, FALSE);
}

BOOLEAN NTAPI NgAcquireForLazyWrite(PVOID Context, BOOLEAN Wait)
{
    PNG_FCB Fcb = Context;
    if (!ExAcquireResourceSharedLite(Fcb->Header.PagingIoResource, Wait))
        return FALSE;
    ASSERT(IoGetTopLevelIrp() == NULL);
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
}

VOID NTAPI NgReleaseFromLazyWrite(PVOID Context)
{
    PNG_FCB Fcb = Context;
    if (IoGetTopLevelIrp() == (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP)
        IoSetTopLevelIrp(NULL);
    ExReleaseResourceLite(Fcb->Header.PagingIoResource);
}

BOOLEAN NTAPI NgAcquireForReadAhead(PVOID Context, BOOLEAN Wait)
{
    PNG_FCB Fcb = Context;
    if (!ExAcquireResourceSharedLite(Fcb->Header.Resource, Wait))
        return FALSE;
    ASSERT(IoGetTopLevelIrp() == NULL);
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
}

VOID NTAPI NgReleaseFromReadAhead(PVOID Context)
{
    PNG_FCB Fcb = Context;
    if (IoGetTopLevelIrp() == (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP)
        IoSetTopLevelIrp(NULL);
    ExReleaseResourceLite(Fcb->Header.Resource);
}

/*
 * Under CoreLock, after a change: once the system is shutting down, nothing stays unsynced until the shutdown's last sync
 * (NgShutdown); after that one the sync fails (ngc_freeze) and the change stays in memory.
 */
VOID NgAfterChange(PNG_VCB Vcb)
{
    if (Vcb->WriteThrough)
    {
        int Err = ngc_sync(Vcb->Core);
        Vcb->Syncs++;
        if (Err)
            DPRINT1("ntfsng: write-through sync failed %d\n", Err);
    }
}

/*
 * A write-through write completes only once its data, the metadata it changed (sizes, the contents
 * of a file resident in its MFT record) and their journal commit are on the medium.  The commit
 * flushes the device even when no metadata changed.
 */
static NTSTATUS NgCommitWriteThrough(PNG_VCB Vcb)
{
    int Err;
    NgAcquireCore(Vcb);
    Err = NgCommitEx(Vcb, TRUE);
    Vcb->Syncs++;
    NgReleaseCore(Vcb);
    if (Err)
        DPRINT1("ntfsng: write-through commit failed %d\n", Err);
    return Err ? STATUS_UNEXPECTED_IO_ERROR : STATUS_SUCCESS;
}

/*
 * Group commit, under CoreLock: a non-cached write-through write of @Length bytes that extended @Fcb was written to the
 * device and waited for (its data is in the device's cache: any later commit's first flush puts it on the medium before the
 * COMMITTED header that records the new sizes), and its commit is left to a batch.  The batch is committed here once
 * NG_GROUP_DEFAULT_MB accumulated; until then FlushFileBuffers, a cleanup of the file, the flusher (within NG_GROUP_PERIOD_MS)
 * or any other commit covers it.  Windows does not make such a write durable at its return on a disk with a volatile cache
 * and no FUA either (it sends neither a flush nor FUA for it there).  Returns the commit's error, if it ran.
 */
static int NgGroupWritten(PNG_VCB Vcb, PNG_FCB Fcb, ULONG Length)
{
    BOOLEAN First = Vcb->GroupBytes == 0;
    int Err = 0;

    Vcb->GroupSeq++;
    if (Vcb->GroupSeq == 0)
        Vcb->GroupSeq = 1;     /* 0 means "none" in an FCB */
    Fcb->GroupSeq = Vcb->GroupSeq;
    if (First)
        Vcb->GroupSince = (LONGLONG)KeQueryInterruptTime();
    Vcb->GroupBytes += Length;
    NgProfile.Stage[NGP_GROUP_WRITE].Count++;
    NgProfile.Stage[NGP_GROUP_WRITE].Bytes += Length;
    if (Vcb->GroupBytes >= ((ULONGLONG)NG_GROUP_DEFAULT_MB << 20))
    {
        Err = NgCommitEx(Vcb, TRUE);
        Vcb->Syncs++;
        NgProfile.Stage[NGP_GROUP_COMMIT].Count++;
        if (Err)
            DPRINT1("ntfsng: group commit failed %d\n", Err);
    }
    else if (First)
    {
        /* The flusher shortens its period to NG_GROUP_PERIOD_MS while a batch is open. */
        KeSetEvent(&Vcb->CommitKick, IO_NO_INCREMENT, FALSE);
    }
    return Err;
}

/* IRP_MJ_CLEANUP of a handle to @Fcb (MainResource held, not CoreLock): writes of a group commit to it that no commit covers yet are committed. */
VOID NgGroupCleanup(PNG_VCB Vcb, PNG_FCB Fcb)
{
    int Err;

    if (!Fcb->GroupSeq || (LONG)(Fcb->GroupSeq - Vcb->GroupDone) <= 0)
        return;
    NgAcquireCore(Vcb);
    if ((LONG)(Fcb->GroupSeq - Vcb->GroupDone) > 0 && !Vcb->WrongMedia && !Vcb->RawWritten && !Vcb->Dismounted)
    {
        Err = NgCommitEx(Vcb, TRUE);
        Vcb->Syncs++;
        NgProfile.Stage[NGP_GROUP_CLEANUP].Count++;
        if (Err)
            DPRINT1("ntfsng: group commit at cleanup of %I64x failed %d\n", Fcb->MftNo, Err);
    }
    Fcb->GroupSeq = 0;
    NgReleaseCore(Vcb);
}

/* Header sizes from the core inode (caller holds CoreLock and the node). */
static VOID NgSizesFromCore(PNG_FCB Fcb)
{
    LONGLONG Alloc;
    ngc_stat(Fcb->Node, &Fcb->Stat);
    Alloc = (Fcb->Stat.size + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1);
    if ((LONGLONG)Fcb->Stat.alloc > Alloc)
        Alloc = Fcb->Stat.alloc;
    Fcb->Header.AllocationSize.QuadPart = Alloc;
    if (Alloc > Fcb->CachedEnd)
        Fcb->CachedEnd = Alloc;
    NgWriteSize(&Fcb->Header.FileSize.QuadPart, Fcb->Stat.size);
    Fcb->Header.ValidDataLength.QuadPart = Fcb->Stat.size;
}

/* Last write and change time to now plus the archive bit, once per modification burst. */
VOID NgApplyModified(PNG_FCB Fcb)
{
    static const long long Now[4] = { 0, 0, -1, -1 };
    static const long long ChangeOnly[4] = { 0, 0, 0, -1 };
    PNG_VCB Vcb = Fcb->Vcb;
    if (!Fcb->Modified || Vcb->ReadOnly || !Fcb->HasNode || Fcb->Deleted)
        return;
    Fcb->Modified = FALSE;
    NgAcquireCore(Vcb);
    if (!NgEnsureNode(Fcb))
    {
        ngc_set_info(Vcb->Core, Fcb->Node, Fcb->UserSetWriteTime ? ChangeOnly : Now,
                     FILE_ATTRIBUTE_ARCHIVE, Fcb->IsDirectory ? 0 : FILE_ATTRIBUTE_ARCHIVE);
        NgAfterChange(Vcb);
        if (Fcb->OpenHandles == 0)
            NgParkNode(Fcb);
    }
    NgReleaseCore(Vcb);
}

/*
 * Whole-stream flushes and purges always name an explicit range.  Given no range (or length 0),
 * ReactOS MmFlushSegment and MmPurgeSegment end at the page table that was created last, which
 * is not the highest one once a file has shrunk and grown: pages above it are neither flushed
 * nor purged (stale data came back after a later grow).  The range ends past every size the
 * stream has had, and goes in chunks because the length is a ULONG.
 */
#define NG_RANGE_CHUNK 0x40000000
static LONGLONG NgCachedLimit(PNG_FCB Fcb)
{
    LONGLONG End = max(Fcb->CachedEnd, Fcb->Header.AllocationSize.QuadPart);
    /* The section is no larger than the allocation, so no page lies past it; the range is not padded by a view or two:
     * Mm visits every page of a named range (about 1 us each), and 128 of them made every delete and flush of a small
     * cached file cost 100 us. */
    return (End + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1);
}

VOID NgFlushStream(PNG_FCB Fcb, PIO_STATUS_BLOCK Iosb)
{
    LARGE_INTEGER Li;
    LONGLONG End;

    Iosb->Status = STATUS_SUCCESS;
    Iosb->Information = 0;
    if (Fcb->SectionObjectPointers.SharedCacheMap)
    {
        /* Cc walks its views up to FileSize and hands Mm explicit ranges itself. */
        CcFlushCache(&Fcb->SectionObjectPointers, NULL, 0, Iosb);
        return;
    }
    if (!Fcb->SectionObjectPointers.DataSectionObject)
        return;
    End = NgCachedLimit(Fcb);
    for (Li.QuadPart = 0; Li.QuadPart < End; Li.QuadPart += NG_RANGE_CHUNK)
    {
        IO_STATUS_BLOCK One;
        One.Status = STATUS_SUCCESS;
        CcFlushCache(&Fcb->SectionObjectPointers, &Li, (ULONG)min(End - Li.QuadPart, (LONGLONG)NG_RANGE_CHUNK), &One);
        if (!NT_SUCCESS(One.Status) && NT_SUCCESS(Iosb->Status))
            Iosb->Status = One.Status;
    }
}

/* Drops every cached page of the stream from Start on; FALSE if something was in use. */
BOOLEAN NgPurgeFrom(PNG_FCB Fcb, LONGLONG Start)
{
    LARGE_INTEGER Li;
    LONGLONG End = NgCachedLimit(Fcb);
    BOOLEAN Ok;

    /* Cc's views first (its view walk handles an open end correctly), then Mm's pages by range. */
    Li.QuadPart = Start;
    Ok = CcPurgeCacheSection(&Fcb->SectionObjectPointers, &Li, 0, FALSE);
    for (; Ok && Fcb->SectionObjectPointers.DataSectionObject && Li.QuadPart < End; Li.QuadPart += NG_RANGE_CHUNK)
        Ok = CcPurgeCacheSection(&Fcb->SectionObjectPointers, &Li,
                                 (ULONG)min(End - Li.QuadPart, (LONGLONG)NG_RANGE_CHUNK), FALSE);
    return Ok;
}

/*
 * Zeroes the pages of the stream that are in memory from From on.  The purge after a cut can fail (a view or a page
 * in use, a read in flight: it gives up at the first one and leaves every page after it), and CcZeroData leaves a
 * page in memory as it is, so a page of the old data that survived would show through a later growth.  Lowering
 * the cache map's file size makes the cache manager zero the resident pages past it; the real sizes come back at
 * once (the caller holds MainResource exclusive, nothing reads in between).  A stream with no cache map gets one
 * for this (the lazy writer deletes it again once nobody has the file open).
 */
static VOID NgZeroResidentFrom(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG From)
{
    CC_FILE_SIZES Sizes, Cur;

    if (!FileObject || !Fcb->SectionObjectPointers.DataSectionObject)
        return;
    if (!Fcb->SectionObjectPointers.SharedCacheMap)
    {
        if (FileObject->PrivateCacheMap)
            return;
        CcInitializeCacheMap(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize, FALSE, &NgGlobal.CacheCallbacks, Fcb);
        CcRosAllowLazyClose(FileObject);
        if (!Fcb->SectionObjectPointers.SharedCacheMap)
            return;
    }
    /*
     * The cache manager zeroes only when the file size goes down.  If the map's size is already above From the
     * lowering below is a decrease; otherwise raise it first, never above the allocation size (the contract of
     * CcSetFileSizes: FileSize <= AllocationSize): when From + 1 does not fit, the allocation size is raised with it
     * (the section is extended, and the restore below shrinks it again and purges what lies past it).
     */
    /* every caller has just set the map to the header sizes (or created it with them) */
    Cur.FileSize = Fcb->Header.FileSize;
    Sizes.AllocationSize = Fcb->Header.AllocationSize;
    Sizes.ValidDataLength.QuadPart = min(Fcb->Header.ValidDataLength.QuadPart, From);
    if (Cur.FileSize.QuadPart <= From)
    {
        Sizes.FileSize.QuadPart = From + 1;
        if (Sizes.FileSize.QuadPart > Sizes.AllocationSize.QuadPart)
            Sizes.AllocationSize.QuadPart = (Sizes.FileSize.QuadPart + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1);
        CcSetFileSizes(FileObject, &Sizes);
        Sizes.AllocationSize = Fcb->Header.AllocationSize;
    }
    Sizes.FileSize.QuadPart = From;
    CcSetFileSizes(FileObject, &Sizes);
    CcSetFileSizes(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize);
}

/*
 * EOF change.  Caller holds MainResource exclusive.  Core first, then the header, then Cc.
 * A shrink flushes Cc first so the core's on-disk view of the surviving bytes is current.
 */
static NTSTATUS NgSetFileSizeEx(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG NewSize, LONGLONG DataFrom, BOOLEAN Undo);

NTSTATUS NgSetFileSize(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG NewSize)
{
    return NgSetFileSizeForWrite(Fcb, FileObject, NewSize, MAXLONGLONG);
}

/*
 * As NgSetFileSize, for a growth made by a write that starts at DataFrom and covers the file up to NewSize: the cached
 * zero fill of the growth stops at DataFrom (the write overwrites the rest, a 1 MB append no longer zeroes 1 MB of cache
 * for the copy to overwrite).  Zeros are still written below DataFrom, so a write past the end finds its gap zero.
 */
NTSTATUS NgSetFileSizeForWrite(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG NewSize, LONGLONG DataFrom)
{
    return NgSetFileSizeEx(Fcb, FileObject, NewSize, DataFrom, FALSE);
}

/*
 * The size change itself.  @Undo: the cut takes back the growth of a write that failed (NgUndoWriteGrowth), to the size
 * the file had when that write took MainResource; it is made also while a view of the file is mapped (see there).
 */
static NTSTATUS NgSetFileSizeEx(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG NewSize, LONGLONG DataFrom, BOOLEAN Undo)
{
    PNG_VCB Vcb = Fcb->Vcb;
    LONGLONG OldSize = Fcb->Header.FileSize.QuadPart;
    LARGE_INTEGER Li, Li2;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN GrowShared;
    int Err;

    if (NewSize < 0)
        return STATUS_INVALID_PARAMETER;
    if (NewSize == OldSize)
        return STATUS_SUCCESS;
    if (NewSize > OldSize)
        Fcb->Grown = TRUE;
    if (NewSize < OldSize)
    {
        Li.QuadPart = NewSize;
        if (!Undo && !MmCanFileBeTruncated(&Fcb->SectionObjectPointers, &Li))
            return STATUS_USER_MAPPED_FILE;
        /* What the failed write copied past the old end is cleared before the flush: none of it reaches the disk */
        if (Undo)
            NgZeroResidentFrom(Fcb, FileObject, NewSize);
        NgFlushStream(Fcb, &Iosb);
    }
    /*
     * A pure growth of a stream that is already large and in clusters (the append of a streaming writer) takes
     * PagingIoResource SHARED, like the lazy writer, and does not wait behind its write-back of the same stream
     * (a 1 MB append waited for a whole write-back request each time: the writer ran at the pace of the
     * write-back and the write-back found one append's worth of dirty data).  What the exclusive mode keeps out
     * is a size change that races with a paging write; growth cannot hurt one: paging writes read the size once
     * (NgReadSize), clip to it, and no dirty page exists beyond a size that was not published yet (the size is
     * published under CoreLock before the data is copied); the clusters and the initialized size change only under
     * CoreLock, and an unlocked transfer checks its mapping again at its end (ngc_dio_end).  Everything else
     * (a shrink, a small or resident stream, the paging file) keeps the exclusive mode.
     */
    GrowShared = NewSize > OldSize && DataFrom != MAXLONGLONG && OldSize >= NG_GROW_SHARED_MIN && !Fcb->IsPagingFile && !Fcb->IsVolume;
    if (GrowShared)
        ExAcquireResourceSharedLite(Fcb->Header.PagingIoResource, TRUE);
    else
        ExAcquireResourceExclusiveLite(Fcb->Header.PagingIoResource, TRUE);
    NgAcquireCore(Vcb);
    /*
     * A growth that may allocate waits for the commit of what a free left uncommitted (ngc_before_alloc), and a
     * metadata overlay past its threshold wants a commit: both here, between core operations, with the journal I/O
     * outside CoreLock.  The core still checks for itself (a free since: it commits synchronously).
     */
    if (NewSize > OldSize && Vcb->Core && ngc_commit_wanted(Vcb->Core, (long long)(NewSize - OldSize)))
    {
        Err = NgCommit(Vcb);
        if (Err)
            DPRINT1("ntfsng: commit before a growth failed %d\n", Err);
    }
    Err = NgEnsureNode(Fcb);
    if (!Err)
        Err = ngc_set_size(Vcb->Core, Fcb->Node, (unsigned long long)NewSize);
    if (Fcb->Node)
        NgSizesFromCore(Fcb);
    if (!Err)
        NgAfterChange(Vcb);
    if (!Err && Fcb->IsPagingFile && !NT_SUCCESS(NgPagingFileMap(Fcb)))
        Err = -NGC_ENOMEM;
    NgReleaseCore(Vcb);
    ExReleaseResourceLite(Fcb->Header.PagingIoResource);
    if (Err)
    {
        DPRINT1("ntfsng: set size of %I64x to %I64d failed %d\n", Fcb->MftNo, NewSize, Err);
        Status = Err == -NGC_ENOSPC ? STATUS_DISK_FULL : NgErrnoToStatus(Err);
    }
    /*
     * Keep the bytes from before a truncation hidden once the file grows again.  ntfsng zero-fills
     * paging reads only past EOF, so the disk can still hold them past the old size.
     */
    _SEH2_TRY
    {
        /*
         * The check of the cache map is not locked against Cc: a closed file's map lives on until the lazy writer
         * wrote its dirty data, and is then deleted without any of our locks.  If that happens between the check
         * and CcZeroData, CcZeroData finds no map and writes the zeros straight to the disk, while Mm may still
         * hold pages of the range from before (the segment outlives the map).  So the growth is followed by the
         * no-map purge whenever the map is gone afterwards: either it was gone before, or it went away during
         * this, and then nothing tells which of the two writes CcZeroData did.  A purge after a
         * cached zeroing whose map the lazy writer deleted since loses nothing: the flush comes first.
         */
        if (FileObject && Fcb->SectionObjectPointers.SharedCacheMap)
        {
            if (NewSize > OldSize && NT_SUCCESS(Status))
            {
                /* With the cache map's valid data length held at the old size, CcZeroData reads
                 * nothing past it from the disk and zeroes the exposed range. */
                CC_FILE_SIZES Sizes;
                Sizes.AllocationSize = Fcb->Header.AllocationSize;
                Sizes.FileSize = Fcb->Header.FileSize;
                Sizes.ValidDataLength.QuadPart = OldSize;
                CcSetFileSizes(FileObject, &Sizes);
                /* Pages of the old data a failed purge left past the old size are cleared first: CcZeroData keeps what a resident page holds.
                 * Zeroing runs to the end of the segment, so a file written by appends, with the pages of a longer old
                 * one still resident, would zero them all again at every growth (an 8K write loop over a 100 MB file
                 * cut to nothing spent 65 s in it). The pages past TailZeroFrom are zero: nothing to clear then, except the rest of the
                 * page the old end is in: a mapped view can write there past the end of the file, and nothing sees it. */
                if (OldSize < Fcb->TailZeroFrom)
                {
                    NgZeroResidentFrom(Fcb, FileObject, OldSize);
                }
                else if (OldSize & (PAGE_SIZE - 1))
                {
                    /* Only the rest of the page the old end is in can hold bytes (a mapped view writes there):
                     * zero it through the cache, as far as the growth reaches */
                    static const UCHAR ZeroPage[PAGE_SIZE];
                    LARGE_INTEGER TailOff;
                    ULONG TailLen = (ULONG)min(NewSize - OldSize, (LONGLONG)(PAGE_SIZE - (OldSize & (PAGE_SIZE - 1))));

                    TailOff.QuadPart = OldSize;
                    CcCopyWrite(FileObject, &TailOff, TailLen, TRUE, (PVOID)ZeroPage);
                }
                CcSetFileSizes(FileObject, &Sizes);
                Li.QuadPart = OldSize;
                Li2.QuadPart = min(NewSize, max(DataFrom, OldSize));
                if (Li2.QuadPart > Li.QuadPart)
                    CcZeroData(FileObject, &Li, &Li2, TRUE);
            }
            CcSetFileSizes(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize);
        }
        if (NewSize > OldSize && Fcb->SectionObjectPointers.DataSectionObject &&
            (!FileObject || !Fcb->SectionObjectPointers.SharedCacheMap))
        {
            /* No cache map: drop whatever Mm still holds from the old EOF's view on (flushed first:
             * the pages below the old EOF may be dirty). */
            Li.QuadPart = OldSize & ~(LONGLONG)(NG_VACB_SIZE - 1);
            CcFlushCache(&Fcb->SectionObjectPointers, &Li, (ULONG)(OldSize - Li.QuadPart) + PAGE_SIZE, &Iosb);
            if (!NgPurgeFrom(Fcb, Li.QuadPart))
            {
                DPRINT1("ntfsng: purge of %I64x from %I64d after a grow failed\n", Fcb->MftNo, Li.QuadPart);
                NgZeroResidentFrom(Fcb, FileObject, OldSize);
            }
        }
        if (NewSize < OldSize && NT_SUCCESS(Status) &&
            (Fcb->SectionObjectPointers.SharedCacheMap || Fcb->SectionObjectPointers.DataSectionObject))
        {
            /* Everything was flushed above, so purging from the view boundary loses nothing. */
            Li.QuadPart = NewSize & ~(LONGLONG)(NG_VACB_SIZE - 1);
            if (!NgPurgeFrom(Fcb, Li.QuadPart))
            {
                DPRINT1("ntfsng: purge of %I64x from %I64d after a shrink failed\n", Fcb->MftNo, Li.QuadPart);
                NgZeroResidentFrom(Fcb, FileObject, NewSize);
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        Fcb->TailZeroFrom = MAXLONGLONG;
    }
    _SEH2_END;
    if (NT_SUCCESS(Status))
    {
        /* Past the new end every resident page is zero: a cut dropped or zeroed them, a growth zeroed them or found
         * them zero (nothing is written past the end of the stream) */
        if (!Err)
            Fcb->TailZeroFrom = NewSize;
        Fcb->Modified = TRUE;
        if (Fcb->LogicalVdl > NewSize)
            Fcb->LogicalVdl = NewSize;
    }
    return Status;
}

/*
 * A write that grew the file failed (its buffer faulted part way, the disk is full, the device failed the data or
 * the commit of a write-through write): the file goes back to @OldSize, the size it had when the write took
 * MainResource (still held), as on Windows: the write reports its error and nothing of it stays, neither the size
 * nor the bytes it copied, also while a view of the file is mapped (measured on Windows 10: the size is back and a read
 * past it returns nothing, with and without a view).
 *
 * The cut is made without asking MmCanFileBeTruncated: it refuses any cut below the section's size while a view
 * exists, and the section grew with this write.  No view can reach past @OldSize: a section is created only with
 * MainResource exclusive (FsRtlAcquireToCreateMappedSection), so every view was made for a file of at most @OldSize
 * bytes, and Mm keeps the section at its larger size (CcSetFileSizes zeroes and purges past the new size, it never shrinks
 * a segment).  The pages past @OldSize are zeroed first (NgSetFileSizeEx), so the bytes the write copied are neither
 * written to the disk nor shown through a view of the last page or a later growth.  One race is not closed:
 * NtExtendSection reads the file size without the file's locks and, finding it large enough while this write had it
 * grown, grows its section without extending the file; such a view then reaches past the end (its pages there read
 * zero and are not written, as a view's bytes past the end of a file never are).
 *
 * The cut is committed at once (a failure path, rare): the growth may have been committed in between (the flusher,
 * a commit of another writer), and a crash right after the failed write must find the old size on the disk.
 */
static VOID NgUndoWriteGrowth(PNG_FCB Fcb, PFILE_OBJECT FileObject, LONGLONG OldSize)
{
    PNG_VCB Vcb = Fcb->Vcb;
    NTSTATUS Status = NgSetFileSizeEx(Fcb, FileObject, OldSize, MAXLONGLONG, TRUE);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ntfsng: the growth of %I64x by a failed write was not taken back to %I64d: %lx\n", Fcb->MftNo, OldSize, Status);
        return;
    }
    if (!Vcb->ReadOnly && !Vcb->Dismounted && !Vcb->RawWritten && !Vcb->WrongMedia)
        NgCommitWriteThrough(Vcb);
}

/*
 * A page write Mm sends for a file of a volume whose lock holder wrote the disk directly, or that is
 * dismounted: the disk is no longer the mounted state's, so the page is not written.  It completes as
 * written: Mm retries a failed page write until it succeeds (MiShutdownSystem would loop) or drops it
 * on the segment's last release anyway.  Logged once per volume and counted.
 */
NTSTATUS NgDropPagingWrite(PNG_VCB Vcb, PNG_FCB Fcb, PIRP Irp, ULONG Length)
{
    if (InterlockedIncrement(&Vcb->DroppedPagingWrites) == 1)
        DbgPrint("ntfsng: volume %08lx: page writes of mapped files are dropped (file %I64x first): %s\n",
                 Vcb->Vpb->SerialNumber, Fcb->MftNo, Vcb->Dismounted ? "dismounted" : "the lock holder wrote the disk directly");
    Irp->IoStatus.Information = Length;
    return STATUS_SUCCESS;
}

/*
 * A page write of a file (not the volume, not a paging file) that writes nothing: the file is deleted,
 * or the lock holder wrote the disk directly (RawWritten, published under CoreLock and read under it).
 * Decided before the medium and read-only checks, which would refuse it.  TRUE with Status set.
 */
BOOLEAN NgDropIfDiscardable(PNG_VCB Vcb, PIRP Irp, PNTSTATUS Status)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNG_FCB Fcb = Stack->FileObject ? Stack->FileObject->FsContext : NULL;
    ULONG Length = Stack->Parameters.Write.Length;
    BOOLEAN Drop;

    if (!(Irp->Flags & IRP_PAGING_IO) || !Fcb || Fcb->IsVolume || Fcb->IsPagingFile || !Length)
        return FALSE;
    if (Fcb->Deleted)
    {
        Irp->IoStatus.Information = Length;
        *Status = STATUS_SUCCESS;
        return TRUE;
    }
    /* Neither set: a transition after this read is caught under CoreLock in NgPagingWrite. */
    if (!Vcb->RawWritten && !Vcb->ReadOnly)
        return FALSE;
    NgAcquireCore(Vcb);
    /* also a volume cut off from its device: a refused page write would be retried forever */
    Drop = Vcb->RawWritten || Vcb->WrongMedia;
    NgReleaseCore(Vcb);
    if (!Drop)
        return FALSE;
    *Status = NgDropPagingWrite(Vcb, Fcb, Irp, Length);
    return TRUE;
}

/* Before and after a transfer of file data the glue sends itself: the places it writes, for ngc_flush_home (core/ngcore.c). */
static VOID NgDioMark(PNG_VCB Vcb, const struct ngc_dio *Dio)
{
    ULONG r;
    for (r = 0; r < Dio->nruns; r++)
        ngc_home_mark(Vcb->Core, Dio->run[r].dev, Dio->run[r].len);
}

static int NgDioTransferDo(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Buffer, PUCHAR Bounce, PMDL Mdl);
static int NgDioZeroTransferDo(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Bounce);

/*
 * The device part of an unlocked paging write (no CoreLock): each run through a bounce buffer, as the
 * core's own data writes go (ngc_dev_write), with the same device request (ngos_dev_write).
 */
static int NgDioTransfer(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Buffer, PUCHAR Bounce, PMDL Mdl)
{
    int Ret;
    NgDioMark(Vcb, Dio);
    Ret = NgDioTransferDo(Vcb, Dio, Buffer, Bounce, Mdl);
    NgDioMark(Vcb, Dio);
    return Ret;
}

static int NgDioZeroTransfer(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Bounce)
{
    int Ret;
    NgDioMark(Vcb, Dio);
    Ret = NgDioZeroTransferDo(Vcb, Dio, Bounce);
    NgDioMark(Vcb, Dio);
    return Ret;
}

static int NgDioTransferDo(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Buffer, PUCHAR Bounce, PMDL Mdl)
{
    ULONG r, Done;

    /*
     * The pages of the write are locked (the paging write's MDL), so the runs go to the device from them: no copy through
     * a bounce buffer, in requests of up to NG_DIO_DIRECT_MAX, every request of the transfer (a fragmented stream has
     * several runs) in flight at once.  Not possible when a piece does not start on a page, or the device takes no MDL:
     * the bounce path below.
     */
    if (Mdl)
    {
        NG_PAGE_WRITE Pw[NG_DIO_IOV];
        ULONG n = 0;
        int Ret = 0;

        for (r = 0; r < Dio->nruns && !Ret; r++)
        {
            for (Done = 0; Done < Dio->run[r].len; )
            {
                ULONG Piece = min(Dio->run[r].len - Done, (ULONG)NG_DIO_DIRECT_MAX);

                if (n == RTL_NUMBER_OF(Pw))
                {
                    Ret = NgDevWritePagesV(Vcb->StorageDevice, Mdl, Pw, n);
                    if (Ret)
                        break;
                    n = 0;
                }
                Pw[n].Off = Dio->run[r].dev + Done;
                Pw[n].SrcOff = Dio->run[r].boff + Done;
                Pw[n].Len = Piece;
                n++;
                Done += Piece;
            }
        }
        if (!Ret && n)
            Ret = NgDevWritePagesV(Vcb->StorageDevice, Mdl, Pw, n);
        /* Unsupported: the bounce path writes the whole transfer again (the same bytes, whatever a first group wrote) */
        if (Ret != NG_DEV_UNSUPPORTED)
            return Ret ? -1 : 0;
    }
    for (r = 0; r < Dio->nruns; r++)
    {
        for (Done = 0; Done < Dio->run[r].len; )
        {
            ULONG n = min(Dio->run[r].len - Done, NG_DIO_BOUNCE);
            RtlCopyMemory(Bounce, Buffer + Dio->run[r].boff + Done, n);
            if (ngos_dev_write(Vcb->StorageDevice, Dio->run[r].dev + Done, Bounce, n))
                return -1;
            Done += n;
        }
    }
    return 0;
}

/* The zero runs of a gap piece (ngc_dio_zero_begin): the bounce buffer, zeroed, written run by run. */
static int NgDioZeroTransferDo(PNG_VCB Vcb, const struct ngc_dio *Dio, PUCHAR Bounce)
{
    ULONG r, Done;
    RtlZeroMemory(Bounce, NG_DIO_BOUNCE);
    for (r = 0; r < Dio->nruns; r++)
    {
        for (Done = 0; Done < Dio->run[r].len; )
        {
            ULONG n = min(Dio->run[r].len - Done, NG_DIO_BOUNCE);
            if (ngos_dev_write(Vcb->StorageDevice, Dio->run[r].dev + Done, Bounce, n))
                return -1;
            Done += n;
        }
    }
    return 0;
}

#define NG_ZGAP_DELETED 1
#define NG_ZGAP_DROP    2

/*
 * Fills the gap between the stream's initialized size and Offset with zeros before a write at Offset, in pieces
 * (ngc_dio_zero_begin, core/ngcore.c) whose device transfer runs without CoreLock, like an unlocked paging write
 * (NgPagingWrite): a gap of tens of megabytes used to be written inside ngc_write under CoreLock, and every other
 * file system call of the volume waited for it.  Each piece takes and drops CoreLock on its own, so a create, a size
 * change or a cluster free of another file gets in between.  The caller holds the FCB's PagingWriteLock exclusive (no
 * other data write or zero fill of the stream), and either PagingIoResource shared or MainResource exclusive (no size
 * change), CoreLock once, Fcb->Node valid and a bounce buffer; CoreLock is held again on return.
 * Returns 0 (the gap is filled, or what is left is for ngc_write to fill under the lock: it does the same work, so a
 * stream or a state this does not take, e.g. sparse or an unaligned tail, still gets its zeros there),
 * NG_ZGAP_DELETED (the file was deleted meanwhile: nothing to write), NG_ZGAP_DROP (a raw volume write started: drop the
 * page write like NgPagingWrite does) or an error (<0).  The initialized size only moves up, after the zeros of the
 * piece are on the device (ngc_dio_end), so a crash leaves the gap zero or unexposed.
 */
static long NgZeroGap(PNG_VCB Vcb, PNG_FCB Fcb, LONGLONG Offset, PUCHAR Bounce)
{
    struct ngc_dio Dio;
    NG_DIO_REG Reg;
    long Z;
    int IoErr;

    for (;;)
    {
        if (Fcb->Deleted)
            return NG_ZGAP_DELETED;
        if (Vcb->RawWritten)
            return NG_ZGAP_DROP;
        /*
         * The transfer of the previous piece ran without CoreLock: a paging read of an FCB without handles, or
         * a create, may have parked the node meanwhile (its piece stayed pinned, so the core was not harmed).
         */
        if (!Fcb->Node)
        {
            Z = NgEnsureNode(Fcb);
            if (Z)
                return Z;
        }
        if (Vcb->CoreDepth != 1 || Vcb->Dismounted || Vcb->WriteThrough)
            return 0;
        Z = ngc_dio_zero_begin(Vcb->Core, Fcb->Node, Offset, &Dio);
        if (Z == NGC_ZERO_DONE || Z == -NGC_EAGAIN)
            return 0;
        if (Z < 0)
            return Z;
        NgDataIoBegin(Vcb, &Dio, &Reg);
        IoErr = NgDioZeroTransfer(Vcb, &Dio, Bounce);
        NgDataIoTransferred(Vcb, &Reg);
        Z = ngc_dio_end(Vcb->Core, &Dio, NULL, IoErr);
        NgDataIoDone(Vcb);
        if (Z == -NGC_EAGAIN)
        {
            /* The caller goes on with Fcb->Node, which may have been parked during the transfer. */
            if (!Fcb->Node)
            {
                if (Fcb->Deleted)
                    return NG_ZGAP_DELETED;
                Z = NgEnsureNode(Fcb);
                if (Z)
                    return Z;
            }
            return 0;
        }
        if (Z < 0)
            return Z;
        Vcb->DioZeroPieces++;
    }
}

/*
 * Unlocked paging write transfers of ONE stream in flight together (the lazy writer's workers and a flushing thread write
 * different ranges of a stream at the same time: one request at a time left the disk idle during each request's set-up and
 * completion, 35 % of the time at 1 MB .. 4 MB requests).  PagingWriteLock is held only for the start of a write (checks,
 * zero fill of a gap, ngc_dio_begin, registering the transfer in DioSlot), not for the transfer.  What keeps it correct:
 *  - A transfer that starts while others are in flight is taken only when it starts exactly where they end (DioChainEnd:
 *    the chain reaches up from the initialized size, so no gap needs zeros); any other write waits until none is in flight,
 *    and then runs as it always did.  The zero fill of a gap, non-cached writes and everything that took PagingWriteLock
 *    for the whole of a write wait for DioInflight == 0 once they hold it (new transfers need that lock to start).
 *  - The initialized size is raised by ngc_dio_end, which only needs the data of ITS range on the device.  A transfer ends
 *    (ngc_dio_end) only after every transfer that started before it has ended, so the initialized size moves up in order and
 *    never past a range that is not on the device.  A transfer whose predecessor failed does not raise it (NgDioSlotPoisoned):
 *    its data is on the device above the initialized size, unreachable, and the pages stay dirty.
 *  - Every transfer holds PagingIoResource shared until it has ended, as before, so size changes, truncation and non-cached
 *    reads (NgWaitStreamWrites) still wait for all of them.
 *  - A waiting transfer holds no CoreLock and is not registered in DioRegList (removed right after its device transfer): the predecessor
 *    needs CoreLock to end, and a cluster free holds CoreLock while it waits for the transfers on its clusters.
 */
static LONG NgDioSlotBegin(PNG_FCB Fcb, LONGLONG Start, LONGLONG End)
{
    KIRQL Irql;
    LONG i, Slot = -1;

    KeAcquireSpinLock(&Fcb->DioLock, &Irql);
    for (i = 0; i < NG_DIO_SLOTS; i++)
    {
        if (!Fcb->DioSlot[i].Used)
        {
            Slot = i;
            break;
        }
    }
    ASSERT(Slot >= 0);
    Fcb->DioSlot[Slot].Start = Start;
    Fcb->DioSlot[Slot].End = End;
    Fcb->DioSlot[Slot].Poisoned = FALSE;
    Fcb->DioSlot[Slot].Used = TRUE;
    if (Fcb->DioInflight++ == 0 || End > Fcb->DioChainEnd)
        Fcb->DioChainEnd = End;
    KeReleaseSpinLock(&Fcb->DioLock, Irql);
    return Slot;
}

/* With PagingWriteLock held, before CoreLock: may the next write at Offset join the transfers in flight?  If not, waits until none is. */
static BOOLEAN NgDioChainOrIdle(PNG_FCB Fcb, LONGLONG Offset)
{
    KIRQL Irql;
    BOOLEAN Chain, Idle;

    for (;;)
    {
        KeAcquireSpinLock(&Fcb->DioLock, &Irql);
        Idle = Fcb->DioInflight == 0;
        Chain = !Idle && Fcb->DioInflight < NG_DIO_SLOTS && Fcb->DioChainEnd == Offset;
        if (!Idle && !Chain)
            KeResetEvent(&Fcb->DioEvent);
        KeReleaseSpinLock(&Fcb->DioLock, Irql);
        if (Idle || Chain)
            return Chain;
        KeWaitForSingleObject(&Fcb->DioEvent, Executive, KernelMode, FALSE, NULL);
    }
}

/* With PagingWriteLock held (no transfer can start), before CoreLock: waits for the transfers in flight to end. */
VOID NgDioWaitIdle(PNG_FCB Fcb)
{
    (VOID)NgDioChainOrIdle(Fcb, -1);
}

/* After the device transfer: waits until every transfer that started before this slot's has ended; TRUE if one of them failed. */
static BOOLEAN NgDioWaitPredecessors(PNG_FCB Fcb, LONG Slot)
{
    KIRQL Irql;
    BOOLEAN Wait;
    LONG i;

    for (;;)
    {
        KeAcquireSpinLock(&Fcb->DioLock, &Irql);
        Wait = FALSE;
        for (i = 0; i < NG_DIO_SLOTS; i++)
        {
            if (i != Slot && Fcb->DioSlot[i].Used && Fcb->DioSlot[i].Start < Fcb->DioSlot[Slot].Start)
                Wait = TRUE;
        }
        if (Wait)
            KeResetEvent(&Fcb->DioEvent);
        KeReleaseSpinLock(&Fcb->DioLock, Irql);
        if (!Wait)
            return Fcb->DioSlot[Slot].Poisoned;
        KeWaitForSingleObject(&Fcb->DioEvent, Executive, KernelMode, FALSE, NULL);
    }
}

/* The transfer has ended (its initialized size raised, or not): the slot goes, the later ones learn whether it failed. */
static VOID NgDioSlotEnd(PNG_FCB Fcb, LONG Slot, BOOLEAN Failed)
{
    KIRQL Irql;
    LONG i;

    KeAcquireSpinLock(&Fcb->DioLock, &Irql);
    if (Failed)
    {
        for (i = 0; i < NG_DIO_SLOTS; i++)
        {
            if (Fcb->DioSlot[i].Used && Fcb->DioSlot[i].Start > Fcb->DioSlot[Slot].Start)
                Fcb->DioSlot[i].Poisoned = TRUE;
        }
    }
    Fcb->DioSlot[Slot].Used = FALSE;
    if (--Fcb->DioInflight == 0)
        Fcb->DioChainEnd = 0;
    KeSetEvent(&Fcb->DioEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Fcb->DioLock, Irql);
}

/*
 * Paging write from the lazy writer or Mm.  It holds the FCB's PagingWriteLock exclusive (one data write
 * of the stream at a time: no zero fill or initialized-size change of another write overlaps it) and,
 * if a try gets it, its PagingIoResource shared (no size change meanwhile; the lazy writer holds it
 * already).  With both, a write of allocated clusters that needs no metadata change other than raising
 * the initialized size runs its device transfer without CoreLock (ngc_dio_begin/end, core/ngcore.c):
 *
 *   CoreLock:   checks, ngc_dio_begin (maps the clusters, pins the node), DioActive++, registered in DioRegList
 *   no lock:    the transfer
 *   CoreLock:   ngc_dio_end (raises the initialized size, updates the core page cache), DioActive--
 *
 * so a create, cleanup or query of another file does not wait behind the disk.  Everything else is
 * written under CoreLock as before.  Invariants for the unlocked part: the transfer is registered in DioRegList exactly
 * across its device transfer, under CoreLock; every cluster free waits under CoreLock for the transfers whose device ranges overlap
 * the clusters it frees (NgDrainDataIoRangeCallback), and every medium change, direct write hand-over, resize and unmount for all of
 * them (NgDrainDataIoCallback), so the clusters written are the stream's and the device is this mount's until the transfer ends; a dismount also waits
 * for DioActive to reach 0 (NgWaitDataIoIdle).
 */
static NTSTATUS NgPagingWrite(PNG_VCB Vcb, PNG_FCB Fcb, PIRP Irp, LONGLONG Offset, ULONG Length)
{
    LONGLONG FileSize = NgReadSize(&Fcb->Header.FileSize.QuadPart);
    PVOID Buffer;
    PUCHAR Bounce = NULL;
    ULONG Clipped;
    BOOLEAN PagingShared, Unlocked = FALSE, Drop = FALSE, Chain = FALSE, WriteLockHeld = TRUE, Poisoned = FALSE;
    LONG Slot = -1;
    struct ngc_dio Dio;
    NG_DIO_REG Reg;
    long Done = 0;
    int IoErr;

    Irp->IoStatus.Information = Length;
    if (Fcb->Deleted || Offset >= FileSize)
        return STATUS_SUCCESS;
    Clipped = (ULONG)min((LONGLONG)Length, FileSize - Offset);
    Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, HighPagePriority);
    if (!Buffer)
    {
        Irp->IoStatus.Information = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ExAcquireResourceExclusiveLite(&Fcb->PagingWriteLock, TRUE);
    PagingShared = ExAcquireResourceSharedLite(Fcb->Header.PagingIoResource, FALSE);
    if (PagingShared && !Vcb->WriteThrough)
        Bounce = ExAllocateFromNPagedLookasideList(&Vcb->DioBounce);
    /* Transfers of this stream in flight: join them (this write starts where they end), or wait until there are none */
    Chain = NgDioChainOrIdle(Fcb, Offset) && Bounce != NULL;
    if (!Chain)
        NgDioWaitIdle(Fcb);
    NgAcquireCore(Vcb);
    /* Deleted under CoreLock: a page writer that raced with the last cleanup's delete drops its data. */
    if (Fcb->Deleted)
    {
        NgReleaseCore(Vcb);
        Done = 0;
        goto out;
    }
    /* RawWritten is published under CoreLock: a writer that passed NgDropIfDiscardable before it is dropped here. */
    if (Vcb->RawWritten)
    {
        NgReleaseCore(Vcb);
        Drop = TRUE;
        goto out;
    }
    Done = NgEnsureNode(Fcb);
    if (!Done && Bounce && !Chain && Vcb->CoreDepth == 1 && !Vcb->Dismounted && !Vcb->WriteThrough)
    {
        /* A write past the initialized size: zero the gap in pieces without CoreLock first (then ngc_dio_begin below). */
        Done = NgZeroGap(Vcb, Fcb, Offset, Bounce);
        if (Done == NG_ZGAP_DELETED)
        {
            NgReleaseCore(Vcb);
            Done = 0;
            goto out;
        }
        if (Done == NG_ZGAP_DROP)
        {
            NgReleaseCore(Vcb);
            Done = 0;
            Drop = TRUE;
            goto out;
        }
    }
    if (!Done && Bounce && Vcb->CoreDepth == 1 && !Vcb->Dismounted && !Vcb->WriteThrough)
    {
        /* Joining transfers in flight: the chain's end is the initialized size to be (read under PagingWriteLock: nothing starts or ends the chain meanwhile but an end, which can only lower it to none) */
        Done = ngc_dio_begin(Vcb->Core, Fcb->Node, Offset, Clipped, Length, &Dio, Chain ? (unsigned long long)Offset : 0);
        if (!Done)
            Unlocked = TRUE;
        else if (Done == -NGC_EAGAIN)
            Done = 0;
    }
    if (Unlocked)
    {
        Slot = NgDioSlotBegin(Fcb, Offset, Offset + Dio.len);
        NgDataIoBegin(Vcb, &Dio, &Reg);
        /* CoreLock is dropped: the next write of the stream may start (its ngc_dio_begin takes CoreLock) */
        ExReleaseResourceLite(&Fcb->PagingWriteLock);
        WriteLockHeld = FALSE;

        IoErr = NgDioTransfer(Vcb, &Dio, Buffer, Bounce, Irp->MdlAddress);

        /* The ranges are not needed any more; the transfers that started before this one end first (no CoreLock, nothing registered) */
        NgDataIoUnregister(Vcb, &Reg);
        Poisoned = NgDioWaitPredecessors(Fcb, Slot);
        NgAcquireCore(Vcb);
        if (Poisoned)
        {
            /* An earlier range failed: the initialized size must not move past it.  The data of this one is on the device, above it. */
            ngc_dio_abandon(Vcb->Core, &Dio);
            Done = -NGC_EIO;
        }
        else
        {
            Done = ngc_dio_end(Vcb->Core, &Dio, Buffer, IoErr);
        }
        NgDataIoDone(Vcb);
        if (Done >= 0)
            Vcb->DioWrites++;
        else if (Done == -NGC_EAGAIN)
        {
            /* The mapping changed under the transfer: write it again under the lock (also drops it if the
             * file went away meanwhile). */
            Vcb->DioRedone++;
            Done = Fcb->Deleted ? 0 : NgEnsureNode(Fcb);
            if (!Done && !Fcb->Deleted)
                Done = ngc_write(Vcb->Core, Fcb->Node, Offset, Clipped, Buffer);
        }
    }
    else if (!Done)
    {
        if (Chain)
        {
            /*
             * Written under the lock after all, with transfers of the stream still in flight below this range: ngc_write would
             * zero the gap up to Offset, over their data.  PagingWriteLock is held (no new one starts) and CoreLock is not
             * held up the stack (it is never held across a Cc or Mm call), so the others can end while this waits.
             */
            ASSERT(Vcb->CoreDepth == 1);
            NgReleaseCore(Vcb);
            NgDioWaitIdle(Fcb);
            NgAcquireCore(Vcb);
            Done = Fcb->Deleted ? 0 : NgEnsureNode(Fcb);
            if (!Done && Vcb->RawWritten)
            {
                NgReleaseCore(Vcb);
                Drop = TRUE;
                goto out;
            }
        }
        if (!Done && !Fcb->Deleted)
        {
            Vcb->DioFallbacks++;
            Done = ngc_write(Vcb->Core, Fcb->Node, Offset, Clipped, Buffer);
        }
    }
    if (Done >= 0)
        NgAfterChange(Vcb);
    if (Fcb->OpenHandles == 0)
        NgParkNode(Fcb);
    NgReleaseCore(Vcb);
    /* The initialized size (or the failure) is published: the slot goes and the next transfers may end */
    if (Slot >= 0)
        NgDioSlotEnd(Fcb, Slot, Done < 0);
out:
    if (Bounce)
        ExFreeToNPagedLookasideList(&Vcb->DioBounce, Bounce);
    if (PagingShared)
        ExReleaseResourceLite(Fcb->Header.PagingIoResource);
    if (WriteLockHeld)
        ExReleaseResourceLite(&Fcb->PagingWriteLock);
    if (Drop)
        return NgDropPagingWrite(Vcb, Fcb, Irp, Length);
    if (Done < 0)
    {
        DPRINT1("ntfsng: paging write of %I64x at %I64d len %lu failed %ld (size %I64d, handles %ld, deleted %u)\n",
                Fcb->MftNo, Offset, Clipped, Done, Fcb->Header.FileSize.QuadPart, Fcb->OpenHandles, Fcb->Deleted);
        Irp->IoStatus.Information = 0;
        return Done == -NGC_EROFS ? STATUS_MEDIA_WRITE_PROTECTED : STATUS_UNEXPECTED_IO_ERROR;
    }
    return STATUS_SUCCESS;
}

/*
 * Writes a locked buffer straight to the storage device, through a sector-aligned pool buffer.  Nothing
 * of the journal orders these writes, so the request completes only once they are on the medium.  A
 * dismounted volume skips the medium check at dispatch, so each chunk is checked here, under the core
 * lock a verify marks the medium gone under: a medium a verify found replaced is never written through
 * this volume.  (A swap after the dismount that no verify sees is not caught: a dismounted volume is not
 * verified again, and the storage driver reports the change only to a mounted volume.)
 */
static NTSTATUS NgWriteDevice(PNG_VCB Vcb, PFILE_OBJECT Holder, LONGLONG Offset, PUCHAR Buffer, ULONG Length)
{
    PUCHAR Bounce = ExAllocatePoolWithTag(NonPagedPool, 64 * 1024, TAG_NTFSNG);
    NTSTATUS Status = STATUS_SUCCESS;
    NG_SHARED_HOLD Hold;
    ULONG Done = 0;

    if (!Bounce)
        return STATUS_INSUFFICIENT_RESOURCES;
    while (Done < Length)
    {
        ULONG n = min(Length - Done, 64 * 1024);
        int Err;
        RtlCopyMemory(Bounce, Buffer + Done, n);
        NgAcquireCoreShared(Vcb, &Hold);
        /*
         * The lock again: an unlock may have run, or be running (LockEnding), since the request started.
         * A dismounted volume's handle writes only while it still holds the lock, as on Windows.
         */
        if (Done == 0 && (Vcb->LockedBy != Holder || Vcb->LockEnding))
        {
            NgReleaseCoreShared(Vcb, &Hold);
            Status = STATUS_ACCESS_DENIED;
            break;
        }
        if (Vcb->WrongMedia)
        {
            NgReleaseCoreShared(Vcb, &Hold);
            Status = STATUS_FILE_INVALID;
            break;
        }
        /* Before the first direct write: no paging write of the mount may land after it (NgPagingWrite). */
        if (Done == 0 && !Vcb->RawWritten)
            NgDrainDataIoCallback(Vcb);
        Err = NgDevWriteDurable(Vcb->StorageDevice, (unsigned long long)Offset + Done, Bounce, n);
        /*
         * The hand-over, in the hold of the first chunk's device write: no core I/O lands between the
         * two, and a write that never reached the device hands nothing over.  From here on the core does
         * no device I/O at all (a read would find what the holder wrote through a stale map), write
         * opens, flushes and the flusher see a read-only volume, a label set is refused (it checks
         * RawWritten under CoreLock), and page writes of files are dropped (NgDropIfDiscardable).  The
         * end of the lock dismounts the volume (NgEndLock), so the next open mounts what is on the disk.
         */
        if (Done == 0 && Err != NG_DEV_NOT_SENT)
        {
            if (!Vcb->RawWritten && !Vcb->Dismounted)
            {
                DPRINT1("ntfsng: the lock holder writes the volume directly (at %I64d len %lu): no I/O of the mount until the lock ends, then a dismount\n",
                        Offset, Length);
                ngc_stop_writes(Vcb->Core);
                ngc_medium_gone(Vcb->Core);
            }
            Vcb->RawWritten = TRUE;
            Vcb->ReadOnly = TRUE;
        }
        NgReleaseCoreShared(Vcb, &Hold);
        if (Err)
        {
            Status = Err == NG_DEV_NOT_SENT ? STATUS_INSUFFICIENT_RESOURCES : STATUS_UNEXPECTED_IO_ERROR;
            break;
        }
        Done += n;
    }
    ExFreePoolWithTag(Bounce, TAG_NTFSNG);
    if (NT_SUCCESS(Status))
    {
        /* Under the same lock: a medium found gone before the flush makes the write fail, not succeed. */
        NgAcquireCoreShared(Vcb, &Hold);
        if (Vcb->WrongMedia)
            Status = STATUS_FILE_INVALID;
        else if (NgDevFlushDurable(Vcb->StorageDevice))
            Status = STATUS_UNEXPECTED_IO_ERROR;
        NgReleaseCoreShared(Vcb, &Hold);
    }
    return Status;
}

/*
 * Writes through a volume handle.  The handle that holds the volume lock writes anywhere, as on
 * Windows (formatters lock the volume and write it).  Once its first direct write was sent to the
 * device, the mounted state no longer describes the disk: the core does no device I/O any more (no
 * flusher pass, lazy write, close or read touches what the holder writes), every later write of the
 * holder goes straight to the disk, the boot code area included, nothing is written back at the
 * dismount, and the end of the lock dismounts the volume.  Without the lock only the boot code
 * ($Boot, the first 8 KiB) may change under the mounted volume: setup installs the boot sector that
 * way, through the core's device path so the journal overlay and the cached boot sector see it.
 */
#define NG_BOOT_REGION 8192

/*
 * The copy of the boot sector in the volume's last sector (the one after the sectors the boot sector counts) lies outside
 * what the core knows: nothing reads, caches or journals it.  Setup brings it up to date with the boot code it put in
 * sector 0, without the volume lock, so only the boot code may change: the sector that is there must be an NTFS boot
 * sector and the new one must have the same BIOS parameter block and signature.  Written to the device at once.
 */
static NTSTATUS NgWriteBackupBootSector(PNG_VCB Vcb, LONGLONG Offset, PUCHAR Buffer, ULONG Length)
{
    PUCHAR Both = ExAllocatePoolWithTag(NonPagedPool, 2 * Length, TAG_NTFSNG);
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    NG_SHARED_HOLD Hold;

    if (!Both)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Both + Length, Buffer, Length);
    if (ngos_dev_read(Vcb->StorageDevice, (unsigned long long)Offset, Both, Length))
    {
        Status = STATUS_UNEXPECTED_IO_ERROR;
    }
    else if (RtlCompareMemory(Both + 3, "NTFS    ", 8) == 8 &&
             RtlCompareMemory(Both + 3, Both + Length + 3, 0x54 - 3) == 0x54 - 3 &&
             RtlCompareMemory(Both + 510, Both + Length + 510, 2) == 2)
    {
        NgAcquireCoreShared(Vcb, &Hold);
        if (Vcb->WrongMedia)
            Status = STATUS_FILE_INVALID;
        else if (NgDevWriteDurable(Vcb->StorageDevice, (unsigned long long)Offset, Both + Length, Length))
            Status = STATUS_UNEXPECTED_IO_ERROR;
        else
            Status = STATUS_SUCCESS;
        NgReleaseCoreShared(Vcb, &Hold);
        DPRINT1("ntfsng: backup boot sector written through the volume handle at %I64d: 0x%lx\n", Offset, Status);
    }
    else
    {
        DPRINT1("ntfsng: volume write at %I64d refused: it changes the BPB of the backup boot sector\n", Offset);
    }
    ExFreePoolWithTag(Both, TAG_NTFSNG);
    return Status;
}

static NTSTATUS NgWriteVolume(PNG_VCB Vcb, PIRP Irp, LONGLONG Offset, ULONG Length)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    BOOLEAN Holder = Vcb->LockedBy == FileObject || Vcb->Dismounted;
    BOOLEAN Raw = Vcb->Dismounted || (Holder && Vcb->RawWritten);
    BOOLEAN Backup = !Holder && Vcb->BootSectors != 0 && Length == Vcb->SectorSize &&
                     Offset == (LONGLONG)(Vcb->BootSectors * Vcb->SectorSize);
    PMDL Mdl = NULL;
    PVOID Buffer;
    NTSTATUS Status = STATUS_SUCCESS;
    int Err;

    if (Vcb->ReadOnly && !Holder)
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (Offset < 0 || ((ULONG)Offset | Length) & (Vcb->SectorSize - 1))
        return STATUS_INVALID_PARAMETER;
    if (!Backup && Offset + Length > NG_BOOT_REGION)
    {
        if (!Holder)
        {
            DPRINT1("ntfsng: volume write at %I64d len %lu refused (outside the boot code, volume not locked)\n", Offset, Length);
            return STATUS_ACCESS_DENIED;
        }
        Raw = TRUE;
    }
    if (Offset == 0 && Length < 512)
        return STATUS_INVALID_PARAMETER;
    if (Irp->MdlAddress)
    {
        Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    }
    else
    {
        Mdl = IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, NULL);
        if (!Mdl)
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            MmProbeAndLockPages(Mdl, Irp->RequestorMode, IoReadAccess);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(Mdl);
            return Status;
        }
        Buffer = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    }
    if (!Buffer)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    if (Backup)
    {
        Status = NgWriteBackupBootSector(Vcb, Offset, Buffer, Length);
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = Length;
        goto out;
    }
    if (Offset == 0 && !Raw)
    {
        /*
         * Only the boot code may change under the mounted volume: the BPB and the signature stay.  Read as one
         * sector of the device (4 KiB on a 4Kn disk: the storage stack takes whole sectors only).
         */
        ULONG Bps = Vcb->SectorSize > 512 ? Vcb->SectorSize : 512;
        PUCHAR Old = ExAllocatePoolWithTag(NonPagedPool, Bps, TAG_NTFSNG);
        BOOLEAN Same;
        if (!Old)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto out;
        }
        Same = !ngos_dev_read(Vcb->StorageDevice, 0, Old, Bps) &&
               RtlCompareMemory(Old + 3, (PUCHAR)Buffer + 3, 0x54 - 3) == 0x54 - 3 &&
               RtlCompareMemory(Old + 510, (PUCHAR)Buffer + 510, 2) == 2;
        ExFreePoolWithTag(Old, TAG_NTFSNG);
        if (!Same && !Holder)
        {
            DPRINT1("ntfsng: volume write at 0 refused: it changes the BPB\n");
            Status = STATUS_ACCESS_DENIED;
            goto out;
        }
        Raw = !Same;
    }
    if (Raw || Vcb->ReadOnly)
    {
        /* Authorized and handed over with its first device write (NgWriteDevice). */
        Status = NgWriteDevice(Vcb, FileObject, Offset, Buffer, Length);
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = Length;
        goto out;
    }
    NgAcquireCore(Vcb);
    Err = ngc_raw_write(Vcb->Core, (unsigned long long)Offset, Buffer, Length);
    if (!Err)
        Err = ngc_sync(Vcb->Core);
    NgReleaseCore(Vcb);
    DPRINT1("ntfsng: boot code written through the volume handle at %I64d len %lu: %d\n", Offset, Length, Err);
    if (Err)
        Status = NgErrnoToStatus(Err);
    else
        Irp->IoStatus.Information = Length;
out:
    if (Mdl)
    {
        MmUnlockPages(Mdl);
        IoFreeMdl(Mdl);
    }
    return Status;
}

NTSTATUS NgWrite(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT FileObject = Stack->FileObject;
    PNG_FCB Fcb = FileObject->FsContext;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    LARGE_INTEGER Offset = Stack->Parameters.Write.ByteOffset;
    ULONG Length = Stack->Parameters.Write.Length;
    BOOLEAN Paging = (Irp->Flags & IRP_PAGING_IO) != 0;
    BOOLEAN NonCached = (Irp->Flags & IRP_NOCACHE) != 0;
    BOOLEAN WriteThrough = (FileObject->Flags & FO_WRITE_THROUGH) || (Stack->Flags & SL_WRITE_THROUGH);
    BOOLEAN Append = (Offset.LowPart == FILE_WRITE_TO_END_OF_FILE && Offset.HighPart == -1);
    BOOLEAN Group;
    PMDL LockedMdl = NULL;
    PVOID Buffer;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status = STATUS_SUCCESS;
    LONGLONG End, OldSize = MAXLONGLONG;
    long Done;
    int Err;

    if (Stack->MinorFunction & IRP_MN_MDL)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (Fcb && Fcb->IsVolume && Length)
    {
        if (Offset.LowPart == FILE_USE_FILE_POINTER_POSITION && Offset.HighPart == -1)
            Offset = FileObject->CurrentByteOffset;
        Status = NgWriteVolume(Vcb, Irp, Offset.QuadPart, Length);
        if (NT_SUCCESS(Status) && (FileObject->Flags & FO_SYNCHRONOUS_IO))
            FileObject->CurrentByteOffset.QuadPart = Offset.QuadPart + Irp->IoStatus.Information;
        return Status;
    }
    if (!Fcb || Fcb->IsVolume || Fcb->IsDirectory || !Fcb->HasNode)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (Vcb->ReadOnly)
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (Length == 0)
        return STATUS_SUCCESS;
    if (Paging && Fcb->IsPagingFile)
        return NgPagingFileIo(Vcb, Fcb, Irp, TRUE, Offset.QuadPart, Length);
    if (Fcb->Stat.flags & NGC_ATTR_NOWRITE)
        return STATUS_ACCESS_DENIED;
    if (Paging)
        return NgPagingWrite(Vcb, Fcb, Irp, Offset.QuadPart, Length);

    if (Offset.LowPart == FILE_USE_FILE_POINTER_POSITION && Offset.HighPart == -1)
    {
        /* Only a synchronous handle has a file position. */
        if (!(FileObject->Flags & FO_SYNCHRONOUS_IO))
            return STATUS_INVALID_PARAMETER;
        Offset = FileObject->CurrentByteOffset;
    }
    if (Offset.QuadPart < 0 && !Append)
        return STATUS_INVALID_PARAMETER;
    /* A handle with FILE_APPEND_DATA but not FILE_WRITE_DATA writes at the end of the file. */
    if (FileObject->FsContext2 && ((PNG_CCB)FileObject->FsContext2)->AppendOnly)
        Append = TRUE;
    if (!FsRtlCheckLockForWriteAccess(&Fcb->FileLock, Irp))
        return STATUS_FILE_LOCK_CONFLICT;
    if (NonCached && !Append && ((Offset.LowPart | Length) & (Vcb->SectorSize - 1)))
        return STATUS_INVALID_PARAMETER;

    /* The user buffer: locked before any core call so no page fault can happen under CoreLock. */
    if (Irp->MdlAddress)
    {
        Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
        if (!Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    else if (NonCached)
    {
        LockedMdl = IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, NULL);
        if (!LockedMdl)
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            MmProbeAndLockPages(LockedMdl, Irp->RequestorMode, IoReadAccess);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(LockedMdl);
            return Status;
        }
        Buffer = MmGetSystemAddressForMdlSafe(LockedMdl, NormalPagePriority);
        if (!Buffer)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto out_mdl;
        }
    }
    else
    {
        /* Checked before the file grows: a bad buffer must not leave a longer file behind. */
        Buffer = Irp->UserBuffer;
        if (!Buffer)
            return STATUS_INVALID_USER_BUFFER;
        if (Irp->RequestorMode != KernelMode)
        {
            _SEH2_TRY
            {
                ProbeForRead(Buffer, Length, 1);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    /*
     * The write throttle of the Windows file system contract: a cached write waits here, before the file's
     * resources are taken, while the cache holds too many dirty pages (the lazy writer posts the deferred
     * writes after each chunk it wrote).  The dispatch routine blocks on its resources anyway, so a
     * caller that cannot wait is held up the same way (CcCanIWrite with Wait).
     */
    if (!NonCached && !WriteThrough && KeGetCurrentIrql() == PASSIVE_LEVEL)
        CcCanIWrite(FileObject, Length, TRUE, FALSE);

    ExAcquireResourceExclusiveLite(Fcb->Header.Resource, TRUE);
    if (Append)
        Offset.QuadPart = Fcb->Header.FileSize.QuadPart;
    if (Offset.QuadPart > MAXLONGLONG - (LONGLONG)Length)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto out_unlock;
    }
    End = Offset.QuadPart + Length;
    /* A write of this driver's own that must not grow the file (FSCTL_SET_ZERO_DATA): cut at the size now, under the resource */
    if (Irp->Tail.Overlay.DriverContext[0] == NG_IRP_NOGROW && End > Fcb->Header.FileSize.QuadPart)
    {
        if (Offset.QuadPart >= Fcb->Header.FileSize.QuadPart)
        {
            Irp->IoStatus.Information = 0;
            goto out_unlock;
        }
        Length = (ULONG)(Fcb->Header.FileSize.QuadPart - Offset.QuadPart);
        End = Offset.QuadPart + Length;
    }
    OldSize = Fcb->Header.FileSize.QuadPart;
    if (End > Fcb->Header.FileSize.QuadPart)
    {
        Status = NgSetFileSizeForWrite(Fcb, FileObject, End, Offset.QuadPart);
        if (!NT_SUCCESS(Status))
            goto out_unlock;
    }

    /*
     * A non-cached write must not leave older bytes in Cc or in a mapped view, and a paging read
     * can bring a purged range back at any time.  While a data section exists the write goes
     * through the cache and straight on to disk.  Without one, the main resource held exclusive
     * keeps a section from being created and cached reads out until the write is on disk.
     */
    if (NonCached && Fcb->SectionObjectPointers.DataSectionObject)
    {
        NonCached = FALSE;
        WriteThrough = TRUE;
        Vcb->NonCachedViaCache++;
    }
    if (!NonCached)
    {
        _SEH2_TRY
        {
            if (!FileObject->PrivateCacheMap)
            {
                CcInitializeCacheMap(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize, FALSE,
                                     &NgGlobal.CacheCallbacks, Fcb);
                CcRosAllowLazyClose(FileObject);
            }
            if (!CcCopyWrite(FileObject, &Offset, Length, TRUE, Buffer))
                Status = STATUS_UNSUCCESSFUL;
            else if (WriteThrough)
            {
                CcFlushCache(FileObject->SectionObjectPointer, &Offset, Length, &Iosb);
                Status = Iosb.Status;
                if (NT_SUCCESS(Status))
                    Status = NgCommitWriteThrough(Vcb);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        /* PagingWriteLock: its zero fill below the start must not overlap a paging write's unlocked transfer. */
        PUCHAR ZBounce = Vcb->WriteThrough ? NULL : ExAllocateFromNPagedLookasideList(&Vcb->DioBounce);

        ExAcquireResourceExclusiveLite(&Fcb->PagingWriteLock, TRUE);
        /* Paging write transfers in flight (they do not hold PagingWriteLock while they run): their initialized size and data come first */
        NgDioWaitIdle(Fcb);
        NgAcquireCore(Vcb);
        Err = NgEnsureNode(Fcb);
        /* MainResource (held) keeps size changes out; the gap below Offset is zeroed without CoreLock, then written here. */
        if (!Err && ZBounce)
        {
            Err = (int)NgZeroGap(Vcb, Fcb, Offset.QuadPart, ZBounce);
            if (Err == NG_ZGAP_DELETED || Err == NG_ZGAP_DROP)
                Err = -NGC_EIO;
        }
        /*
         * A write-through write that extends the file goes to a group commit (NgGroupWritten) on a volume that does that: its
         * data is written and waited for inside ngc_write, before the initialized size moves in the overlay, as for a plain
         * non-cached write.  Any other write-through write commits before it returns.
         */
        Group = WriteThrough && Vcb->GroupCommit && !Vcb->WriteThrough && End > OldSize;
        /* The data of a write-through write goes to the device with FUA when it honours it (the journal commit that follows then needs no flush for it). */
        if (WriteThrough && !Group)
        {
            ngc_set_data_fua(Vcb->Core, 1);
            ngc_set_defer(Vcb->Core, 1);	/* the data is sent and waited for in NgCommitEx (in flight with the journal slots), or below */
        }
        Done = Err ? Err : ngc_write(Vcb->Core, Fcb->Node, Offset.QuadPart, Length, Buffer);
        if (WriteThrough && !Group)
        {
            ngc_set_defer(Vcb->Core, 0);
            ngc_set_data_fua(Vcb->Core, 0);
        }
        if (Done >= 0)
        {
            NgAfterChange(Vcb);
            /* Between core operations: the journal I/O runs without CoreLock. */
            if (Group)
            {
                if (NgGroupWritten(Vcb, Fcb, Length))
                    Done = -NGC_EIO;
            }
            else if (WriteThrough && NgCommitEx(Vcb, TRUE))
                Done = -NGC_EIO;
        }
        /* Nothing sent for this write may be in flight when the lock is let go or the buffer is given back. */
        if (WriteThrough && ngc_drain_data(Vcb->Core) && Done >= 0)
            Done = -NGC_EIO;
        NgReleaseCore(Vcb);
        ExReleaseResourceLite(&Fcb->PagingWriteLock);
        if (ZBounce)
            ExFreeToNPagedLookasideList(&Vcb->DioBounce, ZBounce);
        if (Done < 0)
        {
            DPRINT1("ntfsng: write of %I64x at %I64d len %lu failed %ld\n", Fcb->MftNo, Offset.QuadPart, Length, Done);
            Status = Done == -NGC_EROFS ? STATUS_MEDIA_WRITE_PROTECTED :
                     Done == -NGC_ENOSPC ? STATUS_DISK_FULL : STATUS_UNEXPECTED_IO_ERROR;
        }
    }
    if (NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = Length;
        Fcb->Modified = TRUE;
        if (End > Fcb->LogicalVdl)
            Fcb->LogicalVdl = End;
        if (FileObject->Flags & FO_SYNCHRONOUS_IO)
            FileObject->CurrentByteOffset.QuadPart = Offset.QuadPart + Length;
        FileObject->Flags |= FO_FILE_MODIFIED;
    }
out_unlock:
    /* A failed write leaves the file at the size it had (a growth that failed part way included) */
    if (!NT_SUCCESS(Status) && Fcb->Header.FileSize.QuadPart > OldSize)
        NgUndoWriteGrowth(Fcb, FileObject, OldSize);
    ExReleaseResourceLite(Fcb->Header.Resource);
out_mdl:
    if (LockedMdl)
    {
        MmUnlockPages(LockedMdl);
        IoFreeMdl(LockedMdl);
    }
    return Status;
}

/* Flushes every cached stream of the volume through Cc, then the core metadata. */
int NgFlushVolume(PNG_VCB Vcb)
{
    PLIST_ENTRY Entry;
    PNG_FCB *List;
    ULONG Count = 0, Cap = 0, i;
    IO_STATUS_BLOCK Iosb;
    int Err, StreamErr = 0;

    if (Vcb->ReadOnly)
        return 0;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    for (Entry = Vcb->FcbList.Flink; Entry != &Vcb->FcbList; Entry = Entry->Flink)
        Cap++;
    List = Cap ? ExAllocatePoolWithTag(NonPagedPool, Cap * sizeof(PNG_FCB), TAG_NTFSNG) : NULL;
    if (Cap && !List)
    {
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        return -NGC_ENOMEM;     /* the streams cannot be listed, so their cached data cannot be flushed */
    }
    if (List)
    {
        for (Entry = Vcb->FcbList.Flink; Entry != &Vcb->FcbList && Count < Cap; Entry = Entry->Flink)
        {
            PNG_FCB Fcb = CONTAINING_RECORD(Entry, NG_FCB, VcbLinks);
            InterlockedIncrement(&Fcb->RefCount);
            List[Count++] = Fcb;
        }
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    for (i = 0; i < Count; i++)
    {
        PNG_FCB Fcb = List[i];
        if (Fcb->SectionObjectPointers.DataSectionObject)
        {
            ExAcquireResourceSharedLite(Fcb->Header.Resource, TRUE);
            NgFlushStream(Fcb, &Iosb);
            ExReleaseResourceLite(Fcb->Header.Resource);
            if (!NT_SUCCESS(Iosb.Status) && !StreamErr)
                StreamErr = -NGC_EIO;
        }
        NgApplyModified(Fcb);
        NgDereferenceFcb(Fcb);
    }
    if (List)
        ExFreePoolWithTag(List, TAG_NTFSNG);
    NgAcquireCore(Vcb);
    {
        ULONG Seq = Vcb->GroupSeq;
        ULONGLONG Bytes = Vcb->GroupBytes;
        Err = ngc_sync(Vcb->Core);
        if (!Err)
            NgGroupCommitted(Vcb, Seq, Bytes);
    }
    Vcb->Syncs++;
    NgReleaseCore(Vcb);
    if (Err)
        DPRINT1("ntfsng: volume sync failed %d\n", Err);
    return StreamErr ? StreamErr : Err;
}

NTSTATUS NgFlushBuffers(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PNG_FCB Fcb = FileObject ? FileObject->FsContext : NULL;
    PNG_VCB Vcb = DeviceObject->DeviceExtension;
    IO_STATUS_BLOCK Iosb;
    int Err;

    /* After the lock holder's direct writes only the disk's cache is flushed, never the mounted state. */
    if (Fcb && Fcb->IsVolume && Vcb->RawWritten)
        return NgDevFlushDurable(Vcb->StorageDevice) ? STATUS_UNEXPECTED_IO_ERROR : STATUS_SUCCESS;
    /* Data written before a failed resize can no longer reach the disk: a flush must not report it there. */
    if (Fcb && Vcb->WritesLost)
        return STATUS_UNEXPECTED_IO_ERROR;
    if (!Fcb || Vcb->ReadOnly)
        return STATUS_SUCCESS;
    if (Fcb->IsVolume)
        return NgFlushVolume(Vcb) ? STATUS_UNEXPECTED_IO_ERROR : STATUS_SUCCESS;
    Iosb.Status = STATUS_SUCCESS;
    if (Fcb->SectionObjectPointers.DataSectionObject)
    {
        ExAcquireResourceExclusiveLite(Fcb->Header.Resource, TRUE);
        NgFlushStream(Fcb, &Iosb);
        ExReleaseResourceLite(Fcb->Header.Resource);
    }
    NgApplyModified(Fcb);
    NgAcquireCore(Vcb);
    /*
     * A flushed file is complete on the volume itself, not only in the journal: its size, allocation, initialized size,
     * the runs that reach its data, its names and its directory entries are in place when this returns, together with
     * every other change committed before.  A reader that does not replay the journal (the boot loader, another system,
     * an offline tool) relies on that: a hive whose header was written after a flush that grew it must not look longer
     * than its file.  The commit may still be retained (durable in the journal, two device flushes), and stays so when
     * the file's base MFT record on the disk already is its current one apart from times and attributes (an overwrite
     * inside the file): then a reader finds everything of it as now.  The flush knows that without reading the disk when
     * it saw or put the record there itself and no write since can have touched it (Fcb->Home, ngc_flush_home); else it
     * reads the record.  Otherwise the retained pages are written in place (ngc_checkpoint: one more device flush),
     * together with whatever else was retained.
     */
    Err = NgCommitEx(Vcb, TRUE);
    if (!Err)
    {
        if (Fcb->IsDirectory || NgEnsureNode(Fcb))
            Err = ngc_checkpoint(Vcb->Core);
        else
            Err = ngc_flush_home(Vcb->Core, Fcb->Node, &Fcb->Home, Fcb->HomeFresh);
        Fcb->HomeFresh = FALSE;
    }
    Vcb->Syncs++;
    NgReleaseCore(Vcb);
    if (Err)
        return STATUS_UNEXPECTED_IO_ERROR;
    return Iosb.Status;
}

/*
 * ReactOS sends IRP_MJ_SHUTDOWN to file system control devices in IoShutdownSystem(1), after
 * the registry and Cc have flushed.  The volume ends clean with this sync, and it is the last one:
 * the core writes and commits nothing after it (ngc_freeze).  Programs can still run until the
 * power goes off (the power button shuts the system down without ending them), and a commit of
 * theirs that the power cut short would leave a transaction for the journal's replay, which a
 * reader that does not replay it (another system on the same disk) never sees.  Their later
 * changes stay in memory; a flush of them fails.  The freeze follows only the request to the control
 * device: the same handler serves volume devices, where a driver's shutdown request is no last sync.
 */
NTSTATUS NgShutdown(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PLIST_ENTRY Entry;
    PNG_VCB Local[16], *Vcbs = Local, *Heap = NULL;
    ULONG Count = 0, Cap = RTL_NUMBER_OF(Local), Live = 0, Skipped = 0, i;
    unsigned long Writes, Syncs, Skips, Dirties;
    unsigned long long Bytes;
    UNREFERENCED_PARAMETER(Irp);

    /* Each volume in the snapshot is pinned, so the pointers stay valid outside the list lock; a
     * dismount is waited for (create gate) and its volume skipped. */
    ExAcquireFastMutex(&NgGlobal.VcbListLock);
    for (Entry = NgGlobal.VcbList.Flink; Entry != &NgGlobal.VcbList; Entry = Entry->Flink)
        if (!CONTAINING_RECORD(Entry, NG_VCB, GlobalLinks)->WrongMedia)
            Live++;
    ExReleaseFastMutex(&NgGlobal.VcbListLock);
    if (Live > Cap)
    {
        /* Room for a volume that mounts between the count and the snapshot. */
        Heap = ExAllocatePoolWithTag(PagedPool, (Live + 8) * sizeof(PNG_VCB), TAG_NTFSNG);
        if (Heap)
        {
            Vcbs = Heap;
            Cap = Live + 8;
        }
    }
    ExAcquireFastMutex(&NgGlobal.VcbListLock);
    for (Entry = NgGlobal.VcbList.Flink; Entry != &NgGlobal.VcbList; Entry = Entry->Flink)
    {
        /* Volumes whose medium went away stay listed: they must not take the slots of live ones. */
        PNG_VCB V = CONTAINING_RECORD(Entry, NG_VCB, GlobalLinks);
        if (V->WrongMedia)
            continue;
        if (Count < Cap)
        {
            /* Listed: it holds the pin of its mount, so this one cannot be the last. */
            NgPinVcb(V);
            Vcbs[Count++] = V;
        }
        else
            Skipped++;
    }
    ExReleaseFastMutex(&NgGlobal.VcbListLock);
    if (Skipped)
        DPRINT1("ntfsng: shutdown: %lu volumes not flushed (no room for them)\n", Skipped);
    for (i = 0; i < Count; i++)
    {
        PNG_VCB Vcb = Vcbs[i];
        if (Vcb->ReadOnly || Vcb->WrongMedia)
            continue;
        ExAcquireResourceSharedLite(&Vcb->CreateGate, TRUE);
        if (Vcb->Dismounted || Vcb->RawWritten)
        {
            /* Gone, or the lock holder wrote the disk directly: mounted state is not written over it. */
            ExReleaseResourceLite(&Vcb->CreateGate);
            continue;
        }
        NgFlushVolume(Vcb);
        Vcb->WriteThrough = TRUE;
        NgAcquireCore(Vcb);
        /* Paging writes in their unlocked transfer reach the device before the sync's flush. */
        NgDrainDataIoCallback(Vcb);
        ngc_sync(Vcb->Core);
        /* Only the system's shutdown (the request to the control device) is the last sync.  A shutdown
         * request that a driver sends to a volume device can come at any time; it syncs and nothing more. */
        if (DeviceObject == NgGlobal.ControlDevice)
            ngc_freeze(Vcb->Core);
        ngc_volinfo(Vcb->Core, &Vcb->Info);
        ngc_jnl_report(Vcb->Core);
        NgReleaseCore(Vcb);
        DPRINT1("ntfsng: shutdown: volume %08lx flushed, %s, %lu syncs, %lu non-cached writes via Cc, paging file %ld reads %ld writes\n",
                Vcb->Vpb->SerialNumber, Vcb->Info.dirty ? "STILL DIRTY" : "clean", Vcb->Syncs, Vcb->NonCachedViaCache,
                Vcb->PagingFileReads, Vcb->PagingFileWrites);
        NgPrintLockStats(Vcb);
        ExReleaseResourceLite(&Vcb->CreateGate);
    }
    for (i = 0; i < Count; i++)
        NgUnpinVcb(Vcbs[i]);
    if (Heap)
        ExFreePoolWithTag(Heap, TAG_NTFSNG);
    ngc_write_stats(&Writes, &Bytes, &Syncs, &Skips, &Dirties);
    DPRINT1("ntfsng: shutdown: %lu device writes, %I64u bytes, %lu core syncs (%lu skipped: nothing dirty), %lu folio dirties, stack max %lu (IRP_MJ 0x%x), core at device %lu\n",
            Writes, Bytes, Syncs, Skips, Dirties, NgGlobal.MaxStackUsed, NgGlobal.MaxStackMajor, NgGlobal.MaxStackAtIo);
    return STATUS_SUCCESS;
}

/*
 * Hands the purge of a deleted file's cached data to the flusher thread (cleanup of the last handle, MainResource held, the cache
 * map uninitialized with a cut to 0).  The queue holds a reference on the FCB.  Nothing writes the data meanwhile: a paging write
 * of a deleted stream is dropped (NgPagingWrite), and the file is out of the namespace.  FALSE (the caller purges itself): no
 * flusher (read-only mount, shutdown), the volume dismounting, or the file not deleted.
 */
BOOLEAN NgCanQueueDeletedPurge(PNG_VCB Vcb)
{
    return Vcb->Flusher && !Vcb->Dismounted && !Vcb->WrongMedia;
}

BOOLEAN NgQueueDeletedPurge(PNG_FCB Fcb)
{
    PNG_VCB Vcb = Fcb->Vcb;
    BOOLEAN Queued = FALSE;

    if (!Fcb->Deleted || !NgCanQueueDeletedPurge(Vcb))
        return FALSE;
    KeAcquireGuardedMutex(&Vcb->FcbListLock);
    if (!Fcb->PurgeLinks.Flink && Vcb->Flusher && !Vcb->Dismounted)
    {
        InterlockedIncrement(&Fcb->RefCount);
        InsertTailList(&Vcb->PurgeList, &Fcb->PurgeLinks);
        Queued = TRUE;
    }
    KeReleaseGuardedMutex(&Vcb->FcbListLock);
    if (Queued)
        KeSetEvent(&Vcb->PurgeKick, IO_NO_INCREMENT, FALSE);
    return Queued;
}

/* The flusher thread, with no lock held: purges the queued deleted FCBs and drops the queue references. */
static VOID NgPurgeDeletedQueue(PNG_VCB Vcb)
{
    for (;;)
    {
        PNG_FCB Fcb;
        KeAcquireGuardedMutex(&Vcb->FcbListLock);
        if (IsListEmpty(&Vcb->PurgeList))
        {
            KeReleaseGuardedMutex(&Vcb->FcbListLock);
            return;
        }
        Fcb = CONTAINING_RECORD(RemoveHeadList(&Vcb->PurgeList), NG_FCB, PurgeLinks);
        Fcb->PurgeLinks.Flink = Fcb->PurgeLinks.Blink = NULL;
        KeReleaseGuardedMutex(&Vcb->FcbListLock);
        if (Fcb->SectionObjectPointers.SharedCacheMap || Fcb->SectionObjectPointers.DataSectionObject)
        {
            ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
            NgPurgeFrom(Fcb, 0);
            ExReleaseResourceLite(&Fcb->MainResource);
        }
        NgDereferenceFcb(Fcb);
    }
}

/*
 * Linux's flusher stand-in: writes back dirty core metadata every NG_FLUSH_PERIOD_MS.  It runs at the
 * priority of the critical work queue (13), where Windows runs the lazy writer and the NTFS checkpoint:
 * it holds CoreLock while it writes back and seals the overlay (the journal I/O of a commit is outside it, NgCommit), and at
 * the default 8 it shared the processors round-robin with busy normal-priority threads, so every open, listing and
 * write on the volume waited for their quanta.  It also wakes when the core kicks it (CommitKick).
 */
static VOID NTAPI NgFlusherThread(PVOID Context)
{
    PNG_VCB Vcb = Context;
    LARGE_INTEGER Period;
    PVOID Objects[3];
    NTSTATUS Wait;
    KeSetBasePriorityThread(KeGetCurrentThread(), NG_FLUSHER_PRIORITY_INCREMENT);
    Period.QuadPart = -10000LL * NG_FLUSH_PERIOD_MS;
    Objects[0] = &Vcb->FlusherStop;
    Objects[1] = &Vcb->CommitKick;
    Objects[2] = &Vcb->PurgeKick;
    for (;;)
    {
        BOOLEAN GroupDue;
        Period.QuadPart = -10000LL * NG_FLUSH_PERIOD_MS;
        if (Vcb->GroupBytes)
        {
            /* A batch of a group commit is open (read without the lock: a hint, checked again under it): wake when it is due. */
            LONGLONG Left = Vcb->GroupSince + 10000LL * NG_GROUP_PERIOD_MS - (LONGLONG)KeQueryInterruptTime();
            if (Left < 1)
                Left = 1;
            if (Left < -Period.QuadPart)
                Period.QuadPart = -Left;
        }
        Wait = KeWaitForMultipleObjects(3, Objects, WaitAny, Executive, KernelMode, FALSE, &Period, NULL);
        if (Wait == STATUS_WAIT_0)
        {
            /* Nothing queued stays behind: the dismount waits for this thread, and each entry holds an FCB reference. */
            NgPurgeDeletedQueue(Vcb);
            break;
        }
        if (Wait == STATUS_WAIT_2)
        {
            NgPurgeDeletedQueue(Vcb);
            continue;
        }
        NgAcquireCore(Vcb);
        GroupDue = Vcb->GroupBytes && (LONGLONG)KeQueryInterruptTime() - Vcb->GroupSince >= 10000LL * NG_GROUP_PERIOD_MS;
        if (GroupDue && (Vcb->WrongMedia || Vcb->RawWritten))
        {
            /* Nothing of this mount reaches the disk any more: no batch to wait for (the period would be 0). */
            Vcb->GroupBytes = 0;
            GroupDue = FALSE;
        }
        if (Wait == STATUS_WAIT_1 && !GroupDue)
        {
            /* The core asked for a commit (its overlay is past the threshold): the journal I/O runs without CoreLock. */
            if (!Vcb->WrongMedia && !Vcb->RawWritten && ngc_commit_wanted(Vcb->Core, 0))
            {
                int Err = NgCommit(Vcb);
                Vcb->Syncs++;
                if (Err)
                    DPRINT1("ntfsng: requested commit failed %d\n", Err);
            }
        }
        else if (!Vcb->WrongMedia && !Vcb->RawWritten && (GroupDue || ngc_dirty(Vcb->Core)))
        {
            /* Busy (or a batch of a group commit is due): commit and keep VOLUME_IS_DIRTY.  Quiet for a whole period: also clear the flag. */
            int Err;
            if (GroupDue || ngc_changed(Vcb->Core))
                Err = NgCommit(Vcb);
            else
            {
                ULONG Seq = Vcb->GroupSeq;
                ULONGLONG Bytes = Vcb->GroupBytes;
                Err = ngc_sync(Vcb->Core);
                if (!Err)
                    NgGroupCommitted(Vcb, Seq, Bytes);
            }
            Vcb->Syncs++;
            if (Err)
            {
                DPRINT1("ntfsng: background sync failed %d\n", Err);
                /* A failed volume commits nothing again (it is read-only or failed now): the batch is not waited for. */
                if (GroupDue)
                    Vcb->GroupBytes = 0;
            }
        }
        NgReleaseCore(Vcb);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS NgStartFlusher(PNG_VCB Vcb)
{
    HANDLE Thread;
    NTSTATUS Status;
    KeInitializeEvent(&Vcb->FlusherStop, NotificationEvent, FALSE);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, NgFlusherThread, Vcb);
    if (!NT_SUCCESS(Status))
        return Status;
    ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Vcb->Flusher, NULL);
    ZwClose(Thread);
    return STATUS_SUCCESS;
}
