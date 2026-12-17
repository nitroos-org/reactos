/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * kshim_jnl.h - metadata block journal of the shim.  While active, every device write that is
 * not marked direct (file data) is held in an in-memory overlay; reads see the overlay.  A
 * commit writes the overlay to the journal area (inside $LogFile), flushes (which also makes the
 * file data written since the last commit durable), writes a checksummed header that commits the
 * transaction, flushes, writes it in place, flushes and marks the header applied.  A crash leaves
 * either the last applied state or a committed transaction that the next mount writes in place
 * again.
 */
#ifndef KSHIM_JNL_H
#define KSHIM_JNL_H

#define KJ_PAGE 4096
#define KJ_MAGIC "NTFSNGJ1"
#define KJ_VERSION 2
#define KJ_VERSION_AREA 3		/* a COMMITTED header of a retained transaction (slot areas, see below): an older driver must not replay it */
#define KJ_HDR_PAGE 3			/* $LogFile page of the header: never a power of two */
#define KJ_FIRST_SLOT_PAGE 5

enum { KJ_ST_ACTIVE = 1, KJ_ST_COMMITTED = 2, KJ_ST_UNJOURNALED = 3, KJ_ST_ERRORS = 4 };
/* Header flags: the core reported errors in this session (kept by every later header, COMMITTED included). */
#define KJ_FL_ERRORS 1
#define KJ_FL_KEEP 2	/* the volume was marked dirty on request (fsutil dirty set, a failed check): the flag is real, not the mounted marker */
#define KJ_FL_AREA1 4	/* version KJ_VERSION_AREA: the slots are in the second area, not the first */
/*
 * The log is marked in use (KJ_MARK_PAGE holds the mark) since before this header reached the medium.  A header with this
 * flag is acted on only while the mark is still there: another system that wrote the volume after our session either reset
 * the log (the mark is gone) or refused to write.  Headers without it (older drivers) are acted on as before.
 */
#define KJ_FL_MARK 8
/*
 * The mark: $LogFile page 2, a place every restart-page scan reads (offsets 0, 512, ..., 4096, 8192, 16384, ...) and that the
 * journal never uses (kj_slot_page skips powers of two).  Its first sector holds struct kj_mark, the rest of the page 0xff.
 * Such a scan then finds a log that is in use without a restart page: a system that does not know our journal resets the log or
 * stays read-only instead of writing over a volume whose last session is still in our journal.  Written in the window of the
 * first COMMITTED header that needs it (before that header's flush), cleared with the header page when the journal is retired.
 */
/*
 * A retired header page (0xff: nothing to act on) carries in its last 32 bytes the stamp of the clean close that retired it:
 * KJ_CLEAN_MAGIC, the volume serial, the update sequence number of $Volume on disk then, the rest 0xff, a CRC-32 of the first
 * 28 bytes.  The header itself stays 0xff (no driver acts on it).  A mount that finds the stamp with $Volume still carrying that
 * number knows that nothing wrote the volume since this driver closed it cleanly: another driver that mounts it read-write
 * rewrites $Volume (the dirty flag), and one that resets the log overwrites the page.
 */
#define KJ_CLEAN_MAGIC "NGCLEAN1"
#define KJ_CLEAN_OFF (KJ_PAGE - 32)
void kj_clean_fill(u8 *page, u64 serial, u16 vol_usn);
int kj_clean_valid(const u8 *page, u64 serial, u16 *vol_usn);

#define KJ_MARK_PAGE 2
#define KJ_MARK_MAGIC "NTFSNGM1"
struct kj_mark {
	char magic[8];
	u32 version;		/* 1 */
	u32 serial_lo, serial_hi;
	u32 crc;		/* CRC-32 of this structure up to here */
};
void kj_mark_fill(u8 *page, u64 serial, int set);	/* the page as the mark (set) or retired (all 0xff) */
int kj_mark_valid(const u8 *page, u64 serial);
/*
 * Retained transactions (see the top of kshim_jnl.c).  A small transaction (at most KJ_RET_MAX pages) is committed into one of
 * two slot areas of KJ_AREA_SLOTS slots (alternating) and its pages are not written in place until a later checkpoint;
 * each such commit carries every page not yet in place, so the newest transaction alone is what replay has to install.
 * The areas start at slot KJ_AREA_BASE and KJ_AREA_BASE + KJ_AREA_SLOTS: (in $LogFile pages) 138.. and 202.., neither crosses
 * a power-of-two page for a transaction of KJ_RET_MAX pages, so one request writes a whole transaction.  An ordinary (not
 * retained) transaction starts at slot 0.
 */
#define KJ_AREA_BASE 128
#define KJ_AREA_SLOTS 64
#define KJ_RET_MAX 32

struct kj_hdr {
	char magic[8];
	u32 version;
	u32 state;
	u64 seq;
	u32 npages;		/* data pages of the committed transaction */
	u32 ndesc;		/* descriptor pages before them */
	u32 payload_crc;	/* CRC-32 over the descriptor and data pages */
	u32 serial_lo, serial_hi;
	u32 page_size;
	u64 hwm;		/* highest slot count ever used */
	/*
	 * Update sequence number of $MFT record 3 ($Volume) on disk before and after the in-place pass
	 * of this transaction.  Equal in a session's ACTIVE header; the ACTIVE header that recovery
	 * writes before it clears the dirty flag names the number before and after that rewrite.
	 * Every driver writes that record when it marks the volume dirty, and every write changes the
	 * number: a different number means another driver changed the volume since this header was
	 * written, and the header must not be acted on.
	 */
	u16 vol_usn_old, vol_usn_new;
	u32 flags;
	u32 hdr_crc;		/* CRC-32 of this structure up to here */
};

struct kj_desc {
	u64 blk;		/* device offset / KJ_PAGE */
	u32 crc;		/* CRC-32 of the data page */
	u8 mask;		/* valid 512-byte sectors */
	/*
	 * Where the in-place pass put each sector (2 bits per sector, sector 0 in the low bits of grp[0]: KJ_DG_*), and the tree
	 * level of a KJ_DG_MOVE sector (the lowest of the page), so that the replay at mount writes in the same order.  Zero in
	 * journals of older drivers, which do not read these bytes (nor does the boot loader): a replay of such a transaction is
	 * ordered around the bitmaps only.
	 */
	u8 grp[2];
	u8 lvl;
};
#define KJ_DESC_PER_PAGE (KJ_PAGE / sizeof(struct kj_desc))
enum { KJ_DG_REST = 0, KJ_DG_NEW = 1, KJ_DG_ALLOC = 2, KJ_DG_MOVE = 3 };

/*
 * The stages of a transaction's in-place pass (kshim_jnl_stage_end), so that a replay after a cut inside the pass resumes it
 * where it stopped instead of writing the final pages over a half-ordered index.  In the slots right after the transaction's
 * own (only a transaction that is not retained has stages): descriptor pages of struct kj_sdesc, then the stage pages, round
 * after round.  Described by struct kj_hdrx at KJ_HDRX_OFF in the header page (in its first sector, after struct kj_hdr: older
 * drivers and the boot loader do not read it), written with the COMMITTED header and again after each round of the pass
 * (@done: rounds complete).  The replay checks seq and both CRCs; anything else: no stages (the final pages as before).
 */
struct kj_sdesc {
	u64 blk;
	u32 crc;		/* CRC-32 of the stage page */
	u8 mask;
	u8 grp[2];		/* as struct kj_desc */
	u8 lvl;
	u32 round;		/* 1.. */
	u32 rsv[3];
};
#define KJ_SDESC_PER_PAGE (KJ_PAGE / sizeof(struct kj_sdesc))
#define KJ_HDRX_OFF 256
#define KJ_HDRX_MAGIC "NTFSNGX1"
struct kj_hdrx {
	char magic[8];
	u64 seq;		/* the COMMITTED header's */
	u32 nsdesc, nspages, nrounds;
	u32 scrc;		/* CRC-32 over the stage descriptor and stage pages */
	u32 done;		/* rounds of the in-place pass complete on the medium */
	u32 xcrc;		/* CRC-32 of this structure up to here */
};

/* One run of the journal file ($LogFile) in KJ_PAGE units. */
struct kj_ext { u64 page; u64 npages; u64 dev; };

/*
 * Where the allocation bitmaps ($MFT:$BITMAP, $Bitmap) are on the device, in bytes.  The in-place pass sets the bits a
 * transaction sets before it writes anything else and clears the bits it clears only after everything else (see kj_apply), so
 * that a reader that does not replay the journal never finds a record or a cluster in use whose bit is clear.  The core
 * gives them under the volume lock before each commit (kshim_jnl_set_bitmaps); the journal takes them over when no journal
 * I/O runs.  @n < 0 (or more than KJ_BM_MAX runs): not known, the pass keeps no such order.
 */
#define KJ_BM_MAX 64
struct kj_brange { u64 off, len; };
void kshim_jnl_set_bitmaps(struct block_device *b, const struct kj_brange *r, int n);

/*
 * The replay of a committed transaction at mount (ngj_recover) through the in-place pass's own order (kj_apply: the bits it
 * sets first, then the pages in the groups their descriptors name, freed records, the bits it clears last, a device flush
 * between parts and groups), so that a power cut inside the replay leaves what a cut inside the pass could leave.
 * kshim_jnl_rp_begin(@npages); kshim_jnl_rp_add per verified page; kshim_jnl_rp_page: the transaction's copy of page @blk
 * (NULL: not in it); kshim_jnl_rp_apply with the bitmaps' places (@nbm < 0: unknown, no order around them); kshim_jnl_rp_free.
 */
struct kj_rp;
struct kj_rp *kshim_jnl_rp_begin(u32 npages);
int kshim_jnl_rp_add(struct kj_rp *rp, const struct kj_desc *d, const void *page);
/* A stage page of a round the pass did not complete (kj_sdesc.round > kj_hdrx.done), in the order of the stage area. */
int kshim_jnl_rp_add_stage(struct kj_rp *rp, const struct kj_sdesc *sd, const void *page);
void kshim_jnl_rp_drop_stages(struct kj_rp *rp);
const void *kshim_jnl_rp_page(struct kj_rp *rp, u64 blk, u8 *mask);
/* @prog(@pctx, round) after each stage round is on the medium: the caller records it in the header (struct kj_hdrx.done). */
int kshim_jnl_rp_apply(struct block_device *b, struct kj_rp *rp, const struct kj_brange *bm, int nbm,
		int (*prog)(void *, u32), void *pctx, u32 rbase);
void kshim_jnl_rp_free(struct kj_rp *rp);

struct kshim_jnl;

/* Record in the system event log that the volume stopped accepting writes (err: a negative errno). */
void kshim_log_volume_failed(struct block_device *b, int err);

u32 kj_crc32(u32 crc, const void *p, size_t n);
u64 kj_slot_page(u64 slot);
int kj_rec_usn(const u8 *rec, size_t avail, u16 *usn);
int kj_page_dev(const struct kj_ext *ext, int next, u64 page, u64 *dev);

/* @lf_size: the $LogFile data size (the clean restart pages name it; 0: none are written). */
int kshim_jnl_activate(struct block_device *b, const struct kj_ext *ext, int next, u64 lf_pages, u64 lf_size,
		u64 serial, u64 seq, u64 vol_rec_off);
/* The journal did not start: drop our clean restart pages (both first sectors to 0xff, as a clear does).  Not 0: keep read-only. */
int kshim_jnl_rstr_drop(struct block_device *b, const struct kj_ext *ext, int next);
/*
 * One clean NTFS restart page as this driver writes it at a clean close ($LogFile pages 0 and 1 are the same), on-medium form;
 * ngj_recover compares a page with it (see the invariant at kj_rstr_dev in kshim_jnl.c).
 */
void kj_rstr_fill(u8 *page, u64 serial, u64 lf_size);
int kshim_jnl_retire(struct block_device *b);
void kshim_jnl_set_keep(struct block_device *b, int keep);
int kshim_jnl_retire_pending(struct block_device *b);
int kshim_jnl_failed(struct block_device *b);	/* a write could not be protected: all writes refused */
/* The disk may hold metadata no commit covers: no journal, or it wrote in place or stopped. */
int kshim_jnl_in_place(struct block_device *b);
/* While on (a resize), a commit or overlay write that would go in place fails instead. */
void kshim_jnl_strict(struct block_device *b, int on);
/* During a resize, the journal refused a write fallback: the write errors that follow are refusals. */
int kshim_jnl_refusing(struct block_device *b);
int kshim_jnl_errors_pending(struct block_device *b);	/* errors known, not yet on the medium */
void kshim_jnl_deactivate(struct block_device *b);
/*
 * 1 committed (device flushed), 0 nothing to do, <0 error.  @aux (the caller's free-cluster count): when the call returns
 * without an error, every change made before it is committed, and kshim_jnl_aux_done returns @aux.
 */
int kshim_jnl_commit(struct block_device *b, u64 aux);
/*
 * The commit in three steps, the middle one without the volume lock (see the comment at the top of kshim_jnl.c):
 * kshim_jnl_seal (lock) 1 -> kshim_jnl_io (no lock, same thread) -> kshim_jnl_reap (lock).
 * seal: 0 nothing pending, -EBUSY another commit's I/O is running (kshim_jnl_wait, then again), -ENOSYS use kshim_jnl_commit.
 * @retain_ok: the caller waits for the transaction to be durable (write-through, a flush): a small one may be committed without
 * putting its pages in place (retained, see kshim_jnl.c); 0 (the flusher): the retained pages are put in place, then it commits.
 */
int kshim_jnl_seal(struct block_device *b, u64 aux, int retain_ok);
int kshim_jnl_io(struct block_device *b);
void kshim_jnl_pre_fail(struct block_device *b);	/* the writes in flight with the slot writes failed: the sealed transaction writes nothing more and fails */
int kshim_jnl_slots_start(struct block_device *b);	/* lock held, right after a seal that returned 1: starts the slot writes of a retained transaction (nobufw2) */
void kshim_jnl_reap(struct block_device *b);
int kshim_jnl_busy(struct block_device *b);
void kshim_jnl_wait(struct block_device *b);
void kshim_jnl_settle(struct block_device *b);	/* wait for the I/O in flight and release a finished sealed transaction */
void kshim_jnl_quiesce(struct block_device *b);	/* wait for the I/O in flight */
unsigned long kshim_jnl_unsettled(struct block_device *b);	/* live + sealed pages */
unsigned long kshim_jnl_retained(struct block_device *b);	/* pages committed (durable in the journal) and not in place yet */
u64 kshim_jnl_aux_done(struct block_device *b);
void kshim_jnl_set_aux(struct block_device *b, u64 aux);
void kshim_jnl_mark_errors(struct block_device *b);
unsigned long kshim_jnl_capacity(struct block_device *b);
int kshim_jnl_ro_page(struct block_device *b, u64 blk, u8 mask, const u8 *data);
unsigned long kshim_jnl_pending(struct block_device *b);
unsigned long kshim_jnl_will_hold(struct block_device *b);
void kshim_jnl_report(struct block_device *b);
/* Test only: nonzero stops the machine half way through writing that commit in place. */
#if DBG
extern unsigned long kshim_jnl_fault;
/* Test only: where JournalFault stops the commit: 0 half way through the in-place pass, 1 before the COMMITTED header,
 * 2 right after it, 3 after the in-place pass; and a pause (ms) of the unlocked journal I/O between its phases. */
extern unsigned long kshim_jnl_fault_stage, kshim_jnl_stall_ms;
/* Test only: the next n COMMITTED header writes complete but report a failure (the header may be on the medium). */
extern unsigned long kshim_jnl_hdr_fail, kshim_jnl_hdr_fail_after;
/* Test only: every Nth stage refused as if the journal had no room (JournalStageRefuse); every Nth in-place pass with stages
 * failing once after its first round as a device error would (JournalRetryFault): its retry resumes. */
extern unsigned long kshim_jnl_stage_refuse, kshim_jnl_retry_fault;
/* Test only (JournalStartFail, JournalDropFail, read at each mount): the journal's start after the remount fails at step 1 (the
 * sync), 2 (the flush) or 3 (the activation); kshim_jnl_rstr_drop fails at step 1..4 (write, flush of page 0; of page 1). */
extern unsigned long kshim_jnl_start_fail, kshim_jnl_drop_fail;
#else
#define kshim_jnl_fault 0UL   /* fault injection compiled out of release */
#define kshim_jnl_fault_stage 0UL
#endif
/* Test only, for this volume: the in-place pass of its next commit fails half way, as a failing device
 * would (KJ_FAULT_APPLY), or no overlay page can be allocated until the resize ends (KJ_FAULT_CAPTURE). */
enum { KJ_FAULT_APPLY = 1, KJ_FAULT_CAPTURE = 2 };

/*
 * Index moves, for readers that do not replay the journal (the boot sector descends the root directory's B-tree, the boot
 * loader scans the index blocks marked in use, another system): part 2 of the in-place pass writes, with a device flush between
 * the groups that are not empty: (a) KJ_ORD_NEW, index blocks allocated since the last checkpoint (nothing on the medium
 * references them); (b) KJ_ORD_ALLOC, what makes such a block part of the index (the directory's record with the run list of
 * $INDEX_ALLOCATION and a resident index $BITMAP, a page of a non-resident one; the root, when it is the parent, goes with it);
 * (c) every other page, with KJ_ORD_RECV, the pages that receive a key moved from another page of the index (a parent block that
 * gains a median, the node that takes a successor, the leaf a key moves down into); (d) KJ_ORD_MOVE, pages that lose a key which
 * still exists elsewhere (the half an index split moved out, a key that moved up or down), one window per tree level, the root
 * first.  Classes are per sector (a page of $MFT holds several directories' records).  Within one index this order serves any
 * number of operations that move keys up or into new blocks (the receiver is new or shallower than the page that loses the key),
 * or one operation that moves a key down (the receiver is deeper): the core starts a STAGE before an operation that cannot
 * share the window with what the index already holds (kshim_jnl_order_state): it hands the journal the current images of the
 * index's hinted sectors (kshim_jnl_order_ranges, kshim_jnl_stage_add, kshim_jnl_stage_end), which the in-place pass writes in
 * their own round, in this order, before the next round.  Every subset of every window then leaves each name of the old state
 * findable by a descent and by a scan of the blocks in use.  The core gives the hints when it changes the pages (the journal
 * cannot tell a new block from a reused one by its bytes).
 */
enum { KJ_ORD_NONE = 0, KJ_ORD_NEW = 1, KJ_ORD_MOVE = 2, KJ_ORD_ALLOC = 3, KJ_ORD_RECV = 4 };
/* The sectors of [off, off+len) take part in an index move: @ord as above, KJ_ORD_MOVE at tree level @lvl of index @dir (its MFT record number). */
void kshim_jnl_order(struct block_device *b, u64 off, u64 len, int ord, int lvl, u32 dir);
/* The root of index @dir moved its entries into a new block: every node of it pending a KJ_ORD_MOVE is one level deeper. */
void kshim_jnl_order_root_moved(struct block_device *b, u32 dir);
/* kshim_jnl_order_state: index @dir has classes in the current stage (KJ_OS_HINTS), one of its operations there moved a key down (KJ_OS_DOWN). */
#define KJ_OS_HINTS 1
#define KJ_OS_DOWN 2
#define KJ_OS_UP 4	/* one of its operations in the current stage moved keys up or into new blocks (kshim_jnl_order_up) */
int kshim_jnl_order_state(struct block_device *b, u32 dir);
void kshim_jnl_order_up(struct block_device *b, u32 dir);
/*
 * The sectors of [off, off+len) lose the classes index @dir gave them (live overlay and pending hints): space the index no longer
 * owns (freed in the period) is then written as the pass writes unclassed data, and a stage of @dir does not look for its image.
 */
void kshim_jnl_order_drop(struct block_device *b, u64 off, u64 len, u32 dir);
/* The classes (mask of 1 << KJ_ORD_*) the sectors of [off, off+len) hold for index @dir in the current stage. */
int kshim_jnl_order_has(struct block_device *b, u64 off, u32 len, u32 dir);
/* Counted: a move down that shared a stage with the ones before it (ntfs_index_begin). */
void kshim_jnl_order_joined(struct block_device *b);
/* Some index has a move down in the current stage. */
int kshim_jnl_order_downs(struct block_device *b);
/* The current period carries index-order classes or stages. */
int kshim_jnl_order_active(struct block_device *b);
/* An operation of index @dir moves a key down in the current stage (the next structural operation of @dir starts a new stage). */
void kshim_jnl_order_down(struct block_device *b, u32 dir);
/* The sectors with classes of index @dir in the current stage: up to @max runs into @off/@len; returns how many there are. */
int kshim_jnl_order_ranges(struct block_device *b, u32 dir, u64 *off, u32 *len, int max);
/* An image of the stage being built: @len bytes (whole sectors) at device offset @off, as the page cache holds them now. */
int kshim_jnl_stage_add(struct block_device *b, u64 off, const void *data, u32 len);
/*
 * The stage being built is complete for index @dir: it takes the classes of its sectors; what follows is a new stage.  -EIO: a
 * classed sector of @dir has no image, -ENOSPC: the overlay with its stages would fill too much of the journal; either way nothing
 * changed (the images went) and the core must refuse its operation.
 */
int kshim_jnl_stage_end(struct block_device *b, u32 dir);
/* The stage being built is given up: its images go, the classes stay. */
void kshim_jnl_stage_abort(struct block_device *b);
/*
 * Private status of an index operation whose stage could not be taken (kshim_jnl_stage_end failed): never leaves the core's
 * namespace entry points, which end the period (commit) and run the operation once more.
 */
#define KJ_ESTAGE (-4000)
/*
 * What the next commit would hold (the live overlay, its stages and, unless @exact, what its writeback would add) has passed a
 * quarter of the journal: the core writes back, then ends the period, before its next index operation.
 */
int kshim_jnl_stage_room_low(struct block_device *b, int exact);
/*
 * An index operation begins (after ngc_index_prepare made its room): a stage of it may be refused (KJ_ESTAGE, the operation runs
 * again) only while it has dirtied nothing; once it has changed anything its stages are always taken.
 */
void kshim_jnl_op_begin(struct block_device *b);
/* A stage could not be taken (@err): @err while the operation changed nothing (it runs again), else 0 and counted unordered. */
int kshim_jnl_stage_fail(struct block_device *b, int err);
/* At least @n free hint entries, before an index operation changes anything (kshim_jnl_order then never loses one); -ENOMEM. */
int kshim_jnl_order_reserve(struct block_device *b, unsigned int n);
/* @n free hint entries on top of those in the pool (for hints given inside an index operation that reserved its own); -ENOMEM. */
int kshim_jnl_order_reserve_more(struct block_device *b, unsigned int n);
/* An index change the order could not serve (counted in the journal report; the rows expect none). */
void kshim_jnl_order_unsafe(struct block_device *b);
void kshim_jnl_arm_fault(struct block_device *b, int kind);
/* The overlay failed and metadata goes in place until a commit's in-place pass succeeds. */
int kshim_jnl_degraded(struct block_device *b);

/* Used by kshim_dev_rw. */
int kshim_jnl_capture(struct block_device *b, u64 off, const u8 *buf, size_t len);
int kshim_jnl_degrade(struct block_device *b);
void kshim_jnl_patch(struct block_device *b, int to_overlay, u64 off, u8 *buf, size_t len);
int kshim_jnl_holds(struct block_device *b, u64 off, u64 len);

/*
 * Writes that reach the volume's place on the medium (not the journal area): every in-place pass of the journal, and every
 * write that does not go through the overlay (file data, the degraded and unjournaled modes, no journal).  kshim_home_mark
 * records [off, off+len) before the write is sent (the writes outside the volume lock: again when it has ended);
 * kshim_home_all records a change of anything (activation, degrade, the lock holder's direct writes, a replaced medium).  kshim_home_changed: nonzero when a write recorded after generation @since
 * may have touched [off, off+len) (two pages that hash alike only make it say so more often); since = kshim_home_now().
 */
#define KSHIM_HOME_N 4096	/* slots of the per-page table (kshim_bdev_open allocates it) */
void kshim_home_mark(struct block_device *b, u64 off, u64 len);
void kshim_home_all(struct block_device *b);
u64 kshim_home_now(struct block_device *b);
int kshim_home_changed(struct block_device *b, u64 off, u64 len, u64 since);
/*
 * Under the volume lock, no journal I/O in flight and nothing sealed: copies to @buf the bytes of [off, off+len) as the retained
 * transaction holds them (what its checkpoint writes in place) and returns 0 when it holds every sector of them; 1 when it holds
 * none (every committed change of them is in place); -ENOENT when it holds some, or something is sealed or in flight.
 */
int kshim_jnl_retained_copy(struct block_device *b, u64 off, u32 len, u8 *buf);

/* Clusters freed by a transaction that is not covered by aux_done: noted at the free, skipped by the allocator (see kshim_jnl.c). */
void kshim_resv_note(struct block_device *b, u64 lcn, u64 nr, u64 tag);
u64 kshim_resv_skip(struct block_device *b, u64 lcn, u64 *next);
s64 kshim_resv_state(struct block_device *b);
void kshim_resv_drop_upto(struct block_device *b, u64 tag);

/* MFT records freed by a transaction that is not in place yet: noted at the free, not handed out before (see kshim_jnl.c). */
void kshim_mresv_born(struct block_device *b, u64 no);
void kshim_mresv_free(struct block_device *b, atomic64_t *watched, u64 no);
int kshim_mresv_held(struct block_device *b, u64 no);
s64 kshim_mresv_state(struct block_device *b);
s64 kshim_mresv_released(struct block_device *b);
void kshim_mresv_counts(struct block_device *b, unsigned long *same, unsigned long *held, unsigned long *peak);

/* Positive increments of a watched counter (the core's free-cluster count) are counted. */
int kshim_watch_add(atomic64_t *v);
void kshim_watch_del(atomic64_t *v);
unsigned long kshim_watch_count(atomic64_t *v);
int kshim_watch_known(atomic64_t *v);
void kshim_watch_hit(atomic64_t *v);

#endif
