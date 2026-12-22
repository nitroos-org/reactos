// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * kshim_jnl.c - the shim's metadata block journal (see kshim_jnl.h).  Callers hold the NT glue's
 * volume lock (CoreLock, always taken exclusive), so the overlay needs no lock of its own.
 *
 * Unlocked commit (kshim_jnl_seal / kshim_jnl_io / kshim_jnl_reap).  A commit used to write its journal
 * pages, header, in-place copy and the flushes (82% of its time) with the volume lock held.  Now:
 *   1. SEAL, under the volume lock: the overlay moves to the "sealed" hash and a new, empty one takes the
 *      writes that follow.  Nothing is written to the device.
 *   2. IO, without the volume lock, by the thread that sealed: the unchanged commit sequence runs on the
 *      sealed pages.  Nobody else touches the sealed entries meanwhile (see below), nobody else writes the
 *      journal area or the header page (every other writer of them first waits for the I/O to end).
 *   3. REAP, under the volume lock, at once or by whoever needs the sealed overlay gone: a finished
 *      transaction is freed (its pages are in place), a failed one is merged back into the live overlay.
 * Rules, all under the volume lock unless said otherwise:
 *   - One sealed transaction at a time.  Seal, the old synchronous commit, retire, degrade, strict mode and
 *     deactivate first wait for the I/O of the sealed one to end (kj_settle).  The I/O needs no lock, so
 *     waiting for it with the volume lock held cannot deadlock.
 *   - Reads (kshim_jnl_patch to the caller's buffer) apply the sealed entries, then the live ones: the live
 *     overlay is newer.  A sealed entry stays until reaped, i.e. also after its pages went in place, so a
 *     device read made before the in-place pass is still patched to the committed value.
 *   - A write of a sector the sealed overlay holds goes to the live overlay (a partial sector starts from
 *     the sealed copy, never from the device, which may not have it yet).  Sealed entries are never
 *     changed while their I/O runs: a direct (file data) write over a sealed sector waits for the I/O first.
 *   - The next transaction cannot be sealed before the previous one is in place, so on the medium the
 *     in-place passes keep their order and a journal slot is never overwritten while it is still needed.
 *   - The caller's "aux" value (the free-cluster count) at the seal becomes aux_done when the transaction
 *     is complete: an allocation that follows a free needs aux_done to have caught up with it.
 *
 * Retained transactions (an unlocked commit of few pages).  The in-place pass, its flush and the ACTIVE header (three of the
 * seven serial device operations of a commit, and the ones a write-through writer waits for without gaining anything: the
 * transaction is durable, and replayable, once its COMMITTED header is) are left to a later checkpoint.  Rules:
 *   - A commit whose pages (the new ones and the retained ones) are at most KJ_RET_MAX is "retained": its transaction is the
 *     union, each page once with its newest bytes, written to the slot area that the retained transaction R is not in
 *     (two areas of KJ_AREA_SLOTS slots, alternating; the header says which, version KJ_VERSION_AREA), then flush, COMMITTED
 *     header, flush: durable.  Its pages are not written in place.  When it ends R is replaced by it: the next commit's slots go
 *     to the other area, so R's slots and header stay valid until the new header is on the medium, and replay of the newest
 *     header installs everything that is not in place.  A failure before the header changes nothing that matters (R and its
 *     header are intact); one at or after it sets j->failed (the header may name the new area; a retry into either area could
 *     overwrite what replay needs) when R exists.
 *   - Retained pages are memory the journal keeps: reads see them (retained, then sealed, then live pages), and the sealed set
 *     of the next commit starts as a copy of them.  A commit that would carry more than KJ_RET_MAX pages (-ENOSYS from the
 *     seal) goes through the synchronous commit, which first puts the retained pages in place.
 *   - kj_checkpoint puts the retained pages in place (sorted, one pass, a flush, the ACTIVE header).  It runs from kj_settle,
 *     i.e. at the quiet flusher pass (ngc_sync), retire, deactivate, degrade, a resize, an allocation that follows a free
 *     (ngc_before_alloc: aux_done follows the checkpoint, not the commit, because replay of retained pages must not land on a
 *     cluster that has been given to file data since), a direct write over retained sectors (kshim_jnl_patch), and a
 *     synchronous commit.  So everything that expects a clean, in-place volume (dismount, the lock holder's direct writes, a
 *     check, shutdown) gets it through ngc_sync.
 *   - The header page belongs to the retained transaction (COMMITTED) until the checkpoint: nobody writes another header over
 *     it before (kshim_jnl_mark_errors waits; the headers of later commits and of the checkpoint carry the errors mark).
 */
#include <kshim.h>
#include <kshim_jnl.h>

#define KJ_BUCKETS 1024
#define KJ_SEGS_PRE 8	/* requests of the slot writes started under the lock (kshim_jnl_slots_start) */
#define KJ_SECT 512
#define KJ_RESV_MAX 256	/* frees (runs) remembered until a commit covers them */
#define KJ_MRESV_SLOTS 4096	/* freed MFT records remembered until the transaction that freed them is in place (power of 2) */
#define KJ_BMC_N 8		/* bitmap pages whose medium copy part 1 of the in-place pass remembers (struct kj_bmc) */

struct kj_ent {
	struct kj_ent *next;
	u64 blk;
	u8 mask;
	/*
	 * Per sector (a page of $MFT holds the records of several directories): KJ_ORD_* (kshim_jnl_order), where in part 2 of the
	 * in-place pass the sector goes; for KJ_ORD_MOVE the tree level of the index node (the root 0); the index (MFT record number).
	 */
	u8 ord[8];
	s16 lvl[8];
	u32 dir[8];
	u32 stage;		/* an image of a stage (kshim_jnl_stage_end): its number */
	u8 lrec;		/* the in-place pass now under way: the sectors part 3 writes (kj_late_records), set before it starts */
	u8 *data;
};

/*
 * Hints for a page that is not in the live overlay yet (the core changes the page cache; the overlay gets it at writeback): a
 * struct kj_ent without data, one per page, its classes merged per sector as the overlay's (mask: the sectors hinted).  They come
 * from a pool the core fills before an index operation changes anything (kshim_jnl_order_reserve), so that a hint is never lost.
 */
/* Directories (indexes) whose current stage holds a key moved down (kshim_jnl_order_down); more: all of them. */
#define KJ_DOWN_MAX 8
#define KJ_HINT_BUCKETS 64
/*
 * A path of the order of index moves that the design makes unreachable (the core refuses an operation before it changes anything
 * when the order could not be kept): a checked build stops there; a free build logs and counts it (order_unsafe).
 */
#if DBG
#define KJ_UNREACHED(what) ngos_bugcheck("journal order: " what, __FILE__, __LINE__)
#else
#define KJ_UNREACHED(what) printk(KERN_ERR "journal order: %s (%s:%d)\n", what, __FILE__, __LINE__)
#endif

struct kshim_jnl {
	struct kj_ent *hash[KJ_BUCKETS];
	unsigned long npages;
	struct kj_ext *ext;
	int next;
	u64 lf_pages;
	u64 capacity;			/* descriptor + data slots */
	u64 seq, hwm;
	u64 serial;
	int degraded;			/* the overlay failed: writes go in place under an UNJOURNALED header */
	int errors;			/* the core reported errors: the header keeps saying so */
	int keep;			/* the dirty flag is a real request (KJ_FL_KEEP): every header says so */
	int readonly;			/* only a replay overlay for a read-only mount: no journal writes */
	int retired;			/* the header page is 0xff: the volume was clean when it was written */
	/*
	 * Clean NTFS restart pages ($LogFile pages 0 and 1, kj_rstr_fill): lf_size is the $LogFile size they name (0: not written);
	 * rstr_ok: they may be written in this session (cleared for good by a flush that failed); rstr_on: some of their bytes may
	 * be on the medium, so they are made 0xff again (kj_rstr_clear) before the mark or any header goes out.
	 */
	u64 lf_size;
	int rstr_ok, rstr_on;
	int mark_on;			/* the mark (KJ_MARK_PAGE) is durable: headers carry KJ_FL_MARK; retire clears it */
	int failed;			/* a metadata write could not be protected: no write may reach the device */
	int errors_durable;		/* a header with the errors mark has reached the medium */
	int errors_writing;
	int strict;			/* a resize runs: nothing goes in place; a fallback fails instead */
	int refused;			/* strict refused a fallback: write errors follow that are not the device's */
	int apply_fault, capture_fault;	/* test only (kshim_jnl_arm_fault) */
	u64 vol_rec_off;		/* device offset of $MFT record 3 ($Volume) */
	u16 vol_usn;			/* its update sequence number on disk (after the last in-place pass) */
	u8 *hdrpage;
	unsigned long commits, committed_pages, max_tx, fallbacks, dropped, replay_pages;
	unsigned long overflows;	/* transactions larger than the journal, written in place under UNJOURNALED */
	/*
	 * The sealed overlay: the transaction whose journal I/O runs without the volume lock.  Sealing (under
	 * the lock) moves the overlay here and starts an empty one; reads look at the live overlay, then at this
	 * one, then at the device.  See "Unlocked commit" below for the rules.
	 */
	struct kj_ent *shash[KJ_BUCKETS];
	unsigned long snpages;
	int sstate;			/* KJ_S_NONE, KJ_S_RUNNING (I/O in flight), KJ_S_DONE (finished, not yet released) */
	int serr;			/* result of the I/O of the sealed transaction */
	struct kj_ent **sv, **stmp;	/* its entries, sorted by the I/O; allocated at the seal */
	unsigned long ssort_n;
	u16 susn_new;
	u64 saux;			/* the caller's value at the seal (see aux_done) */
	u64 aux_done;			/* the caller's value at the last commit that is complete (all changes before it are committed) */
	/* Clusters freed by transactions not covered by aux_done yet (see kshim_resv_note): the allocator leaves them alone. */
	uintptr_t resv_lock;
	struct { u64 lcn, len, tag; } resv[KJ_RESV_MAX];
	int nresv;
	u64 resv_clusters;		/* sum of the lengths of the entries */
	u64 resv_over;			/* a free did not fit the list: the newest tag among those not recorded, 0 when none */
	/* MFT records freed by transactions not covered by aux_done yet (see kshim_mresv_free): not handed out again before. */
	struct { u64 tag; u32 no; u32 used; } held[KJ_MRESV_SLOTS];
	u32 nmresv;			/* live entries (tag above aux_done) at the last refresh, plus those noted since */
	u32 nmresv_used;		/* slots ever used since the table was last cleared */
	u64 mresv_over;			/* a free did not fit the table: the newest tag among those not noted, 0 when none */
	u64 mresv_seen;			/* aux_done at the last kj_mresv_refresh */
	s64 mresv_rel;			/* lowest record released since kshim_mresv_released last asked, S64_MAX when none */
	unsigned long mresv_same, mresv_held_total, mresv_peak;
	/* A free was not noted for a reason other than room (the counter it is tagged with is not known): from then on part 3 of
	 * the in-place pass takes every record whose image is not in use, as without the table (kj_late_records). */
	int mresv_untracked;
	unsigned long p3_early, p3_late;	/* records not in use in a pass: written with part 2 / in part 3 (kj_late_records) */
#if DBG || defined(KJ_P3_VERIFY)
	unsigned long p3_checked, p3_wrong;	/* records for part 2 compared with the medium / found in use there (must stay 0) */
#endif
	/* Records allocated in the open transaction (kshim_mresv_born): a free of one of them is not held. */
	struct { u32 no; u32 gen; } born[KJ_MRESV_SLOTS];
	u32 nborn;
	u32 mrec_gen;			/* points where the live overlay was taken for the medium (kj_mrec_gen_next) */
	struct ngos_ev idle;		/* signalled while no I/O is in flight */
	struct kj_ent *hint[KJ_HINT_BUCKETS];	/* kshim_jnl_order hints of pages the overlay does not hold yet */
	struct kj_ent *hpool;			/* free hint entries (kshim_jnl_order_reserve) */
	unsigned long npool;
	unsigned long nhints, idx_ordered;	/* pending hints; in-place passes that ordered index moves */
	/*
	 * Stages of the live overlay (kshim_jnl_stage_end): images of index pages as they were between two index operations that the
	 * order of one pass cannot serve together, written in place in their own rounds before the overlay's own pages; the sealed
	 * transaction's stages; the stage being built.  down[]: the indexes whose current stage moved a key down.
	 */
	struct kj_ent *stg, *sstg, *bstg;
	u32 nstg, stg_no;
	unsigned long nstg_pages;	/* pages of the live overlay's stages (they go into the journal with it) */
	/*
	 * The transaction being committed / put in place has its stages in the journal (struct kj_hdrx): its COMMITTED header as
	 * written (to rewrite it with the rounds done), the extension.  stage_unkept: stages that did not fit the journal.
	 */
	int hx_on;
	u8 *sdbuf;		/* a page for the stage descriptors (kj_stage_slots): a commit needs no memory for them */
	struct kj_hdr chdr;
	struct kj_hdrx hx;
	unsigned long stage_unkept;
	u32 down[KJ_DOWN_MAX];
	int ndown;
	/* the indexes whose operations in the current stage moved keys up or into new blocks (splits, root moves, successors) */
	u32 up[KJ_DOWN_MAX];
	int nup;
	int order_used;	/* a class was given in the current period (kshim_jnl_order): kshim_jnl_order_active */
	unsigned long downs_joined;	/* moves down that shared a round with earlier ones (kshim_jnl_order_has checked) */
	unsigned long stages, stage_pages, stage_miss, order_unsafe, stage_room;
	/*
	 * The index operation the core runs now (kshim_jnl_op_begin): the dirty generation when it began.  A stage may be refused for
	 * room only while that is unchanged (the operation changed nothing yet, so it can run again); later its stages are taken
	 * whatever the room (stage_late counts those past the room rule; the commit counts the stages when it decides whether the
	 * transaction fits, kj_stage_need).
	 */
	unsigned long long op_gen;
	int op_on;
	unsigned long stage_late;
	unsigned long unlocked_commits, io_us;
	/*
	 * The retained transaction R: the newest commit that is durable in a journal slot area but whose pages are not in place
	 * (kj_checkpoint puts them there later).  It carries every page changed since the last checkpoint, so replaying the
	 * newest header alone is enough.  Readers see R's pages (oldest), then the sealed ones, then the live ones.
	 */
	struct block_device *bdev;
	struct kj_ent *rhash[KJ_BUCKETS];
	unsigned long rnpages;
	int rarea;			/* the slot area R is in (0 or 1) */
	u16 rusn_new;			/* $Volume's number once R is in place */
	u64 raux;			/* the caller's value at R's seal: aux_done when R is in place (frees are covered only then) */
	int ret_ok;			/* the journal area holds two slot areas and retention is not switched off */
	int sretain, sarea;		/* the sealed transaction is committed as a retained one, into this slot area */
	int sckpt;			/* the I/O of the sealed (not retained) transaction first puts the retained pages in place */
	int r_applied;			/* that has been done: reap frees the retained pages */
	int cur_area;			/* the slot area of the COMMITTED header being written, -1: not a retained transaction */
	int hdr_tried;			/* the sealed transaction's COMMITTED header may be on the medium */
	unsigned long retained_commits, checkpoints;
	/* The slot writes of the sealed (retained) transaction were started under the lock, in flight with the file data (kshim_jnl_slots_start) */
	int pre_started, pre_fua, pre_err;
	u32 pre_crc;
	u8 *pre_buf;
	/*
	 * The allocation bitmaps on the device (kshim_jnl_set_bitmaps): pbm as the core last gave them (under the lock), bm what
	 * the in-place pass uses (taken over from pbm only while no journal I/O runs: kj_bm_take).  nbm/npbm < 0: not known.
	 */
	struct kj_brange bm[KJ_BM_MAX], pbm[KJ_BM_MAX];
	int nbm, npbm;
	unsigned long bm_ordered;	/* in-place passes that set bitmap bits first / cleared them last */
	/*
	 * What the medium holds of the last bitmap pages part 1 of the in-place pass merged into (kj_bmc_read): the page as read, or
	 * as the pass left it, with the count of writes to the volume's place at that moment (kshim_home_now).  It still is while
	 * kshim_home_changed says that nothing wrote the page since; then the pass needs no device read to know it.
	 */
	struct kj_bmc { u64 blk, gen; u8 *data; } bmc[KJ_BMC_N];
	unsigned int bmc_next;
	unsigned long bmc_hits, bmc_reads;
};

enum { KJ_S_NONE = 0, KJ_S_RUNNING = 1, KJ_S_DONE = 2 };

/* CRC-32 (the usual, reflected 0xedb88320) eight bytes per step: every page of a commit is checksummed twice (descriptor, payload). */
static u32 kj_crc_t[8][256];
static int kj_crc_ready;
#if DBG
unsigned long kshim_jnl_fault;
unsigned long kshim_jnl_fault_stage;	/* where in the commit the fault stops it: 0 half way through the in-place pass, 1 before the COMMITTED header, 2 after it, 3 after the in-place pass */
unsigned long kshim_jnl_stall_ms;	/* the journal I/O of a sealed transaction sleeps this long between its phases */
unsigned long kshim_jnl_hdr_fail;	/* the next n COMMITTED header writes complete but report a failure (JournalHdrFail) */
unsigned long kshim_jnl_hdr_fail_after;	/* ... from the commit with this number on (JournalHdrFailAfter) */
unsigned long kshim_jnl_stage_refuse;	/* every Nth stage refused for room (JournalStageRefuse) */
unsigned long kshim_jnl_retry_fault;	/* every Nth pass with stages fails once after its first round (JournalRetryFault) */
unsigned long kshim_jnl_start_fail;	/* the journal's start after the remount fails at step 1 sync, 2 flush, 3 activation (JournalStartFail) */
unsigned long kshim_jnl_drop_fail;	/* kshim_jnl_rstr_drop fails at step 1..4: write, flush of page 0; write, flush of page 1 (JournalDropFail) */
static unsigned long kj_refuse_n, kj_retry_n;
#endif
static void kj_mrec_gen_next(struct kshim_jnl *j);

static void kj_crc_init(void)
{
	for (u32 i = 0; i < 256; i++) {
		u32 c = i;
		for (int k = 0; k < 8; k++)
			c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
		kj_crc_t[0][i] = c;
	}
	for (u32 i = 0; i < 256; i++)
		for (int k = 1; k < 8; k++)
			kj_crc_t[k][i] = (kj_crc_t[k - 1][i] >> 8) ^ kj_crc_t[0][kj_crc_t[k - 1][i] & 0xff];
	__atomic_store_n(&kj_crc_ready, 1, __ATOMIC_RELEASE);
}

u32 kj_crc32(u32 crc, const void *p, size_t n)
{
	const u8 *s = p;
	if (!__atomic_load_n(&kj_crc_ready, __ATOMIC_ACQUIRE))
		kj_crc_init();
	crc = ~crc;
	while (n >= 8) {
		u32 a, b;
		memcpy(&a, s, 4);
		memcpy(&b, s + 4, 4);
		a ^= crc;
		crc = kj_crc_t[7][a & 0xff] ^ kj_crc_t[6][(a >> 8) & 0xff] ^ kj_crc_t[5][(a >> 16) & 0xff] ^ kj_crc_t[4][a >> 24] ^
		      kj_crc_t[3][b & 0xff] ^ kj_crc_t[2][(b >> 8) & 0xff] ^ kj_crc_t[1][(b >> 16) & 0xff] ^ kj_crc_t[0][b >> 24];
		s += 8;
		n -= 8;
	}
	while (n--)
		crc = kj_crc_t[0][(crc ^ *s++) & 0xff] ^ (crc >> 8);
	return ~crc;
}

/* Journal slots skip every $LogFile page at a power-of-two offset: restart-page scans read those. */
u64 kj_slot_page(u64 slot)
{
	u64 p = KJ_FIRST_SLOT_PAGE + slot;
	for (u64 q = 8; q <= p; q <<= 1)
		p++;
	return p;
}

/*
 * The volume stopped accepting writes (a device write of the journal failed): leave a record in the system event log,
 * once per volume. Not only a debugger message: a Release system has none. err is a negative errno.
 */
void kshim_log_volume_failed(struct block_device *b, int err)
{
	ngos_volume_failed(b->osdev, err);
}

/*
 * The journal's own device I/O: nothing reaches a medium that replaced the volume's.  Every buffer of these calls (and of
 * kj_batch_flush and kshim_jnl_slots_start) is the journal's own kmalloc memory (ngos.h, ngos_dev_read_pool), allocated
 * until the call returns or the started write is drained: never a caller's buffer, a stack buffer or file data.
 */
static int kj_dev_read(struct block_device *b, u64 off, void *buf, unsigned int len)
{
	return b->kshim_gone || ngos_dev_read_pool(b->osdev, off, buf, len);
}
static int kj_dev_write(struct block_device *b, u64 off, void *buf, unsigned int len)
{
	return b->kshim_gone || b->kshim_frozen || b->kshim_shutdown || ngos_dev_write_pool(b->osdev, off, buf, len, 0);
}
static int kj_dev_write_fua(struct block_device *b, u64 off, void *buf, unsigned int len)
{
	return b->kshim_gone || b->kshim_frozen || b->kshim_shutdown || ngos_dev_write_pool(b->osdev, off, buf, len, 1);
}
static int kj_dev_flush(struct block_device *b)
{
	int err = b->kshim_gone || ngos_dev_flush(b->osdev);
	/* A flush that failed once: no clean restart pages for the rest of the session (see kj_rstr_write). */
	if (err && b->jnl)
		b->jnl->rstr_ok = 0;
	return err;
}

/*
 * The masks count 512-byte sectors; the device's own sector may be larger (4 KiB: a page is one sector).  The journal holds,
 * and writes in place, whole device sectors only: kj_unit is the device sector in bytes (at least KJ_SECT, at most a page;
 * ngc_mount keeps larger ones read-only), kj_units widens a mask to the device sectors it touches.
 */
static unsigned int kj_unit(const struct block_device *b)
{
	return b->logical_block_size > KJ_SECT ? b->logical_block_size : KJ_SECT;
}
static u8 kj_units(const struct block_device *b, u8 m)
{
	unsigned int per = kj_unit(b) / KJ_SECT;
	u8 w = 0;
	if (per <= 1)
		return m;
	for (unsigned int s = 0; s < 8; s += per) {
		u8 g = (u8)(((1u << per) - 1) << s);
		if (m & g)
			w |= g;
	}
	return w;
}

int kj_page_dev(const struct kj_ext *ext, int next, u64 page, u64 *dev)
{
	for (int i = 0; i < next; i++)
		if (page >= ext[i].page && page < ext[i].page + ext[i].npages) {
			*dev = ext[i].dev + (page - ext[i].page) * KJ_PAGE;
			return 0;
		}
	return -EIO;
}

/* The update sequence number of an MFT record from its first bytes (the array lies in the first sector). */
int kj_rec_usn(const u8 *rec, size_t avail, u16 *usn)
{
	u16 uo;
	if (avail < 8 || memcmp(rec, "FILE", 4))
		return -EIO;
	uo = rec[4] | rec[5] << 8;
	if ((uo & 1) || (size_t)uo + 2 > avail || uo + 2 > 512)
		return -EIO;
	*usn = rec[uo] | rec[uo + 1] << 8;
	return 0;
}

void kj_mark_fill(u8 *page, u64 serial, int set)
{
	struct kj_mark m;
	memset(page, 0xff, KJ_PAGE);
	if (!set)
		return;
	memset(&m, 0, sizeof(m));
	memcpy(m.magic, KJ_MARK_MAGIC, 8);
	m.version = 1;
	m.serial_lo = (u32)serial;
	m.serial_hi = (u32)(serial >> 32);
	m.crc = kj_crc32(0, &m, offsetof(struct kj_mark, crc));
	memcpy(page, &m, sizeof(m));
}

int kj_mark_valid(const u8 *page, u64 serial)
{
	struct kj_mark m;
	memcpy(&m, page, sizeof(m));
	return !memcmp(m.magic, KJ_MARK_MAGIC, 8) && m.version == 1 && m.crc == kj_crc32(0, &m, offsetof(struct kj_mark, crc)) &&
	       ((u64)m.serial_hi << 32 | m.serial_lo) == serial;
}

/* The clean-close stamp in the tail of a retired header page (@page already 0xff). */
void kj_clean_fill(u8 *page, u64 serial, u16 vol_usn)
{
	u8 *s = page + KJ_CLEAN_OFF;
	u32 crc;
	int i;
	memcpy(s, KJ_CLEAN_MAGIC, 8);
	for (i = 0; i < 8; i++)
		s[8 + i] = (u8)(serial >> (8 * i));
	s[16] = (u8)vol_usn;
	s[17] = (u8)(vol_usn >> 8);
	crc = kj_crc32(0, s, 28);
	for (i = 0; i < 4; i++)
		s[28 + i] = (u8)(crc >> (8 * i));
}

int kj_clean_valid(const u8 *page, u64 serial, u16 *vol_usn)
{
	const u8 *s = page + KJ_CLEAN_OFF;
	u64 ser = 0;
	u32 crc = 0;
	int i;
	if (memcmp(s, KJ_CLEAN_MAGIC, 8))
		return 0;
	for (i = 0; i < 8; i++)
		ser |= (u64)s[8 + i] << (8 * i);
	for (i = 0; i < 4; i++)
		crc |= (u32)s[28 + i] << (8 * i);
	if (ser != serial || crc != kj_crc32(0, s, 28))
		return 0;
	*vol_usn = (u16)(s[16] | s[17] << 8);
	return 1;
}

static void kj_p16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void kj_p32(u8 *p, u32 v) { kj_p16(p, (u16)v); kj_p16(p + 2, (u16)(v >> 16)); }
static void kj_p64(u8 *p, u64 v) { kj_p32(p, (u32)v); kj_p32(p + 4, (u32)(v >> 32)); }

/*
 * One of the two clean NTFS restart pages ($LogFile pages 0 and 1) as this driver writes them, as it lies on the medium (update
 * sequence array applied, 512-byte stride as for every NTFS multi-sector record).  Fields as in a clean log of version 1.1 with
 * one client "NTFS" and nothing logged: every LSN 0, the restart area flagged clean; seq_number_bits 67 - (bit length of the
 * $LogFile size @lf_size) and file_size @lf_size (both must be exact: measured); the open count derived from @serial, so that
 * the page is this volume's and ngj_recover can tell it from any other system's.  The rest of the page is zero, except one
 * word at each offset inside the page where an NTFS restart-page scan looks for a record (512, 1024 and 2048: the core's
 * ntfs_check_logfile reads $LogFile offsets 0, 512, 1024, 2048, 4096, ...): 0xffffffff, an empty record, so that those offsets
 * read empty whether a sector of the page is written yet or not (the write order at kj_rstr_dev relies on it).
 */
void kj_rstr_fill(u8 *page, u64 serial, u64 lf_size)
{
	u8 *ra = page + 0x30, *cl = ra + 0x40;
	unsigned int bits = 0;
	u16 usn = 1;
	for (u64 s = lf_size; s; s >>= 1)
		bits++;
	memset(page, 0, KJ_PAGE);
	memcpy(page, "RSTR", 4);
	kj_p16(page + 0x04, 0x1e);		/* update sequence array offset */
	kj_p16(page + 0x06, KJ_PAGE / 512 + 1);	/* its count */
	kj_p64(page + 0x08, 0);			/* chkdsk LSN */
	kj_p32(page + 0x10, KJ_PAGE);		/* system page size */
	kj_p32(page + 0x14, KJ_PAGE);		/* log page size */
	kj_p16(page + 0x18, 0x30);		/* restart area offset */
	kj_p16(page + 0x1a, 1);			/* minor version */
	kj_p16(page + 0x1c, 1);			/* major version */
	kj_p64(ra + 0x00, 0);			/* current LSN */
	kj_p16(ra + 0x08, 1);			/* log clients */
	kj_p16(ra + 0x0a, 0xffff);		/* client free list: none */
	kj_p16(ra + 0x0c, 0);			/* client in-use list: client 0 */
	kj_p16(ra + 0x0e, 0x0002);		/* flags: clean */
	kj_p32(ra + 0x10, 67 - bits);		/* seq_number_bits */
	kj_p16(ra + 0x14, 0xe0);		/* restart area length */
	kj_p16(ra + 0x16, 0x40);		/* client array offset */
	kj_p64(ra + 0x18, lf_size);		/* file size */
	kj_p32(ra + 0x20, 0x70);		/* last LSN data length */
	kj_p16(ra + 0x24, 0x30);		/* log record header length */
	kj_p16(ra + 0x26, 0x40);		/* log page data offset */
	kj_p32(ra + 0x28, (u32)(serial ^ (serial >> 32)) ^ 0x4e47524eu);	/* open count: this volume's */
	kj_p64(cl + 0x00, 0);			/* client 0: oldest LSN */
	kj_p64(cl + 0x08, 0);			/* restart LSN */
	kj_p16(cl + 0x10, 0xffff);		/* previous client */
	kj_p16(cl + 0x12, 0xffff);		/* next client */
	kj_p32(cl + 0x1c, 8);			/* name length in bytes */
	memcpy(cl + 0x20, "N\0T\0F\0S\0", 8);
	for (unsigned int o = 512; o < KJ_PAGE; o <<= 1)
		kj_p32(page + o, 0xffffffffu);	/* empty record where a scan looks */
	/* update sequence array: each 512-byte stride's last word saved (all zero here) and replaced by the number */
	kj_p16(page + 0x1e, usn);
	for (unsigned int i = 1; i <= KJ_PAGE / 512; i++) {
		page[0x1e + 2 * i] = page[i * 512 - 2];
		page[0x1e + 2 * i + 1] = page[i * 512 - 1];
		kj_p16(page + i * 512 - 2, usn);
	}
}

/* $Volume's number as it is on the device (at activation, before the overlay holds anything). */
/* @buf: KJ_PAGE bytes of scratch (the header page buffer, between header writes): no allocation. */
static int kj_read_vol_usn(struct block_device *b, u64 off, u16 *usn, u8 *buf)
{
	unsigned int bs = b->logical_block_size >= KJ_SECT ? b->logical_block_size : KJ_SECT;
	u64 base = off & ~(u64)(bs - 1);
	if (bs > KJ_PAGE)
		return -EIO;
	return kj_dev_read(b, base, buf, bs) ? -EIO : kj_rec_usn(buf + (off - base), bs - (size_t)(off - base), usn);
}

static struct kj_ent *kj_find(struct kshim_jnl *j, u64 blk);
static void kj_wait_io(struct kshim_jnl *j);
static void kj_settle(struct kshim_jnl *j);
static int kj_checkpoint(struct kshim_jnl *j);
static void kj_wait_reap(struct kshim_jnl *j);

/* $Volume's number once the overlay is in place: from the overlay when it holds the record's first sector. */
static u16 kj_vol_usn_ent(struct kshim_jnl *j, struct kj_ent *e)
{
	size_t in = (size_t)(j->vol_rec_off % KJ_PAGE);
	u16 usn;
	if (e && (e->mask & (1u << (in / KJ_SECT))) && !kj_rec_usn(e->data + in, KJ_SECT - in % KJ_SECT, &usn))
		return usn;
	return j->vol_usn;
}

static u16 kj_vol_usn_after(struct kshim_jnl *j)
{
	return kj_vol_usn_ent(j, kj_find(j, j->vol_rec_off / KJ_PAGE));
}

/*
 * After an in-place pass that did not come from the overlay alone (degraded writes went straight to the
 * device): the number as it is on the medium now.
 */
/* Nonzero: the number on the medium is unknown, so no header may be written that records one. */
static int kj_resync_vol_usn(struct block_device *b, struct kshim_jnl *j)
{
	return kj_read_vol_usn(b, j->vol_rec_off, &j->vol_usn, j->hdrpage);
}

int kshim_jnl_failed(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (!j)
		return 0;
	/*
	 * A file-data write that completed later failed (ngos_dev_drain): its initialized size is in the overlay and must never
	 * reach the medium.  Same policy as every other failed device write of the journal: j->failed (no further write until the
	 * next mount) and one event log entry (kshim_log_volume_failed).
	 */
	if (!j->failed && ngos_dev_defer_failed(b->osdev)) {
		kshim_log_volume_failed(b, -EIO);
		j->failed = 1;
	}
	return j->failed;
}

int kshim_jnl_in_place(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	return !j || j->degraded || j->failed;
}

void kshim_jnl_arm_fault(struct block_device *b, int kind)
{
	if (!b->jnl)
		return;
	if (kind == KJ_FAULT_APPLY)
		b->jnl->apply_fault = 1;
	else if (kind == KJ_FAULT_CAPTURE)
		b->jnl->capture_fault = 1;
}

int kshim_jnl_refusing(struct block_device *b)
{
	return b->jnl && b->jnl->strict && b->jnl->refused;
}

int kshim_jnl_degraded(struct block_device *b)
{
	return b->jnl && b->jnl->degraded;
}

void kshim_jnl_strict(struct block_device *b, int on)
{
	if (b->jnl) {
		if (on)
			kj_settle(b->jnl);
		b->jnl->strict = on;
		b->jnl->refused = 0;
		if (!on)
			b->jnl->capture_fault = 0;
	}
}

/* A clean volume whose header is still on the medium: the flusher retires it (an earlier retire failed). */
int kshim_jnl_retire_pending(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	return j && !j->readonly && !j->retired && !j->npages && !j->snpages && !j->rnpages && !j->degraded && !j->errors && !j->failed;
}

static int kj_in_area(struct kshim_jnl *j, u64 off, size_t len)
{
	for (int i = 0; i < j->next; i++) {
		u64 s = j->ext[i].dev, e = s + j->ext[i].npages * KJ_PAGE;
		if (off < e && off + len > s)
			return 1;
	}
	return 0;
}

static struct kj_ent *kj_find(struct kshim_jnl *j, u64 blk)
{
	for (struct kj_ent *e = j->hash[blk % KJ_BUCKETS]; e; e = e->next)
		if (e->blk == blk)
			return e;
	return NULL;
}

static struct kj_ent *kj_find_in(struct kj_ent **hash, u64 blk)
{
	for (struct kj_ent *e = hash[blk % KJ_BUCKETS]; e; e = e->next)
		if (e->blk == blk)
			return e;
	return NULL;
}

/* The newest copy below the live overlay: the sealed page, else the retained one. */
static struct kj_ent *kj_find_s(struct kshim_jnl *j, u64 blk)
{
	struct kj_ent *e = j->snpages ? kj_find_in(j->shash, blk) : NULL;
	return e ? e : j->rnpages ? kj_find_in(j->rhash, blk) : NULL;
}

static void kj_wait_io(struct kshim_jnl *j)
{
	while (__atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING)
		ngos_ev_wait(&j->idle);
}

static void kj_free_h(struct kj_ent **hash)
{
	for (int i = 0; i < KJ_BUCKETS; i++) {
		struct kj_ent *e = hash[i], *n;
		for (; e; e = n) {
			n = e->next;
			kfree(e->data);
			kfree(e);
		}
		hash[i] = NULL;
	}
}

static void kj_free_sealed(struct kshim_jnl *j)
{
	kj_free_h(j->shash);
	j->snpages = 0;
}

static void kj_free_retained(struct kshim_jnl *j)
{
	kj_free_h(j->rhash);
	j->rnpages = 0;
}

/*
 * The order class of a sector that several index operations of one stage touched.  A stage holds, per index, either any number of
 * operations that move keys only up or into new blocks (splits, a root moving into a block, a successor replacing a removed node
 * key) or one removal that moves a key down (kshim_jnl_order_state, kshim_jnl_order_down; the core starts a new stage between).
 * A block allocated in the stage stays KJ_ORD_NEW (nothing on the medium references it); the record of an index root that makes
 * a new block part of the index stays KJ_ORD_ALLOC (within such a stage the root loses keys only to new blocks); otherwise a
 * sector that lost a moved key is KJ_ORD_MOVE at the shallowest level it was given (what it received came from deeper or new
 * pages); otherwise one that received a key is KJ_ORD_RECV.
 */
static void kj_ord_merge_s(struct kj_ent *d, int s, u8 ord, s32 lvl, u32 dir)
{
	u8 o = d->ord[s];
	if (ord == KJ_ORD_NONE)
		return;
	d->dir[s] = dir;
	if (o == KJ_ORD_NEW || ord == KJ_ORD_NEW) {
		d->ord[s] = KJ_ORD_NEW;
	} else if (o == KJ_ORD_ALLOC || ord == KJ_ORD_ALLOC) {
		d->ord[s] = KJ_ORD_ALLOC;
	} else if (ord == KJ_ORD_MOVE) {
		if (o != KJ_ORD_MOVE || lvl < d->lvl[s])
			d->lvl[s] = (s16)lvl;
		d->ord[s] = KJ_ORD_MOVE;
	} else if (o != KJ_ORD_MOVE) {
		d->ord[s] = KJ_ORD_RECV;
	}
}

/* The classes of every sector of @e into @d (the same page). */
static void kj_ord_merge(struct kj_ent *d, const struct kj_ent *e)
{
	for (int s = 0; s < 8; s++)
		kj_ord_merge_s(d, s, e->ord[s], e->lvl[s], e->dir[s]);
}

static struct kj_ent *kj_hint_find(struct kshim_jnl *j, u64 blk)
{
	struct kj_ent *h = j->hint[blk % KJ_HINT_BUCKETS];
	while (h && h->blk != blk)
		h = h->next;
	return h;
}

/* A hint entry back to the pool (its classes cleared). */
static void kj_hint_put(struct kshim_jnl *j, struct kj_ent *h)
{
	memset(h, 0, sizeof(*h));
	h->next = j->hpool;
	j->hpool = h;
	j->npool++;
}

/* Unlinks hint @h from its bucket. */
static void kj_hint_unlink(struct kshim_jnl *j, struct kj_ent *h)
{
	struct kj_ent **p = &j->hint[h->blk % KJ_HINT_BUCKETS];
	while (*p && *p != h)
		p = &(*p)->next;
	if (*p)
		*p = h->next;
	j->nhints--;
}

/* A page enters the live overlay: the hints given for it while it was not there. */
static void kj_hint_take(struct kshim_jnl *j, struct kj_ent *e)
{
	struct kj_ent *h;
	if (!j->nhints || !(h = kj_hint_find(j, e->blk)))
		return;
	kj_ord_merge(e, h);
	kj_hint_unlink(j, h);
	kj_hint_put(j, h);
}

static void kj_hints_free(struct kshim_jnl *j)
{
	for (int i = 0; i < KJ_HINT_BUCKETS; i++)
		while (j->hint[i]) {
			struct kj_ent *h = j->hint[i];
			j->hint[i] = h->next;
			kj_hint_put(j, h);
		}
	j->nhints = 0;
}

/* At most this many free hint entries are kept between periods. */
#define KJ_HPOOL_KEEP 256

static void kj_hpool_trim(struct kshim_jnl *j, unsigned long keep)
{
	while (j->npool > keep && j->hpool) {
		struct kj_ent *h = j->hpool;
		j->hpool = h->next;
		kfree(h);
		j->npool--;
	}
}

int kshim_jnl_order_reserve(struct block_device *b, unsigned int n)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return 0;
	while (j->npool < n) {
		struct kj_ent *h = kzalloc(sizeof(*h), GFP_NOFS);
		if (!h)
			return -ENOMEM;
		h->next = j->hpool;
		j->hpool = h;
		j->npool++;
	}
	return 0;
}

int kshim_jnl_order_reserve_more(struct block_device *b, unsigned int n)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return 0;
	return kshim_jnl_order_reserve(b, (unsigned int)j->npool + n);
}

void kshim_jnl_order(struct block_device *b, u64 off, u64 len, int ord, int lvl, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly || !len)
		return;
	j->order_used = 1;
	for (u64 blk = off / KJ_PAGE; blk <= (off + len - 1) / KJ_PAGE; blk++) {
		struct kj_ent *e = kj_find(j, blk);
		u8 sm = 0;
		for (int s = 0; s < 8; s++) {
			u64 so = blk * KJ_PAGE + s * KJ_SECT;
			if (so + KJ_SECT > off && so < off + len)
				sm |= (u8)(1u << s);
		}
		if (!e)
			e = kj_hint_find(j, blk);
		if (!e) {
			e = j->hpool;
			if (!e) {
				/*
				 * The core reserves the entries of an operation before it changes anything (kshim_jnl_order_reserve): not
				 * reached.  The hint would be lost: counted, and a checked build stops here.
				 */
				j->order_unsafe++;
				KJ_UNREACHED("a hint without a reserved entry");
				continue;
			}
			j->hpool = e->next;
			j->npool--;
			memset(e, 0, sizeof(*e));
			e->blk = blk;
			e->next = j->hint[blk % KJ_HINT_BUCKETS];
			j->hint[blk % KJ_HINT_BUCKETS] = e;
			j->nhints++;
		}
		if (!e->data)
			e->mask |= sm;	/* a hint: the sectors hinted */
		for (int s = 0; s < 8; s++)
			if (sm & (1u << s))
				kj_ord_merge_s(e, s, (u8)ord, lvl, dir);
	}
}

/*
 * Only the live overlay and the pending hints can hold classes: the sealed transaction is another in-place pass, and a
 * transaction with classes is never retained (kshim_jnl_seal).
 */
void kshim_jnl_order_root_moved(struct block_device *b, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return;
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *e = j->hash[i]; e; e = e->next)
			for (int s = 0; s < 8; s++)
				if (e->ord[s] == KJ_ORD_MOVE && e->dir[s] == dir)
					e->lvl[s]++;
	for (int i = 0; i < KJ_HINT_BUCKETS; i++)
		for (struct kj_ent *h = j->hint[i]; h; h = h->next)
			for (int s = 0; s < 8; s++)
				if (h->ord[s] == KJ_ORD_MOVE && h->dir[s] == dir)
					h->lvl[s]++;
}

/* Any sector of @e has an order class. */
static int kj_classed(const struct kj_ent *e)
{
	for (int s = 0; s < 8; s++)
		if (e->ord[s])
			return 1;
	return 0;
}

void kshim_jnl_order_drop(struct block_device *b, u64 off, u64 len, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly || !len)
		return;
	for (u64 blk = off / KJ_PAGE; blk <= (off + len - 1) / KJ_PAGE; blk++) {
		struct kj_ent *e = kj_find(j, blk), *h = kj_hint_find(j, blk);
		for (int s = 0; s < 8; s++) {
			u64 so = blk * KJ_PAGE + s * KJ_SECT;
			if (so + KJ_SECT <= off || so >= off + len)
				continue;
			if (e && e->ord[s] && e->dir[s] == dir) {
				e->ord[s] = KJ_ORD_NONE;
				e->lvl[s] = 0;
				e->dir[s] = 0;
			}
			if (h && h->ord[s] && h->dir[s] == dir) {
				h->ord[s] = KJ_ORD_NONE;
				h->lvl[s] = 0;
				h->dir[s] = 0;
			}
		}
		/* a hint left without a class holds nothing: back to the pool */
		if (h && !kj_classed(h)) {
			kj_hint_unlink(j, h);
			kj_hint_put(j, h);
		}
	}
}

/*
 * The live overlay holds classes (its in-place pass orders index moves) or stages.  Called at a seal, after the core wrote back
 * everything: a hint still pending is for a page that did not change (it goes with the period, kj_period_end).
 */
static int kj_has_order(struct kshim_jnl *j)
{
	if (j->stg)
		return 1;
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *e = j->hash[i]; e; e = e->next)
			if (kj_classed(e))
				return 1;
	return 0;
}

int kshim_jnl_order_state(struct block_device *b, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	int st = 0;
	if (!j || j->readonly)
		return 0;
	for (int i = 0; i < KJ_HINT_BUCKETS && !st; i++)
		for (struct kj_ent *h = j->hint[i]; h && !st; h = h->next)
			for (int s = 0; s < 8 && !st; s++)
				st = h->ord[s] && h->dir[s] == dir;
	for (int i = 0; i < KJ_BUCKETS && !st; i++)
		for (struct kj_ent *e = j->hash[i]; e && !st; e = e->next)
			for (int s = 0; s < 8 && !st; s++)
				st = e->ord[s] && e->dir[s] == dir;
	if (j->nup > KJ_DOWN_MAX)
		st |= KJ_OS_UP;
	for (int i = 0; i < j->nup && i < KJ_DOWN_MAX; i++)
		if (j->up[i] == dir)
			st |= KJ_OS_UP;
	if (j->ndown > KJ_DOWN_MAX)
		return st | KJ_OS_HINTS | KJ_OS_DOWN;
	for (int i = 0; i < j->ndown; i++)
		if (j->down[i] == dir)
			st |= KJ_OS_HINTS | KJ_OS_DOWN;
	return st;
}

void kshim_jnl_order_up(struct block_device *b, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return;
	for (int i = 0; i < j->nup && i < KJ_DOWN_MAX; i++)
		if (j->up[i] == dir)
			return;
	if (j->nup < KJ_DOWN_MAX)
		j->up[j->nup] = dir;
	j->nup++;	/* past KJ_DOWN_MAX: every index counts as having one */
}

/*
 * The classes the sectors of [@off, @off + @len) hold for index @dir in the current stage (live overlay and pending hints): a mask
 * of 1 << KJ_ORD_*.  For ntfs_index_begin: may a move down share the stage with the ones before it.
 */
int kshim_jnl_order_has(struct block_device *b, u64 off, u32 len, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	int m = 0;
	if (!j || j->readonly)
		return 0;
	for (u64 o = off & ~(u64)(KJ_SECT - 1); o < off + len; o += KJ_SECT) {
		struct kj_ent *e = kj_find(j, o / KJ_PAGE), *h = kj_hint_find(j, o / KJ_PAGE);
		int s = (int)((o % KJ_PAGE) / KJ_SECT);
		if (e && e->ord[s] && e->dir[s] == dir)
			m |= 1 << e->ord[s];
		if (h && h->ord[s] && h->dir[s] == dir)
			m |= 1 << h->ord[s];
	}
	return m;
}

/* Some index has a move down in the current stage (any change of it then takes a stage: ngc_index_prepare makes room). */
int kshim_jnl_order_downs(struct block_device *b)
{
	return b->jnl && b->jnl->ndown > 0;
}

void kshim_jnl_order_joined(struct block_device *b)
{
	if (b->jnl)
		b->jnl->downs_joined++;
}

void kshim_jnl_order_down(struct block_device *b, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return;
	for (int i = 0; i < j->ndown && i < KJ_DOWN_MAX; i++)
		if (j->down[i] == dir)
			return;
	if (j->ndown < KJ_DOWN_MAX)
		j->down[j->ndown] = dir;
	j->ndown++;	/* past KJ_DOWN_MAX: every index counts as having one */
}

void kshim_jnl_order_unsafe(struct block_device *b)
{
	if (b->jnl)
		b->jnl->order_unsafe++;
	KJ_UNREACHED("an index change inside a takeout that needed a stage");
}

/*
 * The runs of sectors of the live overlay and the pending hints that hold classes of index @dir (a run never crosses a page: one
 * per page and class span), into @off/@len up to @max; returns how many there are (the caller asks again with room for all).
 */
int kshim_jnl_order_ranges(struct block_device *b, u32 dir, u64 *off, u32 *len, int max)
{
	struct kshim_jnl *j = b->jnl;
	int n = 0;
	if (!j || j->readonly)
		return 0;
	for (int i = 0; i < KJ_BUCKETS + KJ_HINT_BUCKETS; i++) {
		struct kj_ent *e = i < KJ_BUCKETS ? j->hash[i] : j->hint[i - KJ_BUCKETS];
		for (; e; e = e->next) {
			int open = 0;
			for (int s = 0; s < 8; s++) {
				if (!(e->ord[s] && e->dir[s] == dir)) {
					open = 0;
					continue;
				}
				if (open) {
					if (n <= max)
						len[n - 1] += KJ_SECT;
					continue;
				}
				if (n < max) {
					off[n] = e->blk * KJ_PAGE + s * KJ_SECT;
					len[n] = KJ_SECT;
				}
				n++;
				open = n <= max;
			}
		}
	}
	return n;
}

/* Into the stage being built: @len bytes (whole sectors) at device offset @off as they are now. */
int kshim_jnl_stage_add(struct block_device *b, u64 off, const void *data, u32 len)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return 0;
	if (off % KJ_SECT || len % KJ_SECT)
		return -EINVAL;
	while (len) {
		u64 blk = off / KJ_PAGE;
		u32 in = (u32)(off % KJ_PAGE), n = min_t(u32, len, KJ_PAGE - in);
		struct kj_ent *e = j->bstg;
		while (e && e->blk != blk)
			e = e->next;
		if (!e) {
			e = kzalloc(sizeof(*e), GFP_NOFS);
			if (e)
				e->data = kzalloc(KJ_PAGE, GFP_NOFS);
			if (!e || !e->data) {
				kfree(e);
				return -ENOMEM;
			}
			e->blk = blk;
			e->next = j->bstg;
			j->bstg = e;
		}
		memcpy(e->data + in, data, n);
		for (u32 s = in / KJ_SECT; s < (in + n) / KJ_SECT; s++)
			e->mask |= (u8)(1u << s);
		/*
		 * A device sector larger than KJ_SECT goes in place whole: the parts of it not given here are taken as they are now
		 * (the device under the overlays), before the next part of this stage may give them.
		 */
		if (kj_units(b, e->mask) != e->mask) {
			unsigned int us = kj_unit(b);
			u8 *t = kmalloc(us, GFP_NOFS);
			if (!t)
				return -ENOMEM;
			for (u32 u = 0; u < KJ_PAGE; u += us) {
				u8 g = kj_units(b, (u8)(1u << (u / KJ_SECT)));
				if (!(e->mask & g) || (e->mask & g) == g)
					continue;
				if (kj_dev_read(b, blk * KJ_PAGE + u, t, us)) {
					kfree(t);
					return -EIO;
				}
				kshim_jnl_patch(b, 0, blk * KJ_PAGE + u, t, us);
				for (u32 s = u; s < u + us; s += KJ_SECT)
					if (!(e->mask & (1u << (s / KJ_SECT))))
						memcpy(e->data + s, t + (s - u), KJ_SECT);
				e->mask |= g;
			}
			kfree(t);
		}
		data = (const u8 *)data + n;
		off += n;
		len -= n;
	}
	return 0;
}

static void kj_free_list(struct kj_ent **l);

/*
 * What the next commit would hold at most: the live overlay, its stages, and a page for every folio or inode dirtied since the
 * last writeback that left nothing dirty (kshim_dirty_since; those pages reach the overlay only with the commit's writeback).
 */
static unsigned long kj_will_hold(struct block_device *b, struct kshim_jnl *j)
{
	return j->npages + j->nstg_pages + kshim_dirty_since(b);
}

/*
 * The room an index operation's stage needs is not there for sure: what the commit would hold has passed a quarter of the journal.
 * @exact: count only the overlay and its stages (the caller has just written everything back).
 */
int kshim_jnl_stage_room_low(struct block_device *b, int exact)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return 0;
	return (exact ? j->npages + j->nstg_pages : kj_will_hold(b, j)) > j->capacity / 4;
}

extern unsigned long long kshim_dirty_gen;

/* An index operation begins (ngc_index_prepare, after its room is made): until it dirties anything, a stage may be refused. */
void kshim_jnl_op_begin(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (!j)
		return;
	j->op_gen = __atomic_load_n(&kshim_dirty_gen, __ATOMIC_SEQ_CST);
	j->op_on = 1;
}

/* The index operation the core runs has dirtied nothing since kshim_jnl_op_begin: it can fail now and run again. */
static int kj_op_clean(struct kshim_jnl *j)
{
	return j->op_on && __atomic_load_n(&kshim_dirty_gen, __ATOMIC_SEQ_CST) == j->op_gen;
}

/*
 * A stage could not be taken (@err: no memory, a sector without an image).  While the operation has changed nothing, @err: it
 * fails and the core runs it again.  Once it has changed something a failure would leave it half done (an unlink that removed
 * one of its names, and whose run again finds that name gone): 0, the change goes on without its stage, counted as an index
 * change outside the order (a checked build stops: the rows expect none).
 */
int kshim_jnl_stage_fail(struct block_device *b, int err)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || kj_op_clean(j))
		return err;
	j->order_unsafe++;
	KJ_UNREACHED("a stage that could not be taken in a half-done operation");
	return 0;
}

/* The stage being built is given up (the core could not image all of it): its images go, every class stays where it was. */
void kshim_jnl_stage_abort(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (j)
		kj_free_list(&j->bstg);
}

/* The image of sector @s of page @blk in the stage being built, or NULL. */
static struct kj_ent *kj_bstg_has(struct kshim_jnl *j, u64 blk, int s)
{
	struct kj_ent *e = j->bstg;
	while (e && e->blk != blk)
		e = e->next;
	return e && (e->mask & (1u << s)) ? e : NULL;
}

/*
 * The stage being built is complete for index @dir: its sectors take the classes the live overlay and the pending hints hold for
 * them (the order of the stage's own round), and those classes go (what follows is ordered as a new stage).  A stage is never
 * taken with a sector of the index missing: when any classed sector of @dir has no image, nothing changes (the images go, the
 * classes stay) and -EIO tells the core to refuse its operation.  When what the commit would hold with the stages (kj_will_hold:
 * the stages go into the journal with the transaction, kj_stage_slots) would pass half the journal, -ENOSPC likewise: the core
 * ends the period and runs the operation again (ngc_stage_retry).
 */
int kshim_jnl_stage_end(struct block_device *b, u32 dir)
{
	struct kshim_jnl *j = b->jnl;
	struct kj_ent **tail;
	unsigned long nb = 0;
	if (!j || j->readonly)
		return 0;
	for (int i = 0; i < KJ_BUCKETS + KJ_HINT_BUCKETS; i++)
		for (struct kj_ent *c = i < KJ_BUCKETS ? j->hash[i] : j->hint[i - KJ_BUCKETS]; c; c = c->next)
			for (int s = 0; s < 8; s++)
				if (c->ord[s] && c->dir[s] == dir && !kj_bstg_has(j, c->blk, s)) {
					j->stage_miss++;
					kj_free_list(&j->bstg);
					return -EIO;
				}
	for (struct kj_ent *e = j->bstg; e; e = e->next)
		nb++;
	/* A stage is written in place before the rest of the pass: what it holds (a name of a file born since) is on the medium. */
	kj_mrec_gen_next(j);
	/* refusable: the operation has changed nothing since it began (it fails cleanly and runs again, ngc_stage_retry) */
	if (kj_op_clean(j)) {
#if DBG
		if (kshim_jnl_stage_refuse && ++kj_refuse_n % kshim_jnl_stage_refuse == 0) {
			j->stage_room++;	/* test only: refused as if there were no room */
			kj_free_list(&j->bstg);
			return -ENOSPC;
		}
#endif
		if (kj_will_hold(b, j) + nb + 2 * (kj_will_hold(b, j) + nb) / KJ_DESC_PER_PAGE + 8 > j->capacity / 2) {
			j->stage_room++;
			kj_free_list(&j->bstg);
			return -ENOSPC;
		}
	} else if (kj_will_hold(b, j) + nb + 2 * (kj_will_hold(b, j) + nb) / KJ_DESC_PER_PAGE + 8 > j->capacity / 2) {
		j->stage_late++;	/* the operation is half done: its stage is taken (the commit counts it, kj_stage_need) */
	}
	for (struct kj_ent *e = j->bstg; e; e = e->next) {
		struct kj_ent *c = kj_find(j, e->blk), *h = kj_hint_find(j, e->blk);
		for (int s = 0; s < 8; s++) {
			if (!(e->mask & (1u << s)))
				continue;
			if (h && h->ord[s] && h->dir[s] == dir)
				kj_ord_merge_s(e, s, h->ord[s], h->lvl[s], h->dir[s]);
			if (c && c->ord[s] && c->dir[s] == dir)
				kj_ord_merge_s(e, s, c->ord[s], c->lvl[s], c->dir[s]);
		}
		e->stage = j->stg_no;
		j->stage_pages++;
		j->nstg_pages++;
	}
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *c = j->hash[i]; c; c = c->next)
			for (int s = 0; s < 8; s++)
				if (c->ord[s] && c->dir[s] == dir) {
					c->ord[s] = KJ_ORD_NONE;
					c->lvl[s] = 0;
				}
	for (int i = 0; i < KJ_HINT_BUCKETS; i++) {
		struct kj_ent *h = j->hint[i], *nx;
		for (; h; h = nx) {
			nx = h->next;
			for (int s = 0; s < 8; s++)
				if (h->ord[s] && h->dir[s] == dir) {
					h->ord[s] = KJ_ORD_NONE;
					h->lvl[s] = 0;
				}
			if (!kj_classed(h)) {
				kj_hint_unlink(j, h);
				kj_hint_put(j, h);
			}
		}
	}
	for (int i = 0; i < j->ndown && i < KJ_DOWN_MAX; i++)
		if (j->down[i] == dir && j->ndown <= KJ_DOWN_MAX) {
			j->down[i] = j->down[--j->ndown];
			break;
		}
	for (int i = 0; i < j->nup && i < KJ_DOWN_MAX; i++)
		if (j->up[i] == dir && j->nup <= KJ_DOWN_MAX) {
			j->up[i] = j->up[--j->nup];
			break;
		}
	/* the stages in the order they were taken */
	tail = &j->stg;
	while (*tail)
		tail = &(*tail)->next;
	*tail = j->bstg;
	j->bstg = NULL;
	j->stg_no++;
	j->nstg++;
	j->stages++;
	return 0;
}

static void kj_free_list(struct kj_ent **l)
{
	while (*l) {
		struct kj_ent *e = *l;
		*l = e->next;
		kfree(e->data);
		kfree(e);
	}
}

/* The live overlay's period ends (sealed, committed, dropped): its pending hints and its stage marks go with it. */
static void kj_period_end(struct kshim_jnl *j)
{
	kj_hints_free(j);
	kj_hpool_trim(j, KJ_HPOOL_KEEP);
	kj_free_list(&j->bstg);
	j->ndown = 0;
	j->nup = 0;
	j->order_used = 0;
}

/* The current period carries index-order classes or stages (an ordered index changed in it). */
int kshim_jnl_order_active(struct block_device *b)
{
	return b->jnl && (b->jnl->order_used || b->jnl->stg);
}

/* A copy of every page of @src into @dst (empty); -ENOMEM leaves @dst empty. */
static int kj_copy_h(struct kj_ent **dst, struct kj_ent **src, unsigned long *count)
{
	unsigned long n = 0;
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *e = src[i]; e; e = e->next) {
			struct kj_ent *c = kzalloc(sizeof(*c), GFP_NOFS);
			if (c)
				c->data = kmalloc(KJ_PAGE, GFP_NOFS);
			if (!c || !c->data) {
				kfree(c);
				kj_free_h(dst);
				*count = 0;
				return -ENOMEM;
			}
			memcpy(c->data, e->data, KJ_PAGE);
			c->blk = e->blk;
			c->mask = e->mask;
			kj_ord_merge(c, e);
			c->next = dst[e->blk % KJ_BUCKETS];
			dst[e->blk % KJ_BUCKETS] = c;
			n++;
		}
	*count = n;
	return 0;
}

/*
 * A transaction that failed before it was in place: its sectors go back to the live overlay (the live copy is newer), its stages
 * before the live ones.  Its classes join the live ones: one pass for two periods, which the order does not promise to serve
 * (order_unsafe counts it; a commit that fails this way is rare: a device error that a retry overcame).
 */
static void kj_merge_back(struct kshim_jnl *j)
{
	struct kj_ent *round = NULL, **rtail = &round, *head = NULL, **t = &head;
	u32 no = j->stg_no++;
	int nomem = 0;
	/*
	 * The sealed pages with classes become a round of their own, after the sealed stages and before the live ones: their images
	 * are the state at the seal (between two operations), so the two passes are still written one after the other.  Without
	 * memory for the copies nothing more is written (the next mount replays the last durable transaction).
	 */
	for (int i = 0; i < KJ_BUCKETS && !nomem; i++)
		for (struct kj_ent *e = j->shash[i]; e && !nomem; e = e->next) {
			struct kj_ent *c;
			u8 *buf;
			if (!kj_classed(e))
				continue;
			c = kzalloc(sizeof(*c), GFP_NOFS);
			buf = c ? kmalloc(KJ_PAGE, GFP_NOFS) : NULL;
			if (!c || !buf) {
				kfree(c);
				nomem = 1;
				break;
			}
			*c = *e;
			c->data = buf;
			memcpy(buf, e->data, KJ_PAGE);
			c->stage = no;
			c->next = NULL;
			*rtail = c;
			rtail = &c->next;
		}
	if (nomem) {
		kj_free_list(&round);
		if (!j->failed)
			kshim_log_volume_failed(j->bdev, -ENOMEM);
		j->failed = 1;
	}
	for (struct kj_ent *e = round; e; e = e->next)
		j->nstg_pages++;
	for (struct kj_ent *e = j->sstg; e; e = e->next)
		j->nstg_pages++;
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *e = j->shash[i]; e; e = e->next) {
			memset(e->ord, 0, sizeof(e->ord));	/* in the round above: not merged into the live classes */
			memset(e->lvl, 0, sizeof(e->lvl));
		}
	*t = j->sstg;
	while (*t)
		t = &(*t)->next;
	*t = round;
	while (*t)
		t = &(*t)->next;
	*t = j->stg;
	j->stg = head;
	j->sstg = NULL;
	for (int i = 0; i < KJ_BUCKETS; i++) {
		struct kj_ent *e = j->shash[i], *n;
		for (; e; e = n) {
			struct kj_ent *c = kj_find(j, e->blk);
			n = e->next;
			if (!c) {
				e->next = j->hash[e->blk % KJ_BUCKETS];
				j->hash[e->blk % KJ_BUCKETS] = e;
				j->npages++;
				continue;
			}
			for (int s = 0; s < 8; s++)
				if ((e->mask & (1u << s)) && !(c->mask & (1u << s))) {
					memcpy(c->data + s * KJ_SECT, e->data + s * KJ_SECT, KJ_SECT);
					c->mask |= 1u << s;
				}
			kj_ord_merge(c, e);
			kfree(e->data);
			kfree(e);
		}
		j->shash[i] = NULL;
	}
	j->snpages = 0;
}

/* Under the volume lock, the I/O is not running: a finished sealed transaction is released. */
static void kj_reap(struct kshim_jnl *j)
{
	if (__atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) != KJ_S_DONE)
		return;
	if (j->r_applied) {
		/* The I/O put the retained pages in place before it committed the sealed ones (whatever became of those). */
		kj_free_retained(j);
		j->aux_done = j->raux;
		j->checkpoints++;
		j->r_applied = 0;
	}
	if (!j->serr) {
		j->commits++;
		j->committed_pages += j->snpages;
		if (j->snpages > j->max_tx)
			j->max_tx = j->snpages;
		if (j->sretain) {
			/*
			 * Durable in a slot area, not in place: the sealed pages (which carry the older retained ones too) become the
			 * retained transaction.  The frees it covers count as committed only when it is in place (aux_done, kj_checkpoint):
			 * a cluster freed here must not receive file data while replay could still write old metadata over it.
			 */
			kj_free_retained(j);
			memcpy(j->rhash, j->shash, sizeof(j->rhash));
			memset(j->shash, 0, sizeof(j->shash));
			j->rnpages = j->snpages;
			j->snpages = 0;
			j->rarea = j->sarea;
			j->rusn_new = j->susn_new;
			j->raux = j->saux;
			j->retained_commits++;
		} else {
			j->aux_done = j->saux;
			kj_free_sealed(j);
		}
		kj_free_list(&j->sstg);
	} else {
		kj_merge_back(j);
	}
	__atomic_store_n(&j->sstate, KJ_S_NONE, __ATOMIC_RELEASE);
}

/* The I/O of the sealed transaction has ended and a finished one is released; the retained pages stay where they are. */
static void kj_wait_reap(struct kshim_jnl *j)
{
	kj_wait_io(j);
	kj_reap(j);
}

/* Volume lock held, no journal I/O in flight: the in-place pass uses the bitmap locations the core gave last. */
static void kj_bm_take(struct kshim_jnl *j)
{
	if (j->npbm > 0)
		memcpy(j->bm, j->pbm, (size_t)j->npbm * sizeof(j->bm[0]));
	j->nbm = j->npbm;
}

void kshim_jnl_set_bitmaps(struct block_device *b, const struct kj_brange *r, int n)
{
	struct kshim_jnl *j = b->jnl;
	if (!j)
		return;
	if (n > KJ_BM_MAX)
		n = -1;
	if (n > 0)
		memcpy(j->pbm, r, (size_t)n * sizeof(j->pbm[0]));
	j->npbm = n;
}

/* Everything committed is in place when this returns (the journal I/O ended, retained pages written) unless a write failed. */
static void kj_settle(struct kshim_jnl *j)
{
	kj_wait_reap(j);
	kj_bm_take(j);
	kj_checkpoint(j);
}

/* Any sector of [off, off+len) held by the entries of @hash. */
static int kj_holds_h(struct kj_ent **hash, u64 off, u64 len)
{
	for (u64 s = off / KJ_SECT * KJ_SECT; s < off + len; s += KJ_SECT) {
		struct kj_ent *e;
		for (e = hash[(s / KJ_PAGE) % KJ_BUCKETS]; e && e->blk != s / KJ_PAGE; e = e->next)
			;
		if (!e) {
			s = (s / KJ_PAGE + 1) * KJ_PAGE - KJ_SECT;	/* next page */
			continue;
		}
		if (e->mask & (1u << ((s % KJ_PAGE) / KJ_SECT)))
			return 1;
	}
	return 0;
}

static void kj_drop_all(struct kshim_jnl *j)
{
	for (int i = 0; i < KJ_BUCKETS; i++) {
		struct kj_ent *e = j->hash[i], *n;
		for (; e; e = n) {
			n = e->next;
			kfree(e->data);
			kfree(e);
		}
		j->hash[i] = NULL;
	}
	j->npages = 0;
	kj_free_list(&j->stg);
	j->nstg = 0;
	j->nstg_pages = 0;
	kj_period_end(j);
}

/*
 * Clean restart pages and the journal (see kj_rstr_fill).  INVARIANT: a header of ours that may need acting on (any header page
 * that is not retired) and our mark are on the medium only while both restart pages read as 0xff (their first 4 bytes, all that
 * ngj_recover and the boot loader look at); our clean pages are on the medium only while the header page is retired and the mark
 * is gone.  So ngj_recover, which takes OUR clean page (compared byte for byte) as it takes 0xff, can never skip a replay by it:
 * whenever such a page is there, there is nothing to replay.
 *
 * The write order keeps every state a power cut can leave one that the readers accept, given that the device writes one sector
 * (the logical sector the journal already uses, kj_unit: 512 bytes on a 512e disk) whole or not at all.  ngj_recover and the
 * boot loader read the first 4 bytes of each page: 0xff or (ngj_recover) our whole page.  The core's restart-page scan
 * (ntfs_check_logfile) reads $LogFile offsets 0, 512, 1024, 2048, 4096, 8192, ...: an empty record (0xffffffff) or a valid
 * restart page at each, the log empty if all are empty; a record that is neither, followed by an empty one, ends the scan
 * without a restart page, and the log is then not usable.  Our page has an empty record at 512, 1024 and 2048 (kj_rstr_fill),
 * so in page 0 only offset 0 can be a problem, and in page 1 only its first sector is read.  A page goes out in two steps, its
 * first sector last: "put" = the sectors after the first, flush, then the first sector, flush (one write and flush when the
 * sector is the page); "drop" = the first sector to 0xff, flush.  Neither leaves a page whose first sector is written without
 * the rest of it.
 *
 * kj_rstr_write, after the retired header page and the cleared mark are flushed (kshim_jnl_retire): put page 1, put page 0.
 * kj_rstr_clear, before the mark or any header: drop page 0, drop page 1.
 * kshim_jnl_rstr_drop, when the journal does not start after the remount (metadata would go in place): the same as kj_rstr_clear;
 * if it fails, the session stays read-only (ngc_mount).
 *
 *   page 0 first sector   page 1 first sector    core scan          ngj_recover / boot loader
 *   0xff                  0xff                   empty log          0xff: nothing of another system's
 *   0xff                  ours (whole page 1)    page 1 valid       0xff + our page
 *   ours (whole page 0)   ours                   page 0 valid       our pages
 * (the sectors after a first sector that is 0xff: ours, 0xff, or a mix; no scan reads them as anything but empty).
 * A flush that fails ends the clean pages for the session (rstr_ok); what is on the medium then is one of these states.
 */
static int kj_rstr_dev(struct kshim_jnl *j, u64 page, u64 *dev)
{
	return kj_page_dev(j->ext, j->next, page, dev);
}

static int kj_rstr_put(struct block_device *b, u64 dev, u8 *buf, unsigned int u)
{
	if (u < KJ_PAGE && (kj_dev_write(b, dev + u, buf + u, KJ_PAGE - u) || kj_dev_flush(b)))
		return -EIO;
	return kj_dev_write(b, dev, buf, u < KJ_PAGE ? u : KJ_PAGE) || kj_dev_flush(b) ? -EIO : 0;
}

static void kj_rstr_write(struct block_device *b, struct kshim_jnl *j)
{
	unsigned int u = kj_unit(b);
	u64 d0, d1;
	if (!j->rstr_ok || !j->lf_size || kj_rstr_dev(j, 0, &d0) || kj_rstr_dev(j, 1, &d1))
		return;
	kj_rstr_fill(j->hdrpage, j->serial, j->lf_size);
	j->rstr_on = 1;
	if (kj_rstr_put(b, d1, j->hdrpage, u) || kj_rstr_put(b, d0, j->hdrpage, u)) {
		j->rstr_ok = 0;
		printk(KERN_WARNING "journal: clean restart pages not written (device error); none for the rest of this session\n");
	}
}

static int kj_rstr_clear(struct block_device *b, struct kshim_jnl *j)
{
	unsigned int u = kj_unit(b);
	u64 d0, d1;
	if (!j->rstr_on)
		return 0;
	if (kj_rstr_dev(j, 0, &d0) || kj_rstr_dev(j, 1, &d1))
		return -EIO;
	memset(j->hdrpage, 0xff, u);
	if (kj_dev_write(b, d0, j->hdrpage, u) || kj_dev_flush(b) || kj_dev_write(b, d1, j->hdrpage, u) || kj_dev_flush(b))
		return -EIO;
	j->rstr_on = 0;
	return 0;
}

/* One step of kshim_jnl_rstr_drop: the first sector of a page to 0xff, flush.  @op numbers the write; op + 1 is its flush. */
static int kj_rstr_drop_one(struct block_device *b, u64 dev, u8 *ff, unsigned int u, unsigned long op)
{
#if DBG
	if (kshim_jnl_drop_fail == op)
		return -EIO;	/* the write reports a failure and did not reach the medium */
#endif
	if (kj_dev_write(b, dev, ff, u))
		return -EIO;
#if DBG
	if (kshim_jnl_drop_fail == op + 1)
		return -EIO;	/* the flush reports a failure; the write may be on the medium */
#endif
	return kj_dev_flush(b) ? -EIO : 0;
}

/*
 * The journal did not start after the remount (kshim_jnl_activate or the sync before it failed): the session would write metadata in
 * place with no header of ours, while our clean restart pages, which say "closed cleanly, nothing to replay", are still on the medium
 * (the mount took them as an empty log, ngj_recover).  Drop them as kj_rstr_clear does, in the same order with the same flushes: page
 * 0's first sector to 0xff, flush, then page 1's, flush.  Every state this leaves is one of the table above kj_rstr_dev, and at the
 * end both pages read as 0xff, as after a clear.  Not 0: the pages may still be there, and the caller keeps the volume read-only.
 */
int kshim_jnl_rstr_drop(struct block_device *b, const struct kj_ext *ext, int next)
{
	unsigned int u = kj_unit(b);
	u64 d0, d1;
	u8 *ff;
	int err;
	if (kj_page_dev(ext, next, 0, &d0) || kj_page_dev(ext, next, 1, &d1))
		return -EIO;
	ff = kmalloc(u, GFP_KERNEL);
	if (!ff)
		return -ENOMEM;
	memset(ff, 0xff, u);
	err = kj_rstr_drop_one(b, d0, ff, u, 1) || kj_rstr_drop_one(b, d1, ff, u, 3) ? -EIO : 0;
	kfree(ff);
	return err;
}

static int kj_hdr_write(struct block_device *b, struct kshim_jnl *j, u32 state, u32 npages, u32 ndesc,
		u32 pcrc, int flush, u16 usn_new)
{
	struct kj_hdr *h = (struct kj_hdr *)j->hdrpage;
	int ret = state == KJ_ST_COMMITTED && j->cur_area >= 0;	/* a retained transaction: slot area cur_area */
	u64 dev;
	if (j->readonly)
		return -EROFS;
	/* No header while our clean restart pages may be there (the invariant above). */
	if (kj_rstr_clear(b, j))
		return -EIO;
	if (j->errors && state == KJ_ST_ACTIVE)
		state = KJ_ST_ERRORS;
	memset(j->hdrpage, 0, KJ_PAGE);
	memcpy(h->magic, KJ_MAGIC, 8);
	h->version = ret ? KJ_VERSION_AREA : KJ_VERSION;
	h->state = state;
	h->seq = j->seq;
	h->npages = npages;
	h->ndesc = ndesc;
	h->payload_crc = pcrc;
	h->serial_lo = (u32)j->serial;
	h->serial_hi = (u32)(j->serial >> 32);
	h->page_size = KJ_PAGE;
	h->hwm = j->hwm;
	h->vol_usn_old = j->vol_usn;
	h->vol_usn_new = usn_new;
	h->flags = (j->errors ? KJ_FL_ERRORS : 0) | (j->keep ? KJ_FL_KEEP : 0) | (ret && j->cur_area ? KJ_FL_AREA1 : 0);
	/* ERRORS and UNJOURNALED ask for a repair whatever happened since: never conditional on the mark. */
	if (j->mark_on && (state == KJ_ST_COMMITTED || state == KJ_ST_ACTIVE))
		h->flags |= KJ_FL_MARK;
	h->hdr_crc = kj_crc32(0, h, offsetof(struct kj_hdr, hdr_crc));
	if (state == KJ_ST_COMMITTED && j->hx_on) {
		/* the stages of this transaction (kj_stage_slots), none of its rounds done yet */
		j->hx.seq = h->seq;
		j->hx.done = 0;
		j->hx.xcrc = kj_crc32(0, &j->hx, offsetof(struct kj_hdrx, xcrc));
		memcpy(j->hdrpage + KJ_HDRX_OFF, &j->hx, sizeof(j->hx));
		j->chdr = *h;
	} else if (state != KJ_ST_COMMITTED) {
		j->hx_on = 0;
	}
	/*
	 * A COMMITTED header that has to be durable goes out with FUA when the device honours it: durable when it
	 * completes, no flush after it.  (What the header needs to be durable before it, the slots and the file
	 * data, is the caller's: kj_tx_commit.  Other headers keep their flush.)
	 */
	if (flush && state == KJ_ST_COMMITTED && b->kshim_fua) {
		if (kj_page_dev(j->ext, j->next, KJ_HDR_PAGE, &dev) || kj_dev_write_fua(b, dev, j->hdrpage, KJ_PAGE))
			return -EIO;
		j->retired = 0;
		return 0;
	}
	if (kj_page_dev(j->ext, j->next, KJ_HDR_PAGE, &dev) || kj_dev_write(b, dev, j->hdrpage, KJ_PAGE))
		return -EIO;
	j->retired = 0;
	if (flush && kj_dev_flush(b))
		return -EIO;
	return 0;
}

/* The mark page (KJ_MARK_PAGE) as the mark (@set) or retired, from the header page buffer (free between header writes). */
static int kj_mark_write(struct block_device *b, struct kshim_jnl *j, int set, int fua)
{
	u64 dev;
	/* No mark while our clean restart pages may be there (the invariant above kj_rstr_dev). */
	if (set && kj_rstr_clear(b, j))
		return -EIO;
	kj_mark_fill(j->hdrpage, j->serial, set);
	if (kj_page_dev(j->ext, j->next, KJ_MARK_PAGE, &dev))
		return -EIO;
	return (fua ? kj_dev_write_fua(b, dev, j->hdrpage, KJ_PAGE) : kj_dev_write(b, dev, j->hdrpage, KJ_PAGE)) ? -EIO : 0;
}

/*
 * The volume is clean on disk (VOLUME_IS_DIRTY cleared and committed, nothing held): the header page
 * goes back to 0xff, so no later mount acts on a header older than what another driver may write
 * next.  The next commit writes a header again before anything goes in place.  The mark goes in the
 * same window: whichever of the two a power cut keeps, the next mount finds nothing to replay, and a
 * mark left behind is cleared by its write pass (a marked header without the mark is not acted on).
 */
int kshim_jnl_retire(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	u64 dev;
	if (!j || j->readonly)
		return 0;
	kj_settle(j);
	if (j->retired || j->npages || j->snpages || j->rnpages || j->degraded || j->errors || j->failed)
		return 0;
	if (j->keep) {
		/*
		 * Dirty on request (a check was asked for): the header with KJ_FL_KEEP stays, but nothing is left to replay, so it is
		 * written again without KJ_FL_MARK and the mark goes, in one window.  Whichever part a power cut keeps, the next mount
		 * finds an ACTIVE header (acted on as before, or not at all) and the dirty flag in $Volume either way.
		 */
		if (!j->mark_on)
			return 0;
		j->mark_on = 0;
		if (kj_hdr_write(b, j, KJ_ST_ACTIVE, 0, 0, 0, 0, j->vol_usn) || kj_mark_write(b, j, 0, 0) || kj_dev_flush(b))
			return -EIO;
		return 0;
	}
	j->mark_on = 0;	/* from here on not known to be there: the next COMMITTED header writes it again first */
	{
		/* The stamp of this clean close: $Volume's number as it is on the device now (nothing is held). */
		u16 usn;
		int stamp = !kj_read_vol_usn(b, j->vol_rec_off, &usn, j->hdrpage);
		memset(j->hdrpage, 0xff, KJ_PAGE);
		if (stamp)
			kj_clean_fill(j->hdrpage, j->serial, usn);
	}
	if (kj_page_dev(j->ext, j->next, KJ_HDR_PAGE, &dev) || kj_dev_write(b, dev, j->hdrpage, KJ_PAGE) ||
	    kj_mark_write(b, j, 0, 0) || kj_dev_flush(b))
		return -EIO;
	j->retired = 1;
	/*
	 * Only now, with the retired header and the cleared mark durable, the clean restart pages: another system then finds a clean
	 * log it can mount read-only (and write without marking the volume dirty).  Their failure does not undo the retire.
	 */
	kj_rstr_write(b, j);
	return 0;
}

int kshim_jnl_activate(struct block_device *b, const struct kj_ext *ext, int next, u64 lf_pages, u64 lf_size,
		u64 serial, u64 seq, u64 vol_rec_off)
{
	struct kshim_jnl *j;
	int err;
	/* A read-only replay overlay is not a journal: a session on it would capture every write and commit none. */
	if (b->jnl)
		return b->jnl->readonly ? -EROFS : 0;
	if (lf_pages < 64)
		return -ENOSPC;
	j = kzalloc(sizeof(*j), GFP_KERNEL);
	if (!j)
		return -ENOMEM;
	j->ext = kmalloc_array(next, sizeof(*ext), GFP_KERNEL);
	j->hdrpage = kmalloc(KJ_PAGE, GFP_KERNEL);
	j->sdbuf = kmalloc(KJ_PAGE, GFP_KERNEL);
	if (!j->ext || !j->hdrpage || !j->sdbuf) {
		kfree(j->ext);
		kfree(j->hdrpage);
		kfree(j->sdbuf);
		kfree(j);
		return -ENOMEM;
	}
	memcpy(j->ext, ext, next * sizeof(*ext));
	ngos_ev_init(&j->idle, 0, 1);
	j->bdev = b;
	j->next = next;
	j->lf_pages = lf_pages;
	j->serial = serial;
	j->seq = seq;
	j->vol_rec_off = vol_rec_off;
	/*
	 * Clean restart pages: the activation's retire writes them (the volume is clean at activation).  What pages 0 and 1 hold
	 * before is not known here (the core emptied the log, but this does not rely on it): the first header clears them anyway.
	 */
	j->lf_size = lf_size;
	j->rstr_ok = 1;
	j->rstr_on = 1;
	j->nbm = j->npbm = -1;	/* bitmap locations not known until the core gives them */
	j->mrec_gen = 1;
	j->mresv_rel = S64_MAX;
	while (kj_slot_page(j->capacity) < lf_pages)
		j->capacity++;
	/* Two slot areas must fit in $LogFile for retained transactions. */
	j->ret_ok = j->capacity >= KJ_AREA_BASE + 2 * KJ_AREA_SLOTS;
	/*
	 * The volume is clean at activation (recovery cleared the dirty flag, or the mount refused a dirty
	 * one), so no header is left on the medium: the first commit writes one.
	 */
	err = kj_read_vol_usn(b, vol_rec_off, &j->vol_usn, j->hdrpage);
	if (!err) {
		b->jnl = j;
		if (kshim_jnl_retire(b))
			printk(KERN_ERR "journal: could not retire the header at mount; the flusher tries again\n");
		b->jnl = NULL;
	}
	if (err) {
		kfree(j->ext);
		kfree(j->hdrpage);
		kfree(j->sdbuf);
		kfree(j);
		return err;
	}
	b->jnl = j;
	kshim_home_all(b);	/* nothing seen of the medium before holds across a change of how it is written */
	printk(KERN_WARNING "journal: active, %llu slots in $LogFile (%llu pages), seq %llu\n",
	       (unsigned long long)j->capacity, (unsigned long long)lf_pages, (unsigned long long)seq);
	return 0;
}

void kshim_jnl_deactivate(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (!j)
		return;
	kj_settle(j);
	kj_free_sealed(j);
	kj_free_retained(j);
	kj_drop_all(j);
	kj_free_list(&j->sstg);
	kj_hpool_trim(j, 0);
	b->jnl = NULL;
	kshim_home_all(b);
	for (int i = 0; i < KJ_BMC_N; i++)
		kfree(j->bmc[i].data);
	kfree(j->ext);
	kfree(j->hdrpage);
	kfree(j->sdbuf);
	kfree(j);
}

/* Pages of the live overlay: what the next commit would write. */
unsigned long kshim_jnl_pending(struct block_device *b)
{
	/* the stage pages go into the journal with the transaction (kj_stage_slots): they count for its size */
	return b->jnl ? b->jnl->npages + b->jnl->nstg_pages : 0;
}

/* At most what the next commit would hold with what its writeback adds (kj_will_hold). */
unsigned long kshim_jnl_will_hold(struct block_device *b)
{
	return b->jnl ? kj_will_hold(b, b->jnl) : 0;
}

/* Live and sealed pages: changes that are not in place yet. */
unsigned long kshim_jnl_unsettled(struct block_device *b)
{
	return b->jnl ? b->jnl->npages + b->jnl->snpages : 0;
}

/* Pages that are durable in the journal and not in place yet (nothing to commit for them, a checkpoint is due). */
unsigned long kshim_jnl_retained(struct block_device *b)
{
	return b->jnl ? b->jnl->rnpages : 0;
}

/* Waits until no journal I/O is in flight, releases a finished sealed transaction and puts retained pages in place. */
void kshim_jnl_settle(struct block_device *b)
{
	if (b->jnl)
		kj_settle(b->jnl);
}

/* Waits for the journal I/O in flight to end, without releasing anything (the medium goes away, the writes stop). */
void kshim_jnl_quiesce(struct block_device *b)
{
	if (b->jnl)
		kj_wait_io(b->jnl);
}

/* The caller's value at the last complete commit (see kshim_jnl_commit's @aux). */
u64 kshim_jnl_aux_done(struct block_device *b)
{
	return b->jnl ? b->jnl->aux_done : 0;
}

void kshim_jnl_set_aux(struct block_device *b, u64 aux)
{
	if (b->jnl)
		b->jnl->aux_done = aux;
}

/* Holds a metadata write in the overlay; -ENOMEM means the caller writes in place. */
int kshim_jnl_capture(struct block_device *b, u64 off, const u8 *buf, size_t len)
{
	struct kshim_jnl *j = b->jnl;
	unsigned int us = kj_unit(b);
	u8 *usec = NULL;	/* a device sector larger than KJ_SECT, read for the part of it the write does not cover */
	int err = 0;
#if DBG
	if (j->capture_fault && j->strict) {
		if (j->capture_fault++ == 1)
			printk(KERN_ERR "journal: no memory for overlay pages until the resize ends (injected)\n");
		return -ENOMEM;
	}
#endif
	if (j->degraded)
		return -ENOMEM;
	if (kj_in_area(j, off, len)) {
		if (j->dropped++ < 4)
			printk(KERN_ERR "journal: dropped a write into the journal area at %llu len %zu\n",
			       (unsigned long long)off, len);
		return 0;
	}
	while (len) {
		u64 blk = off / KJ_PAGE;
		size_t in = off % KJ_PAGE, n = min_t(size_t, len, KJ_PAGE - in);
		struct kj_ent *e = kj_find(j, blk);
		if (!e) {
			e = kzalloc(sizeof(*e), GFP_NOFS);
			if (e)
				e->data = kzalloc(KJ_PAGE, GFP_NOFS);
			if (!e || !e->data) {
				kfree(e);
				err = -ENOMEM;
				goto out;
			}
			e->blk = blk;
			e->next = j->hash[blk % KJ_BUCKETS];
			j->hash[blk % KJ_BUCKETS] = e;
			j->npages++;
			kj_hint_take(j, e);
		}
		/*
		 * A partial sector not held yet starts from the sealed copy (the device may not have it yet),
		 * else from the device copy; bits change only after that.  The sector is the device's (kj_unit):
		 * on a disk with 4 KiB sectors what the write does not cover of its page is filled the same way.
		 */
		for (size_t u = in / us * us; u < in + n; u += us) {
			u8 g = kj_units(b, (u8)(1u << (u / KJ_SECT)));
			struct kj_ent *se;
			int have = 0;
			if ((e->mask & g) == g || (u >= in && u + us <= in + n))
				continue;
			se = kj_find_s(j, blk);
			for (size_t s = u; s < u + us && !err; s += KJ_SECT) {
				if ((e->mask & (1u << (s / KJ_SECT))) || (s >= in && s + KJ_SECT <= in + n))
					continue;
				if (se && (se->mask & (1u << (s / KJ_SECT)))) {
					memcpy(e->data + s, se->data + s, KJ_SECT);
				} else if (us == KJ_SECT) {
					if (kj_dev_read(b, blk * KJ_PAGE + s, e->data + s, KJ_SECT))
						err = -EIO;
				} else {
					if (!usec)
						usec = kmalloc(us, GFP_NOFS);
					if (!usec)
						err = -ENOMEM;
					else if (!have && kj_dev_read(b, blk * KJ_PAGE + u, usec, us))
						err = -EIO;
					else
						memcpy(e->data + s, usec + (s - u), KJ_SECT);
					have = 1;
				}
			}
			if (err)
				goto out;
		}
		memcpy(e->data + in, buf, n);
		{
			u8 m = 0;
			for (size_t s = in / KJ_SECT * KJ_SECT; s < in + n; s += KJ_SECT)
				m |= (u8)(1u << (s / KJ_SECT));
			e->mask |= kj_units(b, m);
		}
		off += n;
		buf += n;
		len -= n;
	}
out:
	kfree(usec);
	return err;
}

/* True when the overlay holds any sector of [off, off+len): a write there must go through kshim_dev_rw. */
int kshim_jnl_holds(struct block_device *b, u64 off, u64 len)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || (!j->npages && !j->snpages && !j->rnpages) || !len)
		return 0;
	return (j->npages && kj_holds_h(j->hash, off, len)) || (j->snpages && kj_holds_h(j->shash, off, len)) ||
	       (j->rnpages && kj_holds_h(j->rhash, off, len));
}

/*
 * Writes to the volume's place on the medium (kshim_jnl.h).  The count only grows; a page's slot holds the count of the last
 * write that touched a page hashing to it, stored before the write is sent (and, by kshim_dev_rw, once more after it ended),
 * so a reader of the slot that finds it at or below its @since knows that no write to the page was sent since.  The in-place
 * passes of the journal run under the volume lock or as the I/O of a sealed transaction (kshim_jnl_busy), so a caller that
 * holds the lock and finds no I/O in flight sees all of theirs; file data written outside the lock is marked before and after.
 * A slot is only ever raised (kshim_home_raise): file data is marked without the volume lock, so a writer that took its count
 * earlier can store it after a later writer stored a higher one into the same slot (two pages that hash alike), and a plain
 * store would then hide the later write from every reader whose @since lies between the two.
 */
static void kshim_home_raise(unsigned long long *slot, u64 g)
{
	u64 o = __atomic_load_n(slot, __ATOMIC_SEQ_CST);
	while (o < g && !__atomic_compare_exchange_n(slot, &o, g, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
		;
}

void kshim_home_all(struct block_device *b)
{
	u64 g = __atomic_add_fetch(&b->kshim_home_gen, 1, __ATOMIC_SEQ_CST);
	kshim_home_raise(&b->kshim_home_wide, g);
}

void kshim_home_mark(struct block_device *b, u64 off, u64 len)
{
	unsigned long long *pg = b->kshim_home_pg;
	u64 g, p, e;
	if (!len)
		return;
	if (!pg) {
		kshim_home_all(b);
		return;
	}
	g = __atomic_add_fetch(&b->kshim_home_gen, 1, __ATOMIC_SEQ_CST);
	e = (off + len - 1) / KJ_PAGE;
	if (e - off / KJ_PAGE >= KSHIM_HOME_N) {
		kshim_home_raise(&b->kshim_home_wide, g);
		return;
	}
	for (p = off / KJ_PAGE; p <= e; p++)
		kshim_home_raise(&pg[p % KSHIM_HOME_N], g);
}

u64 kshim_home_now(struct block_device *b)
{
	return __atomic_load_n(&b->kshim_home_gen, __ATOMIC_SEQ_CST);
}

int kshim_home_changed(struct block_device *b, u64 off, u64 len, u64 since)
{
	unsigned long long *pg = b->kshim_home_pg;
	u64 p, e;
	if (!pg || !len || __atomic_load_n(&b->kshim_home_wide, __ATOMIC_SEQ_CST) > since)
		return 1;
	e = (off + len - 1) / KJ_PAGE;
	if (e - off / KJ_PAGE >= KSHIM_HOME_N)
		return 1;
	for (p = off / KJ_PAGE; p <= e; p++)
		if (__atomic_load_n(&pg[p % KSHIM_HOME_N], __ATOMIC_SEQ_CST) > since)
			return 1;
	return 0;
}

int kshim_jnl_retained_copy(struct block_device *b, u64 off, u32 len, u8 *buf)
{
	struct kshim_jnl *j = b->jnl;
	u32 held = 0, all = len / KJ_SECT;
	/* Nothing sealed (running or finished and not released): the next checkpoint writes the retained pages, as they are now. */
	if (!j || !len || j->snpages || __atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) != KJ_S_NONE ||
	    (off % KJ_SECT) || (len % KJ_SECT))
		return -ENOENT;
	if (!j->rnpages)
		return 1;
	while (len) {
		u64 blk = off / KJ_PAGE;
		u32 in = (u32)(off % KJ_PAGE), n = min_t(u32, len, KJ_PAGE - in);
		struct kj_ent *e = kj_find_in(j->rhash, blk);
		for (u32 s = in; s < in + n; s += KJ_SECT)
			held += e && (e->mask & (1u << (s / KJ_SECT)));
		if (e)
			memcpy(buf, e->data + in, n);
		off += n;
		buf += n;
		len -= n;
	}
	return held == all ? 0 : held ? -ENOENT : 1;
}

/* to_overlay 0: copy held sectors over a buffer read from the device; 1: update held sectors from a direct write. */
void kshim_jnl_patch(struct block_device *b, int to_overlay, u64 off, u8 *buf, size_t len)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || (!j->npages && !j->snpages && !j->rnpages))
		return;
	/*
	 * A direct write over sectors that are durable in the journal but not in place: they go in place first, so that a replay
	 * of the journal can never put older bytes over this write.  (File data and metadata share no sectors unless a cluster
	 * changed owner, which ngc_before_alloc settles first; this is the guard for the rest.)
	 */
	if (to_overlay && j->rnpages && kj_holds_h(j->rhash, off, len))
		kj_settle(j);
	/* A sealed entry is read by the journal I/O until it ends: a write over one of its sectors waits for that. */
	if (to_overlay && j->snpages && __atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING &&
	    kj_holds_h(j->shash, off, len))
		kj_wait_io(j);
	while (len) {
		u64 blk = off / KJ_PAGE;
		size_t in = off % KJ_PAGE, n = min_t(size_t, len, KJ_PAGE - in);
		/* Retained first, then the sealed, then the live overlay, which is newest. */
		struct kj_ent *es[3] = { j->rnpages ? kj_find_in(j->rhash, blk) : NULL,
					 j->snpages ? kj_find_in(j->shash, blk) : NULL,
					 j->npages ? kj_find(j, blk) : NULL };
		for (int k = 0; k < 3; k++) {
			struct kj_ent *e = es[k];
			if (!e)
				continue;
			for (size_t s = in / KJ_SECT * KJ_SECT; s < in + n; s += KJ_SECT) {
				size_t a, z;
				if (!(e->mask & (1u << (s / KJ_SECT))))
					continue;
				a = max_t(size_t, s, in);
				z = min_t(size_t, s + KJ_SECT, in + n);
				if (to_overlay)
					memcpy(e->data + a, buf + (a - in), z - a);
				else
					memcpy(buf + (a - in), e->data + a, z - a);
			}
		}
		off += n;
		buf += n;
		len -= n;
	}
}

static int cmp_ent(const void *a, const void *b)
{
	u64 x = (*(struct kj_ent *const *)a)->blk, y = (*(struct kj_ent *const *)b)->blk;
	return x < y ? -1 : x > y;
}

/*
 * Writes of the journal I/O gathered into requests of up to KJ_BATCH bytes (an ATA command's maximum) to consecutive device
 * offsets, and sent KJ_SEGS requests at a time, all in flight together (a pass of several runs, such as the in-place pass
 * over scattered metadata pages, takes the time of its slowest request, not the sum).  Nothing in a pass depends on the
 * order its requests complete: every pass is followed by a device flush, and the caller waits for the whole pass first.
 * buf NULL: one request per call, one by one (no memory).
 */
#define KJ_BATCH (128 * 1024)
#define KJ_BATCH_BUF (512 * 1024)
#define KJ_SEGS 8
struct kj_batch {
	struct block_device *b;
	u8 *buf;
	size_t cap;			/* bytes of buf */
	size_t used;			/* bytes of buf filled by the segments */
	unsigned int nseg;
	struct { u64 dev; size_t off, len; } seg[KJ_SEGS];
	int err;
	int fua;			/* the transfers go out with FUA (the device honours it) */
};

static void kj_batch_init(struct kj_batch *w, struct block_device *b, unsigned long pages)
{
	size_t want = (size_t)pages * KJ_PAGE, cap = want < KJ_BATCH_BUF ? want : KJ_BATCH_BUF;
	memset(w, 0, sizeof(*w));
	w->b = b;
	if (cap < KJ_BATCH)
		cap = KJ_BATCH;
	w->buf = kmalloc(cap, GFP_NOFS);
	w->cap = w->buf ? cap : 0;
}

static void kj_batch_flush(struct kj_batch *w)
{
	if (w->nseg && !w->err) {
		struct ngos_iov iov[KJ_SEGS];
		for (unsigned int i = 0; i < w->nseg; i++) {
			iov[i].off = w->seg[i].dev;
			iov[i].buf = w->buf + w->seg[i].off;
			iov[i].len = (unsigned int)w->seg[i].len;
		}
		if (w->b->kshim_gone || w->b->kshim_frozen ||
		    ngos_dev_write_v_pool(w->b->osdev, iov, w->nseg, w->fua))
			w->err = -EIO;
	}
	w->nseg = 0;
	w->used = 0;
}

static void kj_batch_add(struct kj_batch *w, u64 dev, const void *data, size_t len)
{
	if (w->err)
		return;
	if (!w->buf) {
		if (w->fua ? kj_dev_write_fua(w->b, dev, (void *)data, (unsigned int)len) : kj_dev_write(w->b, dev, (void *)data, (unsigned int)len))
			w->err = -EIO;
		return;
	}
	if (w->nseg && w->seg[w->nseg - 1].dev + w->seg[w->nseg - 1].len == dev &&
	    w->seg[w->nseg - 1].len + len <= KJ_BATCH && w->used + len <= w->cap) {
		memcpy(w->buf + w->used, data, len);
		w->seg[w->nseg - 1].len += len;
		w->used += len;
		return;
	}
	if (w->nseg == KJ_SEGS || w->used + len > w->cap)
		kj_batch_flush(w);
	if (w->err)
		return;
	w->seg[w->nseg].dev = dev;
	w->seg[w->nseg].off = w->used;
	w->seg[w->nseg].len = len;
	w->nseg++;
	memcpy(w->buf + w->used, data, len);
	w->used += len;
}

/*
 * The sectors of @mask of @e, adjacent ones in one transfer.  Whole device sectors (kj_units): a 512-byte part of a 4 KiB
 * sector goes with the rest of that sector, which the overlay holds whole (kshim_jnl_capture).
 */
static void kj_apply_ent_m(struct kj_batch *w, struct kj_ent *e, u8 mask)
{
	u64 base = e->blk * KJ_PAGE;
	mask = kj_units(w->b, mask) & e->mask;
	kshim_home_mark(w->b, base, KJ_PAGE);	/* the volume's place changes: before anything of the page is sent */
	if (mask == 0xff) {
		kj_batch_add(w, base, e->data, KJ_PAGE);
		return;
	}
	for (int s = 0; s < 8; s++) {
		int z = s;
		if (!(mask & (1u << s)))
			continue;
		while (z + 1 < 8 && (mask & (1u << (z + 1))))
			z++;
		kj_batch_add(w, base + s * KJ_SECT, e->data + s * KJ_SECT, (z - s + 1) * KJ_SECT);
		s = z;
	}
}

static void kj_apply_ent(struct kj_batch *w, struct kj_ent *e)
{
	kj_apply_ent_m(w, e, e->mask);
}

/*
 * The sectors of @e that hold an MFT record which is not in use in the new image (a file deleted, the old target of a rename
 * over it): the in-place pass writes them last, after a device flush, so that a reader that does not replay the journal never
 * finds a directory entry whose record is already free.  Between the two parts such a reader sees the freed record still in
 * use and no longer named (an orphan for chkdsk), never a name without its file.  Found from the bytes alone (a record header:
 * "FILE", the flags and the allocated size lie in its first sector, which the update sequence fix-ups leave alone except for
 * its last two bytes); a page of another kind that looks like one only goes in place a flush later, which changes nothing
 * else.  The replay still installs every page whatever part of the pass reached the medium.
 */
static u8 kj_freed_records(const struct kj_ent *e)
{
	u8 late = 0;
	for (int s = 0; s < 8; s++) {
		const u8 *r = e->data + s * KJ_SECT;
		u32 alloc;
		int ns;
		if (!(e->mask & (1u << s)) || memcmp(r, "FILE", 4))
			continue;
		alloc = r[0x1c] | r[0x1d] << 8 | r[0x1e] << 16 | (u32)r[0x1f] << 24;
		if (alloc < 2 * KJ_SECT || alloc > KJ_PAGE || (alloc & (alloc - 1)) || s * KJ_SECT + alloc > KJ_PAGE)
			continue;
		ns = alloc / KJ_SECT;
		if (!(r[0x16] & 1))	/* MFT_RECORD_IN_USE clear */
			late |= (u8)(((1u << ns) - 1) << s);
		s += ns - 1;
	}
	return late & e->mask;
}

/*
 * Whether the record numbers in the headers of @e's MFT records can be trusted: they come from the medium and nothing checks
 * them on read.  The records of one page of $MFT have consecutive numbers when the page is one piece of the MFT (always at 4 KiB
 * clusters), so every record header in the page must give the same first number (its own number less its place in the page),
 * all with the same size, each at a multiple of its size.  A page without such headers, one that mixes pieces of the MFT (small
 * clusters, a fragmented MFT) or another kind of page answers "no": its records stay in part 3, as before this rule.
 */
static int kj_rec_numbers_agree(const struct kj_ent *e)
{
	u32 first = 0, size = 0;
	int have = 0;
	for (int s = 0; s < 8; s++) {
		const u8 *r = e->data + s * KJ_SECT;
		u32 alloc, no;
		u16 usa;
		int ns;
		if (!(e->mask & (1u << s)) || memcmp(r, "FILE", 4))
			continue;
		alloc = r[0x1c] | r[0x1d] << 8 | r[0x1e] << 16 | (u32)r[0x1f] << 24;
		if (alloc < 2 * KJ_SECT || alloc > KJ_PAGE || (alloc & (alloc - 1)) || s * KJ_SECT + alloc > KJ_PAGE)
			return 0;
		ns = alloc / KJ_SECT;
		usa = r[0x04] | r[0x05] << 8;
		if (usa < 0x30 || (s % ns))
			return 0;
		no = r[0x2c] | r[0x2d] << 8 | r[0x2e] << 16 | (u32)r[0x2f] << 24;
		if (no < (u32)(s / ns))
			return 0;
		if (!have) {
			first = no - (u32)(s / ns);
			size = alloc;
			have = 1;
		} else if (alloc != size || no - (u32)(s / ns) != first) {
			return 0;
		}
		s += ns - 1;
	}
	return have;
}

/*
 * Of the records kj_freed_records finds in @e, those part 3 of the pass must write after part 2: the ones a transaction that is
 * not in place yet freed (kshim_mresv_held; the free and the removal of the names that pointed to the record go in the same
 * pass, so the record waits for part 2).  Any other record whose image says "not in use" is not in use on the medium either: a
 * record formatted when the MFT grew, one whose free is in place already, one that lived and was freed inside the open
 * transaction (kshim_mresv_free does not hold it).  No name or attribute list on the medium points to it, so it goes with
 * part 2, and the pass saves a device flush when nothing else is left for part 3.  Every such record stays in part 3 when the
 * table cannot say: no journal (@j NULL), a free that was not noted (mresv_untracked; one that did not fit makes
 * kshim_mresv_held answer "held" for every record), a record header without the record's number (before NTFS 3.1), record
 * numbers that do not agree within the page (kj_rec_numbers_agree), and the system records 0 to 15, which are never freed.
 */
static u8 kj_late_records(struct block_device *b, struct kshim_jnl *j, const struct kj_ent *e)
{
	u8 late = kj_freed_records(e);
	if (!late || !j || j->readonly || __atomic_load_n(&j->mresv_untracked, __ATOMIC_RELAXED) || !kj_rec_numbers_agree(e))
		return late;
	for (int s = 0; s < 8; s++) {
		const u8 *r = e->data + s * KJ_SECT;
		u32 alloc, no;
		u16 usa;
		int ns;
		if (!(late & (1u << s)))
			continue;
		/* the first sector of a record kj_freed_records took: its header (the allocated size was checked there) */
		alloc = r[0x1c] | r[0x1d] << 8 | r[0x1e] << 16 | (u32)r[0x1f] << 24;
		ns = alloc / KJ_SECT;
		usa = r[0x04] | r[0x05] << 8;
		no = r[0x2c] | r[0x2d] << 8 | r[0x2e] << 16 | (u32)r[0x2f] << 24;
		if (usa >= 0x30 && no >= 16 && !kshim_mresv_held(b, no)) {
#if DBG || defined(KJ_P3_VERIFY)
			{
				/* checked build (and a verification build): the medium must not have this record in use */
				u8 *dev = kmalloc(KJ_SECT, GFP_NOFS);
				int wrong = 0;
				if (dev && !kj_dev_read(b, e->blk * KJ_PAGE + s * KJ_SECT, dev, KJ_SECT)) {
					j->p3_checked++;
					wrong = !memcmp(dev, "FILE", 4) && (dev[0x16] & 1);
				}
				kfree(dev);
				if (wrong) {
					j->p3_wrong++;
					printk(KERN_ERR "journal: MFT record %u is in use on the medium but was not held: it stays in part 3\n", no);
					j->p3_late++;
					s += ns - 1;
					continue;
				}
			}
#endif
			late &= (u8)~(((1u << ns) - 1) << s);
			j->p3_early++;
		} else {
			j->p3_late++;
		}
		s += ns - 1;
	}
	return late;
}

/* The sectors of page @blk that hold allocation bitmaps (@bm: kshim_jnl_set_bitmaps, @nbm runs). */
static u8 kj_bm_mask(const struct kj_brange *bm, int nbm, u64 blk)
{
	u64 p0 = blk * KJ_PAGE, p1 = p0 + KJ_PAGE;
	u8 m = 0;
	for (int i = 0; i < nbm; i++) {
		u64 a = max_t(u64, p0, bm[i].off), z = min_t(u64, p1, bm[i].off + bm[i].len);
		for (u64 s = a; s < z; s += KJ_SECT)
			m |= (u8)(1u << ((s - p0) / KJ_SECT));
	}
	return m;
}

/*
 * Part 1 of the in-place pass: into @buf (KJ_PAGE) what the medium holds of bitmap page @blk.  From struct kj_bmc while no write
 * to the volume's place touched the page since (kshim_home_changed counts a write by any path, the passes' own included), else
 * read, and the page read is remembered.  @j NULL (the replay at mount): always read.  Nonzero: the read failed.
 */
static int kj_bmc_read(struct block_device *b, struct kshim_jnl *j, u64 blk, u8 *buf)
{
	struct kj_bmc *c = NULL;
	u64 gen;
	for (int i = 0; j && i < KJ_BMC_N; i++)
		if (j->bmc[i].data && j->bmc[i].blk == blk)
			c = &j->bmc[i];
	if (c && !kshim_home_changed(b, blk * KJ_PAGE, KJ_PAGE, c->gen)) {
#if DBG
		/* checked builds: the copy must be what the medium holds; if not, say so and go on with the medium's */
		if (!kj_dev_read(b, blk * KJ_PAGE, buf, KJ_PAGE) && memcmp(buf, c->data, KJ_PAGE)) {
			printk(KERN_ERR "journal: remembered bitmap page %llu differs from the medium\n", (unsigned long long)blk);
			memcpy(c->data, buf, KJ_PAGE);
		}
#endif
		memcpy(buf, c->data, KJ_PAGE);
		j->bmc_hits++;
		return 0;
	}
	gen = kshim_home_now(b);	/* before the read: a write after it counts against what the read found */
	if (kj_dev_read(b, blk * KJ_PAGE, buf, KJ_PAGE))
		return -EIO;
	if (!j)
		return 0;
	j->bmc_reads++;
	if (!c) {
		c = &j->bmc[j->bmc_next++ % KJ_BMC_N];
		if (!c->data)
			c->data = kmalloc(KJ_PAGE, GFP_NOFS);
		if (!c->data)
			return 0;
	}
	memcpy(c->data, buf, KJ_PAGE);
	c->blk = blk;
	c->gen = gen;
	return 0;
}

/*
 * After an in-place pass that ended without error: in every sector of @v[i] (the bitmap pages of part 1, @bm[i] != 0) the medium
 * holds the transaction's image (part 1 wrote the bits it sets merged with the medium's, then part 4 the image where it clears
 * some; a sector neither grows nor shrinks only when the medium holds the image already); elsewhere in the page what it held.
 */
static void kj_bmc_passed(struct block_device *b, struct kshim_jnl *j, struct kj_ent **v, unsigned long n, const u8 *bm)
{
	u64 gen = kshim_home_now(b);	/* after the pass's writes ended: every one of them was counted before it was sent */
	for (unsigned long i = 0; i < n; i++)
		for (int k = 0; bm[i] && k < KJ_BMC_N; k++) {
			struct kj_bmc *c = &j->bmc[k];
			if (!c->data || c->blk != v[i]->blk)
				continue;
			/* a write over everything since the copy was taken (degrade, a lock holder, another medium): not known any more */
			if (__atomic_load_n(&b->kshim_home_wide, __ATOMIC_SEQ_CST) > c->gen) {
				kfree(c->data);
				c->data = NULL;
				continue;
			}
			for (int s = 0; s < 8; s++)
				if (v[i]->mask & (1u << s))
					memcpy(c->data + s * KJ_SECT, v[i]->data + s * KJ_SECT, KJ_SECT);
			c->gen = gen;
		}
}

/* A page's classes into the spare bytes of its descriptor (the replay orders by them), and back. */
static void kj_desc_order(struct kj_desc *d, const struct kj_ent *e)
{
	u16 g = 0;
	int lvl = -1;
	for (int s = 0; s < 8; s++) {
		u16 c = e->ord[s] == KJ_ORD_NEW ? KJ_DG_NEW : e->ord[s] == KJ_ORD_ALLOC ? KJ_DG_ALLOC :
			e->ord[s] == KJ_ORD_MOVE ? KJ_DG_MOVE : KJ_DG_REST;
		g |= (u16)(c << (2 * s));
		if (c == KJ_DG_MOVE && (lvl < 0 || e->lvl[s] < lvl))
			lvl = e->lvl[s];
	}
	d->grp[0] = (u8)g;
	d->grp[1] = (u8)(g >> 8);
	d->lvl = (u8)(lvl < 0 ? 0 : lvl > 255 ? 255 : lvl);
}

static void kj_desc_classes(struct kj_ent *e, const struct kj_desc *d)
{
	u16 g = d->grp[0] | (u16)d->grp[1] << 8;
	for (int s = 0; s < 8; s++) {
		u16 c = (g >> (2 * s)) & 3;
		e->ord[s] = c == KJ_DG_NEW ? KJ_ORD_NEW : c == KJ_DG_ALLOC ? KJ_ORD_ALLOC : c == KJ_DG_MOVE ? KJ_ORD_MOVE : KJ_ORD_NONE;
		e->lvl[s] = c == KJ_DG_MOVE ? d->lvl : 0;
	}
}

/*
 * In place, in block order (v sorted), adjacent pages in one transfer, in up to four parts with a device flush between them,
 * so that a reader that does not replay the journal (the boot loader, another system, an offline tool) never finds, after a
 * power cut inside the pass, a record or a cluster in use whose bit is clear (it could hand it out again), nor a name without
 * its record:
 *   1. the allocation bitmap pages with the bits the transaction sets added to what the volume holds (bits it clears stay set);
 *   2. every other page, except sectors of MFT records a transaction not in place yet freed (kj_late_records);
 *   3. those freed records;
 *   4. the bitmap pages as the transaction has them (the bits it clears).
 * A cut between parts leaves at worst something marked in use that is not (a leak a check frees).  Each part is written only
 * when it has something to write; a bitmap sector that already holds its new value is not written at all.  Without the bitmap
 * locations (not given, no memory, a device read that fails) the bitmap pages go with part 2, as any other page.  Replay at
 * mount installs the whole transaction whatever part of the pass reached the medium.
 */
static int kj_apply_part(struct block_device *b, struct kj_ent **v, unsigned long n, unsigned long stop, struct kj_ent *stg);

/* @stg: the stages of these pages (kshim_jnl_stage_end), in the order they were taken, or NULL. */
static int kj_apply(struct block_device *b, struct kj_ent **v, unsigned long n, struct kj_ent *stg)
{
	return kj_apply_part(b, v, n, n, stg);
}

/* The sectors of @e in group @grp of part 2 (0 new blocks, 1 what makes them part of the index, 2 the rest, 3.. losers at level @at). */
static u8 kj_grp_mask(const struct kj_ent *e, int grp, s32 at)
{
	u8 m = 0;
	for (int s = 0; s < 8; s++) {
		u8 o = e->ord[s];
		if (grp == 0 ? o == KJ_ORD_NEW : grp == 1 ? o == KJ_ORD_ALLOC : grp == 2 ? o == KJ_ORD_NONE || o == KJ_ORD_RECV :
		    o == KJ_ORD_MOVE && e->lvl[s] == at)
			m |= (u8)(1u << s);
	}
	return m;
}

/*
 * One round of part 2 over @v[0..n): the groups of kshim_jnl_order (index blocks new in the round, what makes them part of their
 * index, every other sector with those that received a moved key, then the sectors that lost one, a level at a time from the
 * root down), a device flush before a group when anything was written before it (*written, carried over rounds).  @bm: per page
 * the bitmap sectors part 1 and 4 write (NULL: none); the sectors of MFT records a page frees are left to part 3.
 */
static void kj_groups(struct block_device *b, struct kshim_jnl *j, struct kj_batch *w, struct kj_ent **v, struct kj_ent *list,
		unsigned long n, const u8 *bm, int *written)
{
	s32 lv = 0;
	/* @v[0..n), or (@v NULL) the @n entries of @list that follow each other: a stage round, walked without allocating */
#define KJ_EACH(i, x) for (unsigned long i = 0, _go = 1; _go; _go = 0) \
		for (struct kj_ent *_l = list, *x = NULL; i < n && ((x = v ? v[i] : _l), 1); i++, _l = v ? NULL : _l->next)
	for (int grp = 0; !w->err; grp++) {
		s32 at = 0;
		int has = 0, found = 0;
		if (grp >= 3) {
			KJ_EACH(i, x)
				for (int s = 0; s < 8; s++)
					if (x->ord[s] == KJ_ORD_MOVE && (grp == 3 || x->lvl[s] > lv) && (!found || x->lvl[s] < at)) {
						at = x->lvl[s];
						found = 1;
					}
			if (!found)
				break;
		}
		KJ_EACH(i, x) {
			u8 o = bm ? bm[i] : 0, f = x->lrec & ~o;
			if (!has)
				has = (kj_grp_mask(x, grp, at) & x->mask & ~f & ~o) != 0;
		}
		if (has && *written) {
			if (kj_dev_flush(b))
				w->err = -EIO;
			if (j)
				j->idx_ordered++;
		}
		if (has)
			KJ_EACH(i, x) {
				u8 o = bm ? bm[i] : 0, f = x->lrec & ~o, m = kj_grp_mask(x, grp, at) & x->mask & ~f & ~o;
				if (m && !w->err)
					kj_apply_ent_m(w, x, m);
			}
		kj_batch_flush(w);
		*written |= has;
		if (grp >= 3)
			lv = at;
	}
#undef KJ_EACH
}

/* kj_apply; @stop < @n (the fault injection of a checked build only): part 2 ends after @stop pages and nothing follows. */
static int kj_apply_ranges(struct block_device *b, struct kj_ent **v, unsigned long n, unsigned long stop, struct kj_ent *stg,
		const struct kj_brange *bmr, int nbm, int (*prog)(void *, u32), void *pctx, u32 rdone, u32 rbase);

/* The header says rounds 1..@round of the transaction's in-place pass are complete (struct kj_hdrx); not flushed here. */
static int kj_hdr_progress(void *ctx, u32 round)
{
	struct kshim_jnl *j = ctx;
	u64 dev;
	j->hx.done = round;
	j->hx.xcrc = kj_crc32(0, &j->hx, offsetof(struct kj_hdrx, xcrc));
	memset(j->hdrpage, 0, KJ_PAGE);
	memcpy(j->hdrpage, &j->chdr, sizeof(j->chdr));
	memcpy(j->hdrpage + KJ_HDRX_OFF, &j->hx, sizeof(j->hx));
	if (kj_page_dev(j->ext, j->next, KJ_HDR_PAGE, &dev) || kj_dev_write(j->bdev, dev, j->hdrpage, KJ_PAGE))
		return -EIO;
	return 0;
}

static int kj_apply_part(struct block_device *b, struct kj_ent **v, unsigned long n, unsigned long stop, struct kj_ent *stg)
{
	struct kshim_jnl *j = b->jnl;
	int keep = j && j->hx_on && stg;
	/* part 3 of this pass: decided once, before it starts (kj_late_records) */
	for (unsigned long i = 0; i < n; i++)
		v[i]->lrec = kj_late_records(b, j, v[i]);
	for (struct kj_ent *e = stg; e; e = e->next)
		e->lrec = kj_late_records(b, j, e);
	/*
	 * A retry of this pass (kj_tx_apply, after a device error) starts after the last round the header records (they are on the
	 * medium): never an older round over a newer one.
	 */
	return kj_apply_ranges(b, v, n, stop, stg, j ? j->bm : NULL, j ? j->nbm : 0, keep ? kj_hdr_progress : NULL, j,
			       keep ? j->hx.done : 0, 0);
}

/*
 * kj_apply_part with the bitmaps' places given (@nbm runs of @bmr; the replay at mount has no journal yet).  Stage rounds 1..
 * @rdone of @stg are on the medium already and are skipped; @prog(@pctx, @rbase + round) after each other round is flushed, to
 * record it in the header (the replay's rounds are numbered after the ones its header recorded: @rbase).
 */
static int kj_apply_ranges(struct block_device *b, struct kj_ent **v, unsigned long n, unsigned long stop, struct kj_ent *stg,
		const struct kj_brange *bmr, int nbm, int (*prog)(void *, u32), void *pctx, u32 rdone, u32 rbase)
{
	struct kshim_jnl *j = b->jnl;
	struct kj_batch w;
	unsigned long late = 0, set = 0, clear = 0;
	u8 *bm = NULL, *fin = NULL, *tmp = NULL;
	kj_batch_init(&w, b, n);
	if (nbm > 0 && n) {
		bm = kzalloc(2 * n, GFP_NOFS);
		tmp = kmalloc(KJ_PAGE, GFP_NOFS);
		if (!bm || !tmp) {
			kfree(bm);
			kfree(tmp);
			bm = tmp = NULL;
		}
		fin = bm ? bm + n : NULL;
	}
	if (bm) {
		/* Part 1: bm[i] the bitmap sectors of the page, fin[i] those whose bits the transaction clears (part 4). */
		for (unsigned long i = 0; i < n && !w.err; i++) {
			u8 m = kj_bm_mask(bmr, nbm, v[i]->blk) & v[i]->mask, up = 0;
			if (!m)
				continue;
			if (kj_bmc_read(b, j, v[i]->blk, tmp))
				continue;	/* not known what the volume holds: an ordinary page of part 2 */
			bm[i] = m;
			for (int s = 0; s < 8; s++) {
				u8 *d = tmp + s * KJ_SECT;
				const u8 *nw = v[i]->data + s * KJ_SECT;
				int grows = 0, shrinks = 0;
				if (!(m & (1u << s)))
					continue;
				for (int k = 0; k < KJ_SECT; k++) {
					u8 u = d[k] | nw[k];
					grows |= u != d[k];
					shrinks |= u != nw[k];
					d[k] = u;
				}
				if (grows)
					up |= (u8)(1u << s);
				if (shrinks)
					fin[i] |= (u8)(1u << s);
			}
			if (up) {
				/* whole device sectors: what is not merged of one is the device's own copy (tmp) */
				up = kj_units(b, up);
				kshim_home_mark(b, v[i]->blk * KJ_PAGE, KJ_PAGE);
				for (int s = 0; s < 8; s++) {
					int z = s;
					if (!(up & (1u << s)))
						continue;
					while (z + 1 < 8 && (up & (1u << (z + 1))))
						z++;
					kj_batch_add(&w, v[i]->blk * KJ_PAGE + s * KJ_SECT, tmp + s * KJ_SECT, (z - s + 1) * KJ_SECT);
					s = z;
				}
				set++;
			}
			clear += fin[i] != 0;
		}
		kj_batch_flush(&w);
		if (set && !w.err && kj_dev_flush(b))
			w.err = -EIO;
	}
	/*
	 * Part 2.  First the stages, one round each in the order they were taken: the images of index pages between two index
	 * operations of one directory that one round cannot order together (a key moved down, kshim_jnl_order_state).  Then the pages
	 * themselves.  Each round in the groups of kshim_jnl_order; a device flush between two groups that both write something.  A
	 * cut inside a round finds every earlier round complete: each index changes, round by round, by what one round can order.
	 */
	for (unsigned long i = 0; i < stop; i++)
		late += (v[i]->lrec & ~(bm ? bm[i] : 0)) != 0;
	{
		int written = 0;
		u32 r = 0;
		for (struct kj_ent *e = stg; e && !w.err;) {
			struct kj_ent *first = e;
			unsigned long k = 0;
			u32 no = e->stage;
			while (e && e->stage == no) {
				k++;
				e = e->next;
			}
			/* rounds already complete on the medium (a retry of this pass, the header's record) are not written again */
			if (++r <= rdone)
				continue;
			kj_groups(b, j, &w, NULL, first, k, NULL, &written);
			/*
			 * The round is complete on the medium before the header says so (struct kj_hdrx), and that before the next
			 * round writes (its first group flushes first): a replay or a retry resumes after it, never over a later round.
			 */
			if (prog && !w.err) {
				if (kj_dev_flush(b) || prog(pctx, rbase + r))
					w.err = -EIO;
#if DBG
				/* test only: the pass fails here once, after round 1 is complete and recorded (its retry resumes) */
				if (!w.err && j && pctx == j && r == 1 && kshim_jnl_retry_fault &&
				    ++kj_retry_n % kshim_jnl_retry_fault == 0) {
					kj_dev_flush(b);
					printk(KERN_ERR "journal: in-place pass failure injected after stage round 1 of seq %llu (the retry resumes)\n",
					       (unsigned long long)j->seq);
					w.err = -EIO;
				}
#endif
			}
		}
		kj_groups(b, j, &w, v, NULL, stop, bm, &written);
	}
	if (stop < n)
		late = clear = 0;
	/* Part 3 */
	if (late && !w.err) {
		if (kj_dev_flush(b))
			w.err = -EIO;
		for (unsigned long i = 0; i < n && !w.err; i++) {
			u8 f = v[i]->lrec & ~(bm ? bm[i] : 0);
			if (f)
				kj_apply_ent_m(&w, v[i], f);
		}
		kj_batch_flush(&w);
	}
	/* Part 4 */
	if (clear && !w.err) {
		if (kj_dev_flush(b))
			w.err = -EIO;
		for (unsigned long i = 0; i < n && !w.err; i++)
			if (fin[i])
				kj_apply_ent_m(&w, v[i], fin[i]);
		kj_batch_flush(&w);
	}
	if (j && (set || clear))
		j->bm_ordered++;
	if (j && bm && !w.err && stop == n)
		kj_bmc_passed(b, j, v, n, bm);
	kfree(bm);
	kfree(tmp);
	kfree(w.buf);
	return w.err;
}

struct kj_rp {
	unsigned long n, cap;
	struct kj_ent **v;	/* in descriptor order: ascending blocks */
	struct kj_ent *stg, **stail;	/* the stages of the rounds still to do, in order (kshim_jnl_rp_add_stage) */
};

int kshim_jnl_rp_add_stage(struct kj_rp *rp, const struct kj_sdesc *sd, const void *page)
{
	struct kj_ent *e = kzalloc(sizeof(*e), GFP_KERNEL);
	struct kj_desc d = { .blk = sd->blk, .mask = sd->mask, .grp = { sd->grp[0], sd->grp[1] }, .lvl = sd->lvl };
	if (e)
		e->data = kmalloc(KJ_PAGE, GFP_KERNEL);
	if (!e || !e->data) {
		kfree(e);
		return -ENOMEM;
	}
	memcpy(e->data, page, KJ_PAGE);
	e->blk = sd->blk;
	e->mask = sd->mask;
	kj_desc_classes(e, &d);
	e->stage = sd->round;
	if (!rp->stail)
		rp->stail = &rp->stg;
	*rp->stail = e;
	rp->stail = &e->next;
	return 0;
}

struct kj_rp *kshim_jnl_rp_begin(u32 npages)
{
	struct kj_rp *rp = kzalloc(sizeof(*rp), GFP_KERNEL);
	if (rp)
		rp->v = kmalloc_array(npages ? npages : 1, sizeof(*rp->v), GFP_KERNEL);
	if (rp && !rp->v) {
		kfree(rp);
		rp = NULL;
	}
	if (rp)
		rp->cap = npages;
	return rp;
}

int kshim_jnl_rp_add(struct kj_rp *rp, const struct kj_desc *d, const void *page)
{
	struct kj_ent *e;
	if (rp->n >= rp->cap)
		return -EINVAL;
	e = kzalloc(sizeof(*e), GFP_KERNEL);
	if (e)
		e->data = kmalloc(KJ_PAGE, GFP_KERNEL);
	if (!e || !e->data) {
		kfree(e);
		return -ENOMEM;
	}
	memcpy(e->data, page, KJ_PAGE);
	e->blk = d->blk;
	e->mask = d->mask;
	kj_desc_classes(e, d);
	rp->v[rp->n++] = e;
	return 0;
}

const void *kshim_jnl_rp_page(struct kj_rp *rp, u64 blk, u8 *mask)
{
	unsigned long lo = 0, hi = rp->n;
	while (lo < hi) {
		unsigned long mid = lo + (hi - lo) / 2;
		if (rp->v[mid]->blk == blk) {
			*mask = rp->v[mid]->mask;
			return rp->v[mid]->data;
		}
		if (rp->v[mid]->blk < blk)
			lo = mid + 1;
		else
			hi = mid;
	}
	return NULL;
}

int kshim_jnl_rp_apply(struct block_device *b, struct kj_rp *rp, const struct kj_brange *bm, int nbm,
		int (*prog)(void *, u32), void *pctx, u32 rbase)
{
	for (unsigned long i = 1; i < rp->n; i++)
		if (rp->v[i]->blk <= rp->v[i - 1]->blk)
			return -EINVAL;	/* not written by a driver's commit (every one sorts its pages): the caller refuses it */
	/* the replay knows nothing of the frees: every record not in use waits for part 3, as before (kj_late_records) */
	for (unsigned long i = 0; i < rp->n; i++)
		rp->v[i]->lrec = kj_freed_records(rp->v[i]);
	for (struct kj_ent *e = rp->stg; e; e = e->next)
		e->lrec = kj_freed_records(e);
	return kj_apply_ranges(b, rp->v, rp->n, rp->n, rp->stg, bm, nbm < 0 ? 0 : nbm, rp->stg ? prog : NULL, pctx, 0, rbase);
}

void kshim_jnl_rp_drop_stages(struct kj_rp *rp)
{
	kj_free_list(&rp->stg);
	rp->stail = NULL;
}

void kshim_jnl_rp_free(struct kj_rp *rp)
{
	if (!rp)
		return;
	for (unsigned long i = 0; i < rp->n; i++) {
		kfree(rp->v[i]->data);
		kfree(rp->v[i]);
	}
	kj_free_list(&rp->stg);
	kfree(rp->v);
	kfree(rp);
}

/* In place without allocating (the out-of-memory fallbacks), in bucket order; freed MFT records after a flush as in kj_apply. */
static int kj_apply_h(struct block_device *b, struct kj_ent **hash)
{
	struct kj_batch w = { .b = b };
	int late = 0, written = 0;
	s32 lv = 0;
	/*
	 * Part 2 in the groups of kshim_jnl_order, as kj_apply (new index blocks, the rest, moved-key losers by level).  Stages are
	 * not written here: only the live overlay of a degraded volume has them (kj_apply_buckets, order_unsafe counts it).
	 */
	for (int grp = 0; !w.err; grp++) {
		s32 at = 0;
		int has = 0, found = 0;
		for (int i = 0; i < KJ_BUCKETS; i++)
			for (struct kj_ent *e = hash[i]; e; e = e->next) {
				for (int s = 0; grp >= 3 && s < 8; s++)
					if (e->ord[s] == KJ_ORD_MOVE && (grp == 3 || e->lvl[s] > lv) && (!found || e->lvl[s] < at)) {
						at = e->lvl[s];
						found = 1;
					}
				if (grp == 0)
					late |= kj_freed_records(e) != 0;
			}
		if (grp >= 3 && !found)
			break;
		for (int i = 0; i < KJ_BUCKETS && !has; i++)
			for (struct kj_ent *e = hash[i]; e && !has; e = e->next)
				has = (kj_grp_mask(e, grp, at) & e->mask & ~kj_freed_records(e)) != 0;
		if (has && written && kj_dev_flush(b))
			w.err = -EIO;
		for (int i = 0; i < KJ_BUCKETS && !w.err && has; i++)
			for (struct kj_ent *e = hash[i]; e && !w.err; e = e->next) {
				u8 m = kj_grp_mask(e, grp, at) & e->mask & ~kj_freed_records(e);
				if (m)
					kj_apply_ent_m(&w, e, m);
			}
		written |= has;
		if (grp >= 3)
			lv = at;
	}
	if (late && !w.err) {
		if (kj_dev_flush(b))
			w.err = -EIO;
		for (int i = 0; i < KJ_BUCKETS && !w.err; i++)
			for (struct kj_ent *e = hash[i]; e && !w.err; e = e->next) {
				u8 f = kj_freed_records(e);
				if (f)
					kj_apply_ent_m(&w, e, f);
			}
	}
	return w.err;
}

static int kj_apply_buckets(struct block_device *b, struct kshim_jnl *j)
{
	return kj_apply_h(b, j->hash);
}

/* Merge-sort replacement for the shim's insertion sort: a transaction can hold thousands of pages. */
static void kj_sort(struct kj_ent **v, struct kj_ent **tmp, unsigned long n)
{
	if (n < 16) {
		sort(v, n, sizeof(*v), cmp_ent, NULL);
		return;
	}
	unsigned long h = n / 2, i = 0, k = 0, m = h;
	kj_sort(v, tmp, h);
	kj_sort(v + h, tmp, n - h);
	while (i < h && m < n)
		tmp[k++] = v[i]->blk <= v[m]->blk ? v[i++] : v[m++];
	while (i < h)
		tmp[k++] = v[i++];
	while (m < n)
		tmp[k++] = v[m++];
	memcpy(v, tmp, n * sizeof(*v));
}

/*
 * Bounded retries of the two steps of a commit that can be repeated without changing what a crash finds.  Each of them runs
 * after every precondition of the commit is on the medium and with nothing else written to the volume meanwhile (the
 * sealed transaction is owned by this I/O, a later one cannot be sealed before it ends, a direct write over a sealed sector
 * waits for it):
 *   - the COMMITTED header: a pure function of the journal state, which does not change between the attempts; writing it
 *     again puts the same bytes in the same page, whether or not the failed attempt reached the medium, and a torn page is
 *     what its CRC is for.  A replay finds the old header or the new one, never a mixture.
 *   - the in-place pass: the replay of that header does exactly this, to the same sectors, from the same pages; a page
 *     that is in place already is written again with the same bytes.
 * A device that comes back within the retry window (a reset that outlasted the class driver's own retries, a paused
 * virtual disk) therefore costs a delay, not the volume.  After the last attempt the failure is final: the header may or may
 * not name the new area, the transaction is back in the live overlay, and only the replay at the next mount knows which
 * (see the latch in kshim_jnl_io and kj_tx_apply).  1 + 2 + 4 + 8 + 16 s.
 */
#define KJ_RETRY_MAX 5
#define KJ_RETRY_MS 1000u
static int kj_can_retry(struct block_device *b, int try)
{
	return try < KJ_RETRY_MAX && !b->kshim_gone && !b->kshim_frozen;
}

/* DBG: stops the system here when JournalFault asks for this stage of this commit (kshim_jnl_fault_stage). */
#if DBG
static void kj_fault_at(struct block_device *b, struct kshim_jnl *j, unsigned long stage, struct kj_ent **v,
		unsigned long n)
{
	if (!kshim_jnl_fault || j->commits + 1 < kshim_jnl_fault || n < 2 || kshim_jnl_fault_stage != stage)
		return;
	if (stage == 0)
		kj_apply_part(b, v, n, n / 2, NULL);	/* half way: the bits it sets, then half of the other pages */
	else if (stage == 3)
		kj_apply(b, v, n, NULL);
	kj_dev_flush(b);
	printk(KERN_ERR "journal: fault injected in commit %lu seq %llu stage %lu: %lu of %lu pages in place\n",
	       j->commits + 1, (unsigned long long)j->seq, stage, stage == 0 ? n / 2 : stage == 3 ? n : 0, n);
	ngos_bugcheck("journal fault injection", __FILE__, __LINE__);
}
static void kj_stall(void)
{
	if (kshim_jnl_stall_ms)
		ngos_sleep_ms((unsigned int)kshim_jnl_stall_ms);
}
#else
#define kj_fault_at(b, j, stage, v, n) do { } while (0)
#define kj_stall() do { } while (0)
#endif

/*
 * The journal sequence of one transaction of @n pages (@v, sorted by block): descriptor and data slots, flush,
 * COMMITTED header, flush, in place, flush, ACTIVE header.  Runs with the volume lock (synchronous commit) or
 * without it (kshim_jnl_io); it touches only @v, the journal area, the header page and the volume number, which
 * nobody else touches meanwhile.  0, or an error: before the COMMITTED header nothing was changed on the
 * medium that matters (the caller keeps the pages); after it j->failed is set when the in-place pass fails.
 *
 * Two halves.  kj_tx_commit (slots, flush, COMMITTED header, flush) ends with the transaction durable: replay at the next
 * mount installs it whatever happens after.  kj_tx_apply (in place, flush, ACTIVE header) moves its pages to their places.
 * A retained transaction (the top of this file) runs only the first half, into the slot area @base, and its pages go in place
 * with the next checkpoint (kj_checkpoint, which is kj_tx_apply for the retained pages).
 */
/*
 * The stages @stg of a transaction that is not retained into the slots after its own @used ones (struct kj_hdrx): stage
 * descriptor pages, then the stage pages, round after round.  Sets j->hx (the COMMITTED header carries it).  0, also when there
 * are none or the transaction is retained (@base: never has stages); -ENOMEM / -ENOSPC when they cannot go into the journal
 * (no memory, or more than fits: kshim_jnl_seal and kshim_jnl_commit count them first, kj_stage_need, so not reached):
 * the commit fails before its header (nothing committed, the overlay stays for the next attempt) rather than committing a
 * transaction whose replay could not resume its stages.
 */
/*
 * The slots the stages of the period take in a transaction that is not retained (kj_stage_slots): the commit counts them when it
 * decides whether the transaction fits the journal, so that kj_stage_slots never finds them too many.
 */
static unsigned long kj_stage_need(struct kshim_jnl *j)
{
	unsigned long ns = 0;
	for (struct kj_ent *e = j->stg; e; e = e->next)
		ns++;
	return ns + (ns + KJ_SDESC_PER_PAGE - 1) / KJ_SDESC_PER_PAGE;
}

static int kj_stage_slots(struct block_device *b, struct kshim_jnl *j, struct kj_batch *w, struct kj_ent *stg, u64 base,
		unsigned long used)
{
	unsigned long ns = 0, nsd, k = 0;
	struct kj_sdesc *sd;
	u32 crc = 0, round = 0, last = 0;
	j->hx_on = 0;
	memset(&j->hx, 0, sizeof(j->hx));
	if (!stg || base)
		return 0;
	for (struct kj_ent *e = stg; e; e = e->next)
		ns++;
	nsd = (ns + KJ_SDESC_PER_PAGE - 1) / KJ_SDESC_PER_PAGE;
	if (used + nsd + ns > j->capacity) {
		j->stage_unkept++;
		KJ_UNREACHED("stages that do not fit the journal");
		return -ENOSPC;
	}
	sd = (struct kj_sdesc *)j->sdbuf;	/* kj_batch_add copies each page (or writes it at once): one buffer serves all */
	for (unsigned long p = 0, q0 = 0; p < nsd && !w->err; p++) {
		u64 dev;
		struct kj_ent *e = stg;
		for (unsigned long x = 0; x < q0; x++)
			e = e->next;
		memset(sd, 0, KJ_PAGE);
		for (unsigned long q = 0; q < KJ_SDESC_PER_PAGE && k < ns; q++, k++, q0++, e = e->next) {
			struct kj_desc dd;
			if (!k || e->stage != last)
				round++;
			last = e->stage;
			kj_desc_order(&dd, e);
			sd[q].blk = e->blk;
			sd[q].crc = kj_crc32(0, e->data, KJ_PAGE);
			sd[q].mask = e->mask;
			sd[q].grp[0] = dd.grp[0];
			sd[q].grp[1] = dd.grp[1];
			sd[q].lvl = dd.lvl;
			sd[q].round = round;
		}
		crc = kj_crc32(crc, sd, KJ_PAGE);
		if (kj_page_dev(j->ext, j->next, kj_slot_page(used + p), &dev))
			w->err = -EIO;
		else
			kj_batch_add(w, dev, sd, KJ_PAGE);
	}
	k = 0;
	for (struct kj_ent *e = stg; e && !w->err; e = e->next, k++) {
		u64 dev;
		crc = kj_crc32(crc, e->data, KJ_PAGE);
		if (kj_page_dev(j->ext, j->next, kj_slot_page(used + nsd + k), &dev))
			w->err = -EIO;
		else
			kj_batch_add(w, dev, e->data, KJ_PAGE);
	}
	if (w->err)
		return 0;	/* the slot writes failed: the commit fails with that error */
	memcpy(j->hx.magic, KJ_HDRX_MAGIC, 8);
	j->hx.nsdesc = (u32)nsd;
	j->hx.nspages = (u32)ns;
	j->hx.nrounds = round;
	j->hx.scrc = crc;
	j->hx_on = 1;
	if (used + nsd + ns > j->hwm)
		j->hwm = used + nsd + ns;
	return 0;
}

static int kj_tx_commit(struct block_device *b, struct kshim_jnl *j, struct kj_ent **v, unsigned long n,
		unsigned long ndesc, u16 usn_new, u64 base, struct kj_ent *stg)
{
	struct kj_desc *d;
	u32 crc = 0;
	int err = 0, slot_fua = 0;
	j->hx_on = 0;
	d = kmalloc(KJ_PAGE, GFP_NOFS);
	if (!d)
		return -ENOMEM;
	if (j->pre_started) {
		/* The slot writes were started under the volume lock and waited for with the file data (kshim_jnl_slots_start). */
		crc = j->pre_crc;
		slot_fua = j->pre_fua;
	} else {
		/* Descriptor and data slots, adjacent slots in one transfer. */
		struct kj_batch w;
		kj_batch_init(&w, b, ndesc + n);
		/* Slots with FUA when nothing plain is waiting for a flush anyway (then the flush below can go too). */
		w.fua = b->kshim_fua && ngos_dev_clean(b->osdev);
		slot_fua = w.fua;
		for (unsigned long p = 0; p < ndesc && !w.err; p++) {
			u64 dev;
			memset(d, 0, KJ_PAGE);
			for (unsigned long q = 0; q < KJ_DESC_PER_PAGE && p * KJ_DESC_PER_PAGE + q < n; q++) {
				struct kj_ent *e = v[p * KJ_DESC_PER_PAGE + q];
				d[q].blk = e->blk;
				d[q].mask = e->mask;
				d[q].crc = kj_crc32(0, e->data, KJ_PAGE);
				kj_desc_order(&d[q], e);
			}
			crc = kj_crc32(crc, d, KJ_PAGE);
			if (kj_page_dev(j->ext, j->next, kj_slot_page(base + p), &dev))
				w.err = -EIO;
			else
				kj_batch_add(&w, dev, d, KJ_PAGE);
		}
		for (unsigned long i = 0; i < n && !w.err; i++) {
			u64 dev;
			crc = kj_crc32(crc, v[i]->data, KJ_PAGE);
			if (kj_page_dev(j->ext, j->next, kj_slot_page(base + ndesc + i), &dev))
				w.err = -EIO;
			else
				kj_batch_add(&w, dev, v[i]->data, KJ_PAGE);
		}
		if (!w.err) {
			int se = kj_stage_slots(b, j, &w, stg, base, ndesc + n);
			if (se)
				w.err = se;
		}
		kj_batch_flush(&w);
		kfree(w.buf);
		err = w.err;
	}
	/*
	 * The file data written in place since the last commit and the slots just written must be on
	 * the medium before the record that makes replay install the metadata pointing at them: a
	 * volatile write cache may otherwise keep the header and lose them.  With FUA (slots written with it,
	 * and no plain write completed since the last flush: the file data of a write-through write went out
	 * with FUA too) they already are, and the flush is not needed; the COMMITTED header then goes out with
	 * FUA as well (kj_hdr_write).
	 */
	/*
	 * The mark goes in the same window: durable before the header (the flush below, or FUA as the slots when that flush is not
	 * needed), so no COMMITTED header can be on the medium without it.  Once per retire, not per commit.
	 */
	if (!err && !j->mark_on)
		err = kj_mark_write(b, j, 1, slot_fua && ngos_dev_clean(b->osdev));
	if (!err && !(slot_fua && ngos_dev_clean(b->osdev)) && kj_dev_flush(b))
		err = -EIO;
	if (err)
		goto out;
	j->mark_on = 1;
	kj_stall();
	kj_fault_at(b, j, 1, v, n);
	j->seq++;
	if (ndesc + n > j->hwm)
		j->hwm = ndesc + n;
	j->hdr_tried = 1;
	for (int try = 0;; try++) {
		err = kj_hdr_write(b, j, KJ_ST_COMMITTED, (u32)n, (u32)ndesc, crc, 1, usn_new);
#if DBG
		if (!err && kshim_jnl_hdr_fail && j->commits >= kshim_jnl_hdr_fail_after) {
			/* Test only (JournalHdrFail): the write reached the medium, its completion says it failed. */
			kshim_jnl_hdr_fail--;
			err = -EIO;
		}
#endif
		if (!err || !kj_can_retry(b, try))
			break;
		printk(KERN_WARNING "journal: the COMMITTED header of seq %llu failed %d, again in %u ms (%d of %d)\n",
		       (unsigned long long)j->seq, err, KJ_RETRY_MS << try, try + 1, KJ_RETRY_MAX);
		msleep(KJ_RETRY_MS << try);
	}
out:
	kfree(d);
	return err;
}

/* In place, flush, ACTIVE header: the second half of the sequence (see kj_tx_commit).  @stg: the stages of these pages or NULL. */
static int kj_tx_apply(struct block_device *b, struct kshim_jnl *j, struct kj_ent **v, unsigned long n, u16 usn_new,
		struct kj_ent *stg)
{
	int err = 0;
	kj_stall();
	kj_fault_at(b, j, 2, v, n);
	kj_fault_at(b, j, 0, v, n);
#if DBG
	if (j->apply_fault && n >= 2) {
		j->apply_fault = 0;
		kj_apply_part(b, v, n, n / 2, stg);
		kj_dev_flush(b);
		printk(KERN_ERR "journal: in-place write failure injected in seq %llu: %lu of %lu pages in place\n",
		       (unsigned long long)j->seq, n / 2, n);
		err = -EIO;
	} else
#endif
	{
		err = kj_apply(b, v, n, stg);
	}
	if (!err && kj_dev_flush(b))
		err = -EIO;
	for (int try = 0; err && kj_can_retry(b, try); try++) {
		printk(KERN_WARNING "journal: the in-place pass of seq %llu failed %d, again in %u ms (%d of %d)\n",
		       (unsigned long long)j->seq, err, KJ_RETRY_MS << try, try + 1, KJ_RETRY_MAX);
		msleep(KJ_RETRY_MS << try);
		err = kj_apply(b, v, n, stg);
		if (!err && kj_dev_flush(b))
			err = -EIO;
	}
	if (err) {
		/*
		 * Part of a committed transaction may be in place.  Its COMMITTED header is on the medium,
		 * and its replay at the next mount puts the whole transaction in place: no further write
		 * may reach the device until then (a later commit would overwrite its slots, and a header
		 * saying UNJOURNALED would throw the replay away).
		 */
		if (!j->failed)
			kshim_log_volume_failed(b, err);
		j->failed = 1;
		printk(KERN_ERR "journal: the in-place pass of seq %llu failed: no further writes until the next "
		       "mount, which replays it\n", (unsigned long long)j->seq);
		return err;
	}
	kj_fault_at(b, j, 3, v, n);
	j->vol_usn = usn_new;
	return kj_hdr_write(b, j, KJ_ST_ACTIVE, 0, 0, 0, 0, j->vol_usn);
}

static int kj_run_tx(struct block_device *b, struct kshim_jnl *j, struct kj_ent **v, unsigned long n,
		unsigned long ndesc, u16 usn_new, struct kj_ent *stg)
{
	int err;
	j->cur_area = -1;	/* not retained: from slot 0, version KJ_VERSION */
	err = kj_tx_commit(b, j, v, n, ndesc, usn_new, 0, stg);
	return err ? err : kj_tx_apply(b, j, v, n, usn_new, stg);
}

/*
 * The retained transaction goes in place: its pages, a flush, the ACTIVE header (kj_ckpt_io: also called by the journal I/O of
 * a sealed transaction, without the volume lock, which leaves freeing the retained pages to kj_reap).  kj_checkpoint, for
 * callers that hold the volume lock with no journal I/O running (kj_settle), frees them and lets the frees they covered count
 * as committed (aux_done).  A failed in-place pass leaves the COMMITTED header on the medium (replay at the next mount
 * finishes it) and j->failed set, the retained pages in memory.
 */
static int kj_ckpt_io(struct kshim_jnl *j)
{
	struct block_device *b = j->bdev;
	struct kj_ent **v = NULL, **tmp = NULL;
	unsigned long n = j->rnpages, k = 0;
	int err;
	v = kmalloc_array(n, sizeof(*v), GFP_NOFS);
	tmp = kmalloc_array(n, sizeof(*v), GFP_NOFS);
	if (v && tmp) {
		for (int i = 0; i < KJ_BUCKETS; i++)
			for (struct kj_ent *e = j->rhash[i]; e; e = e->next)
				v[k++] = e;
		kj_sort(v, tmp, n);
		err = kj_tx_apply(b, j, v, n, j->rusn_new, NULL);	/* never classes or stages (kshim_jnl_seal) */
	} else {
		/* No memory for the sorted list: the same writes in bucket order, without allocating. */
		err = kj_apply_h(b, j->rhash);
		if (!err && kj_dev_flush(b))
			err = -EIO;
		if (err) {
			if (!j->failed)
				kshim_log_volume_failed(b, err);
			j->failed = 1;
			printk(KERN_ERR "journal: the in-place pass of seq %llu failed: no further writes until the next "
			       "mount, which replays it\n", (unsigned long long)j->seq);
		} else {
			j->vol_usn = j->rusn_new;
			err = kj_hdr_write(b, j, KJ_ST_ACTIVE, 0, 0, 0, 0, j->vol_usn);
		}
	}
	kfree(v);
	kfree(tmp);
	if (j->failed)
		return err ? err : -EIO;
	return 0;	/* in place (a failed ACTIVE header write only leaves a COMMITTED header whose replay is harmless) */
}

static int kj_checkpoint(struct kshim_jnl *j)
{
	int err;
	if (!j->rnpages)
		return 0;
	if (j->failed || j->readonly)
		return j->failed ? -EIO : 0;
	err = kj_ckpt_io(j);
	if (err)
		return err;
	j->aux_done = j->raux;
	kj_free_retained(j);
	j->checkpoints++;
	return 0;
}

/*
 * The synchronous commit, under the volume lock for all of it.  @aux: the caller's value (the free-cluster count)
 * that every change made before this call is covered by when it returns without an error.
 */
int kshim_jnl_commit(struct block_device *b, u64 aux)
{
	struct kshim_jnl *j = b->jnl;
	struct kj_ent **v = NULL, **tmp = NULL;
	unsigned long n, k = 0, ndesc;
	int err = 0;
	u16 usn_new;
	if (j && j->failed)
		return -EIO;
	if (j) {
		kj_mrec_gen_next(j);
		kj_settle(j);	/* a sealed transaction's I/O finishes first; a failed one is back in the live overlay */
	}
	if (j && j->failed)
		return -EIO;
	if (!j || (!j->npages && !j->degraded)) {
		if (j) {
			j->aux_done = aux;
			kj_drop_all(j);	/* the period ends: stages of pages that did not change after all, hints */
		}
		return 0;	/* nothing written: the caller flushes the device itself */
	}
	n = j->npages;
	usn_new = kj_vol_usn_after(j);
	ndesc = (n + KJ_DESC_PER_PAGE - 1) / KJ_DESC_PER_PAGE;
	if (j->readonly)
		return 0;
	if (n) {
		v = kmalloc_array(n, sizeof(*v), GFP_NOFS);
		tmp = kmalloc_array(n, sizeof(*v), GFP_NOFS);
		if (!v || !tmp) {
			/* No memory to build a transaction: in place, under an UNJOURNALED header. */
			if (j->strict && !j->degraded) {
				j->refused = 1;
				err = -ENOMEM;
				goto out;	/* nothing written: the overlay stays */
			}
			j->fallbacks++;
			err = kj_hdr_write(b, j, KJ_ST_UNJOURNALED, 0, 0, 0, 1, j->vol_usn);
			if (err)
				goto out;	/* nothing went in place: the overlay stays for the next attempt */
			j->degraded = 1;	/* until the whole overlay is in place */
			if (j->stg)
				j->order_unsafe++;
			err = kj_apply_buckets(b, j);
			if (!err && kj_dev_flush(b))
				err = -EIO;
			if (!err)
				err = kj_resync_vol_usn(b, j);	/* failing: stays degraded, the next commit redoes it */
			if (!err) {
				j->degraded = 0;
				err = kj_hdr_write(b, j, KJ_ST_ACTIVE, 0, 0, 0, 1, j->vol_usn);
			}
			goto done;
		}
		for (int i = 0; i < KJ_BUCKETS; i++)
			for (struct kj_ent *e = j->hash[i]; e; e = e->next)
				v[k++] = e;
		kj_sort(v, tmp, n);
	}
	if (j->degraded || ndesc + n + kj_stage_need(j) > j->capacity) {
		/*
		 * Does not fit with its stages (or the overlay failed): in place under an UNJOURNALED header, in the order of its
		 * stages.  The room rules of the index operations count what a commit holds (kj_will_hold), so a period with stages
		 * gets here only through one operation larger than a quarter of the journal.
		 */
		if (j->strict && !j->degraded) {
			j->refused = 1;
			printk(KERN_ERR "journal: %lu pages do not fit (%llu slots): refused during a resize\n",
			       n, (unsigned long long)j->capacity);
			err = -ENOSPC;
			goto out;
		}
		j->fallbacks++;
		if (!j->degraded)
			j->overflows++;	/* e.g. one operation that went far past the hard limit (ngc_commit_hard) */
		printk(KERN_WARNING "journal: %lu pages do not fit (%llu slots) or degraded=%d: writing in place (overflow %lu)\n",
		       n, (unsigned long long)j->capacity, j->degraded, j->overflows);
		err = kj_hdr_write(b, j, KJ_ST_UNJOURNALED, 0, 0, 0, 1, j->vol_usn);
		if (err)
			goto out;
		j->degraded = 1;
		err = kj_apply(b, v, n, j->stg);
		if (!err && kj_dev_flush(b))
			err = -EIO;
		if (!err)
			err = kj_resync_vol_usn(b, j);
		if (!err) {
			j->degraded = 0;
			err = kj_hdr_write(b, j, KJ_ST_ACTIVE, 0, 0, 0, 1, j->vol_usn);
		}
		goto done;
	}
	j->hdr_tried = 0;
	err = kj_run_tx(b, j, v, n, ndesc, usn_new, j->stg);
done:
	if (!err) {
		j->commits++;
		j->committed_pages += n;
		if (n > j->max_tx)
			j->max_tx = n;
		kj_drop_all(j);
		j->aux_done = aux;
	}
out:
	if (err)
		printk(KERN_ERR "journal: commit of %lu pages failed %d\n", n, err);
	kfree(v);
	kfree(tmp);
	return err ? err : 1;
}

/*
 * Seals the live overlay for an unlocked commit (under the volume lock).  1: sealed, kshim_jnl_io must follow (without
 * the lock, by this thread) and then kshim_jnl_reap; 0: nothing pending (everything before this call is committed,
 * aux_done is @aux); -EBUSY: the I/O of an earlier sealed transaction is in flight, wait for it (kshim_jnl_wait) and ask
 * again; -ENOSYS: not possible now (degraded, resize running, no memory, does not fit in the journal): use
 * kshim_jnl_commit.
 */
int kshim_jnl_seal(struct block_device *b, u64 aux, int retain_ok)
{
	struct kshim_jnl *j = b->jnl;
	struct kj_ent **v, **tmp;
	unsigned long n, k = 0, total, extra = 0;
	int retain, ckpt = 0, order;
	if (!j)
		return 0;
	if (j->failed)
		return -EIO;
	if (j->readonly)
		return 0;
	if (__atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING)
		return -EBUSY;
	kj_reap(j);
	kj_mrec_gen_next(j);	/* the live overlay goes to a transaction (or, -ENOSYS, to the synchronous commit) */
	kj_bm_take(j);	/* no journal I/O runs now; the I/O of this seal uses them */
	if (j->failed)
		return -EIO;
	if (!j->npages && !j->degraded) {
		/* Retained pages are durable: all there is to commit is committed.  Their frees count when they are in place. */
		if (!j->rnpages)
			j->aux_done = aux;
		kj_drop_all(j);	/* nothing live: the period's hints and stages (of pages that did not change after all) go */
		return 0;
	}
	n = j->npages;
	if (j->degraded || j->strict)
		return -ENOSYS;
	/*
	 * Pages with index-order classes or stages go in place with this transaction: retained, they would be merged with the next
	 * period's (one pass for two periods: the order holds only within one, kj_ord_merge_s).
	 */
	order = kj_has_order(j);
	if (j->rnpages) {
		/*
		 * The transaction carries the retained pages too (each page once).  When the caller does not wait for durability
		 * (@retain_ok 0: the flusher) or that is too many, the retained pages go in place first (the I/O of this
		 * transaction does it before its own slots: the sealed set is then only the live pages and is not retained).
		 */
		for (int i = 0; i < KJ_BUCKETS; i++)
			for (struct kj_ent *e = j->hash[i]; e; e = e->next)
				if (!kj_find_in(j->rhash, e->blk))
					extra++;
		total = j->rnpages + extra;
		if (retain_ok && total <= KJ_RET_MAX && !order) {
			retain = 1;
		} else {
			retain = 0;
			ckpt = 1;
			total = n;
		}
	} else {
		total = n;
		retain = retain_ok && j->ret_ok && n <= KJ_RET_MAX && !order;
	}
	if (!retain && (total + (total + KJ_DESC_PER_PAGE - 1) / KJ_DESC_PER_PAGE + kj_stage_need(j)) > j->capacity)
		return -ENOSYS;
	v = kmalloc_array(total, sizeof(*v), GFP_NOFS);
	tmp = kmalloc_array(total, sizeof(*v), GFP_NOFS);
	if (!v || !tmp) {
		kfree(v);
		kfree(tmp);
		return -ENOSYS;
	}
	j->sarea = retain && j->rnpages ? j->rarea ^ 1 : 0;
	if (retain && j->rnpages && kj_copy_h(j->shash, j->rhash, &j->snpages)) {
		kfree(v);
		kfree(tmp);
		return -ENOSYS;
	}
	/* The live pages move into the sealed set, over the copies of the retained ones (the live ones are newer). */
	for (int i = 0; i < KJ_BUCKETS; i++) {
		struct kj_ent *e = j->hash[i], *nx;
		for (; e; e = nx) {
			struct kj_ent *c = j->snpages ? kj_find_in(j->shash, e->blk) : NULL;
			nx = e->next;
			if (c) {
				for (int s = 0; s < 8; s++)
					if (e->mask & (1u << s))
						memcpy(c->data + s * KJ_SECT, e->data + s * KJ_SECT, KJ_SECT);
				c->mask |= e->mask;
				kj_ord_merge(c, e);
				kfree(e->data);
				kfree(e);
			} else {
				e->next = j->shash[e->blk % KJ_BUCKETS];
				j->shash[e->blk % KJ_BUCKETS] = e;
				j->snpages++;
			}
		}
		j->hash[i] = NULL;
	}
	for (int i = 0; i < KJ_BUCKETS; i++)
		for (struct kj_ent *e = j->shash[i]; e; e = e->next)
			v[k++] = e;
	/* What $Volume's number is once this transaction is in place (from the sealed pages, which hold everything not in place). */
	j->susn_new = kj_vol_usn_ent(j, kj_find_in(j->shash, j->vol_rec_off / KJ_PAGE));
	j->npages = 0;
	j->sstg = j->stg;
	j->stg = NULL;
	j->nstg = 0;
	j->nstg_pages = 0;
	kj_period_end(j);
	j->sv = v;
	j->stmp = tmp;
	j->saux = aux;
	j->serr = 0;
	j->sretain = retain;
	j->sckpt = ckpt;
	j->r_applied = 0;
	j->hdr_tried = 0;
	j->unlocked_commits++;
	ngos_ev_clear(&j->idle);
	__atomic_store_n(&j->sstate, KJ_S_RUNNING, __ATOMIC_RELEASE);
	return 1;
}

/* A sealed transaction's I/O is in flight (under the volume lock: nobody else can start one meanwhile). */
int kshim_jnl_busy(struct block_device *b)
{
	return b->jnl && __atomic_load_n(&b->jnl->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING;
}

/* Waits (without the volume lock, or with: the I/O needs none) until no journal I/O is in flight. */
void kshim_jnl_wait(struct block_device *b)
{
	if (b->jnl)
		kj_wait_io(b->jnl);
}

/*
 * A retained transaction's slot writes, started right after the seal (volume lock held) so that they are in flight together with the
 * file data of the write-through write that is being committed (ngos_dev_write_start); the caller then waits for all of it
 * (ngos_dev_drain) before the lock is let go, and kshim_jnl_io goes on with the flush, the COMMITTED header and the flush.  Same
 * bytes, same slots, same order against the flush and the header as kj_tx_commit writes them; only the data write no longer
 * completes before they are sent.  0: not started (kj_tx_commit writes them as always), 1: started.
 */
int kshim_jnl_slots_start(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned long n, ndesc;
	u64 base, rdev[KJ_SEGS_PRE];
	size_t rlen[KJ_SEGS_PRE], roff[KJ_SEGS_PRE], bytes;
	unsigned int nr = 0;
	struct kj_desc *d;
	u32 crc = 0;
	u8 *buf;
	int fua;
	if (!j || !j->sretain || j->sckpt || j->pre_started || j->failed || __atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) != KJ_S_RUNNING ||
	    b->kshim_gone || b->kshim_frozen || !j->snpages)
		return 0;
	n = j->snpages;
	ndesc = (n + KJ_DESC_PER_PAGE - 1) / KJ_DESC_PER_PAGE;
	base = KJ_AREA_BASE + (u64)j->sarea * KJ_AREA_SLOTS;
	bytes = (size_t)(ndesc + n) * KJ_PAGE;
	kj_sort(j->sv, j->stmp, n);
	buf = kmalloc(bytes, GFP_NOFS);
	if (!buf)
		return 0;
	d = (struct kj_desc *)buf;
	for (unsigned long p = 0; p < ndesc; p++, d = (struct kj_desc *)((u8 *)d + KJ_PAGE)) {
		memset(d, 0, KJ_PAGE);
		for (unsigned long q = 0; q < KJ_DESC_PER_PAGE && p * KJ_DESC_PER_PAGE + q < n; q++) {
			struct kj_ent *e = j->sv[p * KJ_DESC_PER_PAGE + q];
			d[q].blk = e->blk;
			d[q].mask = e->mask;
			d[q].crc = kj_crc32(0, e->data, KJ_PAGE);
			kj_desc_order(&d[q], e);
		}
		crc = kj_crc32(crc, d, KJ_PAGE);
	}
	for (unsigned long i = 0; i < n; i++) {
		memcpy(buf + (ndesc + i) * KJ_PAGE, j->sv[i]->data, KJ_PAGE);
		crc = kj_crc32(crc, buf + (ndesc + i) * KJ_PAGE, KJ_PAGE);
	}
	/* The slots' places on the device, adjacent ones in one request (at most KJ_SEGS_PRE requests, else not started). */
	for (unsigned long i = 0; i < ndesc + n; i++) {
		u64 dev;
		if (kj_page_dev(j->ext, j->next, kj_slot_page(base + i), &dev)) {
			kfree(buf);
			return 0;
		}
		if (nr && rdev[nr - 1] + rlen[nr - 1] == dev && rlen[nr - 1] + KJ_PAGE <= KJ_BATCH) {
			rlen[nr - 1] += KJ_PAGE;
			continue;
		}
		if (nr == KJ_SEGS_PRE) {
			kfree(buf);
			return 0;
		}
		rdev[nr] = dev;
		roff[nr] = i * KJ_PAGE;
		rlen[nr] = KJ_PAGE;
		nr++;
	}
	/* FUA for the slots when nothing plain is waiting for a flush anyway (as kj_tx_commit; the file data is accounted when it is waited for). */
	fua = b->kshim_fua && ngos_dev_clean(b->osdev);
	for (unsigned int i = 0; i < nr; i++) {
		if (ngos_dev_write_start(b->osdev, rdev[i], buf + roff[i], (unsigned int)rlen[i], fua, NGOS_START_POOL)) {
			/* not sent: what was started is waited for and the slots are written as always */
			ngos_dev_drain(b->osdev);
			kfree(buf);
			return 0;
		}
	}
	j->pre_buf = buf;
	j->pre_crc = crc;
	j->pre_fua = fua;
	j->pre_started = 1;
	return 1;
}

/* The writes in flight with the slots failed (the file data, or a slot): this sealed transaction goes no further. */
void kshim_jnl_pre_fail(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (j && __atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING)
		j->pre_err = -EIO;
}

/*
 * The journal I/O of the sealed transaction.  NO volume lock: the caller sealed it under the lock, released the lock and
 * returns to it afterwards, and the device, the journal and this struct stay valid meanwhile (the glue counts the
 * thread as an unlocked I/O, so no dismount frees them).  Returns the result; the transaction stays sealed (readable)
 * until kshim_jnl_reap.
 */
int kshim_jnl_io(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned long n = j->snpages, ndesc = (n + KJ_DESC_PER_PAGE - 1) / KJ_DESC_PER_PAGE;
	unsigned long long t0 = ngos_ticks();
	int err;
	kj_sort(j->sv, j->stmp, n);
	if (j->sckpt) {
		/*
		 * The retained pages first: in place, flush, ACTIVE header.  This transaction's slots (from slot 0) may then overwrite
		 * the slot areas (a crash in between finds the header COMMITTED or ACTIVE: either way the retained transaction is in
		 * place and flushed, and a header whose slots were overwritten is ignored as torn).  They stay readable until kj_reap.
		 */
		err = kj_ckpt_io(j);
		if (!err) {
			j->r_applied = 1;
			/* $Volume's number is what the retained pages made it (j->vol_usn now), unless this transaction changes it again. */
			j->susn_new = kj_vol_usn_ent(j, kj_find_in(j->shash, j->vol_rec_off / KJ_PAGE));
		} else {
			printk(KERN_ERR "journal: the checkpoint before a commit failed %d\n", err);
		}
	} else {
		err = 0;
	}
	if (err) {
		/* nothing of this transaction was written */
	} else if (j->pre_err) {
		err = j->pre_err;	/* the file data or the slots, written in flight with each other, failed: no header */
	} else if (j->sretain) {
		/* Durable in a slot area; the pages stay in memory as the retained transaction (kj_reap) until a checkpoint. */
		j->cur_area = j->sarea;
		err = kj_tx_commit(b, j, j->sv, n, ndesc, j->susn_new, KJ_AREA_BASE + (u64)j->sarea * KJ_AREA_SLOTS, NULL);
		if (err && j->hdr_tried && j->rnpages) {
			/*
			 * The header may be on the medium and names this area: a retry into the other area would overwrite the
			 * slots of the retained transaction, which the header page no longer points to.  Nothing more is written
			 * until the next mount, which replays whichever transaction the medium holds.
			 */
			if (!j->failed)
				kshim_log_volume_failed(b, err);
			j->failed = 1;
			printk(KERN_ERR "journal: the commit header of seq %llu may be on the medium but was not made durable: "
			       "no further writes until the next mount, which replays it\n", (unsigned long long)j->seq);
		}
	} else {
		err = kj_run_tx(b, j, j->sv, n, ndesc, j->susn_new, j->sstg);
	}
	if (err)
		printk(KERN_ERR "journal: commit of %lu pages failed %d\n", n, err);
	kfree(j->sv);
	kfree(j->stmp);
	j->sv = j->stmp = NULL;
	kfree(j->pre_buf);
	j->pre_buf = NULL;
	j->pre_started = j->pre_err = 0;
	j->serr = err;
#if DBG
	j->io_us += (unsigned long)((ngos_ticks() - t0) / 2000);	/* ticks are TSC: ~2 GHz, only an estimate */
#else
	(void)t0;
#endif
	/*
	 * DONE before the event, and j is still touched after DONE is visible: a waiter that sees DONE may reap at once.
	 * That is safe only because j (the journal, freed by kshim_jnl_deactivate at the dismount) outlives this thread's
	 * last access: the caller either holds CoreLock for the whole I/O (NgCommit, not at depth 1 or after a dismount
	 * began), or counts in DioActive until it has CoreLock back (NgPinUnlocked .. NgDataIoDone), and the dismount waits
	 * for DioActive 0 under CoreLock before anything is freed.  A caller without that pin must not use kshim_jnl_io.
	 * The event is not set first: a woken waiter that still saw RUNNING would spin on the signalled event without
	 * yielding (kj_wait_io), which on one CPU against a lower-priority I/O thread never ends.
	 */
	__atomic_store_n(&j->sstate, KJ_S_DONE, __ATOMIC_RELEASE);
	ngos_ev_set(&j->idle);	/* the last access to j by this thread */
	return err;
}

/* Under the volume lock, after kshim_jnl_io (or when anyone else needs the sealed overlay gone): releases a finished transaction. */
void kshim_jnl_reap(struct block_device *b)
{
	if (b->jnl)
		kj_reap(b->jnl);
}

void kshim_jnl_report(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (!j)
		return;
	printk(KERN_WARNING "journal: index order: %lu moves down shared a stage with the ones before them\n", j->downs_joined);
	printk(KERN_WARNING "journal: %lu commits, %lu pages, largest %lu, %lu in-place fallbacks (%lu overflowed the journal), %lu dropped, seq %llu, pending %lu, %lu unlocked commits, %lu retained, %lu checkpoints, %lu in-place passes ordered around bitmaps (%d bitmap runs), %lu flushes ordering index moves (%lu hints pending), %lu stages (%lu pages; refused: %lu with a sector without an image, %lu for room; %lu taken past the room rule in a half-done operation; %lu commits refused whose stages could not go into the journal), %lu index changes outside the order\n",
	       j->commits, j->committed_pages, j->max_tx, j->fallbacks, j->overflows, j->dropped, (unsigned long long)j->seq,
	       j->npages + j->snpages + j->rnpages, j->unlocked_commits, j->retained_commits, j->checkpoints, j->bm_ordered, j->nbm,
	       j->idx_ordered, j->nhints, j->stages, j->stage_pages, j->stage_miss, j->stage_room, j->stage_late, j->stage_unkept,
	       j->order_unsafe);
	printk(KERN_WARNING "journal: bitmap pages of the in-place passes: %lu read from the device, %lu known without a read\n",
	       j->bmc_reads, j->bmc_hits);
	printk(KERN_WARNING "journal: records not in use in in-place passes: %lu with part 2, %lu in part 3%s\n",
	       j->p3_early, j->p3_late, j->mresv_untracked ? " (a free was not noted: all in part 3 since)" : "");
#if DBG || defined(KJ_P3_VERIFY)
	printk(KERN_WARNING "journal: records for part 2 checked against the medium: %lu, in use there: %lu\n",
	       j->p3_checked, j->p3_wrong);
#endif
#if DBG
	printk(KERN_WARNING "journal: unlocked journal I/O about %lu ms in total\n", j->io_us / 1000);
#endif
}

/* ------------------------------------------------------------ clusters freed, not yet committed */
/*
 * File data is written in place.  A cluster freed by a transaction that is not committed (not covered by aux_done) must not
 * receive data of another file before it is: a crash would give the old owner the new data.  The core used to commit before
 * every allocation that followed a free; instead it leaves these clusters out of the allocation (kshim_resv_skip) and waits
 * only when the list is full or the volume has too little other room (kshim_resv_state).  An entry is dropped once aux_done
 * has reached its tag (the free-count after the free), exactly when the old wait would have ended.
 */
static void kj_resv_prune(struct kshim_jnl *j)
{
	u64 done = j->aux_done;
	int i = 0;
	while (i < j->nresv) {
		if (j->resv[i].tag <= done) {
			j->resv_clusters -= j->resv[i].len;
			j->resv[i] = j->resv[--j->nresv];
		} else
			i++;
	}
	if (j->resv_over && j->resv_over <= done)
		j->resv_over = 0;
}

/* A free of @nr clusters at @lcn, counted as free number @tag (called under the volume lock, before the count is raised). */
void kshim_resv_note(struct block_device *b, u64 lcn, u64 nr, u64 tag)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	if (!j || !nr)
		return;
	irql = ngos_spin_lock(&j->resv_lock);
	kj_resv_prune(j);
	if (j->nresv && j->resv[j->nresv - 1].tag == tag && j->resv[j->nresv - 1].lcn + j->resv[j->nresv - 1].len == lcn) {
		j->resv[j->nresv - 1].len += nr;
		j->resv_clusters += nr;
	} else if (j->nresv < KJ_RESV_MAX) {
		j->resv[j->nresv].lcn = lcn;
		j->resv[j->nresv].len = nr;
		j->resv[j->nresv].tag = tag;
		j->nresv++;
		j->resv_clusters += nr;
	} else if (tag > j->resv_over)
		j->resv_over = tag;
	ngos_spin_unlock(&j->resv_lock, irql);
}

/*
 * The end of the reserved range that holds @lcn, else @lcn.  *@next is the first cluster at or after which the answer can
 * change (the end of that range, or the start of the next one; ~0 when none), so a caller that goes up one cluster at a
 * time asks again only from there.  Entries are only added under the volume lock the allocator holds.
 */
u64 kshim_resv_skip(struct block_device *b, u64 lcn, u64 *next)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	u64 end = lcn, nxt = ~0ULL, done;
	int i;
	*next = ~0ULL;
	if (!j || !j->nresv)
		return lcn;
	irql = ngos_spin_lock(&j->resv_lock);
	done = j->aux_done;
	for (i = 0; i < j->nresv; i++) {
		u64 lo = j->resv[i].lcn, hi = lo + j->resv[i].len;
		if (j->resv[i].tag <= done)
			continue;
		if (lcn >= lo && lcn < hi) {
			if (hi > end)
				end = hi;
		} else if (lo > lcn && lo < nxt)
			nxt = lo;
	}
	ngos_spin_unlock(&j->resv_lock, irql);
	*next = end > lcn ? end : nxt;
	return end;
}

/* Non-zero when some free is noted that no complete commit covers yet. */
int kshim_resv_any(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	int any = 0, i;
	if (!j || !j->nresv)
		return 0;
	irql = ngos_spin_lock(&j->resv_lock);
	for (i = 0; i < j->nresv; i++)
		if (j->resv[i].tag > j->aux_done) {
			any = 1;
			break;
		}
	ngos_spin_unlock(&j->resv_lock, irql);
	return any;
}

/* Sets in @bits (bit 0 = cluster @first, @nbits bits) the bits of the clusters that are reserved now. */
void kshim_resv_mark(struct block_device *b, u64 first, u64 nbits, u8 *bits)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	int i;
	if (!j || !j->nresv)
		return;
	irql = ngos_spin_lock(&j->resv_lock);
	for (i = 0; i < j->nresv; i++) {
		u64 lo = j->resv[i].lcn, hi = lo + j->resv[i].len, c;
		if (j->resv[i].tag <= j->aux_done || hi <= first || lo >= first + nbits)
			continue;
		for (c = lo > first ? lo : first; c < hi && c < first + nbits; c++)
			bits[(c - first) >> 3] |= 1 << ((c - first) & 7);
	}
	ngos_spin_unlock(&j->resv_lock, irql);
}

/* A commit that began when the free count was @tag has been completed: every free numbered up to it is covered, whatever aux_done says. */
void kshim_resv_drop_upto(struct block_device *b, u64 tag)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	int i = 0;
	if (!j)
		return;
	irql = ngos_spin_lock(&j->resv_lock);
	while (i < j->nresv) {
		if (j->resv[i].tag <= tag) {
			j->resv_clusters -= j->resv[i].len;
			j->resv[i] = j->resv[--j->nresv];
		} else
			i++;
	}
	if (j->resv_over && j->resv_over <= tag)
		j->resv_over = 0;
	ngos_spin_unlock(&j->resv_lock, irql);
}

/* Clusters the allocator leaves alone now; -1 when the list is not complete (a free was not recorded): the caller must wait for a commit. */
s64 kshim_resv_state(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	s64 n;
	if (!j)
		return 0;
	irql = ngos_spin_lock(&j->resv_lock);
	kj_resv_prune(j);
	n = j->resv_over ? -1 : (s64)j->resv_clusters;
	ngos_spin_unlock(&j->resv_lock, irql);
	return n;
}

/* ------------------------------------------------------------ MFT records freed, not yet in place */
/*
 * A file's record is freed by a transaction: the record's new image says "not in use" and the index entry of the file's name
 * goes.  A reader that knows nothing of the journal (another system, a check that does not replay) sees the volume as the
 * in-place passes left it.  If the record were handed to a new file before that transaction is in place, both changes would
 * be in ONE in-place pass (a retained transaction is merged with the next seal) and the record's image would be the new
 * file's: a cut inside the pass that wrote the record but not the index block without the old name leaves the old name
 * pointing at the new file's record.  The pass writes freed records late (kj_freed_records), but a record reused in the
 * same pass is not freed in its image.  So a freed record is not handed out until aux_done covers the free: then its free
 * and the index changes that went with it are on the medium in place, and a later pass only writes the new file.
 *
 * Except a record whose whole life lies in the open transaction (allocated, then freed, with no seal in between and the
 * overlay not degraded): no image of that file, record or name, is in any transaction, so no pass can write it and there is
 * no old name to point anywhere; on the medium the record is free as before.  Such a record is handed out again at once,
 * as on NTFS for Windows.  That is what create/delete churn without a flush (temporary files of builds, installers, git)
 * does, and holding those records spread the churn over new MFT pages, each written by the next commit.
 * mrec_gen counts the points where the live overlay is taken for the medium (a seal, a synchronous commit, a degrade);
 * kshim_mresv_born notes the generation at the allocation (born[], open addressing, slots of another generation are empty).
 *
 * The tag of a held record is a value of the watched counter (the free-cluster count's increments, compared with aux_done
 * exactly as the cluster reserve above): the free raises it by one without changing the count, so every transaction sealed
 * after the free has an aux value at or above the tag and none sealed before has.  held[] is open addressing too: a slot
 * whose tag aux_done covers is dead (reused by an insertion, skipped by a lookup), a slot never used ends a lookup; the
 * table is cleared when nothing in it is live.  Kept in memory only: a mount starts with every committed transaction
 * replayed and in place, and a cut transaction never freed anything on the medium.
 */
static inline u32 kj_mresv_hash(u32 no, u32 size)
{
	return (no * 2654435761u) & (size - 1);
}

/*
 * The live overlay is taken for the medium: records allocated before are no longer of the open transaction.  Under resv_lock,
 * as kshim_mresv_born and kshim_mresv_free, which read and write born[], nborn and mrec_gen: the volume lock serialises
 * them with this only while every core call holds it exclusively.
 */
static void kj_mrec_gen_next(struct kshim_jnl *j)
{
	unsigned char irql = ngos_spin_lock(&j->resv_lock);

	if (!++j->mrec_gen) {
		memset(j->born, 0, sizeof(j->born));
		j->mrec_gen = 1;
	}
	j->nborn = 0;
	ngos_spin_unlock(&j->resv_lock, irql);
}

/* aux_done moved: count what is live, note the lowest record that became free for the allocator, clear an empty table. */
static void kj_mresv_refresh(struct kshim_jnl *j)
{
	u64 done = j->aux_done, seen = j->mresv_seen;
	u32 live = 0;
	if (done == seen)
		return;
	j->mresv_seen = done;
	if (j->mresv_over && j->mresv_over <= done) {
		j->mresv_over = 0;
		j->mresv_rel = 0;	/* records not noted were freed: the allocator searches from the start */
	}
	for (u32 i = 0; i < KJ_MRESV_SLOTS && j->nmresv_used; i++) {
		if (!j->held[i].used)
			continue;
		if (j->held[i].tag > done)
			live++;
		else if (j->held[i].tag > seen && (s64)j->held[i].no < j->mresv_rel)
			j->mresv_rel = j->held[i].no;
	}
	j->nmresv = live;
	if (!live) {
		memset(j->held, 0, sizeof(j->held));
		j->nmresv_used = 0;
	}
}

/* Under the volume lock and the MFT bitmap lock, after record @no was set in $MFT:$BITMAP for a file. */
void kshim_mresv_born(struct block_device *b, u64 no)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	u32 h;
	if (!j || j->readonly || j->degraded || no >= 0xffffffffull)
		return;
	irql = ngos_spin_lock(&j->resv_lock);
	if (j->nborn < KJ_MRESV_SLOTS / 2) {
		h = kj_mresv_hash((u32)no, KJ_MRESV_SLOTS);
		while (j->born[h].gen == j->mrec_gen && j->born[h].no != (u32)no && j->born[h].no != 0xffffffffu)
			h = (h + 1) & (KJ_MRESV_SLOTS - 1);
		if (j->born[h].gen != j->mrec_gen || j->born[h].no == 0xffffffffu)
			j->nborn++;
		j->born[h].no = (u32)no;
		j->born[h].gen = j->mrec_gen;
	}
	ngos_spin_unlock(&j->resv_lock, irql);
}

/* Under resv_lock: record @no was allocated in the open transaction (kshim_mresv_born); the entry goes. */
static int kj_mrec_take_born(struct kshim_jnl *j, u32 no)
{
	u32 h = kj_mresv_hash(no, KJ_MRESV_SLOTS);
	for (u32 n = 0; n < KJ_MRESV_SLOTS && j->born[h].gen == j->mrec_gen; n++, h = (h + 1) & (KJ_MRESV_SLOTS - 1))
		if (j->born[h].no == no) {
			j->born[h].no = 0xffffffffu;	/* a tombstone: later entries of the chain stay reachable */
			return !j->degraded;
		}
	return 0;
}

/* Under the volume lock and the MFT bitmap lock, after record @no was cleared in $MFT:$BITMAP.  @watched: the counter aux follows. */
void kshim_mresv_free(struct block_device *b, atomic64_t *watched, u64 no)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	u64 tag;
	u32 h;
	if (!j || j->readonly)
		return;
	if (!kshim_watch_known(watched)) {
		__atomic_store_n(&j->mresv_untracked, 1, __ATOMIC_RELAXED);	/* part 3 cannot tell freed records any more */
		return;
	}
	irql = ngos_spin_lock(&j->resv_lock);
	if (no < 0xffffffffull && kj_mrec_take_born(j, (u32)no)) {
		j->mresv_same++;
		ngos_spin_unlock(&j->resv_lock, irql);
		return;
	}
	ngos_spin_unlock(&j->resv_lock, irql);
	tag = (u64)kshim_watch_count(watched) + 1;
	kshim_watch_hit(watched);
	irql = ngos_spin_lock(&j->resv_lock);
	kj_mresv_refresh(j);
	j->mresv_held_total++;
	if (no < 0xffffffffull && j->nmresv_used < KJ_MRESV_SLOTS / 4 * 3) {
		h = kj_mresv_hash((u32)no, KJ_MRESV_SLOTS);
		while (j->held[h].used && j->held[h].tag > j->aux_done)	/* a slot that is not live exists: used < 3/4 */
			h = (h + 1) & (KJ_MRESV_SLOTS - 1);
		if (!j->held[h].used)
			j->nmresv_used++;
		j->held[h].used = 1;
		j->held[h].no = (u32)no;
		j->held[h].tag = tag;
		j->nmresv++;
		if (j->nmresv > j->mresv_peak)
			j->mresv_peak = j->nmresv;
	} else if (tag > j->mresv_over)
		j->mresv_over = tag;
	ngos_spin_unlock(&j->resv_lock, irql);
}

/*
 * Non-zero when record @no must not be handed out now: freed by a transaction that is not in place yet.  While a free did
 * not fit the table every record counts as held (the caller cannot tell which); the core commits before it creates then
 * (kshim_mresv_state).  Under the MFT bitmap lock, which keeps the record free.
 */
int kshim_mresv_held(struct block_device *b, u64 no)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	int held = 0;
	u32 h, n;
	if (!j || (!__atomic_load_n(&j->nmresv_used, __ATOMIC_RELAXED) && !__atomic_load_n(&j->mresv_over, __ATOMIC_RELAXED)))
		return 0;
	irql = ngos_spin_lock(&j->resv_lock);
	kj_mresv_refresh(j);
	if (j->mresv_over > j->aux_done)
		held = 1;
	h = kj_mresv_hash((u32)no, KJ_MRESV_SLOTS);
	for (n = 0; !held && n < KJ_MRESV_SLOTS && j->held[h].used; n++, h = (h + 1) & (KJ_MRESV_SLOTS - 1))
		if (j->held[h].no == (u32)no && j->held[h].tag > j->aux_done)
			held = 1;
	ngos_spin_unlock(&j->resv_lock, irql);
	return held;
}

/* Records held now (kshim_mresv_held); -1 when the table is not complete (a free was not noted): the caller must commit. */
s64 kshim_mresv_state(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	s64 n;
	if (!j || (!__atomic_load_n(&j->nmresv_used, __ATOMIC_RELAXED) && !__atomic_load_n(&j->mresv_over, __ATOMIC_RELAXED)))
		return 0;
	irql = ngos_spin_lock(&j->resv_lock);
	kj_mresv_refresh(j);
	n = j->mresv_over ? -1 : (s64)j->nmresv;
	ngos_spin_unlock(&j->resv_lock, irql);
	return n;
}

/*
 * The lowest record that became free for the allocator (its free is in place) since the last call, -1 when none: the
 * allocator lowers its search start to it (the search goes past held records, see ntfs_mft_record_alloc).
 */
s64 kshim_mresv_released(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	unsigned char irql;
	s64 r;
	if (!j)
		return -1;
	irql = ngos_spin_lock(&j->resv_lock);
	kj_mresv_refresh(j);
	r = j->mresv_rel;
	j->mresv_rel = S64_MAX;
	ngos_spin_unlock(&j->resv_lock, irql);
	return r == S64_MAX ? -1 : r;
}

/* For the journal report: records freed in the transaction that made them (handed out at once), held, most held at once. */
void kshim_mresv_counts(struct block_device *b, unsigned long *same, unsigned long *held, unsigned long *peak)
{
	struct kshim_jnl *j = b->jnl;
	*same = j ? j->mresv_same : 0;
	*held = j ? j->mresv_held_total : 0;
	*peak = j ? j->mresv_peak : 0;
}

/* ------------------------------------------------------------ watched counters */
#define KSHIM_WATCHES 32
static struct { atomic64_t *v; unsigned long n; } kshim_watch[KSHIM_WATCHES];

int kshim_watch_add(atomic64_t *v)
{
	for (int i = 0; i < KSHIM_WATCHES; i++)
		if (!kshim_watch[i].v) {
			kshim_watch[i].v = v;
			kshim_watch[i].n = 0;
			return 0;
		}
	return -ENOSPC;
}

void kshim_watch_del(atomic64_t *v)
{
	for (int i = 0; i < KSHIM_WATCHES; i++)
		if (kshim_watch[i].v == v)
			kshim_watch[i].v = NULL;
}

unsigned long kshim_watch_count(atomic64_t *v)
{
	for (int i = 0; i < KSHIM_WATCHES; i++)
		if (kshim_watch[i].v == v)
			return kshim_watch[i].n;
	return 0;
}

int kshim_watch_known(atomic64_t *v)
{
	for (int i = 0; i < KSHIM_WATCHES; i++)
		if (kshim_watch[i].v == v)
			return 1;
	return 0;
}

void kshim_watch_hit(atomic64_t *v)
{
	for (int i = 0; i < KSHIM_WATCHES; i++)
		if (kshim_watch[i].v == v)
			kshim_watch[i].n++;
}

/* The dirty flag is a real request: the headers written from now on say so (until cleared). */
void kshim_jnl_set_keep(struct block_device *b, int keep)
{
	struct kshim_jnl *j = b->jnl;
	if (j && !j->readonly)
		j->keep = keep;
}

/* The core reported errors: the header says so (needs repair) from now on, so no mount clears the dirty flag. */
void kshim_jnl_mark_errors(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (!j || j->readonly)
		return;
	if (!__atomic_exchange_n(&j->errors, 1, __ATOMIC_SEQ_CST))
		printk(KERN_ERR "journal: the core reported errors: the volume stays marked for repair\n");
	/*
	 * The header with the mark is written here, except: over a COMMITTED header whose transaction could not be
	 * applied (failed: its replay is what the next mount needs); when the mark is on the medium already; and while
	 * the journal I/O of a sealed transaction owns the header page (it runs without the volume lock; the headers it
	 * writes carry the mark once j->errors is set).  Reached from shared (read) holders too: one writer at a time
	 * (errors_writing).  Until errors_durable is set, kshim_jnl_errors_pending keeps ngc_dirty true, so the flusher
	 * calls this again.
	 */
	if (j->failed || j->errors_durable || j->rnpages || __atomic_load_n(&j->sstate, __ATOMIC_ACQUIRE) == KJ_S_RUNNING ||
	    __atomic_exchange_n(&j->errors_writing, 1, __ATOMIC_SEQ_CST))
		return;
	if (!kj_hdr_write(b, j, KJ_ST_ERRORS, 0, 0, 0, 1, j->vol_usn))
		j->errors_durable = 1;
	__atomic_store_n(&j->errors_writing, 0, __ATOMIC_SEQ_CST);
}

int kshim_jnl_errors_pending(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	return j && !j->readonly && j->errors && !j->errors_durable && !j->failed;
}

unsigned long kshim_jnl_capacity(struct block_device *b)
{
	return b->jnl ? (unsigned long)b->jnl->capacity : 0;
}

/* Read-only mount: a committed transaction is shown through the overlay instead of being written. */
int kshim_jnl_ro_page(struct block_device *b, u64 blk, u8 mask, const u8 *data)
{
	struct kshim_jnl *j = b->jnl;
	struct kj_ent *e;
	if (!j) {
		j = kzalloc(sizeof(*j), GFP_KERNEL);
		if (!j)
			return -ENOMEM;
		j->readonly = 1;
		b->jnl = j;
	}
	e = kj_find(j, blk);
	if (!e) {
		e = kzalloc(sizeof(*e), GFP_KERNEL);
		if (e)
			e->data = kmalloc(KJ_PAGE, GFP_KERNEL);
		if (!e || !e->data) {
			kfree(e);
			return -ENOMEM;
		}
		e->blk = blk;
		e->next = j->hash[blk % KJ_BUCKETS];
		j->hash[blk % KJ_BUCKETS] = e;
		j->npages++;
	}
	for (int s = 0; s < 8; s++)
		if (mask & (1u << s)) {
			memcpy(e->data + s * KJ_SECT, data + s * KJ_SECT, KJ_SECT);
			e->mask |= 1u << s;
		}
	return 0;
}

/*
 * The overlay could not take a write: everything goes in place until the next commit, once the
 * UNJOURNALED header is on the medium.  Nonzero: it is not, and the write must fail.
 */
int kshim_jnl_degrade(struct block_device *b)
{
	struct kshim_jnl *j = b->jnl;
	if (j)
		kj_settle(j);
	if (j && j->failed)
		return -EIO;
	if (!j || j->degraded)
		return 0;
	if (j->strict) {
		j->refused = 1;
		return -ENOMEM;
	}
	kshim_home_all(b);
	kj_mrec_gen_next(j);	/* writes go in place from here: a record allocated before may be on the medium */
	printk(KERN_ERR "journal: out of memory for the overlay: writing in place until the next commit\n");
	if (kj_hdr_write(b, j, KJ_ST_UNJOURNALED, 0, 0, 0, 1, j->vol_usn))
		return -EIO;
	j->degraded = 1;
	return 0;
}
