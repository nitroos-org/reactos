// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ngfsck.c - a fast read-only consistency check of a mounted (still read-only) volume, run before
 * the volume goes read-write.  It reads $MFT, $MFT:$BITMAP, $Bitmap and every directory index
 * straight from the device and looks for the damage that makes further writes unsafe:
 *   - an in-use MFT record that is unreadable (magic, fixups, header, attribute chain);
 *   - an in-use record whose bit in $MFT:$BITMAP is clear (the record would be handed out again);
 *   - a cluster referenced by a record but free in $Bitmap, or referenced twice (cross-link);
 *   - a mapping pair outside the volume;
 *   - a directory index entry that names a free record or a record of another sequence number;
 *   - an extension record whose base record is not in use.
 * Leaks (clusters or records marked used that nothing references) are counted and reported but do
 * not make the volume read-only: they cannot cause a double allocation.
 * Something in use that its bitmap marks free (an in-use record clear in $MFT:$BITMAP, a cluster
 * referenced once and free in $Bitmap) is damage for a plain check; the mount-time check and a check
 * with repair count it apart and set the bits (NGC_FSCK_DEFER_MARKS, NGC_FSCK_MARKS, NGC_FSCK_FIX): a
 * set bit loses nothing.  One way a volume gets there: another driver wrote it (allocating a record)
 * while a journal transaction of ours was still to be replayed, and the replay put back the older
 * bitmap page.
 * The NTFS format knowledge here comes from the documented on-disk layout (the core's layout.h);
 * mapping pairs and fixups are decoded by the core's own functions.
 */
#include <kshim.h>
#include "ntfs/ntfs.h"
#include "ntfs/attrib.h"
#include "ntfs/inode.h"
#include "ntfs/mft.h"
#include "ntfs/runlist.h"
#include "ntfs/bitmap.h"
#include "ntfs/lcnalloc.h"
#include "ntfs/dir.h"
#include "ntfs/index.h"
#include "ntfs/collate.h"
#include "ngfsck.h"
#include "ngfsck_acc.h"	/* the bounded accessors: every on-disk structure parsed here goes through them */
#include <ngos.h>

int kshim_dev_rw(struct block_device *b, int write, u64 off, void *buf, size_t len);

/* Cluster bitmaps above this size (16 MB: 512 GB of 4 KB clusters) are not checked cluster by cluster. */
#define NGF_MAX_CBMP (16u << 20)
#define NGF_CHUNK (256u << 10)
#define NGF_MAX_REPORT 12
#define NGF_MAX_STALE 65536	/* stale names, orphans, lost index blocks recorded for a repair (more: nothing is repaired) */
/* Whether a base's attribute list on the medium names an extension record (ngf_ext_listing). */
#define NGF_EXT_LISTED		0	/* the list names it (or not judged) */
#define NGF_EXT_UNLISTED	1	/* not named by the list (or no list): an orphan extension, freed */
#define NGF_EXT_UNDECIDED	2	/* not named, and it holds an attribute the list knows nowhere: left, read-only */
#define NGF_EXT_NAME		3	/* the list cannot be read and it holds a $FILE_NAME: left, read-only */
#define NGF_EXT_ADOPT		4	/* the list cannot be read: taken for the list written again */
/*
 * The rebuild of a directory index from the file records (ngf_rebuild): off in this release.  A directory whose index
 * structure is damaged beyond the exact repairs, or whose duplicate name has no exact removal, is reported (the finding names
 * the directory) and keeps the volume read-only; chkdsk names it as what blocks.
 */
#define NGF_REBUILD 0

struct ngf {
	struct ntfs_volume *vol;
	struct block_device *b;
	struct ngc_fsck_res *r;
	u8 *mftbmp;		/* $MFT:$BITMAP */
	u64 mftbmp_bits;
	u8 *lcnbmp;		/* $Bitmap */
	u8 *ref;		/* clusters referenced by records */
	u16 *seq;		/* per record: sequence number, 0 = not in use */
	u8 *isdir;
	u8 *ok;			/* records pass 1 validated: the only ones pass 2 parses */
	u8 *leakrec;		/* with fix: records marked in $MFT:$BITMAP that are not in use */
	u8 *unmrec;		/* with marks: in-use records whose $MFT:$BITMAP bit is clear */
	/*
	 * Per base record, its extended attributes as pass 1 saw them (NGF_EA_*); NULL (no memory): the pair is not checked.
	 * With NGC_FSCK_DROP_STALE, the base records whose broken pair the repair removes (bad_eas).
	 */
	u8 *eafl;
	u64 *eafix;
	unsigned int neafix;
	bool eafix_lost;
	/* With NGC_FSCK_DROP_STALE, the base records whose reparse flag the repair sets (rp_noflag; NGF_RP_* in eafl). */
	u64 *rpfix;
	unsigned int nrpfix;
	bool rpfix_lost;
	int fix;		/* the NGC_FSCK_* bits of the caller */
	bool marks;		/* unmarked records and clusters are counted (and maybe repaired), not damage */
	bool mft_whole;	/* every record of $MFT was checked (the record count is the $MFT size) */
	u64 nrec;
	u64 tail_leaks;	/* bits set in $MFT:$BITMAP past the end of $MFT (records nrec and up) */
	u8 *rec;		/* one record */
	u8 *chunk;		/* records being walked */
	u8 *ib;			/* one index block */
	struct ngf_stale **stale;	/* with NGC_FSCK_DROP_STALE: the stale names found, to be removed */
	unsigned int nstale;
	bool stale_lost;	/* a stale name could not be recorded (too many, no memory): none is removed */
	/*
	 * Names of the records (pass 1) against the directory entries (pass 2): every $FILE_NAME of every record in use, in its
	 * base record or in an extension record, as (base record, hash of parent reference + namespace + name, parent record,
	 * seen); sorted by record after pass 1, nstart[rec] .. nstart[rec + 1] are a record's names.  seen = a reachable
	 * directory entry with that name was found.  named = any of the record's names was seen.  names_on false when there is no
	 * memory (or more than NGF_MAX_NAMES names): then neither a name a record does not carry nor a missing name is looked for.
	 * key: the offset in nkey of the name's whole key (ngf_key_put: parent reference, namespace, length, name); the hash is
	 * only a filter, an entry is the name only if its key equals this key byte for byte (ngf_fn_key_eq).
	 */
	struct ngf_name { u32 rec, h, parent; u32 seen; u32 key; } *names;
	u32 nnames, maxnames;
	u8 *nkey;		/* the names' keys, packed (see key above) */
	u32 nkeylen, maxnkey;
	u32 *nstart;
	bool names_on;
	u8 *named;
	u8 *skipped;		/* directories whose index was not walked (their entries are not known) */
	u64 *orph;		/* with NGC_FSCK_DROP_STALE: the orphans found */
	unsigned int norph;
	bool orph_lost;
	u64 (*lostib)[2];	/* with NGC_FSCK_DROP_STALE: lost index blocks (directory, byte position in $INDEX_ALLOCATION) */
	unsigned int nlostib;
	bool lostib_lost;
	u64 (*umib)[2];		/* with NGC_FSCK_DROP_STALE: unmarked index blocks (directory, block number) */
	unsigned int numib;
	bool umib_lost;
	u64 (*outn)[2];		/* with NGC_FSCK_DROP_STALE: nodes with subtrees outside the allocation or empty leaves (directory,
				   block or -1: the root) */
	unsigned int noutn;
	bool outn_lost;
	u64 rbd[64];		/* directories to rebuild (ngf_rebuild_mark) */
	unsigned int nrbd;
	bool rbd_lost;
	/* Attribute lists (ngf_alists): extension records (base, record), base records with a list, the lists that do not match. */
	/* bseq: the base's sequence number the extension names; st: whether its base's list names it (NGF_EXT_*, ngf_ext_listing) */
	struct ngf_ext { u64 base, no; u16 bseq; u8 st; u8 pad0; u16 pad[2]; } *ext;
	unsigned int next, maxext;
	u64 *alb;
	unsigned int nalb, maxalb;
	bool al_lost;
	u64 *badal;
	unsigned int nbadal, maxbadal;
	u64 *cpast;		/* directories whose index allocation is mapped past its size, to cut (see past_extents) */
	unsigned int ncpast, maxcpast;
	struct ngf_stale **nless;	/* entries naming a record that holds no $FILE_NAME (see nameless): their keys restored */
	unsigned int nnless, maxnless;
	bool nless_lost;
	char pend[128];		/* the finding reported last, not yet counted by a repairable class (ngf_settle) */
	unsigned int pend_sum;
	bool pend_on;
	u64 *pbd;		/* directories whose index bitmap marks blocks past the allocation (see past_bits) */
	unsigned int npbd, maxpbd;
	bool pbd_lost;
	u64 *ubd;		/* directories whose non-resident index bitmap is initialized short of its size (see uninit_bits) */
	unsigned int nubd, maxubd;
	bool ubd_lost;
	/*
	 * Unlinked index blocks (see unlinked_iblocks), per directory while its blocks are walked (ngf_dir), one bit per block
	 * number below NGF_ULB_BITS: lrefb, a node entry of the root or of a block in use points at it; lokb, a block in use
	 * with INDX magic and good fixups; ldupb, every entry of the block is a copy of a name a lookup finds elsewhere (only
	 * then may the repair clear its bit).  lhi: one past the highest block number touched (what is cleared afterwards).
	 */
	u8 *lrefb, *lokb, *ldupb;
	u64 lhi;
	u32 lvbits, libs;	/* the directory's subnode VCN shift and index block size, for the node entries */
	u64 (*ulb)[2];		/* with NGC_FSCK_DROP_STALE: unlinked index blocks the repair clears (directory, block number) */
	unsigned int nulb, maxulb;
	bool ulb_lost;
	u64 fdir[16];		/* directories where a repair of this run failed: not written again in this run (ngf_dir_fail) */
	unsigned int nfdir;
	bool fdir_all;		/* more of them than fdir holds: no directory is written again in this run */
	u64 *oext;		/* orphan extension records (see orphan_exts) */
	unsigned int noext, maxoext;
	bool oext_lost;
	/*
	 * Duplicate names: the entries of the directory being walked that name a record by one of its names (the name's slot in
	 * names, whose key the entry's key equals byte for byte; reference), sorted at the end of the directory: two equal ones are
	 * the same name of the same record twice, never two names whose hashes collide (a split whose old block
	 * was not trimmed yet: one copy out of order).  Not damage; recorded for the repair (ngf_drop_dups).
	 */
	struct ngf_dent { u32 h; u32 key; __le64 mref; } *dent;	/* key: the name's key in nkey (its first equal one) */
	unsigned int ndent, maxdent;
	bool dent_lost;
	struct ngf_dup { u64 dir; __le64 mref; u32 key; u32 done; } *dups;	/* key: in nkey, the exact name to remove */
	unsigned int ndups;
	bool dups_lost;
	struct ngf_dirv *dv;	/* the directory being walked, whole (NULL: reachability judged by the ordered walk, ow_*) */
	/*
	 * The ordered walk (ngf_ow_walk) of a directory not held whole: the blocks a descent reaches (ow_rb, one bit per block)
	 * and the entries no lookup lands on (ow_bad: block number, -1 for the root, and offset), sorted.  ow_on: judged.
	 */
	bool ow_on;
	bool ow_deferred;	/* the directory has an attribute list: ngf_dir_core walks it */
	u8 *ow_buf[34];		/* one block buffer per tree level of the walk (64 KiB each, allocated on first use) */
	u8 *ow_rb;
	u8 *ow_um;		/* blocks the walk reached whose index $BITMAP bit is clear (unmarked index blocks): in use */
	u64 ow_nblk;
	struct ngf_owbad { s64 node; u32 ofs; u32 pad; } *ow_bad;
	unsigned int ow_nbad, ow_maxbad;
	/*
	 * Blocks two node entries point at (ngf_ow_twice): per block, the first node entry the walk came by (its node, -1 the root;
	 * the VCN it names; whether it is the end entry and the only entry of its node) and how the block's keys lay against that
	 * entry's range (1 all inside, -1 all outside, 0 neither or not a leaf).  tps: the stale node entries decided (the entry
	 * of @node naming @vcn; @freebn a node left with no entry by the cut, freed; @tvcn the block it named), for ngf_cut_node.
	 */
	/* ofs: the entry's offset in its node's index header (two entries of one node can name the same block). */
	struct ngf_owfp { s64 node; s64 vcn; s8 st; u8 endonly; u8 pad[2]; u32 ofs; } *ow_fp;
	struct ngf_tps { u64 dir; s64 node; s64 vcn; s64 freebn; s64 tvcn; u32 ofs; u32 pad; } *tps;
	unsigned int ntps, maxtps;
	bool tps_lost;
	/*
	 * Node splits cut short (ngf_ow_half_split): in the directory being walked, the entries of block trim_bn from trim_ofs on
	 * are the moved ones (not judged: the trim removes them); with a repair each is recorded in trims.
	 */
	bool trim_cur;
	s64 trim_bn;
	u32 trim_ofs;
	struct ngf_trim { u64 dir; u64 bn; u32 ofs; u32 pad; s64 cvcn, svcn; } *trims;	/* svcn: the new node (sibling) */
	unsigned int ntrims;
	bool trims_lost;
	s64 cur_node;		/* where the entries ngf_entries walks are: -1 the index root, else the block number */
};

/* Swaps two elements of @size bytes. */
static void ngf_swap(u8 *a, u8 *b, size_t size)
{
	while (size--) {
		u8 t = *a;
		*a++ = *b;
		*b++ = t;
	}
}

/*
 * Heapsort: the check sorts arrays of one entry per name of the volume or of a directory (hundreds of thousands); the shim's
 * sort() is an insertion sort, quadratic, meant for the core's short arrays.  O(n log n), in place, no allocation.
 */
static void ngf_sort(void *base, size_t num, size_t size, int (*cmp)(const void *, const void *))
{
	u8 *b = base;
	size_t start, end, root, child;
	if (num < 2)
		return;
	for (start = num / 2; start-- > 0;) {
		for (root = start; (child = 2 * root + 1) < num; root = child) {
			if (child + 1 < num && cmp(b + child * size, b + (child + 1) * size) < 0)
				child++;
			if (cmp(b + root * size, b + child * size) >= 0)
				break;
			ngf_swap(b + root * size, b + child * size, size);
		}
	}
	for (end = num - 1; end > 0; end--) {
		ngf_swap(b, b + end * size, size);
		for (root = 0; (child = 2 * root + 1) < end; root = child) {
			if (child + 1 < end && cmp(b + child * size, b + (child + 1) * size) < 0)
				child++;
			if (cmp(b + root * size, b + child * size) >= 0)
				break;
			ngf_swap(b + root * size, b + child * size, size);
		}
	}
}

static int ngf_dent_cmp(const void *a, const void *b)
{
	const struct ngf_dent *x = a, *y = b;
	if (x->h != y->h)
		return x->h < y->h ? -1 : 1;
	if (x->key != y->key)
		return x->key < y->key ? -1 : 1;
	if (x->mref != y->mref)
		return le64_to_cpu(x->mref) < le64_to_cpu(y->mref) ? -1 : 1;
	return 0;
}

/* One named entry of the directory being walked. */
static void ngf_dent_add(struct ngf *f, u32 h, u32 key, __le64 mref)
{
	if (f->dent_lost)
		return;
	if (f->ndent == f->maxdent) {
		unsigned int n = f->maxdent ? 2 * f->maxdent : 256;
		struct ngf_dent *d = n <= (1u << 22) ? kvmalloc(n * sizeof(*d), GFP_KERNEL) : NULL;
		if (!d) {
			f->dent_lost = true;	/* duplicates are not looked for in this directory */
			return;
		}
		if (f->dent)
			memcpy(d, f->dent, f->ndent * sizeof(*d));
		kvfree(f->dent);
		f->dent = d;
		f->maxdent = n;
	}
	f->dent[f->ndent].h = h;
	f->dent[f->ndent].key = key;
	f->dent[f->ndent++].mref = mref;
}

/* A copy of a name to remove (ngf_drop_dup), recorded only for a repair: @key the name's whole key in nkey. */
static void ngf_dup_add(struct ngf *f, u64 dir, __le64 mref, u32 key)
{
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (!f->dups || f->ndups >= NGF_MAX_STALE) {
		f->dups_lost = true;
		return;
	}
	f->dups[f->ndups].dir = dir;
	f->dups[f->ndups].mref = mref;
	f->dups[f->ndups].done = 0;
	f->dups[f->ndups++].key = key;
}

/* End of a directory: equal neighbours after sorting are duplicate names. */
static void ngf_dent_done(struct ngf *f, u64 dir)
{
	unsigned int i;
	if (!f->dent_lost && f->ndent > 1) {
		ngf_sort(f->dent, f->ndent, sizeof(*f->dent), ngf_dent_cmp);
		for (i = 1; i < f->ndent; i++) {
			if (ngf_dent_cmp(&f->dent[i - 1], &f->dent[i]))
				continue;
			f->r->dup_entries++;
			if (f->r->dup_entries <= NGF_MAX_REPORT)
				printk(KERN_WARNING "CHECK (duplicate): directory %llu: record %llu named twice by the same name\n",
				       dir, (unsigned long long)MREF_LE(f->dent[i].mref));
			if (!(f->fix & NGC_FSCK_DROP_STALE))
				continue;
			if (!f->dups || f->ndups >= NGF_MAX_STALE) {
				f->dups_lost = true;
				continue;
			}
			f->dups[f->ndups].dir = dir;
			f->dups[f->ndups].mref = f->dent[i].mref;
			f->dups[f->ndups].done = 0;
			f->dups[f->ndups++].key = f->dent[i].key;
		}
	}
	f->ndent = 0;
	f->dent_lost = false;
}

/* An index block marked in use whose contents are not an index block: recorded for the repair (ngf_drop_stale). */
static void ngf_lost_iblock(struct ngf *f, u64 dir, u64 pos)
{
	f->r->lost_iblocks++;
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (!f->lostib || f->nlostib >= NGF_MAX_STALE) {
		f->lostib_lost = true;
		return;
	}
	f->lostib[f->nlostib][0] = dir;
	f->lostib[f->nlostib++][1] = pos;
}

/* An unmarked index block (see unmarked_iblocks): reported, and recorded for the repair (ngf_drop_stale). */
static void ngf_unmarked_iblock(struct ngf *f, u64 dir, u64 bn)
{
	f->r->unmarked_iblocks++;
	if (f->r->unmarked_iblocks <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (unmarked): directory %llu: index block %llu is in a node's subtree but free in the index $BITMAP\n",
		       dir, bn);
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (!f->umib || f->numib >= NGF_MAX_STALE) {
		f->umib_lost = true;
		return;
	}
	f->umib[f->numib][0] = dir;
	f->umib[f->numib++][1] = bn;
}

static void ngf_fatal(struct ngf *f, const char *fmt, ...);

/*
 * Node @node (a block number, or -1: the index root) of directory @dir, recorded to be rewritten without its subtrees outside
 * the allocation and its empty leaves (ngf_cut_node).
 */
static void ngf_node_rec(struct ngf *f, u64 dir, u64 node)
{
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (f->noutn && f->outn[f->noutn - 1][0] == dir && f->outn[f->noutn - 1][1] == node)
		return;		/* the node is rewritten once */
	if (!f->outn || f->noutn >= NGF_MAX_STALE || !f->names_on) {
		f->outn_lost = true;	/* without the names of the records, the names that go cannot be judged */
		return;
	}
	f->outn[f->noutn][0] = dir;
	f->outn[f->noutn++][1] = node;
}

/* A node entry of block @node whose subtree (VCN @vcn) is outside the allocation (see outside_subtrees): damage, recorded. */
static bool ngf_grow(void **p, unsigned int *max, unsigned int n, size_t size, unsigned int cap);
static inline int tbit(const u8 *m, u64 i);

/*
 * Directory @dir's index bitmap (@bits, @blen bytes) for an index of @nblk blocks: the bits set at or past @nblk (see past_bits),
 * reported and recorded for the repair.
 */
static void ngf_past_bits(struct ngf *f, u64 dir, const u8 *bits, u32 blen, u64 nblk)
{
	u64 b, n = 0;
	for (b = nblk; b < (u64)blen * 8; b++)
		n += tbit(bits, b);
	if (!n)
		return;
	f->r->past_bits++;
	if (f->r->past_bits <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (bitmap): directory %llu: its index bitmap marks %llu blocks at or past the end of the index "
		       "allocation (%llu blocks)\n", dir, n, nblk);
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (ngf_grow((void **)&f->pbd, &f->maxpbd, f->npbd, sizeof(u64), NGF_MAX_STALE))
		f->pbd[f->npbd++] = dir;
	else
		f->pbd_lost = true;
}

/* Block numbers the unlinked-block bits cover (8 KiB per bitmap): a directory index of more blocks is not judged past it. */
#define NGF_ULB_BITS (65536u)
static inline void sbit(u8 *m, u64 i);
static s64 ngf_ie_vcn(const struct index_entry *ie, u32 len);

/* A node entry @ie (@len bytes) of the root or of a block in use points at a block: noted (see lrefb). */
static void ngf_ulb_ref(struct ngf *f, const struct index_entry *ie, u32 len)
{
	s64 vcn = ngf_ie_vcn(ie, len);
	u64 bn;
	if (!f->lrefb || vcn < 0 || !f->libs)
		return;
	bn = ngf_vcn_bn(vcn, f->lvbits, f->libs);
	if (bn < NGF_ULB_BITS) {
		sbit(f->lrefb, bn);
		if (bn + 1 > f->lhi)
			f->lhi = bn + 1;
	}
}

/*
 * Directory @dir's index block @bn is in use (its bit set), an index block (INDX magic, good fixups) and no node entry of the
 * root or of a block in use points at it: an unlinked index block (see unlinked_iblocks).  Reported; recorded for the repair
 * only when @clear: every entry it holds was judged, by a walk that finished, an entry a lookup does not reach (unreach_entries)
 * or a duplicate.  Such an entry is not a name of its record: a record that only this block named is an orphan, which the
 * repair enters again before any removal.  An entry not so judged (a stale name, a key not judged) keeps the block.
 */
static void ngf_unlinked_iblock(struct ngf *f, u64 dir, u64 bn, bool clear)
{
	f->r->unlinked_iblocks++;
	if (f->r->unlinked_iblocks <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (unlinked): directory %llu: index block %llu marked in use, no node points at it%s\n",
		       dir, (unsigned long long)bn, clear ? "" : " (holds names found nowhere else, or not judged: left)");
	if (!(f->fix & NGC_FSCK_DROP_STALE) || !clear)
		return;
	if (ngf_grow((void **)&f->ulb, &f->maxulb, f->nulb, sizeof(*f->ulb), NGF_MAX_STALE)) {
		f->ulb[f->nulb][0] = dir;
		f->ulb[f->nulb++][1] = bn;
	} else {
		f->ulb_lost = true;
	}
}

/*
 * Directory @dir's non-resident index bitmap is initialized up to @init of its @size bytes (see uninit_bits): reported and
 * recorded for the repair.
 */
static void ngf_uninit_bits(struct ngf *f, u64 dir, s64 init, s64 size)
{
	if (init >= size)
		return;
	f->r->uninit_bits++;
	if (f->r->uninit_bits <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (bitmap): directory %llu: its index bitmap is initialized up to byte %lld of %lld\n", dir,
		       (long long)init, (long long)size);
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (ngf_grow((void **)&f->ubd, &f->maxubd, f->nubd, sizeof(u64), NGF_MAX_STALE))
		f->ubd[f->nubd++] = dir;
	else
		f->ubd_lost = true;
}

static void ngf_outside(struct ngf *f, u64 dir, u64 node, s64 vcn)
{
	ngf_fatal(f, "directory %llu: node block %llu points at index block VCN %lld, outside the index allocation", dir, node, vcn);
	f->r->outside_subtrees++;
	ngf_node_rec(f, dir, node);
}

/* Block @bn, a leaf with no entry, is the subtree of an entry of node @node (-1: the root): see empty_leaves.  Recorded. */
static void ngf_empty_leaf(struct ngf *f, u64 dir, s64 node, u64 bn)
{
	f->r->empty_leaves++;
	if (f->r->empty_leaves <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (empty leaf): directory %llu: index block %llu is a leaf with no entry\n", dir, bn);
	ngf_node_rec(f, dir, (u64)node);
}

/*
 * A directory whose index structure is damaged in a way no exact repair covers (see rebuild_dirs): recorded for the rebuild
 * (at most NGF_MAX_REBUILD directories per check; more: none is rebuilt).
 */
#define NGF_MAX_REBUILD 64
static void ngf_rebuild_mark(struct ngf *f, u64 dir)
{
	unsigned int i;
	/* The rebuild off: the finding is damage no repair covers (ngf_settle names it), the volume stays read-only. */
	if (!NGF_REBUILD)
		return;
	f->r->rebuild_fatal++;
	for (i = 0; i < f->nrbd; i++)
		if (f->rbd[i] == dir)
			return;
	f->r->rebuild_dirs++;
	if (f->nrbd >= NGF_MAX_REBUILD) {
		f->rbd_lost = true;
		return;
	}
	f->rbd[f->nrbd++] = dir;
}

/* A finding of damage to directory @dir's index structure: reported as damage and recorded for the rebuild. */
#define ngf_struct(f, dir, ...) do { ngf_fatal(f, __VA_ARGS__); ngf_rebuild_mark(f, dir); } while (0)

/*
 * At most this many names are kept (20 bytes each: 160 MB), and their keys in at most NGF_MAX_NKEY bytes; more and the name
 * checks are left out.
 */
#define NGF_MAX_NAMES (8u << 20)
#define NGF_MAX_NKEY (256u << 20)

/* The packed key at offset @off of nkey (ngf_key_pack). */
static inline const u8 *ngf_key(struct ngf *f, u32 off)
{
	return f->nkey + off;
}

/* One $FILE_NAME @fn (passed ngf_fn_ok) of record @rec (pass 1): its hash, its whole key and its parent. */
static void ngf_name_add(struct ngf *f, u32 rec, const struct file_name_attr *fn, u32 parent)
{
	u32 kl = NGF_KEY_LEN(fn->file_name_length);
	if (!f->names_on)
		return;
	if (f->maxnkey - f->nkeylen < kl) {
		u32 n = f->maxnkey ? 2 * f->maxnkey : (64u << 10);
		u8 *p = n <= NGF_MAX_NKEY ? kvmalloc(n, GFP_KERNEL) : NULL;
		if (!p) {
			f->names_on = false;	/* not judged at all rather than judged on half the names */
			return;
		}
		if (f->nkey)
			memcpy(p, f->nkey, f->nkeylen);
		kvfree(f->nkey);
		f->nkey = p;
		f->maxnkey = n;
	}
	if (f->nnames == f->maxnames) {
		u32 n = f->maxnames ? 2 * f->maxnames : 4096;
		struct ngf_name *p = n <= NGF_MAX_NAMES ? kvmalloc((size_t)n * sizeof(*p), GFP_KERNEL) : NULL;
		if (!p) {
			f->names_on = false;	/* not judged at all rather than judged on half the names */
			return;
		}
		if (f->names)
			memcpy(p, f->names, (size_t)f->nnames * sizeof(*p));
		kvfree(f->names);
		f->names = p;
		f->maxnames = n;
	}
	f->names[f->nnames].rec = rec;
	f->names[f->nnames].h = ngf_fnhash(fn);
	f->names[f->nnames].parent = parent;
	f->names[f->nnames].key = f->nkeylen;
	f->names[f->nnames++].seen = 0;
	f->nkeylen += ngf_key_pack(fn, f->nkey + f->nkeylen);
}

/*
 * The slot of record @t's name whose key equals $FILE_NAME @fn's (passed ngf_fn_ok), the hash @h only a filter: in *@canon the
 * first such slot (the name's identity), the returned one unseen if one is (a record may carry the same name twice); 0 none,
 * else slot + 1.
 */
static u32 ngf_name_find(struct ngf *f, u64 t, const struct file_name_attr *fn, u32 h, u32 *canon)
{
	u32 first, end, k, hit = 0;
	first = f->nstart[t];
	end = f->nstart[t + 1];
	for (k = first; k < end; k++) {
		if (f->names[k].h != h || !ngf_fn_key_eq(fn, ngf_key(f, f->names[k].key)))
			continue;
		if (!hit)
			*canon = k;
		if (!hit || (f->names[hit - 1].seen && !f->names[k].seen))
			hit = k + 1;
	}
	return hit;
}

static int ngf_name_cmp(const void *a, const void *b)
{
	const struct ngf_name *x = a, *y = b;
	if (x->rec != y->rec)
		return x->rec < y->rec ? -1 : 1;
	return x->h < y->h ? -1 : x->h > y->h;
}

/* After pass 1: the names sorted by record and the index nstart (nrec + 1 entries).  false: no memory (names off). */
static bool ngf_names_index(struct ngf *f)
{
	u32 i, r = 0;
	if (!f->names_on)
		return false;
	f->nstart = kvmalloc((size_t)(f->nrec + 1) * sizeof(u32), GFP_KERNEL);
	if (!f->nstart) {
		f->names_on = false;
		return false;
	}
	if (f->nnames > 1)
		ngf_sort(f->names, f->nnames, sizeof(*f->names), ngf_name_cmp);
	for (i = 0; i < f->nnames; i++)
		while (r <= f->names[i].rec)
			f->nstart[r++] = i;
	while (r <= f->nrec)
		f->nstart[r++] = f->nnames;
	return true;
}

/* The names of record @t: [*first, *end) in f->names. */
static inline void ngf_names_of(struct ngf *f, u64 t, u32 *first, u32 *end)
{
	*first = f->nstart[t];
	*end = f->nstart[t + 1];
}

/* A directory index entry that names a record not in use (or of another sequence number): the directory and the key. */
struct ngf_stale {
	u64 dir;
	__le64 mref;		/* what the entry names, record and sequence number as on disk */
	u32 keylen;
	u32 amb;		/* a lost long name (ngf_longname_add) that another entry could be too: not given back */
	u8 key[];
};

/* The findings a repair covers (NGC_FSCK_NAMES_ONLY): each is counted by its class right after its ngf_fatal. */
static unsigned int ngf_rsum(const struct ngc_fsck_res *r)
{
	return r->stale_entries + r->orphans + r->lost_iblocks + r->outside_subtrees + r->rebuild_fatal + r->bad_alists +
	       r->orphan_exts + r->past_extents + r->nameless + r->bad_eas + r->rp_noflag;
}

/*
 * The finding reported last: if no repairable class counted it before the next finding (or the end of the check), no repair
 * covers it, and the first such one is what blocks (bwhy).
 */
static void ngf_settle(struct ngf *f)
{
	if (f->pend_on && ngf_rsum(f->r) == f->pend_sum && !f->r->bwhy[0])
		strscpy(f->r->bwhy, f->pend, sizeof(f->r->bwhy));
	f->pend_on = false;
}

static void ngf_fatal(struct ngf *f, const char *fmt, ...)
{
	va_list ap;
	char line[160];
	ngf_settle(f);
	f->r->fatal++;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (f->r->fatal <= NGF_MAX_REPORT)
		printk(KERN_ERR "CHECK: %s\n", line);
	if (!f->r->why[0])
		strscpy(f->r->why, line, sizeof(f->r->why));
	if (!f->r->bwhy[0]) {
		strscpy(f->pend, line, sizeof(f->pend));
		f->pend_sum = ngf_rsum(f->r);
		f->pend_on = true;
	}
}

/*
 * A repair that failed: counted in repair_errors, reported, and the first one kept in rwhy (what the mount log and chkdsk name
 * as what blocks).  The repairs of other files go on (each one is complete or not done); the removals wait (ngf_drop_stale).
 */
static void ngf_rfail(struct ngf *f, const char *fmt, ...)
{
	va_list ap;
	char line[160];
	f->r->repair_errors++;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (f->r->repair_errors <= NGF_MAX_REPORT)
		printk(KERN_ERR "CHECK (repair): %s\n", line);
	if (!f->r->rwhy[0])
		strscpy(f->r->rwhy, line, sizeof(f->r->rwhy));
}

/* At most this many failed repairs in a run: then the run stops (a failure that repeats for every file: memory, the device). */
#define NGF_MAX_RFAIL 8

static void ngf_dir_fail(struct ngf *f, u64 dir)
{
	unsigned int i;
	for (i = 0; i < f->nfdir; i++)
		if (f->fdir[i] == dir)
			return;
	if (f->nfdir < ARRAY_SIZE(f->fdir))
		f->fdir[f->nfdir++] = dir;
	else
		f->fdir_all = true;
}

static bool ngf_dir_failed(struct ngf *f, u64 dir)
{
	unsigned int i;
	if (f->fdir_all)
		return true;
	for (i = 0; i < f->nfdir; i++)
		if (f->fdir[i] == dir)
			return true;
	return false;
}

static void ngf_leak(struct ngf *f, const char *fmt, ...)
{
	va_list ap;
	char line[160];
	f->r->leaks++;
	if (f->r->leaks > NGF_MAX_REPORT)
		return;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printk(KERN_WARNING "CHECK (leak): %s\n", line);
}

/* Something in use that its bitmap marks free (a repair sets the bit); reported under the leak budget. */
static void ngf_unmarked(struct ngf *f, const char *fmt, ...)
{
	va_list ap;
	char line[160];
	if (f->r->unmarked_records + (f->r->unmarked_clusters ? 1 : 0) > NGF_MAX_REPORT)
		return;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printk(KERN_WARNING "CHECK (unmarked): %s\n", line);
}

static inline int tbit(const u8 *m, u64 i) { return (m[i >> 3] >> (i & 7)) & 1; }
static inline void sbit(u8 *m, u64 i) { m[i >> 3] |= (u8)(1u << (i & 7)); }

/* Whether block @bn of the directory being walked is an unmarked index block the walk reached (in use). */
static bool ngf_ow_um(struct ngf *f, u64 bn)
{
	return f->ow_um && bn < f->ow_nblk && tbit(f->ow_um, bn);
}

/* Finding text for a failed stream read: the device refused it (-EIO) or the runs do not cover it. */
static const char *ngf_rerr(int err)
{
	return err == -EIO ? "unreadable (device read failed)" : "unreadable";
}

/*
 * Reads [off, off+len) of the stream described by @rl (cluster runs) into @buf; holes read as zero.
 * -EINVAL when the runs do not cover the range, else the device read's error.
 */
static int ngf_read_rl(struct ngf *f, struct runlist_element *rl, u64 off, u8 *buf, u32 len)
{
	struct ntfs_volume *vol = f->vol;
	u64 pos = off, end = off + len;
	while (pos < end) {
		s64 vcn = (s64)(pos >> vol->cluster_size_bits);
		u64 run_end, n;
		while (rl && rl->length && rl->vcn + rl->length <= vcn)
			rl++;
		if (!rl || !rl->length || rl->vcn > vcn)
			return -EINVAL;
		run_end = (u64)(rl->vcn + rl->length) << vol->cluster_size_bits;
		n = min_t(u64, run_end, end) - pos;
		if (rl->lcn == LCN_HOLE) {
			memset(buf + (pos - off), 0, n);
		} else if (rl->lcn < 0) {
			return -EINVAL;
		} else {
			int err = kshim_dev_rw(f->b, 0, ((u64)rl->lcn << vol->cluster_size_bits) +
					       (pos - ((u64)rl->vcn << vol->cluster_size_bits)), buf + (pos - off), (size_t)n);
			if (err)
				return err;
		}
		pos += n;
	}
	return 0;
}

/* Writes @len bytes at @off of a non-resident stream with run list @rl, straight to the device (no holes).  0 or -errno. */
static int ngf_write_rl(struct ngf *f, struct runlist_element *rl, u64 off, u8 *buf, u32 len)
{
	struct ntfs_volume *vol = f->vol;
	u64 pos = off, end = off + len;
	while (pos < end) {
		s64 vcn = (s64)(pos >> vol->cluster_size_bits);
		u64 run_end, n;
		int err;
		while (rl && rl->length && rl->vcn + rl->length <= vcn)
			rl++;
		if (!rl || !rl->length || rl->vcn > vcn || rl->lcn < 0 || rl->lcn + rl->length > vol->nr_clusters)
			return -EINVAL;	/* a hole, or a run outside the volume: nothing is written */
		run_end = (u64)(rl->vcn + rl->length) << vol->cluster_size_bits;
		n = min_t(u64, run_end, end) - pos;
		err = kshim_dev_rw(f->b, 1, ((u64)rl->lcn << vol->cluster_size_bits) +
				   (pos - ((u64)rl->vcn << vol->cluster_size_bits)), buf + (pos - off), (size_t)n);
		if (err)
			return err;
		pos += n;
	}
	return 0;
}

/*
 * The whole stream of a system inode ($Bitmap, $MFT:$BITMAP) through the core's page cache.
 * NULL with *err -ENOMEM (no memory, or too large to check) or -EIO (unreadable).
 */
static u8 *ngf_read_inode(struct ngf *f, struct inode *vi, u64 *size, int *err)
{
	u64 sz = (u64)i_size_read(vi), pos;
	u8 *buf;
	*err = -ENOMEM;
	if (sz == 0 || sz > (64u << 20))
		return NULL;
	buf = kvmalloc((size_t)((sz + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1)), GFP_KERNEL);
	if (!buf)
		return NULL;
	for (pos = 0; pos < sz; pos += PAGE_SIZE) {
		struct folio *fo = read_mapping_folio(vi->i_mapping, (pgoff_t)(pos >> PAGE_SHIFT), NULL);
		if (IS_ERR(fo)) {
			kvfree(buf);
			*err = -EIO;
			return NULL;
		}
		memcpy(buf + pos, fo->data, min_t(u64, PAGE_SIZE, sz - pos));
		folio_put(fo);
	}
	*size = sz;
	*err = 0;
	return buf;
}

/* Marks the clusters of one non-resident attribute extent as referenced. */
static void ngf_runs(struct ngf *f, u64 mft_no, struct attr_record *a)
{
	struct ntfs_volume *vol = f->vol;
	struct runlist_element *rl, *r;
	size_t cnt = 0;
	if (f->r->fatal > 1000)
		return;
	rl = ntfs_mapping_pairs_decompress(vol, a, NULL, &cnt);
	if (IS_ERR(rl)) {
		ngf_fatal(f, "record %llu: attribute 0x%x has bad mapping pairs", mft_no, le32_to_cpu(a->type));
		return;
	}
	for (r = rl; r && r->length; r++) {
		s64 c;
		if (r->lcn < 0)
			continue;
		if (r->length < 0 || f->r->clusters > 2 * (u64)vol->nr_clusters) {
			ngf_fatal(f, "record %llu: runs reference more clusters than the volume has", mft_no);
			break;
		}
		if (r->lcn + r->length > vol->nr_clusters) {
			ngf_fatal(f, "record %llu: run %lld+%lld past the end of the volume", mft_no, r->lcn, r->length);
			continue;
		}
		f->r->clusters += r->length;
		if (mft_no == FILE_LogFile)
			f->r->log_clusters += r->length;
		else if (mft_no < 24)
			f->r->sys_clusters += r->length;
		else if (a->type == AT_INDEX_ALLOCATION)
			f->r->index_clusters += r->length;
		if (!f->ref)
			continue;
		/* One finding of each kind per run; every cluster of the run is still marked referenced. */
		int twice = 0, free = 0;
		for (c = r->lcn; c < r->lcn + r->length; c++) {
			if (tbit(f->ref, c) && !twice++)
				ngf_fatal(f, "record %llu: cluster %lld referenced twice", mft_no, c);
			sbit(f->ref, c);
			if (tbit(f->lcnbmp, c))
				continue;
			if (f->marks) {
				f->r->unmarked_clusters++;
				if (!free++)
					ngf_unmarked(f, "record %llu: cluster %lld in use but free in $Bitmap", mft_no, c);
			} else if (!free++) {
				ngf_fatal(f, "record %llu: cluster %lld in use but free in $Bitmap", mft_no, c);
			}
		}
	}
	kvfree(rl);
}

/* Two attribute records of one record with the same type and name (the name compared as stored). */
static bool ngf_attr_same_name(const struct attr_record *a, const struct attr_record *b)
{
	return a->name_length == b->name_length &&
	       !memcmp((const u8 *)a + le16_to_cpu(a->name_offset), (const u8 *)b + le16_to_cpu(b->name_offset),
		       2u * a->name_length);
}

#define NGF_EA_INFO	1	/* eafl: $EA_INFORMATION seen */
#define NGF_EA_DATA	2	/* eafl: $EA seen */
#define NGF_EA_KEEP	4	/* eafl: one of them non-resident or in an extension record */
#define NGF_RP_ATTR	8	/* eafl: a $REPARSE_POINT seen (base or extension record) */
#define NGF_RP_FLAG	16	/* eafl: the base record's resident $STANDARD_INFORMATION carries FILE_ATTR_REPARSE_POINT */
#define NGF_RP_SIRES	32	/* eafl: the base record holds a resident $STANDARD_INFORMATION (the flag can be set there) */
#define NGF_ORD_MAX	32	/* attributes of one record compared with each other for duplicates */

/*
 * Validates one in-use record (fixups already applied) and walks its attributes; false when the
 * record is malformed (pass 2 then leaves it alone).  Ranges are checked by subtraction.
 */
static bool ngf_record(struct ngf *f, u64 mft_no, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs, prev = 0, nseen = 0;
	struct attr_record *a, *seen[NGF_ORD_MAX];
	bool bad, order = false, si = false, ext = ngf_rec_is_ext(m);
	u64 base = ext ? MREF_LE(m->base_mft_record) : mft_no;
	if (ntfs_mft_record_check(vol, m, mft_no) || !ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs)) {
		ngf_fatal(f, "record %llu: corrupt header", mft_no);
		return false;
	}
	/* Every attribute through ngf_attr_next: header, name, value or mapping pairs offset inside the record. */
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		u32 t = le32_to_cpu(a->type), k;
		/*
		 * The attribute records of a record in order of their type, and no attribute twice: the same type and name twice
		 * is allowed only for the extents of one non-resident attribute (different lowest VCNs), and for names.
		 */
		if (t < prev)
			order = true;
		prev = t;
		for (k = 0; k < nseen && a->type != AT_FILE_NAME; k++) {
			if (seen[k]->type != a->type || !ngf_attr_same_name(seen[k], a))
				continue;
			if (!a->non_resident || !seen[k]->non_resident ||
			    a->data.non_resident.lowest_vcn == seen[k]->data.non_resident.lowest_vcn)
				order = true;
		}
		if (nseen < NGF_ORD_MAX)
			seen[nseen++] = a;
		if (a->type == AT_STANDARD_INFORMATION)
			si = true;
		/* A non-resident attribute's sizes (in its first extent): its data cannot be larger than its allocation. */
		if (a->non_resident && !a->data.non_resident.lowest_vcn &&
		    le64_to_cpu(a->data.non_resident.data_size) > le64_to_cpu(a->data.non_resident.allocated_size)) {
			ngf_fatal(f, "record %llu: attribute 0x%x: data size %lld larger than its allocated size %lld", mft_no, t,
				  (long long)le64_to_cpu(a->data.non_resident.data_size),
				  (long long)le64_to_cpu(a->data.non_resident.allocated_size));
			f->r->size_past_alloc++;
		}
		if (f->eafl && base < f->nrec) {
			if (a->type == AT_EA_INFORMATION)
				f->eafl[base] |= NGF_EA_INFO;
			else if (a->type == AT_EA)
				f->eafl[base] |= NGF_EA_DATA;
			if ((a->type == AT_EA_INFORMATION || a->type == AT_EA) && (a->non_resident || ext))
				f->eafl[base] |= NGF_EA_KEEP;
			if (a->type == AT_REPARSE_POINT)
				f->eafl[base] |= NGF_RP_ATTR;
			if (a->type == AT_STANDARD_INFORMATION && !ext && !a->non_resident) {
				u32 vl;
				struct standard_information *sinf = (struct standard_information *)ngf_res_val(a, &vl);
				if (sinf && vl >= offsetof(struct standard_information, file_attributes) + sizeof(__le32)) {
					f->eafl[base] |= NGF_RP_SIRES;
					if (sinf->file_attributes & FILE_ATTR_REPARSE_POINT)
						f->eafl[base] |= NGF_RP_FLAG;
				}
			}
		}
		if (a->type == AT_REPARSE_POINT)
			f->r->reparse++;
		if (f->names_on && a->type == AT_FILE_NAME && !a->non_resident) {
			/*
			 * Every name, in the base record or in an extension record: kept for the base.  One from an extension record
			 * is marked with it (seen = its number + 1): it counts only if the base's list names that record
			 * (ngf_names_unlisted, after pass 1).
			 */
			u32 vl;
			struct file_name_attr *fn = (struct file_name_attr *)ngf_res_val(a, &vl);
			u64 base = ngf_rec_is_ext(m) ? MREF_LE(m->base_mft_record) : mft_no;
			if (ngf_fn_ok(fn, vl) && base < f->nrec) {
				u64 p = MREF_LE(fn->parent_directory);
				u32 n0 = f->nnames;
				ngf_name_add(f, (u32)base, fn, p < f->nrec ? (u32)p : 0);
				if (base != mft_no && f->nnames == n0 + 1)
					f->names[n0].seen = (u32)mft_no + 1;
			}
		}
		if (a->non_resident)
			ngf_runs(f, mft_no, a);
	}
	if (bad) {
		ngf_fatal(f, "record %llu: attribute at %u is malformed (its length, name, value or mapping pairs lie outside it)",
			  mft_no, ofs);
		return false;
	}
	if (order) {
		ngf_fatal(f, "record %llu: its attribute records are out of order or hold the same attribute twice", mft_no);
		f->r->attr_order++;
	}
	/*
	 * A base record in use with no $STANDARD_INFORMATION is no file (a record taken for a file whose creation failed before
	 * its first attribute): not a record to mark in use or to keep.  The system files' records (below 24) are left out.
	 */
	if (!ext && !si && mft_no >= 24) {
		ngf_fatal(f, "record %llu: in use, holds no $STANDARD_INFORMATION", mft_no);
		f->r->no_stdinfo++;
	}
	return true;
}

static bool ngf_reach(struct ngf *f, struct index_entry *want, u32 want_ofs);

/* ntfs_collate of the keys of two index entries; -EINVAL too when a name does not fit its key. */
static int ngf_collate(struct ngf *f, __le32 cr, const struct index_entry *a, const struct index_entry *b)
{
	u32 al = le16_to_cpu(a->key_length), bl = le16_to_cpu(b->key_length);
	if (!ngf_key_ok(cr, &a->key, al) || !ngf_key_ok(cr, &b->key, bl))
		return -EINVAL;
	return ntfs_collate(f->vol, cr, &a->key, al, &b->key, bl);
}
static bool ngf_ow_reach(struct ngf *f, u32 ofs);

/* Records a stale name for NGC_FSCK_DROP_STALE (the entry was bounds-checked by the caller). */
static void ngf_stale_add(struct ngf *f, u64 dir, struct index_entry *ie)
{
	u32 klen = le16_to_cpu(ie->key_length);
	struct ngf_stale *s;
	if (!(f->fix & NGC_FSCK_DROP_STALE) || f->stale_lost)
		return;
	if (f->nstale >= NGF_MAX_STALE || !f->stale || klen < sizeof(struct file_name_attr) ||
	    klen > le16_to_cpu(ie->length) - sizeof(struct index_entry_header)) {
		f->stale_lost = true;
		return;
	}
	s = kmalloc(sizeof(*s) + klen, GFP_KERNEL);
	if (!s) {
		f->stale_lost = true;
		return;
	}
	s->dir = dir;
	s->mref = ie->data.dir.indexed_file;
	s->keylen = klen;
	s->amb = 0;
	memcpy(s->key, &ie->key, klen);
	f->stale[f->nstale++] = s;
}

/*
 * An entry naming a record that holds no $FILE_NAME (see nameless), or (@lng) a record whose long name in this directory was lost
 * while its DOS alias stayed (ngf_long_lost): reported, and its key kept for the repair (ngf_name_restore).  Two entries that
 * could each be the lost long name of one record: neither is given back (amb), the volume stays read-only for it.
 */
static void ngf_nameless_add(struct ngf *f, u64 dir, struct index_entry *ie, u64 t, bool lng)
{
	u32 klen = le16_to_cpu(ie->key_length), i;
	struct ngf_stale *s;
	if (lng)
		ngf_fatal(f, "directory %llu: entry names record %llu by a long name the record lost (its DOS name here stands alone)",
			  dir, t);
	else
		ngf_fatal(f, "directory %llu: entry names record %llu, which holds no name (its names were lost with a record)", dir, t);
	f->r->nameless++;
	if (!(f->fix & NGC_FSCK_DROP_STALE) || f->nless_lost)
		return;
	s = ngf_grow((void **)&f->nless, &f->maxnless, f->nnless, sizeof(*f->nless), NGF_MAX_STALE) ?
	    kmalloc(sizeof(*s) + klen, GFP_KERNEL) : NULL;
	if (!s) {
		f->nless_lost = true;
		return;
	}
	s->dir = dir;
	s->mref = ie->data.dir.indexed_file;
	s->keylen = klen;
	s->amb = 0;
	memcpy(s->key, &ie->key, klen);
	for (i = 0; lng && i < f->nnless; i++)
		if (f->nless[i]->dir == dir && MREF_LE(f->nless[i]->mref) == t)
			f->nless[i]->amb = s->amb = 1;
	f->nless[f->nnless++] = s;
}

/*
 * Whether entry key @fn (Win32 namespace, a whole $FILE_NAME of directory @dir) naming record @t of its sequence number is the
 * record's long name lost with an extension record: the record (validated) holds a DOS-namespace name in @dir and no Win32 (or
 * Win32 and DOS) name there.  A DOS alias never stands without its long name in its directory (both are written together, in
 * one record, by every create and rename), so the long name is the file's live name; the entry holds it whole.
 */
static bool ngf_long_lost(struct ngf *f, u64 t, u16 s, u64 dir, const struct file_name_attr *fn)
{
	u32 first = f->nstart[t], end = f->nstart[t + 1], k;
	bool dos = false;
	if (fn->file_name_type != FILE_NAME_WIN32 || MREF_LE(fn->parent_directory) != dir || !s || s != f->seq[t] ||
	    !tbit(f->ok, t))
		return false;
	for (k = first; k < end; k++) {
		u8 type = ngf_key(f, f->names[k].key)[8];
		if (f->names[k].parent != dir)
			continue;
		if (type == FILE_NAME_DOS)
			dos = true;
		else if (type == FILE_NAME_WIN32 || type == FILE_NAME_WIN32_AND_DOS)
			return false;
	}
	return dos;
}

/* One index entry list (in the root or in an index block): every entry must name an in-use record. */
static void ngf_entries(struct ngf *f, u64 dir, struct index_header *ih, u32 room)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
	if (!ngf_ih_ok(ih, room)) {
		ngf_struct(f, dir, "directory %llu: index header out of bounds", dir);
		return;
	}
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		u64 t;
		u16 s;
		u32 dup0 = ~0u;
		if (!ie) {
			ngf_struct(f, dir, "directory %llu: index entry at %u lies outside its block (or its key outside the entry)", dir,
				   ofs);
			return;
		}
		if (ie->flags & INDEX_ENTRY_NODE)
			ngf_ulb_ref(f, ie, len);
		if (ie->flags & INDEX_ENTRY_END)
			return;
		if (f->trim_cur && f->cur_node == f->trim_bn && ofs >= f->trim_ofs) {
			/* the moved entries of a node split cut short: the trim removes them (their subnodes still count as linked) */
			for (ofs += len; (ie = ngf_ie_at(ih, ofs, end, &len)); ofs += len) {
				if (ie->flags & INDEX_ENTRY_NODE)
					ngf_ulb_ref(f, ie, len);
				if (ie->flags & INDEX_ENTRY_END)
					break;
			}
			return;
		}
		/* An entry of a block that is not judged a copy below: that block's bit is never cleared as unlinked. */
		if (f->cur_node >= 0 && (u64)f->cur_node < NGF_ULB_BITS && f->ldupb)
			dup0 = f->r->unreach_entries + f->r->dup_entries;
		t = MREF_LE(ie->data.dir.indexed_file);
		s = MSEQNO_LE(ie->data.dir.indexed_file);
		f->r->ientries++;
		if (t >= f->nrec && !f->mft_whole) {
			/* Past $MFT:$BITMAP but inside $MFT: a record that was not checked, maybe in use. */
			ngf_fatal(f, "directory %llu: entry names free record %llu", dir, t);
		} else if (t >= f->nrec || !f->seq[t] || (s && s != f->seq[t])) {
			/*
			 * A stale name: the record does not exist ($MFT ends before it), or it was read and is not in use (a
			 * record in use that could not be read is reported by the record pass), or it is in use for another
			 * file.  The name leads nowhere.
			 */
			if (t >= f->nrec || !f->seq[t])
				ngf_fatal(f, "directory %llu: entry names free record %llu", dir, t);
			else
				ngf_fatal(f, "directory %llu: entry names record %llu seq %u, record has seq %u", dir, t, s, f->seq[t]);
			f->r->stale_entries++;
			ngf_stale_add(f, dir, ie);
		} else if (f->names_on) {
			/*
			 * The record is in use: the entry must be one of its names.  One that is not (the record says another
			 * directory or another name) is a stale name too: a rename whose two index blocks did not both reach the
			 * disk leaves the file under its old and its new name, with one $FILE_NAME.
			 */
			u32 klen = le16_to_cpu(ie->key_length), first, end, hit = 0;
			struct file_name_attr *fn = &ie->key.file_name;
			ngf_names_of(f, t, &first, &end);
			if (first == end && t >= 24 && s && s == f->seq[t] && tbit(f->ok, t) && klen >= sizeof(*fn) &&
			    klen <= len - sizeof(struct index_entry_header) && klen >= sizeof(*fn) + 2u * fn->file_name_length &&
			    MREF_LE(fn->parent_directory) == dir) {
				/*
				 * A record in use, of this sequence number, that holds no name at all, and an entry whose key (a whole
				 * $FILE_NAME of this directory) names it: its names were in an extension record that was lost.
				 */
				sbit(f->named, t);
				ngf_nameless_add(f, dir, ie, t, false);
			} else if (first == end || klen < sizeof(*fn) || klen > len - sizeof(struct index_entry_header) ||
			    klen < sizeof(*fn) + 2u * fn->file_name_length) {
				sbit(f->named, t);	/* not judged (no names known, or a key that is not a name) */
			} else {
				/* The record's name whose whole key this key is (the hash only picks the candidates). */
				u32 h = ngf_fnhash(fn), canon = 0;
				hit = ngf_name_find(f, t, fn, h, &canon);
				if (hit && (f->ow_on ? !ngf_ow_reach(f, ofs) : f->dv && !ngf_reach(f, ie, ofs))) {
					/*
					 * A name of the record that a lookup does not reach: it does not count as naming it (if no
					 * reachable entry does, the record is an orphan and is entered again), and it is removed by the
					 * repair (as a duplicate: the copy a lookup does not reach).  Not damage by itself.
					 */
					f->r->unreach_entries++;
					if (f->r->unreach_entries <= NGF_MAX_REPORT)
						printk(KERN_WARNING "CHECK (unreachable): directory %llu: entry naming record %llu is out of reach of a lookup\n",
						       dir, t);
					ngf_dup_add(f, dir, ie->data.dir.indexed_file, f->names[canon].key);
				} else if (hit) {
					sbit(f->named, t);
					f->names[hit - 1].seen = 1;
					ngf_dent_add(f, h, f->names[canon].key, ie->data.dir.indexed_file);
				} else if (ngf_long_lost(f, t, s, dir, fn) &&
					   (f->ow_on ? ngf_ow_reach(f, ofs) : !f->dv || ngf_reach(f, ie, ofs))) {
					/*
					 * Not stale: the record's long name, lost with an extension record while its DOS alias here
					 * stayed; a lookup reaches the entry.  Given back from the entry, never removed.
					 */
					sbit(f->named, t);
					ngf_nameless_add(f, dir, ie, t, true);
				} else {
					ngf_fatal(f, "directory %llu: entry names record %llu, which has no such name", dir, t);
					f->r->stale_entries++;
					ngf_stale_add(f, dir, ie);
				}
			}
		}
		if (dup0 != ~0u && f->r->unreach_entries + f->r->dup_entries == dup0)
			f->ldupb[(u64)f->cur_node >> 3] &= (u8)~(1u << ((u64)f->cur_node & 7));
		ofs += len;
	}
}

/*
 * The directory being walked, held whole while its entries are checked, so that each entry can be looked up the way a lookup
 * finds names (ngf_reach).  Only for directories whose blocks fit in NGF_MAX_DIRMEM; otherwise reachability is not judged.
 */
#define NGF_MAX_DIRMEM (16u << 20)
struct ngf_dirv {
	struct index_header *root;	/* the $INDEX_ROOT's header and the room after it */
	u32 root_room;
	u8 **blk;			/* per block number: the block (fixups applied) or NULL (not in use, or unreadable) */
	u64 nblk;
	u32 ibs;
	u8 vcn_shift;			/* a subnode VCN to a byte position */
	__le32 cr;			/* the collation rule of the index */
	struct runlist_element *rl;	/* the allocation's run list */
};

/* The header of block @vcn (a subnode pointer) and its block number in @bnp, or NULL. */
static struct index_header *ngf_child(struct ngf *f, struct index_entry *ie, s64 *bnp)
{
	struct ngf_dirv *dv = f->dv;
	u32 len = le16_to_cpu(ie->length);
	s64 vcn;
	u64 bn;
	if (!(ie->flags & INDEX_ENTRY_NODE) || len < sizeof(struct index_entry_header) + 8)
		return NULL;
	vcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
	if (vcn < 0)
		return NULL;
	bn = ngf_vcn_bn(vcn, dv->vcn_shift, dv->ibs);
	if (bn >= dv->nblk || !dv->blk[bn])
		return NULL;
	*bnp = (s64)bn;
	return &((struct index_block *)dv->blk[bn])->index;
}

/*
 * Whether a lookup of @want's key from the root lands on @want itself (@want_ofs bytes into the index header of node
 * f->cur_node: -1 the root, else a block number): the descent the core does (ntfs_index_lookup): in each node, the first entry
 * whose key does not collate before the key; equal: found; greater (or the end): its subnode.  An entry a lookup does not land
 * on is a name nobody can open, or a second copy of a name a lookup finds elsewhere (a split cut short: names left out of key
 * order in the old block, or a block no node points to).
 */
static bool ngf_reach(struct ngf *f, struct index_entry *want, u32 want_ofs)
{
	struct ngf_dirv *dv = f->dv;
	struct index_header *ih = dv->root;
	u32 room = dv->root_room, depth;
	s64 node = -1;
	for (depth = 0; ih && depth < 32; depth++) {
		u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
		struct index_header *next = NULL;
		if (!ngf_ih_ok(ih, room))
			return false;
		for (;;) {
			u32 len;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			int c;
			if (!ie)
				return false;
			if (ie->flags & INDEX_ENTRY_END) {
				next = ngf_child(f, ie, &node);
				break;
			}
			c = ngf_collate(f, dv->cr, want, ie);
			if (c == -EINVAL)
				return true;	/* cannot judge: taken as reachable */
			if (c == 0)
				return node == f->cur_node && ofs == want_ofs;
			if (c < 0) {
				next = ngf_child(f, ie, &node);
				break;
			}
			ofs += len;
		}
		if (!next)
			return false;
		ih = next;
		room = dv->ibs - offsetof(struct index_block, index);
	}
	return false;
}

static void ngf_dir_free(struct ngf_dirv *dv)
{
	u64 i;
	if (!dv)
		return;
	for (i = 0; dv->blk && i < dv->nblk; i++)
		kvfree(dv->blk[i]);
	kvfree(dv->blk);
	kvfree(dv->rl);
	kfree(dv);
}

/*
 * The whole index of directory @dir (record @m, fixups applied) for ngf_reach: the root as it is in @m, and every block marked
 * in use whose INDX magic and fixups are good (the others are reported by ngf_dir).  NULL (reachability not judged) when the
 * index cannot be held: attribute list, allocation in extension records, more than NGF_MAX_DIRMEM, no memory, a read error.
 */
static struct ngf_dirv *ngf_dir_load(struct ngf *f, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs, ibs = 0, blen = 0;
	struct attr_record *alloc = NULL, *bmp = NULL, *a;
	struct ngf_dirv *dv;
	struct runlist_element *rl;
	u8 *bits = NULL, *bbuf = NULL;
	size_t cnt = 0;
	u64 size, bn;
	bool bad;
	if (!ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs))
		return NULL;
	dv = kzalloc(sizeof(*dv), GFP_KERNEL);
	if (!dv)
		return NULL;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST)
			goto fail;
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			u32 vlen;
			struct index_root *ir = (struct index_root *)ngf_res_val(a, &vlen);
			if (vlen < sizeof(*ir))
				goto fail;
			dv->root = &ir->index;
			dv->root_room = vlen - offsetof(struct index_root, index);
			dv->cr = ir->collation_rule;
			ibs = le32_to_cpu(ir->index_block_size);
		} else if (a->name_length == 4 && a->type == AT_INDEX_ALLOCATION && a->non_resident) {
			if ((s64)le64_to_cpu(a->data.non_resident.lowest_vcn))
				goto fail;
			alloc = a;
		} else if (a->name_length == 4 && a->type == AT_BITMAP) {
			bmp = a;
		}
	}
	if (bad || !dv->root || dv->cr != COLLATION_FILE_NAME)
		goto fail;
	if (!alloc)
		return dv;		/* the root holds the whole index */
	if (!bmp || !ngf_ibs_ok(ibs))
		goto fail;
	size = le64_to_cpu(alloc->data.non_resident.data_size);
	if (size > le64_to_cpu(alloc->data.non_resident.allocated_size) || size > NGF_MAX_DIRMEM ||
	    le64_to_cpu(alloc->data.non_resident.highest_vcn) + 1 <
	    (s64)(le64_to_cpu(alloc->data.non_resident.allocated_size) >> vol->cluster_size_bits))
		goto fail;
	dv->ibs = ibs;
	dv->vcn_shift = vol->cluster_size <= ibs ? vol->cluster_size_bits : vol->sector_size_bits;
	dv->nblk = size / ibs;
	if (!bmp->non_resident) {
		bits = (u8 *)bmp + le16_to_cpu(bmp->data.resident.value_offset);
		blen = le32_to_cpu(bmp->data.resident.value_length);
	} else {
		struct runlist_element *brl;
		u64 bsz = le64_to_cpu(bmp->data.non_resident.data_size);
		if (bsz > 65536 || (s64)le64_to_cpu(bmp->data.non_resident.lowest_vcn))
			goto fail;
		brl = ntfs_mapping_pairs_decompress(vol, bmp, NULL, &cnt);
		if (IS_ERR(brl))
			goto fail;
		bbuf = kmalloc(65536, GFP_KERNEL);
		if (!bbuf || ngf_read_rl(f, brl, 0, bbuf, (u32)bsz)) {
			kvfree(brl);
			goto fail;
		}
		kvfree(brl);
		bits = bbuf;
		blen = (u32)bsz;
	}
	if ((u64)blen * 8 < dv->nblk)
		goto fail;
	dv->blk = kvmalloc(dv->nblk * sizeof(*dv->blk) + 1, GFP_KERNEL);
	if (!dv->blk)
		goto fail;
	memset(dv->blk, 0, dv->nblk * sizeof(*dv->blk));
	rl = ntfs_mapping_pairs_decompress(vol, alloc, NULL, &cnt);
	if (IS_ERR(rl))
		goto fail;
	for (bn = 0; bn < dv->nblk; bn++) {
		u8 *b;
		if (!tbit(bits, bn))
			continue;
		b = kvmalloc(ibs, GFP_KERNEL);
		if (!b || ngf_read_rl(f, rl, bn * ibs, b, ibs)) {
			kvfree(b);
			kvfree(rl);
			goto fail;
		}
		/*
		 * Held only when its header lies inside the block (ngf_ib_ok after the fixups): every reader of a held block (the
		 * walk, the half-split matcher, ngf_reach) then reads entries inside it.  Anything else is not held: a lost block,
		 * reported by ngf_dir; it holds no names.
		 */
		if (!ntfs_is_indx_record(((struct index_block *)b)->magic) || post_read_mst_fixup((struct ntfs_record *)b, ibs) ||
		    !ngf_ib_ok((struct index_block *)b, ibs)) {
			kvfree(b);
			continue;
		}
		dv->blk[bn] = b;
	}
	dv->rl = rl;		/* blocks whose bit is clear are read when a node entry points at them (unmarked index blocks) */
	kfree(bbuf);
	return dv;
fail:
	kfree(bbuf);
	ngf_dir_free(dv);
	return NULL;
}

/*
 * The ordered walk: reachability without holding the index.  From the root, each node's entries in order; an entry is one a
 * lookup lands on exactly when its key collates strictly between the bounds the path to its node gives (the separators of the
 * node entries above) and strictly after every entry before it in its node (the descent takes the first entry that does not
 * collate before the key).  The subtree of an entry covers the keys after every entry before it and before it; the end entry's
 * subtree the keys after every entry of the node.  Memory: one block per tree level.  A block that two node entries point at
 * is damage of the index structure (no repair of names can make it whole).  Blocks: read raw through the allocation's run list,
 * or through the core's index inode (a directory with an attribute list).
 */
struct ngf_rd {
	struct runlist_element *rl;	/* raw reads, or */
	struct inode *ia;		/* through the core, or */
	struct ngf_dirv *dv;		/* the directory held whole (blocks in memory, fixups applied) */
	const u8 *bits;
	u64 nblk;
	u32 ibs;
	u8 vbits;
	__le32 cr;
	bool twice;
};

/* Whether block @bn is in use (its bit in the index $BITMAP; held whole: loaded). */
static bool ngf_rd_inuse(struct ngf_rd *rd, u64 bn)
{
	if (bn >= rd->nblk)
		return false;
	if (rd->dv)
		return rd->dv->blk && rd->dv->blk[bn];
	return rd->bits && tbit(rd->bits, bn);
}

/* Block @bn into @buf with fixups applied: 0, 1 not an index block (reported by the walk of the blocks), -EIO. */
static int ngf_rd_block(struct ngf *f, struct ngf_rd *rd, u64 bn, u8 *buf)
{
	struct index_block *ib = (struct index_block *)buf;
	s64 pos = (s64)(bn * rd->ibs);
	if (rd->dv) {
		if (bn >= rd->dv->nblk)
			return 1;
		if (rd->dv->blk[bn]) {
			memcpy(buf, rd->dv->blk[bn], rd->ibs);
			/* Fixups applied when it was loaded; its header is checked again here as on every other path. */
			return ngf_ib_ok(ib, rd->ibs) ? 0 : 1;
		}
		/* Not loaded: its bit is clear (or it is a lost block): read from the device (an unmarked block). */
		if (!rd->dv->rl || ngf_read_rl(f, rd->dv->rl, (u64)pos, buf, rd->ibs))
			return 1;
	} else if (rd->rl ? ngf_read_rl(f, rd->rl, (u64)pos, buf, rd->ibs) : ntfs_inode_attr_pread(rd->ia, pos, rd->ibs, buf) != rd->ibs)
		return -EIO;
	/* Every source: INDX magic, fixups, and a header whose entries lie inside the block (ngf_ib_ok). */
	if (!ntfs_is_indx_record(ib->magic) || post_read_mst_fixup((struct ntfs_record *)ib, rd->ibs) || !ngf_ib_ok(ib, rd->ibs))
		return 1;
	return 0;
}

static bool ngf_ow_badd(struct ngf *f, s64 node, u32 ofs)
{
	if (f->ow_nbad == f->ow_maxbad) {
		unsigned int n = f->ow_maxbad ? 2 * f->ow_maxbad : 64;
		struct ngf_owbad *b = n <= (1u << 20) ? kvmalloc(n * sizeof(*b), GFP_KERNEL) : NULL;
		if (!b)
			return false;
		if (f->ow_bad)
			memcpy(b, f->ow_bad, f->ow_nbad * sizeof(*b));
		kvfree(f->ow_bad);
		f->ow_bad = b;
		f->ow_maxbad = n;
	}
	f->ow_bad[f->ow_nbad].node = node;
	f->ow_bad[f->ow_nbad].ofs = ofs;
	f->ow_bad[f->ow_nbad++].pad = 0;
	return true;
}

/* <0, 0, >0 as the core collates two entries' keys; 0x7fffffff when it cannot (not judged). */
static int ngf_kcmp(struct ngf *f, __le32 cr, const struct index_entry *a, const struct index_entry *b)
{
	int c = ngf_collate(f, cr, a, b);
	return c == -EINVAL ? 0x7fffffff : c;
}

/* The $I30 collation of the walk, for ngf_leaf_side (acc). */
struct ngf_kctx { struct ngf *f; __le32 cr; };
static int ngf_kcmp_cb(void *ctx, const struct index_entry *a, const struct index_entry *b)
{
	struct ngf_kctx *k = ctx;
	return ngf_kcmp(k->f, k->cr, a, b);
}

/* Where the keys of leaf block @ih lie against the range after @lo and before @hi, by the walk's collation (ngf_leaf_side). */
static int ngf_ow_side(struct ngf *f, __le32 cr, struct index_header *ih, u32 ibs, const struct index_entry *lo,
		       const struct index_entry *hi)
{
	struct ngf_kctx k = { f, cr };
	return ngf_leaf_side(ih, ibs, lo, hi, ngf_kcmp_cb, &k);
}

/*
 * Block @bn (VCN @vcn), a leaf, is the subtree of a second node entry: the end entry of node @node when @endonly says it is the
 * node's only entry, else an entry of it, whose range puts the block's keys on side @st (ngf_leaf_side); the first entry the
 * walk came by is in f->ow_fp[bn].  When one of the two holds every key of the block and the other none, the other is a stale
 * pointer (a split or a merge half done, a block freed and used again elsewhere): which one is decided by the keys alone.  It is
 * recorded to be cut (ngf_cut_node: its name entered again); the end entry that is a node's only entry cannot go alone: the
 * entry naming that node goes, and the node, then empty, is freed.  true: decided (and recorded, with a repair).
 */
static bool ngf_ow_twice(struct ngf *f, u64 dir, u64 bn, s64 vcn, s64 node, bool endonly, int st, u32 ofs)
{
	struct ngf_owfp *fp;
	s64 snode, svcn, freebn = -1, stnode;
	int stale;
	bool send;
	u32 sofs;
	if (!f->ow_fp || bn >= f->ow_nblk)
		return false;
	fp = &f->ow_fp[bn];
	stale = ngf_two_parent_stale(fp->st, st);
	if (!stale)
		return false;
	if (stale == 2) {
		snode = node;
		send = endonly;
		sofs = ofs;
	} else {
		snode = fp->node;
		send = fp->endonly;
		sofs = fp->ofs;
	}
	svcn = vcn;
	stnode = snode;
	if (send) {
		/* The stale entry is its node's only one: the entry naming that node (its first parent) goes, the node is freed. */
		if (snode < 0 || (u64)snode >= f->ow_nblk || !tbit(f->ow_rb, (u64)snode))
			return false;
		freebn = snode;
		svcn = f->ow_fp[snode].vcn;
		sofs = f->ow_fp[snode].ofs;
		snode = f->ow_fp[snode].node;
	}
	ngf_fatal(f, "directory %llu: index block %llu is the subtree of two node entries; the one in node %lld is stale (the block's "
		  "keys lie outside its range)", dir, (unsigned long long)bn, (long long)stnode);
	f->r->outside_subtrees++;
	f->r->two_parent_stale++;
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return true;
	if (!ngf_grow((void **)&f->tps, &f->maxtps, f->ntps, sizeof(*f->tps), NGF_MAX_STALE)) {
		f->tps_lost = true;
		return true;
	}
	f->tps[f->ntps].dir = dir;
	f->tps[f->ntps].node = snode;
	f->tps[f->ntps].vcn = svcn;
	f->tps[f->ntps].freebn = freebn;
	f->tps[f->ntps].ofs = sofs;
	f->tps[f->ntps].pad = 0;
	f->tps[f->ntps++].tvcn = vcn;
	ngf_node_rec(f, dir, (u64)snode);
	return true;
}

/*
 * The stale entry recorded for node @node of directory @dir that names @vcn at offset @ofs of the node's index header
 * (ngf_ow_twice), or NULL.  By its offset too: the entry that holds the block's keys can be in the same node and name the same
 * block, and it stays.
 */
static struct ngf_tps *ngf_tps_of(struct ngf *f, u64 dir, s64 node, s64 vcn, u32 ofs)
{
	unsigned int i;
	for (i = 0; i < f->ntps; i++)
		if (f->tps[i].dir == dir && f->tps[i].node == node && f->tps[i].vcn == vcn && f->tps[i].ofs == ofs)
			return &f->tps[i];
	return NULL;
}

/* The child VCN of node entry @ie (@len bytes), or -1. */
static s64 ngf_ie_vcn(const struct index_entry *ie, u32 len)
{
	if (!(ie->flags & INDEX_ENTRY_NODE) || len < sizeof(struct index_entry_header) + 8)
		return -1;
	return (s64)le64_to_cpu(*(const __le64 *)((const u8 *)ie + len - 8));
}

/*
 * A node split cut short, exactly: node @ih (block @node), reached through a parent entry whose key is @hi, whose next parent
 * entry points at block VCN @sib_vcn.  The ordered pass of a node split writes the new node and the parent's new separator
 * before it trims the old node; cut in between (and nothing replays it) the old node still holds the separator (an entry that
 * collates equal to @hi and names its record) and after it the moved entries, which the new node holds with the same subtrees.
 * Recognised only when the old node's entries after the separator equal the new node's first entries one by one (key, record
 * reference and subtree) and the old node's
 * end entry has the subtree of the new node's next entry (the new node may have gained entries after the split) - the trim the
 * pass would have written then loses nothing.  Sets f->trim_* and records the trim; true when it is that shape.
 */
static bool ngf_ow_half_split(struct ngf *f, struct ngf_rd *rd, u64 dir, struct index_header *ih, s64 node,
			      const struct index_entry *hi, s64 sib_vcn)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length), mofs = 0, xo, xend;
	struct index_entry *m = NULL;
	struct index_header *xh;
	u8 *xb;
	u64 xbn;
	bool same = false;
	s64 mvcn;
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		if (!ie || (ie->flags & INDEX_ENTRY_END))
			return false;
		if (ngf_kcmp(f, rd->cr, ie, hi) >= 0) {
			/*
			 * The separator copy: the parent's separator itself (the same record, and the same key byte for byte, not
			 * only collation-equal; both keys lie inside their entries: ngf_ie_at).
			 */
			if (ngf_kcmp(f, rd->cr, ie, hi) || ie->data.dir.indexed_file != hi->data.dir.indexed_file ||
			    ie->key_length != hi->key_length || memcmp(&ie->key, &hi->key, le16_to_cpu(ie->key_length)))
				return false;
			m = ie;
			mofs = ofs;
			break;
		}
		ofs += len;
	}
	mvcn = m ? ngf_ie_vcn(m, le16_to_cpu(m->length)) : -1;
	xbn = ngf_vcn_bn(sib_vcn, rd->vbits, rd->ibs);
	if (mvcn < 0 || !ngf_rd_inuse(rd, xbn))
		return false;
	xb = kvmalloc(rd->ibs, GFP_KERNEL);
	if (!xb)
		return false;
	if (ngf_rd_block(f, rd, xbn, xb))
		goto out;
	/* ngf_rd_block returned 0: the sibling's header lies inside its block (ngf_ib_ok), whatever the source. */
	xh = &((struct index_block *)xb)->index;
	xo = le32_to_cpu(xh->entries_offset);
	xend = le32_to_cpu(xh->index_length);
	ofs = mofs + le16_to_cpu(m->length);
	/* The entries after the separator and the new node's entries, one by one, end entries included. */
	for (;;) {
		u32 al, bl;
		struct index_entry *a = ngf_ie_at(ih, ofs, end, &al), *b = ngf_ie_at(xh, xo, xend, &bl);
		if (!a || !b || !(a->flags & INDEX_ENTRY_NODE) || !(b->flags & INDEX_ENTRY_NODE) ||
		    ngf_ie_vcn(a, al) != ngf_ie_vcn(b, bl))
			break;
		/*
		 * The old node's end entry: its subtree is that of the new node's entry at the same place (the new node may have
		 * gained entries after the split: they follow, in subtrees of their own).
		 */
		if (a->flags & INDEX_ENTRY_END) {
			same = true;
			break;
		}
		if (b->flags & INDEX_ENTRY_END)
			break;
		if (a->key_length != b->key_length || le16_to_cpu(a->key_length) > al - sizeof(struct index_entry_header) - 8 ||
		    a->data.dir.indexed_file != b->data.dir.indexed_file || memcmp(&a->key, &b->key, le16_to_cpu(a->key_length)))
			break;
		ofs += al;
		xo += bl;
	}
out:
	kvfree(xb);
	if (!same)
		return false;
	f->r->half_splits++;
	printk(KERN_WARNING "CHECK: directory %llu: node block %llu still holds the entries moved to block VCN %lld (a node split cut short)\n",
	       dir, (unsigned long long)node, sib_vcn);
	f->trim_cur = true;
	f->trim_bn = node;
	f->trim_ofs = mofs;
	if (f->trims && !f->trims_lost) {
		if (f->ntrims >= NGF_MAX_STALE) {
			f->trims_lost = true;
		} else {
			f->trims[f->ntrims].dir = dir;
			f->trims[f->ntrims].bn = (u64)node;
			f->trims[f->ntrims].ofs = mofs;
			f->trims[f->ntrims].pad = 0;
			f->trims[f->ntrims].svcn = sib_vcn;
			f->trims[f->ntrims++].cvcn = mvcn;
		}
	}
	return true;
}

/*
 * One node (the root: @node -1) of the walk, its keys bounded by @lo / @hi (NULL: open); @sib_vcn: the subtree of the parent
 * entry after the one that points here (-1: none).  false: the walk could not finish.
 */
static bool ngf_ow_node(struct ngf *f, struct ngf_rd *rd, u64 dir, struct index_header *ih, u32 room, s64 node,
			const struct index_entry *lo, const struct index_entry *hi, s64 sib_vcn, int depth)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
	const struct index_entry *mx = NULL;
	bool trim = false, mx_in = false, good;
	if (depth > 32)
		return false;
	if (!ngf_ih_ok(ih, room))
		return true;		/* reported by the walk of the entries */
	if (node >= 0 && hi && sib_vcn >= 0 && !f->trim_cur && (ih->flags & INDEX_NODE))
		trim = ngf_ow_half_split(f, rd, dir, ih, node, hi, sib_vcn);
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		const struct index_entry *clo, *chi;
		bool last, moved = trim && ofs == f->trim_ofs;
		s64 nsib = -1;
		if (!ie)
			return true;	/* reported by the walk of the entries */
		last = !!(ie->flags & INDEX_ENTRY_END);
		if (moved)
			last = true;	/* the trimmed node: the separator's subtree becomes the end entry's, the rest is gone */
		/*
		 * The subtree's bounds: after the larger of @lo and every entry before this one; before this one and @hi.  Two
		 * collations per entry in order: with @hi and with the largest entry before it (which, when it was in order itself,
		 * is known to follow @lo); the others only for entries out of order.
		 */
		clo = !mx ? lo : (mx_in || !lo || ngf_kcmp(f, rd->cr, mx, lo) > 0) ? mx : lo;
		good = false;
		if (!last) {
			int b = hi ? ngf_kcmp(f, rd->cr, ie, hi) : -1, c = mx ? ngf_kcmp(f, rd->cr, ie, mx) : 1, a;
			a = mx && mx_in && c > 0 ? 1 : lo ? ngf_kcmp(f, rd->cr, ie, lo) : 1;
			good = a > 0 && b < 0 && c > 0;
			chi = b < 0 ? ie : hi;
			if (!good && !ngf_ow_badd(f, node, ofs))
				return false;
			if (!mx || c > 0) {
				mx = ie;
				mx_in = good;
			}
			{
				u32 nl;
				struct index_entry *nx = ngf_ie_at(ih, ofs + len, end, &nl);
				if (nx)
					nsib = ngf_ie_vcn(nx, nl);
			}
		} else {
			chi = hi;
		}
		/*
		 * No lookup reaches a subtree whose range is empty (an entry out of order or out of bounds): not walked.  An entry in
		 * order has a range (its bound before it precedes it); the end entry's range is empty only after an entry out of order.
		 */
		if ((ie->flags & INDEX_ENTRY_NODE) && len >= sizeof(struct index_entry_header) + 8 &&
		    (good || !clo || !chi || (last && clo == mx && mx_in) || ngf_kcmp(f, rd->cr, clo, chi) < 0)) {
			s64 vcn = ngf_ie_vcn(ie, len);
			u64 bn = ngf_vcn_bn(vcn, rd->vbits, rd->ibs);
			bool inuse = ngf_rd_inuse(rd, bn);
			/* At or past the end of the allocation: no block there (the record that extended it was lost). */
			if (node >= 0 && vcn >= 0 && bn >= rd->nblk && (rd->bits || rd->dv))
				ngf_outside(f, dir, (u64)node, vcn);
			/*
			 * A block of the allocation whose bit is clear: in use when it is an index block of this place (INDX
			 * magic, good fixups, its own VCN) - an unmarked index block (the record holding the bitmap was lost by a
			 * cut, the node pointing at the block was kept).  Anything else there is not walked (out of reach).
			 */
			if ((inuse || (f->ow_um && bn < rd->nblk)) && !tbit(f->ow_rb, bn)) {
				u8 *buf;
				int e;
				/* One buffer per tree level, kept for the directory (no allocation per block). */
				if (!f->ow_buf[depth + 1])
					f->ow_buf[depth + 1] = kvmalloc(65536, GFP_KERNEL);
				buf = f->ow_buf[depth + 1];
				if (!buf)
					return false;
				e = ngf_rd_block(f, rd, bn, buf);
				if (e < 0)
					return false;
				if (!inuse && !e && (s64)le64_to_cpu(((struct index_block *)buf)->index_block_vcn) != vcn)
					e = 1;
				if (!inuse && !e) {
					sbit(f->ow_um, bn);
					ngf_unmarked_iblock(f, dir, bn);
				}
				if (!inuse && e) {
					/*
					 * A block of the allocation that a node entry on a lookup's path points at, its bit clear, and not
					 * an index block of this place (no INDX magic, a torn update sequence, another VCN): a lookup or an
					 * insert that descends there fails in the core.  A lost block: marked in use, then written again as
					 * an empty leaf (its names come back from their records; the empty leaf is cut in the next run).
					 */
					ngf_fatal(f, "directory %llu: index block at %llu, the subtree of a node entry, is not an index block (bit clear)",
						  dir, (unsigned long long)(bn * rd->ibs));
					ngf_lost_iblock(f, dir, bn * rd->ibs);
					ngf_unmarked_iblock(f, dir, bn);
					sbit(f->ow_rb, bn);
				}
				if (inuse || !e) {
					struct index_header *ch = &((struct index_block *)buf)->index;
					sbit(f->ow_rb, bn);
					/* The first entry that names this block, and where the block's keys lie against its range. */
					if (f->ow_fp && bn < f->ow_nblk) {
						f->ow_fp[bn].node = node;
						f->ow_fp[bn].vcn = vcn;
						f->ow_fp[bn].endonly = (ie->flags & INDEX_ENTRY_END) &&
								       ofs == le32_to_cpu(ih->entries_offset);
						f->ow_fp[bn].st = e ? 0 : ngf_ow_side(f, rd->cr, ch, rd->ibs, clo, chi);
						f->ow_fp[bn].ofs = ofs;
					}
					if (!e && ngf_leaf_noentry(ch, rd->ibs))
						ngf_empty_leaf(f, dir, node, bn);
					if (!e && !ngf_ow_node(f, rd, dir, &((struct index_block *)buf)->index,
							       rd->ibs - offsetof(struct index_block, index), (s64)bn, clo, chi, nsib,
							       depth + 1))
						return false;
				}
			} else if ((inuse || (f->ow_um && bn < rd->nblk)) && tbit(f->ow_rb, bn)) {
				/* A second entry names it: decided by the keys when they lie wholly inside one range and outside the other. */
				int st = 0;
				if (!f->ow_buf[depth + 1])
					f->ow_buf[depth + 1] = kvmalloc(65536, GFP_KERNEL);
				if (f->ow_buf[depth + 1] && !ngf_rd_block(f, rd, bn, f->ow_buf[depth + 1]))
					st = ngf_ow_side(f, rd->cr, &((struct index_block *)f->ow_buf[depth + 1])->index, rd->ibs, clo, chi);
				if (!ngf_ow_twice(f, dir, bn, vcn, node, (ie->flags & INDEX_ENTRY_END) &&
						  ofs == le32_to_cpu(ih->entries_offset), st, ofs))
					ngf_struct(f, dir, "directory %llu: index block %llu is the subtree of two node entries (the index is damaged)",
						   dir, (unsigned long long)bn);
				rd->twice = true;	/* either way its names are not judged in this run */
			}
		} else if ((ie->flags & INDEX_ENTRY_NODE) && len >= sizeof(struct index_entry_header) + 8) {
			/*
			 * A subtree no lookup reaches is not walked, but an enumeration still goes into it: an empty leaf there ends a
			 * listing early (the end entry after a copy of the parent's separator, its range empty).  Reported and cut.
			 */
			s64 vcn = ngf_ie_vcn(ie, len);
			u64 bn = ngf_vcn_bn(vcn, rd->vbits, rd->ibs);
			u8 *buf;
			if (ngf_rd_inuse(rd, bn)) {
				if (!f->ow_buf[depth + 1])
					f->ow_buf[depth + 1] = kvmalloc(65536, GFP_KERNEL);
				buf = f->ow_buf[depth + 1];
				if (!buf)
					return false;
				if (!ngf_rd_block(f, rd, bn, buf)) {
					struct index_header *ch = &((struct index_block *)buf)->index;
					if (ngf_leaf_noentry(ch, rd->ibs))
						ngf_empty_leaf(f, dir, node, bn);
				}
			}
		}
		if (last)
			break;
		ofs += len;
	}
	return true;
}

static int ngf_owbad_cmp(const void *a, const void *b)
{
	const struct ngf_owbad *x = a, *y = b;
	if (x->node != y->node)
		return x->node < y->node ? -1 : 1;
	return x->ofs < y->ofs ? -1 : x->ofs > y->ofs;
}

static void ngf_ow_free(struct ngf *f)
{
	kvfree(f->ow_rb);
	kvfree(f->ow_um);
	kvfree(f->ow_bad);
	kvfree(f->ow_fp);
	f->ow_rb = NULL;
	f->ow_um = NULL;
	f->ow_bad = NULL;
	f->ow_fp = NULL;
	f->ow_nbad = f->ow_maxbad = 0;
	f->ow_nblk = 0;
	f->ow_on = false;
	f->trim_cur = false;
}

/* The walk's block buffers (end of the check). */
static void ngf_ow_bufs_free(struct ngf *f)
{
	unsigned int i;
	for (i = 0; i < ARRAY_SIZE(f->ow_buf); i++) {
		kvfree(f->ow_buf[i]);
		f->ow_buf[i] = NULL;
	}
}

/* The walk of directory @dir from its root header @rih (@rroom bytes).  Sets f->ow_on when it finished. */
static void ngf_ow_walk(struct ngf *f, struct ngf_rd *rd, u64 dir, struct index_header *rih, u32 rroom)
{
	ngf_ow_free(f);
	if (rd->cr != COLLATION_FILE_NAME)
		return;
	f->ow_nblk = rd->bits || rd->dv ? rd->nblk : 0;
	f->ow_rb = kvmalloc((f->ow_nblk + 8) / 8, GFP_KERNEL);
	if (!f->ow_rb)
		return;
	memset(f->ow_rb, 0, (f->ow_nblk + 8) / 8);
	f->ow_um = kvzalloc((f->ow_nblk + 8) / 8, GFP_KERNEL);
	if (!f->ow_um) {
		ngf_ow_free(f);
		return;
	}
	/* No memory for it: a two-parent block is not decided (damage, as before). */
	f->ow_fp = f->ow_nblk ? kvzalloc(f->ow_nblk * sizeof(*f->ow_fp), GFP_KERNEL) : NULL;
	f->trim_cur = false;
	if (!ngf_ow_node(f, rd, dir, rih, rroom, -1, NULL, NULL, -1, 0)) {
		ngf_ow_free(f);
		return;
	}
	if (f->ow_nbad > 1)
		ngf_sort(f->ow_bad, f->ow_nbad, sizeof(*f->ow_bad), ngf_owbad_cmp);
	f->ow_on = true;
}

/* Whether the entry @ofs bytes into the node f->cur_node is one a lookup lands on (by the ordered walk). */
static bool ngf_ow_reach(struct ngf *f, u32 ofs)
{
	s64 node = f->cur_node;
	unsigned int lo = 0, hi = f->ow_nbad;
	if (node >= 0 && ((u64)node >= f->ow_nblk || !tbit(f->ow_rb, (u64)node)))
		return false;		/* a block no node entry points at */
	while (lo < hi) {
		unsigned int mid = (lo + hi) / 2;
		const struct ngf_owbad *b = &f->ow_bad[mid];
		if (b->node == node && b->ofs == ofs)
			return false;
		if (b->node < node || (b->node == node && b->ofs < ofs))
			lo = mid + 1;
		else
			hi = mid;
	}
	return true;
}

/*
 * The ordered walk of a directory whose base record holds its whole index description (no attribute list) but that is not
 * held whole (over NGF_MAX_DIRMEM, or no memory for it): its blocks read raw.  A directory it cannot walk is not walked: its
 * files are not judged and the check does not count it as checked.
 */
static void ngf_ow_raw(struct ngf *f, u64 dir, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs, blen = 0, rroom = 0;
	struct attr_record *alloc = NULL, *bmp = NULL, *a;
	struct index_header *rih = NULL;
	struct ngf_rd rd = { 0 };
	struct runlist_element *rl = NULL;
	u8 *bbuf = NULL;
	size_t cnt = 0;
	bool bad;
	if (!ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs))
		return;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST) {
			f->ow_deferred = true;	/* walked by ngf_dir_core */
			return;
		}
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			u32 vlen;
			struct index_root *ir = (struct index_root *)ngf_res_val(a, &vlen);
			if (vlen < sizeof(*ir))
				return;
			rih = &ir->index;
			rroom = vlen - offsetof(struct index_root, index);
			rd.cr = ir->collation_rule;
			rd.ibs = le32_to_cpu(ir->index_block_size);
		} else if (a->name_length == 4 && a->type == AT_INDEX_ALLOCATION && a->non_resident) {
			if ((s64)le64_to_cpu(a->data.non_resident.lowest_vcn))
				return;
			alloc = a;
		} else if (a->name_length == 4 && a->type == AT_BITMAP) {
			bmp = a;
		}
	}
	if (bad || !rih)
		return;
	if (alloc) {
		u64 size = le64_to_cpu(alloc->data.non_resident.data_size);
		/* Sizes from disk capped by the volume: the walk's per-block bitmaps are sized from it. */
		if (!bmp || !ngf_ibs_ok(rd.ibs) ||
		    size > le64_to_cpu(alloc->data.non_resident.allocated_size) ||
		    size > ((u64)vol->nr_clusters << vol->cluster_size_bits) ||
		    le64_to_cpu(alloc->data.non_resident.highest_vcn) + 1 <
		    (s64)(le64_to_cpu(alloc->data.non_resident.allocated_size) >> vol->cluster_size_bits))
			return;
		rd.nblk = size / rd.ibs;
		rd.vbits = vol->cluster_size <= rd.ibs ? vol->cluster_size_bits : vol->sector_size_bits;
		if (!bmp->non_resident) {
			rd.bits = (u8 *)bmp + le16_to_cpu(bmp->data.resident.value_offset);
			blen = le32_to_cpu(bmp->data.resident.value_length);
		} else {
			struct runlist_element *brl;
			u64 bsz = le64_to_cpu(bmp->data.non_resident.data_size);
			if (bsz > 65536 || (s64)le64_to_cpu(bmp->data.non_resident.lowest_vcn))
				return;
			brl = ntfs_mapping_pairs_decompress(vol, bmp, NULL, &cnt);
			if (IS_ERR(brl))
				return;
			bbuf = kmalloc(65536, GFP_KERNEL);
			if (!bbuf || ngf_read_rl(f, brl, 0, bbuf, (u32)bsz)) {
				kvfree(brl);
				kfree(bbuf);
				return;
			}
			kvfree(brl);
			rd.bits = bbuf;
			blen = (u32)bsz;
		}
		if ((u64)blen * 8 < rd.nblk) {
			kfree(bbuf);
			return;
		}
		rl = ntfs_mapping_pairs_decompress(vol, alloc, NULL, &cnt);
		if (IS_ERR(rl)) {
			kfree(bbuf);
			return;
		}
		rd.rl = rl;
	}
	ngf_ow_walk(f, &rd, dir, rih, rroom);
	if (rd.twice)
		f->ow_on = false;	/* reported as damage: names are not judged in it */
	if (rl)
		kvfree(rl);
	kfree(bbuf);
}

/* A directory whose index is not walked: counted, and its children are not judged as orphans. */
static void ngf_skip(struct ngf *f, u64 dir)
{
	f->r->dirs_skipped++;
	if (f->skipped && dir < f->nrec)
		sbit(f->skipped, dir);
}

/*
 * The $I30 index of directory @dir whose base record has an attribute list, walked through the core: the inode, the
 * $INDEX_ROOT found by the core's attribute lookup (which follows the list into extension records), the index allocation and
 * its bitmap as the core's attribute inodes.  The same judgements as ngf_dir; what the core cannot open or read leaves the
 * directory not walked (its records are not judged as orphans), never damage by itself.  Reachability is not judged here.
 */
static void ngf_dir_core(struct ngf *f, u64 dir)
{
	struct ntfs_volume *vol = f->vol;
	struct inode *dvi, *ia = NULL, *bm = NULL;
	struct ntfs_inode *dni;
	struct ntfs_attr_search_ctx *ctx;
	u8 *root = NULL, *bits = NULL;
	u32 rlen = 0, ibs;
	s64 size = 0, bsize, pos;
	bool walked = false, large, unjudged = false;
	struct ntfs_inode *ani = NULL;
	struct runlist_element *rl = NULL;
	dvi = ntfs_iget(vol->sb, dir);
	if (IS_ERR(dvi)) {
		ngf_skip(f, dir);
		return;
	}
	dni = NTFS_I(dvi);
	mutex_lock(&dni->mrec_lock);
	ctx = ntfs_attr_get_search_ctx(dni, NULL);
	if (ctx && !ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) && !ctx->attr->non_resident) {
		u32 alen = le32_to_cpu(ctx->attr->length), vo = le16_to_cpu(ctx->attr->data.resident.value_offset);
		rlen = le32_to_cpu(ctx->attr->data.resident.value_length);
		/* The value inside its attribute (subtraction form), and no more than a record holds. */
		root = rlen >= sizeof(struct index_root) && vo <= alen && rlen <= alen - vo && alen <= vol->mft_record_size ?
		       kmalloc(rlen, GFP_KERNEL) : NULL;
		if (root)
			memcpy(root, (u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset), rlen);
	}
	if (ctx)
		ntfs_attr_put_search_ctx(ctx);
	mutex_unlock(&dni->mrec_lock);
	if (!root)
		goto out;
	f->dv = NULL;
	f->cur_node = -1;
	ibs = le32_to_cpu(((struct index_root *)root)->index_block_size);
	large = !!(((struct index_root *)root)->index.flags & LARGE_INDEX);
	if (large) {
		if (!ngf_ibs_ok(ibs))
			goto out;
		/* The core refuses (and reports an error) an index allocation without its bitmap: damage of the structure. */
		{
			/* A lookup that failed (no memory) is not "missing": the directory is not walked, never damage. */
			int hb = ntfs_attr_present(dni, AT_BITMAP, I30, 4);
			int ha = hb < 0 ? 0 : ntfs_attr_present(dni, AT_INDEX_ALLOCATION, I30, 4);
			if (hb < 0 || ha < 0)
				goto out;
			if (!hb || !ha) {
				ngf_struct(f, dir, "directory %llu: a large index without its $INDEX_ALLOCATION or $BITMAP", dir);
				walked = true;
				goto out;
			}
		}
		ia = ntfs_index_iget(dvi, I30, 4);
		if (IS_ERR(ia))
			goto out;
		bm = ntfs_attr_iget(dvi, AT_BITMAP, I30, 4);
		if (IS_ERR_OR_NULL(bm))
			goto out;
		size = i_size_read(ia);
		bsize = i_size_read(bm);
		bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
		if (!bits || ntfs_inode_attr_pread(bm, 0, bsize, bits) != bsize)
			goto out;
		if ((u64)bsize * 8 < (u64)(size / ibs)) {
			ngf_struct(f, dir, "directory %llu: index bitmap of %lld bytes too small for %lld bytes of index", dir, bsize, size);
			walked = true;
			goto out;
		}
		ngf_past_bits(f, dir, bits, (u32)bsize, (u64)(size / ibs));
		if (NInoNonResident(NTFS_I(bm)))
			ngf_uninit_bits(f, dir, NTFS_I(bm)->initialized_size, NTFS_I(bm)->data_size);
		/*
		 * The allocation's whole run list (its extents can be in extension records too), so that its blocks are read straight
		 * from the device as for any other directory: one call per block through the page cache costs several times more.
		 * Not mapped: read through the core.
		 */
		ani = NTFS_I(ia);
		down_write(&ani->runlist.lock);
		if (!ntfs_attr_map_whole_runlist(ani) && ani->runlist.rl) {
			downgrade_write(&ani->runlist.lock);
			rl = ani->runlist.rl;
		} else {
			up_write(&ani->runlist.lock);
		}
	}
	if (!large && ngf_ih_has_node(&((struct index_root *)root)->index, rlen - offsetof(struct index_root, index))) {
		/* As above: no memory is not "missing". */
		int ha = ntfs_attr_present(dni, AT_INDEX_ALLOCATION, I30, 4);
		if (ha < 0)
			goto out;
		if (!ha) {
			ngf_struct(f, dir, "directory %llu: a node entry in the root of an index without its $INDEX_ALLOCATION", dir);
			walked = true;
			goto out;
		}
	}
	/* Reachability: the ordered walk through the core; one that cannot finish leaves the directory not checked. */
	if (f->names_on) {
		struct ngf_rd rd = { .ia = large ? ia : NULL, .rl = rl, .bits = large ? bits : NULL, .nblk = large ? (u64)(size / ibs) : 0,
				     .ibs = ibs, .vbits = dni->itype.index.vcn_size_bits,
				     .cr = ((struct index_root *)root)->collation_rule };
		ngf_ow_walk(f, &rd, dir, &((struct index_root *)root)->index, rlen - offsetof(struct index_root, index));
		if (rd.twice)
			f->ow_on = false;	/* reported as damage */
		else if (!f->ow_on)
			unjudged = true;
	}
	f->cur_node = -1;
	ngf_entries(f, dir, &((struct index_root *)root)->index, rlen - offsetof(struct index_root, index));
	walked = !unjudged;
	if (!large)
		goto out;
	for (pos = 0; pos + ibs <= size; pos += ibs) {
		struct index_block *ib = (struct index_block *)f->ib;
		u64 bn = (u64)(pos / ibs);
		if (!tbit(bits, bn) && !ngf_ow_um(f, bn))
			continue;
		if (rl ? ngf_read_rl(f, rl, (u64)pos, f->ib, ibs) != 0 : ntfs_inode_attr_pread(ia, pos, ibs, f->ib) != ibs) {
			walked = false;		/* not read: not judged */
			break;
		}
		if (!ntfs_is_indx_record(ib->magic)) {
			ngf_fatal(f, "directory %llu: index block at %lld in use but has no INDX magic", dir, pos);
			ngf_lost_iblock(f, dir, (u64)pos);
			continue;
		}
		if (post_read_mst_fixup((struct ntfs_record *)ib, ibs)) {
			ngf_fatal(f, "directory %llu: index block at %lld has bad fixups", dir, pos);
			ngf_lost_iblock(f, dir, (u64)pos);
			continue;
		}
		f->cur_node = (s64)bn;
		ngf_entries(f, dir, &ib->index, ibs - offsetof(struct index_block, index));
	}
out:
	if (!walked)
		ngf_skip(f, dir);
	kvfree(bits);
	kfree(root);
	if (rl)
		up_read(&ani->runlist.lock);
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	if (!IS_ERR_OR_NULL(ia))
		iput(ia);
	iput(dvi);
}

/* Checks the $I30 index of directory @dir (record @m, fixups applied). */
static void ngf_dir(struct ngf *f, u64 dir, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs;
	u32 ibs = 0, blen = 0;
	int rerr;
	struct attr_record *alloc = NULL, *bmp = NULL, *a;
	u8 *bits = NULL;
	bool alist = false, bad, rnode = false;
	/* The unlinked-block bits start empty for each directory (an earlier one may have returned before clearing them). */
	if (f->lokb && f->lhi) {
		size_t nb = (size_t)((f->lhi + 7) / 8);
		memset(f->lrefb, 0, nb);
		memset(f->lokb, 0, nb);
		memset(f->ldupb, 0, nb);
	}
	f->lhi = 0;
	f->libs = 0;
	/* Pass 1 validated this record (f->ok); walked again through the accessors all the same. */
	if (!ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs))
		return;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST)
			alist = true;	/* sorts before every index attribute: known before any of them is met */
		if (alist)
			continue;
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			u32 vlen;
			struct index_root *ir = (struct index_root *)ngf_res_val(a, &vlen);
			if (vlen < sizeof(*ir)) {
				ngf_struct(f, dir, "directory %llu: $INDEX_ROOT too small", dir);
				return;
			}
			ibs = le32_to_cpu(ir->index_block_size);
			f->libs = ibs;
			f->lvbits = vol->cluster_size <= ibs ? vol->cluster_size_bits : vol->sector_size_bits;
			f->cur_node = -1;
			rnode = ngf_ih_has_node(&ir->index, vlen - offsetof(struct index_root, index));
			ngf_entries(f, dir, &ir->index, vlen - offsetof(struct index_root, index));
		} else if (a->name_length == 4 && a->type == AT_INDEX_ALLOCATION && a->non_resident &&
			   !(s64)le64_to_cpu(a->data.non_resident.lowest_vcn)) {
			alloc = a;
		} else if (a->name_length == 4 && a->type == AT_BITMAP) {
			bmp = a;
		}
	}
	if (bad)
		return;		/* pass 1 reported it; never parsed further */
	if (alist) {
		/*
		 * With an attribute list the index root, the allocation or its bitmap may live in an extension record: the
		 * directory is walked through the core, whose attribute lookup follows the list (what the base record above held of
		 * the root was not judged: the walk starts over).  Not when that list does not match its records (ngf_alists):
		 * the core would fail on it; the directory is not walked until the repair has written the list again.
		 */
		unsigned int i;
		for (i = 0; i < f->nbadal && f->badal[i] != dir; i++)
			;
		if (i < f->nbadal || f->al_lost) {
			ngf_skip(f, dir);
			return;
		}
		ngf_dir_core(f, dir);
		return;
	}
	/* The subtree of such an entry is nowhere: its names are lost, and a lookup that goes there fails in the core. */
	if (rnode && !alloc) {
		ngf_struct(f, dir, "directory %llu: a node entry in the root of an index without its $INDEX_ALLOCATION", dir);
		return;
	}
	if (alloc && ngf_ibs_ok(ibs)) {
		size_t cnt = 0;
		u64 size = le64_to_cpu(alloc->data.non_resident.data_size), pos, limit;
		u64 asize = le64_to_cpu(alloc->data.non_resident.allocated_size);
		struct runlist_element *rl;
		if (size > asize) {
			ngf_struct(f, dir, "directory %llu: index data size %llu beyond its allocation %llu", dir, size, asize);
			return;
		}
		if (le64_to_cpu(alloc->data.non_resident.highest_vcn) + 1 < (s64)(asize >> vol->cluster_size_bits)) {
			/* The allocation continues in extension records: its blocks are not walked here. */
			ngf_skip(f, dir);
			return;
		}
		/* Only blocks whose bit is set in the index $BITMAP are in use; freed blocks keep stale entries. */
		if (!bmp) {
			ngf_struct(f, dir, "directory %llu: $INDEX_ALLOCATION without $BITMAP", dir);
			return;
		}
		if (!bmp->non_resident) {
			bits = (u8 *)bmp + le16_to_cpu(bmp->data.resident.value_offset);
			blen = le32_to_cpu(bmp->data.resident.value_length);
		} else {
			struct runlist_element *brl;
			u64 bsz = le64_to_cpu(bmp->data.non_resident.data_size);
			u64 binit = le64_to_cpu(bmp->data.non_resident.initialized_size);
			if (bsz > 65536 || (s64)le64_to_cpu(bmp->data.non_resident.lowest_vcn)) {
				ngf_skip(f, dir);
				return;
			}
			brl = ntfs_mapping_pairs_decompress(vol, bmp, NULL, &cnt);
			if (IS_ERR(brl))
				return;
			bits = kmalloc(65536, GFP_KERNEL);
			rerr = bits ? ngf_read_rl(f, brl, 0, bits, (u32)bsz) : -ENOMEM;
			if (rerr) {
				kvfree(brl);
				kfree(bits);
				/* No memory: the directory is not checked, as when the whole check cannot run. */
				if (rerr == -ENOMEM)
					ngf_skip(f, dir);
				else
					ngf_struct(f, dir, "directory %llu: index $BITMAP %s", dir, ngf_rerr(rerr));
				return;
			}
			kvfree(brl);
			blen = (u32)bsz;
			/* Past the initialized size the bitmap reads as zero, whatever the clusters hold (see uninit_bits). */
			if (binit < bsz) {
				memset(bits + binit, 0, bsz - binit);
				ngf_uninit_bits(f, dir, (s64)binit, (s64)bsz);
			}
		}
		rl = ntfs_mapping_pairs_decompress(vol, alloc, NULL, &cnt);
		if (IS_ERR(rl)) {
			if (bmp->non_resident)
				kfree(bits);
			return;		/* reported by the record pass */
		}
		/* Every index block needs a bit, as the core requires when it loads the index. */
		if ((u64)blen * 8 < size / ibs) {
			ngf_struct(f, dir, "directory %llu: index bitmap of %u bytes too small for %llu bytes of index", dir, blen, size);
			if (bmp->non_resident)
				kfree(bits);
			kvfree(rl);
			return;
		}
		ngf_past_bits(f, dir, bits, blen, size / ibs);
		limit = size;
		for (pos = 0; limit >= ibs && pos <= limit - ibs; pos += ibs) {
			struct index_block *ib = (struct index_block *)f->ib;
			u64 bn = pos / ibs;
			/* ... and the unmarked index blocks the walk reached (in use: a lookup reads them). */
			if (!tbit(bits, bn) && !ngf_ow_um(f, bn))
				continue;
			rerr = ngf_read_rl(f, rl, pos, f->ib, ibs);
			if (rerr) {
				ngf_struct(f, dir, "directory %llu: index block at %llu %s", dir, pos, ngf_rerr(rerr));
				break;
			}
			if (!ntfs_is_indx_record(ib->magic)) {
				ngf_fatal(f, "directory %llu: index block at %llu in use but has no INDX magic", dir, pos);
				ngf_lost_iblock(f, dir, pos);
				continue;
			}
			if (post_read_mst_fixup((struct ntfs_record *)ib, ibs)) {
				ngf_fatal(f, "directory %llu: index block at %llu has bad fixups", dir, pos);
				ngf_lost_iblock(f, dir, pos);
				continue;
			}
			f->cur_node = (s64)bn;
			if (f->lokb && bn < NGF_ULB_BITS) {
				sbit(f->lokb, bn);
				sbit(f->ldupb, bn);	/* cleared by the first entry of the block that is not a copy */
				if (bn + 1 > f->lhi)
					f->lhi = bn + 1;
			}
			ngf_entries(f, dir, &ib->index, ibs - offsetof(struct index_block, index));
		}
		/*
		 * Every block in use was read (no read error ended the loop above): a valid block in use that no node entry of the
		 * root or of a block in use points at is unlinked.  A lookup never reads it; another system that enumerates the
		 * blocks by the bitmap, or checks them, finds a block outside the tree (Windows' chkdsk: an error in the index).
		 */
		if (f->lokb && limit >= ibs && pos > limit - ibs) {
			bool walked = f->ow_on || f->dv;
			u64 n = min_t(u64, size / ibs, NGF_ULB_BITS);
			for (u64 bn = 0; bn < n; bn++)
				if (tbit(bits, bn) && tbit(f->lokb, bn) && !tbit(f->lrefb, bn))
					ngf_unlinked_iblock(f, dir, bn, walked && tbit(f->ldupb, bn));
		}
		kvfree(rl);
		if (bmp->non_resident)
			kfree(bits);
	}
	if (f->lokb && f->lhi) {
		size_t nb = (size_t)((f->lhi + 7) / 8);
		memset(f->lrefb, 0, nb);
		memset(f->lokb, 0, nb);
		memset(f->ldupb, 0, nb);
	}
	f->lhi = 0;
	f->libs = 0;
}

/*
 * NGC_FSCK_DROP_STALE: removes the stale names, when they are the only damage the check found and every one of them was
 * recorded.  A stale name leads nowhere (the record it names is free, or belongs to another file, which keeps its own
 * names): what a power cut inside an in-place pass leaves when the journal that would have completed the pass is gone
 * (another system reset the log).  Removing it loses nothing that could be read; the clusters and the record bit it
 * leaves marked are leaks, which a check with NGC_FSCK_FIX frees afterwards.  Each entry is looked up through the core's
 * index code by its key, and removed only if the entry found names exactly the record and sequence number it named in
 * the check (another entry with an equal key is left alone and the repair counts as failed).  A name the record does not
 * carry (it names another directory or another name) is removed the same way: the record keeps the names its $FILE_NAMEs
 * give.  Then each orphan is entered again, under every $FILE_NAME it carries, in the directory that name says
 * (ngf_reconnect).  The caller holds the volume lock and commits.
 */
static void ngf_reconnect(struct ngf *f, u64 no);

/*
 * A duplicate name (ngf_dent_done): the same name of the same record in two entries of one directory.  The copy a lookup
 * reaches (the core's descent, as every reader that looks names up) is kept; the other one, in a leaf block marked in use, is
 * removed from that block (written through the core).  In rounds: NGF_DUP_EARLY (before the additions: a copy whose name a
 * lookup does not find yet, its record an orphan entered again later, waits), NGF_DUP_LEAVES (after them), NGF_DUP_NODES
 * (once no copy is left in a leaf: a copy in a node entry whose subtree is an empty leaf is removed with ngf_drop_node_copy).
 * A copy in the index root, or in a node entry whose subtree holds entries, is left (reported, still not damage).
 */
#define NGF_DUP_EARLY	0
#define NGF_DUP_LEAVES	1
#define NGF_DUP_NODES	2
/* The scanners below remove only an entry naming @mref whose whole key equals @key (ngf_fn_same), never one with an equal hash. */
static int ngf_scan_remove(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key, s64 skip,
			   u32 skip_ofs);
static int ngf_drop_node_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key,
			      s64 skip_vcn, u32 skip_ofs, bool pred_ok);
static int ngf_drop_root_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key,
			      s64 skip_ofs, bool pred_ok);

/*
 * Removes from directory @dni (locked by the caller) the entry with key @key that names exactly @mref (record and sequence
 * number): looked up through the core and removed there; when a lookup does not reach it (out of key order, a block no node
 * points to), found by scanning the blocks.  0, or -errno (-ENOENT / -ESTALE: not there).
 */
/*
 * Whether index entry @e (one the core's lookup returned: it matched by collation, which can call two different keys equal) has
 * exactly the key @fn (passed ngf_fn_ok): its key inside the entry, every byte of the name's key equal.
 */
static bool ngf_ie_same(const struct index_entry *e, const struct file_name_attr *fn)
{
	u32 el = le16_to_cpu(e->length), ekl = le16_to_cpu(e->key_length);
	return el >= sizeof(struct index_entry_header) && ekl <= el - sizeof(struct index_entry_header) &&
	       ngf_fn_ok(&e->key.file_name, ekl) && ngf_fn_same(&e->key.file_name, fn);
}

static int ngf_rm_key(struct inode *dvi, struct ntfs_inode *dni, const void *key, u32 klen, __le64 mref)
{
	struct ntfs_index_context *icx = ntfs_index_ctx_get(dni, I30, 4);
	int err = icx ? 0 : -ENOMEM;
	while (!err) {
		err = ntfs_index_lookup(key, klen, icx);
		if (err)
			break;
		/* The entry the lookup lands on is removed only if it is this one: it names exactly @mref by exactly @key. */
		if (icx->entry->data.dir.indexed_file != mref || !ngf_fn_ok((const struct file_name_attr *)key, klen) ||
		    !ngf_ie_same(icx->entry, key)) {
			err = -ESTALE;
			break;
		}
		err = ntfs_index_rm(icx);
		if (err != -EAGAIN)
			break;
		mark_mft_record_dirty(icx->actx->ntfs_ino);
		ntfs_index_ctx_reinit(icx);
		err = 0;
	}
	if (!err)
		mark_mft_record_dirty(icx->actx->ntfs_ino);
	if (icx)
		ntfs_index_ctx_put(icx);
	if ((err == -ENOENT || err == -ESTALE) && ngf_fn_ok((const struct file_name_attr *)key, klen)) {
		/* Only an entry naming exactly @mref by exactly this key (ngf_fn_same) is removed; none such: nothing is. */
		const struct file_name_attr *k = key;
		int rm = ngf_scan_remove(dvi, dni, mref, k, -2, 0);
		/* Not in a leaf: an entry of a node or of the index root (it carries a subtree: replaced, see ngf_drop_node_copy). */
		if (!rm)
			rm = ngf_drop_node_copy(dvi, dni, mref, k, -2, 0, true);
		if (!rm)
			rm = ngf_drop_root_copy(dvi, dni, mref, k, -1, true);
		err = rm > 0 ? 0 : rm < 0 ? rm : err;
	}
	return err;
}

static void ngf_drop_dup(struct ngf *f, struct ngf_dup *d, int round)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi, *dvi = NULL;
	struct ntfs_inode *ni, *dni;
	struct ntfs_attr_search_ctx *ctx;
	struct ntfs_index_context *icx;
	struct file_name_attr *key = NULL;
	u32 klen = 0, reach_ofs = 0;
	s64 reach = -2;
	int err = -ENOENT, done = 0;
	/* The key: the record's $FILE_NAME whose whole key is the duplicate's (parent, namespace, name: never a hash). */
	vi = ntfs_iget(vol->sb, MREF_LE(d->mref));
	if (IS_ERR(vi))
		goto out;
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ctx = ntfs_attr_get_search_ctx(ni, NULL);
	while (ctx && !ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
		u32 vl, l;
		struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
		if (!fn || !ngf_fn_ok(fn, vl))
			continue;
		l = sizeof(*fn) + 2u * fn->file_name_length;
		if (MREF_LE(fn->parent_directory) != d->dir || !ngf_fn_key_eq(fn, ngf_key(f, d->key)))
			continue;
		key = kmalloc(l, GFP_KERNEL);
		if (key) {
			memcpy(key, fn, l);
			klen = l;
		}
		break;
	}
	if (ctx)
		ntfs_attr_put_search_ctx(ctx);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!key)
		goto out;
	dvi = ntfs_iget(vol->sb, d->dir);
	if (IS_ERR(dvi)) {
		dvi = NULL;
		goto out;
	}
	dni = NTFS_I(dvi);
	mutex_lock(&dni->mrec_lock);
	/* Where a lookup finds it: the root (-1) or the VCN of a block. */
	icx = ntfs_index_ctx_get(dni, I30, 4);
	/* The copy kept: the entry a lookup lands on, if it names exactly this record by exactly this key. */
	if (icx && !ntfs_index_lookup(key, klen, icx) && icx->entry->data.dir.indexed_file == d->mref &&
	    ngf_ie_same(icx->entry, key)) {
		reach = icx->is_in_root ? -1 : (s64)le64_to_cpu(icx->ib->index_block_vcn);
		reach_ofs = icx->is_in_root ? (u32)((u8 *)icx->entry - (u8 *)&icx->ir->index) :
					      (u32)((u8 *)icx->entry - (u8 *)&icx->ib->index);
	}
	if (icx)
		ntfs_index_ctx_put(icx);
	if (reach == -2 && round == NGF_DUP_EARLY) {
		mutex_unlock(&dni->mrec_lock);
		iput(dvi);
		kfree(key);
		return;
	}
	if (reach != -2) {
		err = ngf_scan_remove(dvi, dni, d->mref, key, reach, reach_ofs);
		if (!err && round == NGF_DUP_NODES)
			err = ngf_drop_node_copy(dvi, dni, d->mref, key, reach, reach_ofs, false);
		if (!err && round == NGF_DUP_NODES)
			err = ngf_drop_root_copy(dvi, dni, d->mref, key, reach == -1 ? (s64)reach_ofs : -1, false);
		done = err != 0;
		if (err > 0)
			err = 0;
	}
	mutex_unlock(&dni->mrec_lock);
out:
	if (dvi)
		iput(dvi);
	kfree(key);
	if (round != NGF_DUP_NODES && !done)
		return;	/* not in a leaf (or not readable now): a later round tries again */
	d->done = 1;
	if (done && !err) {
		r->dropped_dups++;
		printk(KERN_WARNING "CHECK (repair): directory %llu: the copy of record %llu's name a lookup does not reach removed\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
	} else if (done) {
		ngf_rfail(f, "directory %llu: the copy of record %llu's name a lookup does not reach could not be removed (%d)",
			  d->dir, (unsigned long long)MREF_LE(d->mref), err);
	} else {
		/*
		 * A copy in the root or in a node over a subtree that holds entries: no exact removal.  The directory is rebuilt
		 * from the file records at the end of this run (ngf_drop_stale), which leaves every name once.
		 */
		unsigned int k;
		if (!NGF_REBUILD) {
			/* The rebuild off: left (a lookup finds the record either way); reported as not corrected. */
			printk(KERN_WARNING "CHECK (repair): directory %llu: duplicate name of record %llu in the root or a node: no exact removal, left\n",
			       d->dir, (unsigned long long)MREF_LE(d->mref));
			return;
		}
		printk(KERN_WARNING "CHECK (repair): directory %llu: duplicate name of record %llu in the root or a node: the directory is rebuilt\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
		for (k = 0; k < f->nrbd && f->rbd[k] != d->dir; k++)
			;
		if (k == f->nrbd && f->nrbd < ARRAY_SIZE(f->rbd))
			f->rbd[f->nrbd++] = d->dir;
	}
}

/*
 * The other copy of a duplicate name is a node entry: it carries a subtree, so a leaf scan does not remove it.  When the copies
 * in leaves are gone, the subtree under a node copy a lookup does not reach can be what is left of a block that held nothing
 * but moved names (another system that wrote into the directory split the untrimmed old block of a split cut short): one leaf
 * with no entry.  Such a node entry is cut out of its block and its empty leaf is freed in the index $BITMAP; the entries
 * around it keep their subtrees, and nothing a lookup reaches changes.  A copy in the index root, or one whose subtree still
 * holds entries, is left.  The reached copy is at block VCN @skip_vcn (-1: the root), @skip_ofs bytes into its index header.
 * 1 removed, 0 none, -EIO.
 */
/*
 * The in-order predecessor of a node entry whose subtree starts at block VCN @cvcn: the last entry of the rightmost leaf under
 * it (from each node down its end entry's subtree).  On success the leaf (fixups applied) is in @lbuf, at byte position
 * @lpos of the allocation, the entry @pofs bytes into its index header, @plen bytes long.  0: no such entry (an empty leaf, a
 * block not in use or not readable).
 */
static int ngf_pred_find(struct inode *ia, const u8 *bits, s64 bsize, s64 size, u32 ibs, u8 vbits, s64 cvcn, u8 *lbuf,
			 s64 *lpos, u32 *pofs, u32 *plen)
{
	struct index_block *lb = (struct index_block *)lbuf;
	int depth;
	for (depth = 0; depth < 32 && cvcn >= 0; depth++) {
		s64 cpos;
		u64 cbn;
		struct index_header *ih = &lb->index;
		u32 ofs, end, last = 0;
		bool have = false;
		if (!ngf_vcn_pos(cvcn, vbits, ibs, size, &cpos))
			return 0;
		cbn = (u64)(cpos / ibs);
		if (cbn >= (u64)bsize * 8 || !tbit(bits, cbn) ||
		    ntfs_inode_attr_pread(ia, cpos, ibs, lbuf) != ibs || !ntfs_is_indx_record(lb->magic) ||
		    post_read_mst_fixup((struct ntfs_record *)lb, ibs) || !ngf_ib_ok(lb, ibs))
			return 0;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		for (;;) {
			u32 len;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			if (!ie)
				return 0;
			if (ie->flags & INDEX_ENTRY_END) {
				if (!(ih->flags & INDEX_NODE)) {
					if (!have)
						return 0;
					*lpos = cpos;
					*pofs = last;
					*plen = le16_to_cpu(((struct index_entry *)((u8 *)ih + last))->length);
					return 1;
				}
				if (!(ie->flags & INDEX_ENTRY_NODE) || len < sizeof(struct index_entry_header) + 8)
					return 0;
				cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
				break;
			}
			last = ofs;
			have = true;
			ofs += len;
		}
	}
	return 0;
}

/*
 * Whether the subtree starting at block VCN @cvcn holds no entry: nodes whose only entry is the end entry, down to a leaf with
 * no entry.  The block numbers of that chain go to @bns (at most 32).  Their count, 0 if the subtree holds an entry or a block
 * of it is not in use or not readable.
 */
static int ngf_subtree_empty(struct inode *ia, const u8 *bits, s64 bsize, s64 size, u32 ibs, u8 vbits, s64 cvcn, u8 *buf,
			     u64 *bns)
{
	struct index_block *b = (struct index_block *)buf;
	int n;
	for (n = 0; n < 32 && cvcn >= 0; n++) {
		s64 cpos;
		u64 cbn;
		struct index_entry *ie;
		u32 len;
		if (!ngf_vcn_pos(cvcn, vbits, ibs, size, &cpos))
			return 0;
		cbn = (u64)(cpos / ibs);
		if (cbn >= (u64)bsize * 8 || !tbit(bits, cbn) ||
		    ntfs_inode_attr_pread(ia, cpos, ibs, buf) != ibs || !ntfs_is_indx_record(b->magic) ||
		    post_read_mst_fixup((struct ntfs_record *)b, ibs) || !ngf_ib_ok(b, ibs))
			return 0;
		ie = ngf_ie_at(&b->index, le32_to_cpu(b->index.entries_offset), le32_to_cpu(b->index.index_length), &len);
		if (!ie || !(ie->flags & INDEX_ENTRY_END))
			return 0;
		bns[n] = cbn;
		if (!(b->index.flags & INDEX_NODE))
			return n + 1;
		if (!(ie->flags & INDEX_ENTRY_NODE) || len < sizeof(struct index_entry_header) + 8)
			return 0;
		cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
	}
	return 0;
}

/* Frees the blocks @bns[@n] in the index $BITMAP (@bits, written back through @bm).  1 or -EIO. */
static int ngf_free_blocks(struct inode *bm, u8 *bits, const u64 *bns, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		bits[bns[i] >> 3] &= (u8)~(1u << (bns[i] & 7));
		if (ntfs_inode_attr_pwrite(bm, (s64)(bns[i] >> 3), 1, &bits[bns[i] >> 3], false) != 1)
			return -EIO;
	}
	return 1;
}

/*
 * Builds in @out the entry that replaces a node entry: the leaf entry @p (@plen bytes) made a node entry pointing at @cvcn.
 * Returns its length.
 */
static u32 ngf_pred_entry(u8 *out, const struct index_entry *p, u32 plen, s64 cvcn)
{
	struct index_entry *e = (struct index_entry *)out;
	memcpy(out, p, plen);
	e->length = cpu_to_le16(plen + 8);
	e->flags |= INDEX_ENTRY_NODE;
	*(__le64 *)(out + plen) = cpu_to_le64(cvcn);
	return plen + 8;
}

/* Cuts the entry @pofs / @plen out of the leaf in @lbuf and writes the leaf at @lpos.  1 or -EIO. */
static int ngf_pred_cut(struct inode *ia, u8 *lbuf, u32 ibs, s64 lpos, u32 pofs, u32 plen)
{
	struct index_header *ih = &((struct index_block *)lbuf)->index;
	u32 end = le32_to_cpu(ih->index_length);
	memmove((u8 *)ih + pofs, (u8 *)ih + pofs + plen, end - pofs - plen);
	ih->index_length = cpu_to_le32(end - plen);
	if (pre_write_mst_fixup((struct ntfs_record *)lbuf, ibs) || ntfs_inode_attr_pwrite(ia, lpos, ibs, lbuf, false) != ibs)
		return -EIO;
	return 1;
}

static int ngf_drop_node_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key,
			      s64 skip_vcn, u32 skip_ofs, bool pred_ok)
{
	struct inode *ia, *bm = NULL;
	u8 *buf = NULL, *cbuf = NULL, *bits = NULL;
	u32 ibs = dni->itype.index.block_size;
	u8 vbits = dni->itype.index.vcn_size_bits;
	s64 size, pos, bsize;
	int done = 0;
	ia = ntfs_index_iget(dvi, I30, 4);
	if (!IS_ERR(ia))
		bm = ntfs_attr_iget(dvi, AT_BITMAP, I30, 4);
	if (IS_ERR(ia) || IS_ERR_OR_NULL(bm) || ibs < NTFS_BLOCK_SIZE || ibs > 65536)
		goto out;
	size = i_size_read(ia);
	bsize = i_size_read(bm);
	buf = kvmalloc(ibs, GFP_KERNEL);
	cbuf = kvmalloc(ibs, GFP_KERNEL);
	bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
	if (!buf || !cbuf || !bits || ntfs_inode_attr_pread(bm, 0, bsize, bits) != bsize)
		goto out;
	for (pos = 0; pos + ibs <= size && !done; pos += ibs) {
		struct index_block *ib = (struct index_block *)buf;
		struct index_header *ih = &ib->index;
		u32 ofs, end;
		if ((u64)(pos / ibs) >= (u64)bsize * 8 || !tbit(bits, (u64)(pos / ibs)))
			continue;
		if (ntfs_inode_attr_pread(ia, pos, ibs, buf) != ibs || !ntfs_is_indx_record(ib->magic) ||
		    post_read_mst_fixup((struct ntfs_record *)ib, ibs) || !ngf_ib_ok(ib, ibs) || !(ih->flags & INDEX_NODE))
			continue;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		for (;;) {
			u32 len, kl;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			s64 cvcn;
			u64 bns[32];
			int nb;
			if (!ie || len < sizeof(struct index_entry_header) + 8 || (ie->flags & INDEX_ENTRY_END))
				break;
			kl = le16_to_cpu(ie->key_length);
			if (!(ie->flags & INDEX_ENTRY_NODE) || ie->data.dir.indexed_file != mref ||
			    ((s64)le64_to_cpu(ib->index_block_vcn) == skip_vcn && ofs == skip_ofs) ||
			    kl < sizeof(struct file_name_attr) || kl > len - sizeof(struct index_entry_header) - 8 ||
			    kl < sizeof(struct file_name_attr) + 2u * ie->key.file_name.file_name_length ||
			    !ngf_fn_same(&ie->key.file_name, key)) {
				ofs += len;
				continue;
			}
			/* Its subtree: empty (nodes with only their end entry down to a leaf with no entry), or holding entries. */
			cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
			nb = cvcn < 0 ? 0 : ngf_subtree_empty(ia, bits, bsize, size, ibs, vbits, cvcn, cbuf, bns);
			if (!nb) {
				/*
				 * A subtree that holds entries: the B-tree delete of an internal key (@pred_ok: an entry that names
				 * a free record, nothing else in the tree in question).  Its in-order predecessor (the last entry of
				 * the rightmost leaf under it) takes its place, keeping its subtree pointer, and leaves its leaf.
				 * Only if the node has room for it; both blocks written through the core.
				 */
				s64 lpos;
				u32 pofs, plen, nlen;
				u8 ne[1024];
				if (!pred_ok)
					break;
				/*
				 * The node grows by the predecessor's length: bounded by the block's real room (never by the
				 * allocated_size on the medium alone, which a damaged block can claim larger than the block).
				 */
				u32 room = min_t(u32, ibs - offsetof(struct index_block, index), le32_to_cpu(ih->allocated_size));
				if (!ngf_pred_find(ia, bits, bsize, size, ibs, vbits, cvcn, cbuf, &lpos, &pofs, &plen) || lpos == pos ||
				    plen > sizeof(ne) - 8 || !ngf_ih_grow_ok(room, end, len, plen + 8))
					break;
				nlen = ngf_pred_entry(ne, (struct index_entry *)((u8 *)&((struct index_block *)cbuf)->index + pofs),
						      plen, cvcn);
				memmove((u8 *)ie + nlen, (u8 *)ie + len, end - ofs - len);
				memcpy(ie, ne, nlen);
				ih->index_length = cpu_to_le32(end - len + nlen);
				if (pre_write_mst_fixup((struct ntfs_record *)ib, ibs) ||
				    ntfs_inode_attr_pwrite(ia, pos, ibs, buf, false) != ibs) {
					done = -EIO;
					break;
				}
				done = ngf_pred_cut(ia, cbuf, ibs, lpos, pofs, plen);
				break;
			}
			memmove(ie, (u8 *)ie + len, end - ofs - len);
			ih->index_length = cpu_to_le32(end - len);
			if (pre_write_mst_fixup((struct ntfs_record *)ib, ibs) || ntfs_inode_attr_pwrite(ia, pos, ibs, buf, false) != ibs) {
				done = -EIO;
				break;
			}
			done = ngf_free_blocks(bm, bits, bns, nb);
			break;
		}
	}
out:
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	if (!IS_ERR_OR_NULL(ia))
		iput(ia);
	kvfree(buf);
	kvfree(cbuf);
	kvfree(bits);
	return done;
}

/*
 * As ngf_drop_node_copy for a copy that is an entry of the index root (another system split the untrimmed old block of a split
 * of the root): an entry of the $INDEX_ROOT that names @mref by exactly the name @key, other than the one a lookup reached
 * (@skip_ofs bytes into the root's index header, -1: the reached copy is not in the root), whose subtree is a leaf block in use
 * with no entry, is cut out of the root (the resident value shrinks, as the core does when the root loses entries) and the
 * empty leaf is freed in the index $BITMAP.  1 removed, 0 none, -errno.
 */
static int ngf_drop_root_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key,
			      s64 skip_ofs, bool pred_ok)
{
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct inode *ia, *bm = NULL;
	struct index_root *ir;
	struct index_header *ih;
	u8 *cbuf = NULL, *bits = NULL;
	u32 ibs = dni->itype.index.block_size, vlen, ofs, end, cofs = 0;
	u8 vbits = dni->itype.index.vcn_size_bits;
	s64 size, bsize, cvcn = -1, lpos = 0;
	u64 bns[32];
	u32 pofs = 0, plen = 0, nlen = 0;
	u8 ne[1024];
	bool pred = false;
	int done = 0, pass, nb = 0;
	ia = ntfs_index_iget(dvi, I30, 4);
	if (!IS_ERR(ia))
		bm = ntfs_attr_iget(dvi, AT_BITMAP, I30, 4);
	if (IS_ERR(ia) || IS_ERR_OR_NULL(bm) || ibs < NTFS_BLOCK_SIZE || ibs > 65536)
		goto out;
	size = i_size_read(ia);
	bsize = i_size_read(bm);
	cbuf = kvmalloc(ibs, GFP_KERNEL);
	bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
	if (!cbuf || !bits || ntfs_inode_attr_pread(bm, 0, bsize, bits) != bsize)
		goto out;
	/* Two looks at the root, the child block read in between: the record is not held while the index is read or written. */
	for (pass = 0; pass < 2 && !done; pass++) {
		ctx = ntfs_attr_get_search_ctx(dni, NULL);
		if (!ctx || ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) || ctx->attr->non_resident)
			break;
		vlen = le32_to_cpu(ctx->attr->data.resident.value_length);
		/* The value inside its attribute (subtraction form), the attribute inside a record. */
		if (le32_to_cpu(ctx->attr->length) > dni->vol->mft_record_size ||
		    le16_to_cpu(ctx->attr->data.resident.value_offset) > le32_to_cpu(ctx->attr->length) ||
		    vlen > le32_to_cpu(ctx->attr->length) - le16_to_cpu(ctx->attr->data.resident.value_offset))
			break;
		ir = (struct index_root *)((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset));
		ih = &ir->index;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		if (vlen < sizeof(*ir) || !ngf_ih_ok(ih, vlen - offsetof(struct index_root, index)))
			break;
		for (;;) {
			u32 len, kl, nsize;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			if (!ie || len < sizeof(struct index_entry_header) + 8 || (ie->flags & INDEX_ENTRY_END))
				break;
			kl = le16_to_cpu(ie->key_length);
			if (!(ie->flags & INDEX_ENTRY_NODE) || ie->data.dir.indexed_file != mref || (s64)ofs == skip_ofs ||
			    kl < sizeof(struct file_name_attr) || kl > len - sizeof(struct index_entry_header) - 8 ||
			    kl < sizeof(struct file_name_attr) + 2u * ie->key.file_name.file_name_length ||
			    !ngf_fn_same(&ie->key.file_name, key) || (pass && (ofs != cofs ||
			    (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8)) != cvcn))) {
				ofs += len;
				continue;
			}
			if (!pass) {
				/* The candidate: its subtree is looked at with the record released. */
				cofs = ofs;
				cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
				break;
			}
			if (pred) {
				/* Replaced by its in-order predecessor (see ngf_drop_node_copy); the root grows or shrinks by the difference. */
				nsize = offsetof(struct index_root, index) + end - len + nlen;
				if (nlen > len) {
					if (ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize))
						break;	/* no room in the record: left */
					ir = (struct index_root *)((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset));
					ih = &ir->index;
					ie = (struct index_entry *)((u8 *)ih + ofs);
				}
				memmove((u8 *)ie + nlen, (u8 *)ie + len, end - ofs - len);
				memcpy(ie, ne, nlen);
				ih->index_length = cpu_to_le32(end - len + nlen);
				ih->allocated_size = ih->index_length;
				if (nlen <= len && ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize)) {
					done = -EIO;
					break;
				}
			} else {
				memmove(ie, (u8 *)ie + len, end - ofs - len);
				ih->index_length = cpu_to_le32(end - len);
				ih->allocated_size = ih->index_length;
				nsize = offsetof(struct index_root, index) + end - len;
				if (ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize)) {
					done = -EIO;
					break;
				}
			}
			dni->data_size = nsize;
			dni->initialized_size = nsize;
			dni->allocated_size = (nsize + 7) & ~7;
			mark_mft_record_dirty(ctx->ntfs_ino);
			done = 1;
			break;
		}
		ntfs_attr_put_search_ctx(ctx);
		ctx = NULL;
		if (!pass) {
			if (cvcn < 0)
				break;
			nb = ngf_subtree_empty(ia, bits, bsize, size, ibs, vbits, cvcn, cbuf, bns);
			if (!nb) {
				/* A subtree that holds entries: its in-order predecessor takes the root entry's place (@pred_ok only). */
				if (!pred_ok || !ngf_pred_find(ia, bits, bsize, size, ibs, vbits, cvcn, cbuf, &lpos, &pofs, &plen) || plen + 8 > sizeof(ne))
					break;
				nlen = ngf_pred_entry(ne, (struct index_entry *)((u8 *)&((struct index_block *)cbuf)->index + pofs), plen, cvcn);
				pred = true;
			}
		}
	}
	if (done == 1 && pred) {
		done = ngf_pred_cut(ia, cbuf, ibs, lpos, pofs, plen);
	} else if (done == 1) {
		done = ngf_free_blocks(bm, bits, bns, nb);
	}
out:
	if (ctx)
		ntfs_attr_put_search_ctx(ctx);
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	if (!IS_ERR_OR_NULL(ia))
		iput(ia);
	kvfree(cbuf);
	kvfree(bits);
	return done;
}

/*
 * Removes from directory @dni (locked) the first leaf entry, in a block marked in use, that names @mref by exactly the
 * name @key (every byte of the key), other than the entry @skip_ofs bytes into the index header of the block at VCN @skip (the copy a lookup reaches, which
 * can share its block with the other: two keys out of order in one leaf); written through the core.  1 removed, 0 none
 * found, -EIO.
 */
static int ngf_scan_remove(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *key, s64 skip,
			   u32 skip_ofs)
{
	struct inode *ia, *bm = NULL;
	u8 *buf = NULL, *bits = NULL;
	u32 ibs = dni->itype.index.block_size;
	s64 size, pos, bsize;
	int done = 0;
	ia = ntfs_index_iget(dvi, I30, 4);
	if (!IS_ERR(ia))
		bm = ntfs_attr_iget(dvi, AT_BITMAP, I30, 4);
	if (IS_ERR(ia) || IS_ERR_OR_NULL(bm) || ibs < NTFS_BLOCK_SIZE || ibs > 65536)
		goto out;
	size = i_size_read(ia);
	bsize = i_size_read(bm);
	buf = kvmalloc(ibs, GFP_KERNEL);
	bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
	if (!buf || !bits || ntfs_inode_attr_pread(bm, 0, bsize, bits) != bsize)
		goto out;
	for (pos = 0; pos + ibs <= size && !done; pos += ibs) {
		struct index_block *ib = (struct index_block *)buf;
		struct index_header *ih = &ib->index;
		u32 ofs, end;
		if ((u64)(pos / ibs) >= (u64)bsize * 8 || !tbit(bits, (u64)(pos / ibs)))
			continue;
		if (ntfs_inode_attr_pread(ia, pos, ibs, buf) != ibs || !ntfs_is_indx_record(ib->magic) ||
		    post_read_mst_fixup((struct ntfs_record *)ib, ibs) || !ngf_ib_ok(ib, ibs))
			continue;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		for (;;) {
			u32 len, kl;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			if (!ie || (ie->flags & INDEX_ENTRY_END))
				break;
			kl = le16_to_cpu(ie->key_length);
			if (!(ie->flags & INDEX_ENTRY_NODE) && ie->data.dir.indexed_file == mref &&
			    !((s64)le64_to_cpu(ib->index_block_vcn) == skip && ofs == skip_ofs) &&
			    kl >= sizeof(struct file_name_attr) && kl <= len - sizeof(struct index_entry_header) &&
			    kl >= sizeof(struct file_name_attr) + 2u * ie->key.file_name.file_name_length &&
			    ngf_fn_same(&ie->key.file_name, key)) {
				memmove(ie, (u8 *)ie + len, end - ofs - len);
				ih->index_length = cpu_to_le32(end - len);
				done = pre_write_mst_fixup((struct ntfs_record *)ib, ibs) ? -EIO :
				       ntfs_inode_attr_pwrite(ia, pos, ibs, buf, false) == ibs ? 1 : -EIO;
				break;
			}
			ofs += len;
		}
	}
out:
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	if (!IS_ERR_OR_NULL(ia))
		iput(ia);
	kvfree(buf);
	kvfree(bits);
	return done;
}

/*
 * A lost index block (marked in use, contents not an index block) is written again as an empty leaf block at the same place,
 * through the core ($INDEX_ALLOCATION of the directory, so it is journaled as any index write).  A node entry that points to
 * it then leads to an empty subtree; the names the block should have held named records that are now orphans (entered again
 * by ngf_reconnect: the record's own $FILE_NAME says the directory and the name) or records that are not in use (nothing to
 * lose).  Its bit stays set: the block stays allocated to the directory.
 */
static void ngf_replace_iblock(struct ngf *f, u64 dir, u64 pos)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(vol->sb, dir), *ia;
	struct ntfs_inode *ni;
	struct index_block *ib = NULL;
	struct index_entry_header *end;
	u32 ibs = 0, eo;
	s64 vcn, done = -EIO;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to write its lost index block again (%ld)", dir, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ia = ntfs_index_iget(vi, I30, 4);
	if (!IS_ERR(ia)) {
		/* The directory inode holds the index geometry it read from its $INDEX_ROOT. */
		ibs = ni->itype.index.block_size;
		if (ibs >= NTFS_BLOCK_SIZE && ibs <= 65536 && !(pos % ibs))
			ib = kvzalloc(ibs, GFP_NOFS);
	}
	if (ib) {
		vcn = (s64)(pos >> ni->itype.index.vcn_size_bits);
		ib->magic = magic_INDX;
		ib->usa_ofs = cpu_to_le16(sizeof(struct index_block));
		ib->usa_count = cpu_to_le16(ibs / NTFS_BLOCK_SIZE + 1);
		*(__le16 *)((u8 *)ib + sizeof(struct index_block)) = cpu_to_le16(1);
		ib->index_block_vcn = cpu_to_le64(vcn);
		eo = (sizeof(struct index_header) + (ibs / NTFS_BLOCK_SIZE + 1) * 2 + 7) & ~7u;
		ib->index.entries_offset = cpu_to_le32(eo);
		ib->index.index_length = cpu_to_le32(eo + sizeof(struct index_entry_header));
		ib->index.allocated_size = cpu_to_le32(ibs - offsetof(struct index_block, index));
		ib->index.flags = LEAF_NODE;
		end = (struct index_entry_header *)((u8 *)&ib->index + eo);
		end->length = cpu_to_le16(sizeof(struct index_entry_header));
		end->flags = INDEX_ENTRY_END;
		if (!pre_write_mst_fixup((struct ntfs_record *)ib, ibs))
			done = ntfs_inode_attr_pwrite(ia, (s64)pos, ibs, (u8 *)ib, false);
		kvfree(ib);
	}
	if (!IS_ERR(ia))
		iput(ia);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (done != (s64)ibs || !ibs) {
		ngf_rfail(f, "directory %llu: the lost index block at %llu could not be written again (%lld)", dir, pos, (long long)done);
		return;
	}
	r->replaced_iblocks++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: lost index block at %llu written again as an empty leaf\n", dir, pos);
}

/*
 * An unmarked index block (ngf_unmarked_iblock) is marked in use in the directory's index $BITMAP, through the core (the bitmap
 * attribute, so the commit holds it as any index write).  It loses nothing: the block holds the entries a lookup already reads;
 * until the bit is set an index write could allocate it again over those entries.
 */
static void ngf_mark_iblock(struct ngf *f, u64 dir, u64 bn)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, dir), *bm;
	struct ntfs_inode *ni;
	u8 byte;
	int done = 0;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to mark index block %llu in use (%ld)", dir, (unsigned long long)bn,
			  PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (!IS_ERR_OR_NULL(bm)) {
		if ((s64)(bn >> 3) < i_size_read(bm) && ntfs_inode_attr_pread(bm, (s64)(bn >> 3), 1, &byte) == 1) {
			byte |= (u8)(1u << (bn & 7));
			done = ntfs_inode_attr_pwrite(bm, (s64)(bn >> 3), 1, &byte, false) == 1;
		}
		iput(bm);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!done) {
		ngf_rfail(f, "directory %llu: index block %llu could not be marked in use", dir, (unsigned long long)bn);
		return;
	}
	r->marked_iblocks++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: index block %llu marked in use in the index $BITMAP\n", dir,
	       (unsigned long long)bn);
}

/*
 * Clears the bits of directory @dir's index bitmap at and past the end of its index allocation (see past_bits), through the
 * core's attribute inodes (as ngf_mark_iblock).  The blocks there do not exist: nothing a lookup reads changes.
 */
static void ngf_clear_past_bits(struct ngf *f, u64 dir)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, dir), *bm, *ia;
	struct ntfs_inode *ni;
	u8 *bits = NULL;
	s64 bsize = 0, nblk = -1, b;
	int done = 0;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to clear its index bitmap past the end (%ld)", dir, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ia = ntfs_index_iget(vi, I30, 4);
	if (!IS_ERR_OR_NULL(ia)) {
		if (ni->itype.index.block_size)
			nblk = i_size_read(ia) / ni->itype.index.block_size;
		iput(ia);
	}
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (!IS_ERR_OR_NULL(bm) && nblk >= 0) {
		bsize = i_size_read(bm);
		bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
		if (bits && ntfs_inode_attr_pread(bm, 0, bsize, bits) == bsize) {
			for (b = nblk; b < bsize * 8; b++)
				bits[b >> 3] &= (u8)~(1u << (b & 7));
			/* From the byte of the first bit past the end: the bytes before it are not changed. */
			done = ntfs_inode_attr_pwrite(bm, nblk >> 3, bsize - (nblk >> 3), bits + (nblk >> 3), false) ==
			       bsize - (nblk >> 3);
		}
	}
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	kvfree(bits);
	if (!done) {
		ngf_rfail(f, "directory %llu: its index bitmap past the end of the allocation could not be cleared", dir);
		return;
	}
	r->cleared_bits++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: its index bitmap cleared past the end of the allocation (%lld blocks)\n",
	       dir, (long long)nblk);
}

/*
 * Clears the bit of directory @dir's unlinked index block @bn (see unlinked_iblocks) in its index bitmap, through the core's
 * attribute inode (as ngf_clear_past_bits).  No node points at the block, so no lookup reads it: the tree does not change.
 * The block's clusters stay in the index allocation (its size and the bitmap's size do not change); a later split takes the
 * block again as a free one.  Only the one bit changes (its byte is read and written back).
 */
static void ngf_clear_iblock(struct ngf *f, u64 dir, u64 bn)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, dir), *bm, *ia;
	struct ntfs_inode *ni;
	s64 nblk = -1;
	u8 byte;
	int done = 0;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to free its unlinked index block %llu (%ld)", dir,
			  (unsigned long long)bn, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ia = ntfs_index_iget(vi, I30, 4);
	if (!IS_ERR_OR_NULL(ia)) {
		if (ni->itype.index.block_size)
			nblk = i_size_read(ia) / ni->itype.index.block_size;
		iput(ia);
	}
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (!IS_ERR_OR_NULL(bm) && nblk >= 0 && (s64)bn < nblk && (s64)(bn >> 3) < i_size_read(bm) &&
	    ntfs_inode_attr_pread(bm, bn >> 3, 1, &byte) == 1) {
		if (!(byte & (1u << (bn & 7)))) {
			done = 2;	/* clear already */
		} else {
			byte &= (u8)~(1u << (bn & 7));
			done = ntfs_inode_attr_pwrite(bm, bn >> 3, 1, &byte, false) == 1;
		}
	}
	if (!IS_ERR_OR_NULL(bm))
		iput(bm);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!done) {
		ngf_rfail(f, "directory %llu: the bit of its unlinked index block %llu could not be cleared", dir, (unsigned long long)bn);
		return;
	}
	if (done == 1) {
		r->freed_iblocks++;
		printk(KERN_WARNING "CHECK (repair): directory %llu: unlinked index block %llu freed in the index $BITMAP\n", dir,
		       (unsigned long long)bn);
	}
}

/*
 * Initializes directory @dir's non-resident index bitmap up to its data size (see uninit_bits): zeros from the initialized size
 * on, through the core's attribute inode (as ngf_clear_past_bits).  Those bytes read as zero already: no bit changes.
 */
static void ngf_init_bits(struct ngf *f, u64 dir)
{
	static u8 zeros[64];
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, dir), *bm;
	struct ntfs_inode *ni, *bni;
	s64 init = -1, size = -1;
	bool done = false;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to initialize its index bitmap (%ld)", dir, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (!IS_ERR_OR_NULL(bm)) {
		bni = NTFS_I(bm);
		init = bni->initialized_size;
		size = bni->data_size;
		done = true;
		while (NInoNonResident(bni) && bni->initialized_size < bni->data_size) {
			s64 pos = bni->initialized_size, len = min_t(s64, bni->data_size - pos, sizeof(zeros));
			if (ntfs_inode_attr_pwrite(bm, pos, len, zeros, false) != len) {
				done = false;
				break;
			}
		}
		iput(bm);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!done) {
		ngf_rfail(f, "directory %llu: its index bitmap could not be initialized up to its size", dir);
		return;
	}
	r->inited_bits++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: its index bitmap initialized from byte %lld up to its size %lld\n", dir,
	       (long long)init, (long long)size);
}

/*
 * Trims the old node of a node split cut short (ngf_ow_half_split): from the separator on, its entries go, and its end entry
 * takes the separator's subtree - what the split's last group would have written.  Through the core's index allocation (as
 * any index write).  The entry at the trim must still be the node entry the check saw.
 */
static void ngf_trim_node(struct ngf *f, struct ngf_trim *t)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, t->dir), *ia;
	struct ntfs_inode *ni;
	struct index_block *ib;
	struct index_header *ih;
	struct index_entry *ie, *e;
	u8 *buf = NULL, *xbuf = NULL;
	u32 ibs, ofs, end, len, elen;
	int done = 0;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to trim node block %llu (%ld)", t->dir, (unsigned long long)t->bn,
			  PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ia = ntfs_index_iget(vi, I30, 4);
	ibs = ni->itype.index.block_size;
	if (IS_ERR(ia) || ibs < NTFS_BLOCK_SIZE || ibs > 65536)
		goto out;
	buf = kvmalloc(ibs, GFP_KERNEL);
	ib = (struct index_block *)buf;
	if (!buf || ntfs_inode_attr_pread(ia, (s64)(t->bn * ibs), ibs, buf) != ibs || !ntfs_is_indx_record(ib->magic) ||
	    post_read_mst_fixup((struct ntfs_record *)ib, ibs) || !ngf_ib_ok(ib, ibs))
		goto out;
	ih = &ib->index;
	end = le32_to_cpu(ih->index_length);
	/* The entry at t->ofs, found by walking from the first entry (an entry boundary, not just an offset inside). */
	for (ofs = le32_to_cpu(ih->entries_offset); ofs < t->ofs; ofs += len)
		if (!(ie = ngf_ie_at(ih, ofs, end, &len)) || (ie->flags & INDEX_ENTRY_END))
			goto out;
	ie = ngf_ie_at(ih, t->ofs, end, &len);
	if (ofs != t->ofs || !ie || (ie->flags & INDEX_ENTRY_END) || ngf_ie_vcn(ie, len) != t->cvcn)
		goto out;
	/*
	 * The entries after it still equal the new node's one by one (key bytes, record reference, subtree), and the old node's
	 * end entry has the subtree of the new node's entry at that place: read again now, as the check saw it
	 * (ngf_ow_half_split), so that the trim removes only copies.
	 */
	{
		s64 spos;
		u32 xo, xend, al, bl;
		struct index_header *xh;
		struct index_entry *a, *b;
		bool same = false;
		xbuf = kvmalloc(ibs, GFP_KERNEL);
		if (!xbuf || !ngf_vcn_pos(t->svcn, ni->itype.index.vcn_size_bits, ibs, i_size_read(ia), &spos) ||
		    ntfs_inode_attr_pread(ia, spos, ibs, xbuf) != ibs || !ntfs_is_indx_record(((struct index_block *)xbuf)->magic) ||
		    post_read_mst_fixup((struct ntfs_record *)xbuf, ibs) || !ngf_ib_ok((struct index_block *)xbuf, ibs))
			goto out;
		xh = &((struct index_block *)xbuf)->index;
		xo = le32_to_cpu(xh->entries_offset);
		xend = le32_to_cpu(xh->index_length);
		for (ofs = t->ofs + len; ; ofs += al, xo += bl) {
			a = ngf_ie_at(ih, ofs, end, &al);
			b = ngf_ie_at(xh, xo, xend, &bl);
			if (!a || !b || !(a->flags & INDEX_ENTRY_NODE) || !(b->flags & INDEX_ENTRY_NODE) ||
			    ngf_ie_vcn(a, al) != ngf_ie_vcn(b, bl))
				break;
			if (a->flags & INDEX_ENTRY_END) {
				same = true;
				break;
			}
			if ((b->flags & INDEX_ENTRY_END) || a->key_length != b->key_length ||
			    a->data.dir.indexed_file != b->data.dir.indexed_file ||
			    memcmp(&a->key, &b->key, le16_to_cpu(a->key_length)))
				break;
		}
		if (!same)
			goto out;
	}
	/* The end entry after it. */
	for (ofs = t->ofs; ; ofs += elen) {
		if (!(e = ngf_ie_at(ih, ofs, end, &elen)))
			goto out;
		if (e->flags & INDEX_ENTRY_END)
			break;
	}
	if (!(e->flags & INDEX_ENTRY_NODE) || elen < sizeof(struct index_entry_header) + 8)
		goto out;
	memmove(ie, e, elen);
	*(__le64 *)((u8 *)ie + elen - 8) = cpu_to_le64(t->cvcn);
	ih->index_length = cpu_to_le32(t->ofs + elen);
	done = pre_write_mst_fixup((struct ntfs_record *)ib, ibs) ||
	       ntfs_inode_attr_pwrite(ia, (s64)(t->bn * ibs), ibs, buf, false) != ibs ? -EIO : 1;
out:
	if (!IS_ERR_OR_NULL(ia))
		iput(ia);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	kvfree(buf);
	kvfree(xbuf);
	if (done > 0) {
		r->trimmed_nodes++;
		printk(KERN_WARNING "CHECK (repair): directory %llu: node block %llu trimmed as its split would have (a node split cut short)\n",
		       t->dir, (unsigned long long)t->bn);
	} else {
		ngf_rfail(f, "directory %llu: node block %llu could not be trimmed", t->dir, (unsigned long long)t->bn);
	}
}

/* Whether node entry @ie (@len bytes) names a record in use by one of its names (by the check's tables). */
static bool ngf_names_record(struct ngf *f, const struct index_entry *ie, u32 len)
{
	const struct file_name_attr *fn = &ie->key.file_name;
	u64 t = MREF_LE(ie->data.dir.indexed_file);
	u16 s = MSEQNO_LE(ie->data.dir.indexed_file);
	u32 kl = le16_to_cpu(ie->key_length), canon;
	if (!f->names_on || t >= f->nrec || !f->seq[t] || (s && s != f->seq[t]) || kl < sizeof(*fn) ||
	    kl > len - sizeof(struct index_entry_header) - 8 || kl < sizeof(*fn) + 2u * fn->file_name_length)
		return false;
	/* One of the record's names exactly (whole key), not one whose hash is equal. */
	return ngf_name_find(f, t, fn, ngf_fnhash(fn), &canon) != 0;
}

/* Keeps node entry @ie of directory @dir in @ra (at most NGF_MAX_STALE) to be entered again.  false: no room, no memory. */
static bool ngf_readd_keep(struct ngf_stale **ra, unsigned int *nra, u64 dir, const struct index_entry *ie)
{
	u32 kl = le16_to_cpu(ie->key_length);
	struct ngf_stale *s;
	if (*nra >= NGF_MAX_STALE)
		return false;
	s = kmalloc(sizeof(*s) + kl, GFP_KERNEL);
	if (!s)
		return false;
	s->dir = dir;
	s->mref = ie->data.dir.indexed_file;
	s->keylen = kl;
	s->amb = 0;
	memcpy(s->key, &ie->key, kl);
	ra[(*nra)++] = s;
	return true;
}

/* Whether the block at VCN @vcn (inside the allocation, in use) is a leaf with no entry; its block number in @bnp. */
static bool ngf_leaf_empty(struct inode *ia, const u8 *bits, s64 bsize, s64 size, u32 ibs, u8 vbits, s64 vcn, u8 *cbuf, u64 *bnp)
{
	struct index_header *h = &((struct index_block *)cbuf)->index;
	s64 pos;
	u64 bn;
	if (!ngf_vcn_pos(vcn, vbits, ibs, size, &pos))
		return false;
	bn = (u64)(pos / ibs);
	if (bn >= (u64)bsize * 8 || !tbit(bits, bn) || ntfs_inode_attr_pread(ia, pos, ibs, cbuf) != ibs ||
	    !ntfs_is_indx_record(((struct index_block *)cbuf)->magic) || post_read_mst_fixup((struct ntfs_record *)cbuf, ibs))
		return false;
	*bnp = bn;
	return ngf_leaf_noentry(h, ibs);
}

/*
 * Rewrites node @node of directory @dir (a block number, or -1: the index root) without its subtrees outside the allocation
 * (see outside_subtrees) and its empty leaves (see empty_leaves): an entry whose subtree is one of them goes; when the end
 * entry's is, the last entry kept before it goes and the end entry takes its subtree (in the root with no entry left, the end
 * entry becomes a leaf's: the index is empty).  The keys stay in order and every subtree left is one a lookup reached before;
 * a lookup for a key whose subtree went descends into the next subtree, a range that holds no key below it.  The names that
 * went and name a record in use by that name are kept in @ra to be entered again once every such node is rewritten (an entry
 * going in must not descend outside).  The empty leaves cut out are freed in the index $BITMAP.  Through the core, as any
 * index write.  A block node with no entry to give the end entry a subtree is left (a repair error if the subtree is outside;
 * an empty leaf under it is reported and left).
 */
static void ngf_cut_node(struct ngf *f, u64 dir, u64 node, struct ngf_stale **ra, unsigned int *nra)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, dir), *ia = NULL, *bm = NULL;
	struct ntfs_inode *ni;
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct index_header *ih, *oh;
	u8 *buf = NULL, *out = NULL, *cbuf = NULL, *bits = NULL, vbits;
	u32 ibs, ofs, end, o, lastk = 0, ncut = 0, nout = 0, ntp = 0, vlen = 0, room;
	u64 fb[64], cbn;
	int nfb = 0, done = 0;
	s64 size, bsize;
	bool root = node == ~0ULL, leafify = false;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to cut node %lld (%ld)", dir, (long long)node, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ibs = ni->itype.index.block_size;
	vbits = ni->itype.index.vcn_size_bits;
	ia = ntfs_index_iget(vi, I30, 4);
	if (IS_ERR(ia)) {
		ia = NULL;
		goto out;
	}
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (IS_ERR_OR_NULL(bm)) {
		bm = NULL;
		goto out;
	}
	if (ibs < NTFS_BLOCK_SIZE || ibs > 65536)
		goto out;
	size = i_size_read(ia);
	bsize = i_size_read(bm);
	buf = kvmalloc(65536, GFP_KERNEL);
	out = kvmalloc(65536, GFP_KERNEL);
	cbuf = kvmalloc(ibs, GFP_KERNEL);
	bits = bsize > 0 && bsize <= 65536 ? kvmalloc(bsize, GFP_KERNEL) : NULL;
	if (!buf || !out || !cbuf || !bits || ntfs_inode_attr_pread(bm, 0, bsize, bits) != bsize)
		goto out;
	if (root) {
		ctx = ntfs_attr_get_search_ctx(ni, NULL);
		if (!ctx || ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) || ctx->attr->non_resident)
			goto out;
		vlen = le32_to_cpu(ctx->attr->data.resident.value_length);
		/* The value inside its attribute (subtraction form), the attribute inside a record. */
		if (vlen < sizeof(struct index_root) || le32_to_cpu(ctx->attr->length) > f->vol->mft_record_size ||
		    le16_to_cpu(ctx->attr->data.resident.value_offset) > le32_to_cpu(ctx->attr->length) ||
		    vlen > le32_to_cpu(ctx->attr->length) - le16_to_cpu(ctx->attr->data.resident.value_offset))
			goto out;
		memcpy(buf, (u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset), vlen);
		ntfs_attr_put_search_ctx(ctx);
		ctx = NULL;
		ih = &((struct index_root *)buf)->index;
		room = vlen - offsetof(struct index_root, index);
		memcpy(out, buf, vlen);
		oh = &((struct index_root *)out)->index;
	} else {
		struct index_block *ib = (struct index_block *)buf;
		if ((s64)((node + 1) * ibs) > size || ntfs_inode_attr_pread(ia, (s64)(node * ibs), ibs, buf) != ibs ||
		    !ntfs_is_indx_record(ib->magic) || post_read_mst_fixup((struct ntfs_record *)ib, ibs))
			goto out;
		ih = &ib->index;
		room = ibs - offsetof(struct index_block, index);
		memcpy(out, buf, ibs);
		oh = &((struct index_block *)out)->index;
	}
	ofs = le32_to_cpu(ih->entries_offset);
	end = le32_to_cpu(ih->index_length);
	if (!(ih->flags & INDEX_NODE) || !ngf_ih_ok(ih, room))
		goto out;
	o = ofs;
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		s64 vcn;
		bool outside;
		if (!ie || !(ie->flags & INDEX_ENTRY_NODE))
			goto out;
		vcn = ngf_ie_vcn(ie, len);
		/* Its block reaches past the end of the allocation (no shift of the on-disk VCN that can overflow). */
		outside = vcn >= 0 && (size < (s64)ibs || vcn > ((size - (s64)ibs) >> vbits));
		if (outside) {
			nout++;
		} else if (ngf_leaf_empty(ia, bits, bsize, size, ibs, vbits, vcn, cbuf, &cbn)) {
			if (nfb >= (int)ARRAY_SIZE(fb))
				goto out;
			fb[nfb++] = cbn;
			outside = true;
		} else if (ngf_tps_of(f, dir, (s64)node, vcn, ofs)) {
			/*
			 * A stale pointer to a block another entry holds (ngf_ow_twice): the entry goes, the block stays.  Only the
			 * entry at the offset the walk recorded: another entry of this node may name the same block and hold its keys.
			 */
			struct ngf_tps *tp = ngf_tps_of(f, dir, (s64)node, vcn, ofs);
			if (tp->freebn >= 0) {
				/* The node it names must still be an empty node whose end entry names the block: then it is freed. */
				s64 pos;
				u32 l0;
				struct index_header *nh = &((struct index_block *)cbuf)->index;
				struct index_entry *e0;
				if (!ngf_vcn_pos(vcn, vbits, ibs, size, &pos) || (u64)(pos / ibs) != (u64)tp->freebn ||
				    ntfs_inode_attr_pread(ia, pos, ibs, cbuf) != ibs || !ntfs_is_indx_record(((struct index_block *)cbuf)->magic) ||
				    post_read_mst_fixup((struct ntfs_record *)cbuf, ibs) || !ngf_ib_ok((struct index_block *)cbuf, ibs) ||
				    !(nh->flags & INDEX_NODE) ||
				    !(e0 = ngf_ie_at(nh, le32_to_cpu(nh->entries_offset), le32_to_cpu(nh->index_length), &l0)) ||
				    !(e0->flags & INDEX_ENTRY_END) || ngf_ie_vcn(e0, l0) != tp->tvcn)
					goto out;
				if ((u64)tp->freebn < (u64)bsize * 8 && tbit(bits, (u64)tp->freebn)) {
					if (nfb >= (int)ARRAY_SIZE(fb))
						goto out;
					fb[nfb++] = (u64)tp->freebn;
				}
			}
			ntp++;
			outside = true;
		}
		if (ie->flags & INDEX_ENTRY_END) {
			if (outside && !lastk && root) {
				/* No entry left in the root: the index is empty (the end entry becomes a leaf's). */
				memcpy((u8 *)oh + o, ie, sizeof(struct index_entry_header));
				((struct index_entry *)((u8 *)oh + o))->length = cpu_to_le16(sizeof(struct index_entry_header));
				((struct index_entry *)((u8 *)oh + o))->flags &= ~INDEX_ENTRY_NODE;
				oh->flags &= ~LARGE_INDEX;
				o += sizeof(struct index_entry_header);
				leafify = true;
				ncut++;
				done = 1;
				break;
			}
			if (outside) {
				struct index_entry *p;
				u32 plen;
				if (!lastk) {
					if (nout || ntp)
						goto out;
					nfb--;		/* an empty leaf under a block node with nothing else: left */
					printk(KERN_WARNING "CHECK (repair): directory %llu: an empty leaf under node block %llu, its only subtree, left\n",
					       dir, (unsigned long long)node);
					memcpy((u8 *)oh + o, ie, len);
					o += len;
					done = 1;
					break;
				}
				p = (struct index_entry *)((u8 *)oh + lastk);
				plen = le16_to_cpu(p->length);
				vcn = ngf_ie_vcn(p, plen);
				if (ngf_names_record(f, p, plen) && !ngf_readd_keep(ra, nra, dir, p))
					goto out;
				o = lastk;
				ncut++;
			}
			memcpy((u8 *)oh + o, ie, len);
			*(__le64 *)((u8 *)oh + o + len - 8) = cpu_to_le64(vcn);
			o += len;
			done = 1;
			break;
		}
		if (outside) {
			if (ngf_names_record(f, ie, len) && !ngf_readd_keep(ra, nra, dir, ie))
				goto out;
			ncut++;
		} else {
			memmove((u8 *)oh + o, ie, len);
			lastk = o;
			o += len;
		}
		ofs += len;
	}
	if (done && ncut && !root) {
		oh->index_length = cpu_to_le32(o);
		if (pre_write_mst_fixup((struct ntfs_record *)out, ibs) ||
		    ntfs_inode_attr_pwrite(ia, (s64)(node * ibs), ibs, out, false) != ibs)
			done = -EIO;
	} else if (done && ncut) {
		/* The root: its value shrinks; written only if it is still what was read. */
		u32 nsize = offsetof(struct index_root, index) + o;
		oh->index_length = cpu_to_le32(o);
		oh->allocated_size = oh->index_length;
		done = -EIO;
		ctx = ntfs_attr_get_search_ctx(ni, NULL);
		u32 cvl;
		if (ctx && !ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) && !ctx->attr->non_resident &&
		    ngf_ctx_val(ctx->attr, f->vol->mft_record_size, &cvl) && cvl == vlen &&
		    !memcmp((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset), buf, vlen) &&
		    !ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize)) {
			memcpy((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset), out, nsize);
			ni->data_size = nsize;
			ni->initialized_size = nsize;
			ni->allocated_size = (nsize + 7) & ~7;
			if (leafify)
				NInoClearIndexAllocPresent(ni);
			mark_mft_record_dirty(ctx->ntfs_ino);
			done = 1;
		}
	}
	if (done > 0 && nfb && ngf_free_blocks(bm, bits, fb, nfb) < 0)
		done = -EIO;
out:
	if (ctx)
		ntfs_attr_put_search_ctx(ctx);
	if (bm)
		iput(bm);
	if (ia)
		iput(ia);
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	kvfree(buf);
	kvfree(out);
	kvfree(cbuf);
	kvfree(bits);
	if (done > 0) {
		if (nout)
			r->cut_outside++;
		if (ntp) {
			r->two_parent_cut += ntp;
			printk(KERN_WARNING "CHECK (repair): directory %llu: node %lld: %u stale pointers to blocks other entries hold cut out\n",
			       dir, (long long)node, ntp);
		}
		r->dropped_leaves += nfb;
		if (ncut)
			printk(KERN_WARNING "CHECK (repair): directory %llu: node %lld: %u subtrees outside the index allocation and %d empty leaves cut out\n",
			       dir, (long long)node, nout, nfb);
	} else {
		ngf_rfail(f, "directory %llu: node %lld: its subtrees outside the index allocation or empty leaves could not be cut out",
			  dir, (long long)node);
	}
}

/* Enters again a name that went with a cut (ngf_cut_node), unless a lookup finds it there already for its record. */
static void ngf_readd(struct ngf *f, struct ngf_stale *s)
{
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(f->vol->sb, s->dir);
	struct ntfs_inode *ni;
	struct ntfs_index_context *icx;
	int err = -ENOMEM;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to enter the name of record %llu again (%ld)", s->dir,
			  (unsigned long long)MREF_LE(s->mref), PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	icx = ntfs_index_ctx_get(ni, I30, 4);
	if (icx) {
		err = ntfs_index_lookup(s->key, s->keylen, icx);
		/* There already only if the entry names exactly this record by exactly this key (not a collation-equal one). */
		if (!err)
			err = icx->entry->data.dir.indexed_file == s->mref &&
			      ngf_fn_ok((struct file_name_attr *)s->key, s->keylen) &&
			      ngf_ie_same(icx->entry, (struct file_name_attr *)s->key) ? 0 : -EEXIST;
		ntfs_index_ctx_put(icx);
		if (err == -ENOENT)
			err = ntfs_index_add_filename(ni, (struct file_name_attr *)s->key, le64_to_cpu(s->mref));
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (err) {
		ngf_rfail(f, "directory %llu: the name of record %llu that went with a cut could not be entered again (%d)",
			  s->dir, (unsigned long long)MREF_LE(s->mref), err);
	}
}

/* Room for one more element in the array *@p (*@max elements of @size bytes, @n used; at most @cap).  false: none. */
static bool ngf_grow(void **p, unsigned int *max, unsigned int n, size_t size, unsigned int cap)
{
	unsigned int m;
	void *q;
	if (n < *max)
		return true;
	m = *max ? 2 * *max : 256;
	if (m > cap)
		m = cap;
	if (n >= m)
		return false;
	q = kvmalloc((size_t)m * size, GFP_KERNEL);
	if (!q)
		return false;
	if (*p)
		memcpy(q, *p, (size_t)n * size);
	kvfree(*p);
	*p = q;
	*max = m;
	return true;
}

/* Pass 1: an extension record (its base) or a base record with an attribute list, for ngf_alists. */
static void ngf_alist_note(struct ngf *f, u64 no, struct mft_record *m)
{
	u32 used, ofs;
	struct attr_record *a;
	bool bad;
	if (ngf_rec_is_ext(m)) {
		if (!ngf_grow((void **)&f->ext, &f->maxext, f->next, sizeof(*f->ext), 1u << 22)) {
			f->al_lost = true;
			return;
		}
		f->ext[f->next].base = MREF_LE(m->base_mft_record);
		f->ext[f->next].bseq = MSEQNO_LE(m->base_mft_record);
		f->ext[f->next].st = NGF_EXT_LISTED;	/* until ngf_ext_listing judges it */
		f->ext[f->next++].no = no;
		return;
	}
	if (!ngf_rec_hdr(m, f->vol->mft_record_size, &used, &ofs))
		return;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST) {
			if (!ngf_grow((void **)&f->alb, &f->maxalb, f->nalb, sizeof(*f->alb), 1u << 22)) {
				f->al_lost = true;
				return;
			}
			f->alb[f->nalb++] = no;
			return;
		}
	}
}

/*
 * After pass 1, when the sequence number of every record in use is known (pass 1 gives it to those pass 0 skipped): the
 * extension records whose base is not in use or is in use with another sequence number (see orphan_exts).
 */
static void ngf_orphan_exts(struct ngf *f)
{
	unsigned int i;
	for (i = 0; i < f->next; i++) {
		u64 base = f->ext[i].base, no = f->ext[i].no;
		u16 bs = f->ext[i].bseq ? f->ext[i].bseq : 0xffff;
		if (base < f->nrec && f->seq[base] && bs == f->seq[base]) {
			/* A base in use: the extension is the file's only if its list names it (ngf_ext_listing). */
			if (f->ext[i].st == NGF_EXT_UNDECIDED) {
				ngf_fatal(f, "record %llu: extension of record %llu, not in its list, holds what the list has nowhere: not freed",
					  no, base);
				continue;
			}
			if (f->ext[i].st == NGF_EXT_NAME) {
				ngf_fatal(f, "record %llu: holds a name, and the list of its base %llu cannot be read: not decided", no, base);
				continue;
			}
			if (f->ext[i].st != NGF_EXT_UNLISTED)
				continue;
			ngf_fatal(f, "record %llu: extension of record %llu, whose attribute list does not name it (left over)", no, base);
		} else {
			ngf_fatal(f, "record %llu: extension of free record %llu", no, base);
		}
		f->r->orphan_exts++;
		if (ngf_grow((void **)&f->oext, &f->maxoext, f->noext, sizeof(u64), NGF_MAX_STALE))
			f->oext[f->noext++] = no;
		else
			f->oext_lost = true;
	}
}

static int ngf_ext_cmp(const void *x, const void *y)
{
	const struct ngf_ext *a = x, *b = y;
	if (a->base != b->base)
		return a->base < b->base ? -1 : 1;
	return a->no < b->no ? -1 : a->no > b->no;
}

/* Record @no read raw (as the check reads $MFT), fixups applied, into @buf.  0 or -errno. */
static int ngf_rec_read(struct ngf *f, u64 no, u8 *buf)
{
	struct ntfs_inode *mni = NTFS_I(f->vol->mft_ino);
	u32 rs = f->vol->mft_record_size;
	int err;
	down_read(&mni->runlist.lock);
	err = ngf_read_rl(f, mni->runlist.rl, no * rs, buf, rs);
	up_read(&mni->runlist.lock);
	if (err)
		return err < 0 ? err : -EIO;
	if (!ntfs_is_file_record(((struct mft_record *)buf)->magic))
		return -ENOENT;		/* not a FILE record (never written, or a record slot of nothing) */
	if (post_read_mst_fixup((struct ntfs_record *)buf, rs))
		return -EIO;		/* a FILE record that cannot be read: not judged */
	/* Not in use: the header only (no caller reads an attribute of a record that is not in use). */
	if (!(((struct mft_record *)buf)->flags & MFT_RECORD_IN_USE))
		return 0;
	/*
	 * In use: parsed by its caller only when pass 1 accepted it (a record pass 1 rejected is never parsed again) and when its
	 * attributes, as read now, all pass the accessors up to the end marker (it may have changed since pass 1).
	 */
	if ((no < f->nrec && !tbit(f->ok, no)) || !ngf_rec_valid((struct mft_record *)buf, rs))
		return -EIO;
	return 0;
}

/* One attribute list entry, as listed or as an attribute of a record. */
struct ngf_ale {
	u32 type;
	u8 nlen;
	u16 inst;
	s64 lvcn;
	u64 mref;
	const u8 *name;
	s64 hvcn;		/* of a record's attribute: its highest VCN (-1: resident) */
	struct attr_record *a;	/* of a record's attribute: the attribute */
};

/*
 * The order of an attribute list: type, name, lowest VCN; then record and instance (several attributes of one type, name and
 * VCN - the names of a file - are listed in record order), so that two lists of the same entries sort the same.
 */
static int ngf_ale_cmp(const void *x, const void *y)
{
	const struct ngf_ale *a = x, *b = y;
	int c = 0;
	if (a->type != b->type)
		return a->type < b->type ? -1 : 1;
	if (a->nlen && b->nlen)
		c = memcmp(a->name, b->name, 2u * min(a->nlen, b->nlen));
	if (c)
		return c;
	if (a->nlen != b->nlen)
		return a->nlen < b->nlen ? -1 : 1;
	if (a->lvcn != b->lvcn)
		return a->lvcn < b->lvcn ? -1 : 1;
	if (MREF(a->mref) != MREF(b->mref))
		return MREF(a->mref) < MREF(b->mref) ? -1 : 1;
	return a->inst < b->inst ? -1 : a->inst > b->inst;
}

/* The attributes of record @m (reference @mref) but its attribute list, appended to @e (@n used, @cap).  New count, or -1. */
static int ngf_ale_rec(struct mft_record *m, u32 rs, u64 mref, struct ngf_ale *e, int n, int cap)
{
	u32 used, ofs;
	struct attr_record *a;
	bool bad;
	if (!ngf_rec_hdr(m, rs, &used, &ofs))
		return -1;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type != AT_ATTRIBUTE_LIST) {
			if (n >= cap)
				return -1;
			e[n].type = le32_to_cpu(a->type);
			e[n].nlen = a->name_length;
			e[n].inst = le16_to_cpu(a->instance);
			e[n].lvcn = a->non_resident ? (s64)le64_to_cpu(a->data.non_resident.lowest_vcn) : 0;
			e[n].mref = mref;
			e[n].name = (u8 *)a + le16_to_cpu(a->name_offset);
			e[n].hvcn = a->non_resident ? (s64)le64_to_cpu(a->data.non_resident.highest_vcn) : -1;
			e[n].a = a;
			n++;
		}
	}
	return bad ? -1 : n;
}

/* The entries of an attribute list value @v (@vlen bytes) into @e (@cap).  Count, or -1 when it does not parse. */
static int ngf_ale_list(const u8 *v, u32 vlen, struct ngf_ale *e, int cap)
{
	u32 o = 0;
	int n = 0;
	while (o < vlen) {
		const struct attr_list_entry *le = (const struct attr_list_entry *)(v + o);
		u32 l;
		if (vlen - o < offsetof(struct attr_list_entry, name) || n >= cap)
			return -1;
		l = le16_to_cpu(le->length);
		if (l < offsetof(struct attr_list_entry, name) || (l & 7) || l > vlen - o ||
		    le->name_offset + 2u * le->name_length > l)
			return -1;
		e[n].type = le32_to_cpu(le->type);
		e[n].nlen = le->name_length;
		e[n].inst = le16_to_cpu(le->instance);
		e[n].lvcn = (s64)le64_to_cpu(le->lowest_vcn);
		e[n].mref = le64_to_cpu(le->mft_reference);
		e[n].name = v + o + le->name_offset;
		n++;
		o += l;
	}
	return n;
}

#define NGF_AL_MAXEXT	64	/* extension records of one base record judged */
#define NGF_AL_MAXENT	1024	/* attributes of one base record judged */

/*
 * The value of base record @m's $ATTRIBUTE_LIST as on the medium (resident, or read from its clusters), allocated, its length
 * in *@vlen; NULL when it has none (*@has 0) or it cannot be read (*@has 1).
 */
static u8 *ngf_list_val(struct ngf *f, struct mft_record *m, u32 *vlen, int *has)
{
	u32 rs = f->vol->mft_record_size, used, ofs;
	u8 *val = NULL;
	struct attr_record *a;
	bool bad;
	*has = 0;
	*vlen = 0;
	/* Any record walked here: its header and attributes through the accessors (it may not have passed pass 1). */
	if (!ngf_rec_hdr(m, rs, &used, &ofs))
		return NULL;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST) {
			*has = 1;
			if (!a->non_resident) {
				/* The value lies inside its attribute (ngf_attr_next): at most a record's size. */
				u8 *v = ngf_res_val(a, vlen);
				if ((val = kvmalloc((size_t)*vlen + 1, GFP_KERNEL)))
					memcpy(val, v, *vlen);
			} else {
				size_t cnt = 0;
				struct runlist_element *rl = ntfs_mapping_pairs_decompress(f->vol, a, NULL, &cnt);
				u64 ds = le64_to_cpu(a->data.non_resident.data_size);
				if (!IS_ERR(rl) && ds <= (256u << 10) && (val = kvmalloc(ds + 1, GFP_KERNEL)) &&
				    ngf_read_rl(f, rl, 0, val, (u32)ds)) {
					kvfree(val);
					val = NULL;
				}
				if (!IS_ERR(rl))
					kvfree(rl);
				*vlen = (u32)ds;
			}
			break;
		}
	}
	return val;
}

/*
 * Whether base record @m's attribute list on the medium names record @x: 1 it does, 0 it does not (or there is no list), -1
 * the list cannot be read or does not parse.  @e: room for NGF_AL_MAXENT entries.
 */
static int ngf_list_names(struct ngf *f, struct mft_record *m, u64 x, struct ngf_ale *e)
{
	u32 vlen;
	int has, n, k;
	u8 *val = ngf_list_val(f, m, &vlen, &has);
	if (!has)
		return 0;
	n = val ? ngf_ale_list(val, vlen, e, NGF_AL_MAXENT) : -1;
	kvfree(val);
	if (n < 0)
		return -1;
	for (k = 0; k < n; k++)
		if (MREF(e[k].mref) == x)
			return 1;
	return 0;
}

/*
 * After pass 1, for every extension record whose base is in use with the sequence number it names: whether the base's list on
 * the medium names it (st).  Only a record the list names is part of the file (what the core follows): an extension of a base
 * with no list, or one its list does not name, is left over (a rename or a growth torn between records: the base record and
 * its list are one state, the extension another).  Its attributes are not the base's: its names are not counted for it
 * (ngf_names_unlisted), the list is not written again with it (ngf_al_expected), and it is freed as an orphan extension when
 * nothing of it is lost by that: every attribute but a $FILE_NAME it holds is one the list places in another record (a stale
 * copy).  Else (it holds an attribute the list knows nowhere) it is left and the volume stays read-only.  A list that cannot be
 * read or does not parse (a torn list: its new cluster not written) names nothing: the extensions that name the base are taken
 * (the list is written again from them) unless one holds a $FILE_NAME - a name only the list could tell live from stale (a
 * rename torn across records): then nothing is decided and the file stays read-only.
 */
/*
 * Whether the $FILE_NAME @fn (@len bytes) is entered: its parent directory (in use with the sequence number it names) holds an
 * entry with exactly that key naming record @base.  1 yes, 0 no, -1 not known (the directory not in use or not readable, or
 * an entry of @base whose key is only collation-equal).  A lookup
 * through the core, as the repair's (ngf_reconnect).
 */
static int ngf_name_entered(struct ngf *f, u64 base, struct file_name_attr *fn, u32 len)
{
	u64 p = MREF_LE(fn->parent_directory);
	struct inode *pvi;
	struct ntfs_index_context *icx;
	int res = -1;
	if (p >= f->nrec || !f->seq[p] || !tbit(f->isdir, p) ||
	    (MSEQNO_LE(fn->parent_directory) && MSEQNO_LE(fn->parent_directory) != f->seq[p]))
		return -1;
	pvi = ntfs_iget(f->vol->sb, p);
	if (IS_ERR(pvi))
		return -1;
	mutex_lock(&NTFS_I(pvi)->mrec_lock);
	icx = ntfs_index_ctx_get(NTFS_I(pvi), I30, 4);
	if (icx) {
		int e = ntfs_index_lookup(fn, len, icx);
		/* Entered: an entry of this record with exactly this key; this record under a collation-equal key: not known (-1). */
		if (!e)
			res = MREF_LE(icx->entry->data.dir.indexed_file) != base ? 0 : ngf_ie_same(icx->entry, fn) ? 1 : -1;
		else if (e == -ENOENT)
			res = 0;
		ntfs_index_ctx_put(icx);
	}
	mutex_unlock(&NTFS_I(pvi)->mrec_lock);
	iput(pvi);
	return res;
}

/*
 * Whether the WIN32 name @fn (an extension's) is the long name the DOS name of base record @m (@rs bytes) belongs to: the base
 * holds a DOS-namespace name in @fn's directory and no WIN32 (or WIN32+DOS) name there.  A DOS name never stands without its
 * WIN32 partner in the same directory, so that partner is the file's live name; a rename leaves its record a whole pair in the
 * new directory, never a DOS name alone.
 */
static bool ngf_dos_partner(struct mft_record *m, u32 rs, struct file_name_attr *fn)
{
	u32 used, ofs;
	struct attr_record *a;
	bool dos = false, win = false, bad;
	if (fn->file_name_type != FILE_NAME_WIN32 || !ngf_rec_hdr(m, rs, &used, &ofs))
		return false;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		u32 vl;
		struct file_name_attr *bn;
		if (a->type != AT_FILE_NAME || a->non_resident)
			continue;
		bn = (struct file_name_attr *)ngf_res_val(a, &vl);
		if (!ngf_fn_ok(bn, vl))
			continue;
		if (MREF_LE(bn->parent_directory) != MREF_LE(fn->parent_directory))
			continue;
		if (bn->file_name_type == FILE_NAME_DOS)
			dos = true;
		else if (bn->file_name_type == FILE_NAME_WIN32 || bn->file_name_type == FILE_NAME_WIN32_AND_DOS)
			win = true;
	}
	return !bad && dos && !win;
}

/*
 * Whether attribute @x of an extension record of base record @m (@rs bytes) is an extent of the directory's $I30 index allocation
 * that lies wholly at or past the allocated size the base record's first extent gives (a leftover of a larger index: the base and
 * its list are one state and do not reach it).  Taken only when the cluster map was checked: its clusters then become leaks the
 * next run frees, and a cluster another record maps is a cross-link the check reports first.
 */
static bool ngf_ext_past_end(struct ngf *f, struct mft_record *m, u32 rs, const struct ngf_ale *x)
{
	u32 used, ofs;
	struct attr_record *a;
	bool bad;
	if (!f->ref || f->r->clusters_skipped || x->type != le32_to_cpu(AT_INDEX_ALLOCATION) || x->nlen != 4 ||
	    memcmp(x->name, I30, 8) || x->hvcn < 0 || x->lvcn <= 0 || !ngf_rec_hdr(m, rs, &used, &ofs))
		return false;
	while ((a = ngf_attr_next(m, used, &ofs, &bad)))
		/* ngf_attr_next: the 8-byte name lies inside the attribute. */
		if (a->type == AT_INDEX_ALLOCATION && a->non_resident && a->name_length == 4 &&
		    !memcmp((u8 *)a + le16_to_cpu(a->name_offset), I30, 8) && !a->data.non_resident.lowest_vcn)
			return (u64)x->lvcn >= le64_to_cpu(a->data.non_resident.allocated_size) >> f->vol->cluster_size_bits;
	return false;
}

static int ngf_ext_cmp(const void *x, const void *y);
static void ngf_ext_listing(struct ngf *f)
{
	u32 rs = f->vol->mft_record_size;
	u8 *b = kvmalloc(rs, GFP_KERNEL), *xr = kvmalloc(rs, GFP_KERNEL), *val = NULL;
	struct ngf_ale *le = kvmalloc(2 * NGF_AL_MAXENT * sizeof(*le), GFP_KERNEL), *xe = le ? le + NGF_AL_MAXENT : NULL;
	unsigned int i = 0, j;
	if (!b || !xr || !le) {
		f->al_lost = true;	/* not judged: no list is written again in this run */
		goto out;
	}
	if (f->next > 1)
		ngf_sort(f->ext, f->next, sizeof(*f->ext), ngf_ext_cmp);
	while (i < f->next) {
		u64 base = f->ext[i].base;
		struct mft_record *m = (struct mft_record *)b;
		u32 vlen = 0;
		int has = 0, nl = -1;
		for (j = i; j < f->next && f->ext[j].base == base; j++)
			;
		if (base >= f->nrec || !f->seq[base] || ngf_rec_read(f, base, b) || ngf_rec_is_ext(m)) {
			i = j;		/* a free base (ngf_orphan_exts), or not read now: not judged here */
			continue;
		}
		kvfree(val);
		val = ngf_list_val(f, m, &vlen, &has);
		if (has)
			nl = val ? ngf_ale_list(val, vlen, le, NGF_AL_MAXENT) : -1;
		for (; i < j; i++) {
			struct ngf_ext *x = &f->ext[i];
			struct mft_record *xm = (struct mft_record *)xr;
			int k, a, nx;
			bool named = false, other = false, fname = false;
			if (x->bseq && x->bseq != f->seq[base])
				continue;	/* names another use of the record: ngf_orphan_exts */
			if (x->no >= f->nrec || ngf_rec_read(f, x->no, xr) || !(xm->flags & MFT_RECORD_IN_USE))
				continue;	/* not judged */
			nx = ngf_ale_rec(xm, rs, MK_MREF(x->no, le16_to_cpu(xm->sequence_number)), xe, 0, NGF_AL_MAXENT);
			if (nx < 0)
				continue;
			for (k = 0; has && nl > 0 && k < nl && !named; k++)
				named = MREF(le[k].mref) == x->no;
			if (named)
				continue;
			for (a = 0; a < nx; a++) {
				if (xe[a].type == le32_to_cpu(AT_FILE_NAME)) {
					fname = true;
					continue;
				}
				/* Placed by the list in another record (same type, name and lowest VCN): a stale copy. */
				for (k = 0; has && nl > 0 && k < nl; k++)
					if (le[k].type == xe[a].type && le[k].nlen == xe[a].nlen && le[k].lvcn == xe[a].lvcn &&
					    (!le[k].nlen || !memcmp(le[k].name, xe[a].name, 2u * le[k].nlen)))
						break;
				/* ... or a directory index's extent wholly at or past the size the base gives it: nothing of the file. */
				if (has && nl > 0 && k == nl && ngf_ext_past_end(f, m, rs, &xe[a]))
					continue;
				if (!has || nl <= 0 || k == nl)
					other = true;
			}
			if (has && nl < 0) {
				/*
				 * The list cannot be read.  A name in the extension is taken only if its directory holds an entry
				 * with that name naming the base (the index says it is live: a list grown in place whose new
				 * cluster did not reach the medium, the name's entry did); a name no entry holds is not decided.
				 */
				x->st = NGF_EXT_ADOPT;
				for (a = 0; fname && a < nx && x->st == NGF_EXT_ADOPT; a++) {
					struct attr_record *ar = xe[a].a;
					u32 vo, vl;
					if (xe[a].type != le32_to_cpu(AT_FILE_NAME))
						continue;
					vo = le16_to_cpu(ar->data.resident.value_offset);
					vl = le32_to_cpu(ar->data.resident.value_length);
					if (ar->non_resident || vo > le32_to_cpu(ar->length) || vl > le32_to_cpu(ar->length) - vo ||
					    !ngf_fn_ok((struct file_name_attr *)((u8 *)ar + vo), vl) ||
					    (ngf_name_entered(f, base, (struct file_name_attr *)((u8 *)ar + vo), vl) != 1 &&
					     !ngf_dos_partner(m, rs, (struct file_name_attr *)((u8 *)ar + vo))))
						x->st = NGF_EXT_NAME;
				}
			} else if (!has)
				x->st = NGF_EXT_UNLISTED;	/* no list: the base holds the whole file, nothing of it is here */
			else
				x->st = other ? NGF_EXT_UNDECIDED : NGF_EXT_UNLISTED;
		}
	}
out:
	kvfree(val);
	kvfree(le);
	kvfree(xr);
	kvfree(b);
}

/*
 * Names pass 1 took from extension records (seen = the extension's number + 1 until here) count for their base only when the
 * extension is part of the file (ngf_ext_listing): the others are dropped; seen is 0 again for the directory pass.
 */
static void ngf_names_unlisted(struct ngf *f)
{
	u8 *unl;
	u32 i, k = 0, dropped = 0;
	if (!f->names_on)
		return;
	unl = kvzalloc(f->nrec / 8 + 1, GFP_KERNEL);
	if (!unl) {
		f->names_on = false;
		return;
	}
	for (i = 0; i < f->next; i++)
		if (f->ext[i].st == NGF_EXT_UNLISTED || f->ext[i].st == NGF_EXT_UNDECIDED || f->ext[i].st == NGF_EXT_NAME)
			if (f->ext[i].no < f->nrec)
				sbit(unl, f->ext[i].no);
	for (i = 0; i < f->nnames; i++) {
		u32 src = f->names[i].seen;
		if (src && src - 1 < f->nrec && tbit(unl, src - 1)) {
			dropped++;
			continue;
		}
		f->names[k] = f->names[i];
		f->names[k++].seen = 0;
	}
	f->nnames = k;
	kvfree(unl);
	if (dropped)
		printk(KERN_WARNING "CHECK: %u names in extension records their base's attribute list does not name: not the file's names\n",
		       dropped);
}

/*
 * The attributes of base record @no (its record, fixups applied, in @base) and of every extension record in use that names
 * it with its sequence number, sorted as an attribute list, into @e; the extension records are read into @xb (one record each).
 * Count, or -1 (too many, unreadable).
 */
static int ngf_al_expected(struct ngf *f, u64 no, struct mft_record *base, u8 *xb, struct ngf_ale *e)
{
	u32 rs = f->vol->mft_record_size;
	u16 seq = le16_to_cpu(base->sequence_number);
	unsigned int lo = 0, hi = f->next, i, nx = 0;
	int n;
	n = ngf_ale_rec(base, rs, MK_MREF(no, seq), e, 0, NGF_AL_MAXENT);
	while (lo < hi) {
		unsigned int mid = (lo + hi) / 2;
		if (f->ext[mid].base < no)
			lo = mid + 1;
		else
			hi = mid;
	}
	for (i = lo; n >= 0 && i < f->next && f->ext[i].base == no; i++) {
		struct mft_record *m = (struct mft_record *)(xb + (size_t)nx * rs);
		u64 x = f->ext[i].no;
		int rerr;
		if (nx >= NGF_AL_MAXEXT)
			return -1;
		if (x >= f->nrec || !f->seq[x])
			continue;	/* not in use: not an extension of this base record (any more) */
		if (f->ext[i].st != NGF_EXT_LISTED && f->ext[i].st != NGF_EXT_ADOPT)
			continue;	/* not named by the list on the medium: not the file's (ngf_ext_listing) */
		rerr = ngf_rec_read(f, x, (u8 *)m);
		if (rerr && rerr != -ENOENT)
			return -1;	/* a record that cannot be read now is not judged absent: the list is not judged */
		if (rerr || !(m->flags & MFT_RECORD_IN_USE) || MREF_LE(m->base_mft_record) != no ||
		    MSEQNO_LE(m->base_mft_record) != seq)
			continue;	/* not an extension of this base record (any more) */
		n = ngf_ale_rec(m, rs, MK_MREF(x, le16_to_cpu(m->sequence_number)), e, n, NGF_AL_MAXENT);
		nx++;
	}
	if (n > 1)
		ngf_sort(e, n, sizeof(*e), ngf_ale_cmp);
	return n;
}

/*
 * The $I30 $BITMAP of the directory whose base record is @base (@rs bytes), for an index allocation cut to @have bytes: 0 when
 * it is resident there (with @fix, every bit of a block at or past the new end cleared), -1 when it is not (or the block size is
 * not known).
 */
static int ngf_cut_bits(u8 *base, u32 rs, u64 have, bool fix)
{
	struct mft_record *m = (struct mft_record *)base;
	u32 used, ofs, ibs = 0;
	struct attr_record *bmp = NULL, *a;
	u64 b;
	bool bad;
	if (!ngf_rec_hdr(m, rs, &used, &ofs))
		return -1;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->name_length == 4 && !memcmp((u8 *)a + le16_to_cpu(a->name_offset), I30, 8) && !a->non_resident) {
			u32 vl;
			u8 *v = ngf_res_val(a, &vl);
			if (a->type == AT_INDEX_ROOT && vl >= sizeof(struct index_root))
				ibs = le32_to_cpu(((struct index_root *)v)->index_block_size);
			else if (a->type == AT_BITMAP)
				bmp = a;
		}
	}
	if (bad || !bmp || !ngf_ibs_ok(ibs))
		return -1;
	if (fix) {
		u8 *bits = (u8 *)bmp + le16_to_cpu(bmp->data.resident.value_offset);
		u32 vl = le32_to_cpu(bmp->data.resident.value_length);
		for (b = have / ibs; b < (u64)vl * 8; b++)
			bits[b >> 3] &= (u8)~(1u << (b & 7));
	}
	return 0;
}

/*
 * The non-resident attributes among @e (@n entries, sorted as an attribute list): their extents must run from VCN 0 without a
 * gap or overlap up to the end of the allocation the first extent gives.  0: they do.  1: one ends short (its last extent was
 * lost with the record that held it); with @fix the first extent's sizes are cut to what the extents map, the data that is gone
 * with them (it must be in the base record @base, @rs bytes; neither compressed nor sparse).  -1: anything else (a gap).
 */
static int ngf_al_short(struct ngf *f, struct ngf_ale *e, int n, u8 *base, u32 rs, bool fix)
{
	int k = 0, res = 0;
	while (k < n) {
		int j = k, i;
		s64 next = 0;
		struct attr_record *first = NULL;
		while (j < n && e[j].type == e[k].type && e[j].nlen == e[k].nlen &&
		       (!e[k].nlen || !memcmp(e[j].name, e[k].name, 2u * e[k].nlen)))
			j++;
		if (e[k].hvcn >= 0) {
			for (i = k; i < j; i++) {
				/*
				 * VCNs from disk: bounded so that the byte count below cannot wrap.  Not by the volume's clusters: a VCN
				 * is a place in the attribute, and a sparse or compressed one maps VCNs far past the volume's size.
				 */
				if (e[i].hvcn < e[i].lvcn || e[i].lvcn != next ||
				    (u64)e[i].hvcn >= (~0ULL >> 1) >> f->vol->cluster_size_bits) {
					res = -1;
					break;
				}
				if (!e[i].lvcn)
					first = e[i].a;
				next = e[i].hvcn + 1;
			}
			if (i == j && first) {
				u64 alloc = le64_to_cpu(first->data.non_resident.allocated_size);
				u64 have = (u64)next << f->vol->cluster_size_bits;
				if (have > alloc) {
					/*
					 * The extents map clusters PAST the allocated size (a growth torn between records: the
					 * extension with the new runs reached the medium, the base record's sizes did not).  Only for
					 * a directory's index allocation, and only cut by ngf_cut_past after ngf_past_exact.
					 */
					if (e[k].type != le32_to_cpu(AT_INDEX_ALLOCATION) ||
					    (first->flags & (ATTR_COMPRESSION_MASK | ATTR_IS_SPARSE)) || (res && res != 2))
						return -1;
					res = 2;
				}
				if (have < alloc) {
					if (res == 2)
						return -1;
					/*
					 * Cut only a directory's index allocation: what it held comes back from the file records (the
					 * names repair, the rebuild), nothing of a file is in it.  A file's data or any other attribute
					 * is never shortened: its data may still be on the medium (reported, the volume stays read-only).
					 */
					if (e[k].type != le32_to_cpu(AT_INDEX_ALLOCATION) ||
					    (u8 *)first < base || (u8 *)first >= base + rs ||
					    (first->flags & (ATTR_COMPRESSION_MASK | ATTR_IS_SPARSE)))
						return -1;
					/*
					 * The index's $BITMAP loses the blocks past the new end with it (another system enumerates the
					 * blocks by the bitmap and fails on one past the allocation): in the same record write when it
					 * is resident in this base record; else the next check finds the bits past the end and clears
					 * them through the core (past_bits).
					 */
					ngf_cut_bits(base, rs, have, fix);
					if (!res)
						res = 1;
					if (fix) {
						first->data.non_resident.allocated_size = cpu_to_le64(have);
						if (le64_to_cpu(first->data.non_resident.data_size) > have)
							first->data.non_resident.data_size = cpu_to_le64(have);
						if (le64_to_cpu(first->data.non_resident.initialized_size) >
						    le64_to_cpu(first->data.non_resident.data_size))
							first->data.non_resident.initialized_size = first->data.non_resident.data_size;
					}
				}
			}
		}
		k = j;
	}
	return res;
}

/*
 * A directory whose index allocation's extents map clusters past its allocated size (ngf_al_short 2): whether cutting the
 * mapping back to the size is exact.  It is when the cluster map was checked (so no other record maps those clusters: that
 * would be a cross-link, damage that keeps the repair off) and the index's own $BITMAP marks no block at or past the size (no
 * block there is in use for the index).  @e: the record's attributes (ngf_al_expected).  NULL, or why not.
 */
static const char *ngf_past_exact(struct ngf *f, struct ngf_ale *e, int n)
{
	struct attr_record *alloc_a = NULL, *bmp_a = NULL, *root_a = NULL;
	u64 alloc, nblk, b;
	u32 ibs = 0, blen;
	u8 *bits = NULL;
	const char *why = NULL;
	int k;
	if (!f->ref || f->r->clusters_skipped)
		return "the cluster map was not checked";
	for (k = 0; k < n; k++) {
		if (e[k].nlen != 4 || memcmp(e[k].name, I30, 8))
			continue;
		if (e[k].type == le32_to_cpu(AT_INDEX_ALLOCATION) && !e[k].lvcn)
			alloc_a = e[k].a;
		else if (e[k].type == le32_to_cpu(AT_BITMAP))
			bmp_a = e[k].a;
		else if (e[k].type == le32_to_cpu(AT_INDEX_ROOT))
			root_a = e[k].a;
	}
	if (!alloc_a || !bmp_a || !root_a || root_a->non_resident ||
	    le32_to_cpu(root_a->data.resident.value_length) < sizeof(struct index_root))
		return "the index attributes are not all there";
	ibs = le32_to_cpu(((struct index_root *)((u8 *)root_a + le16_to_cpu(root_a->data.resident.value_offset)))->index_block_size);
	if (!ngf_ibs_ok(ibs))
		return "the index block size is not valid";
	alloc = le64_to_cpu(alloc_a->data.non_resident.allocated_size);
	nblk = alloc / ibs;
	if (!bmp_a->non_resident) {
		blen = le32_to_cpu(bmp_a->data.resident.value_length);
		bits = (u8 *)bmp_a + le16_to_cpu(bmp_a->data.resident.value_offset);
		for (b = nblk; b < (u64)blen * 8; b++)
			if (tbit(bits, b))
				return "the index bitmap marks a block past the size";
		return NULL;
	}
	{
		size_t cnt = 0;
		struct runlist_element *rl = ntfs_mapping_pairs_decompress(f->vol, bmp_a, NULL, &cnt);
		u64 bsz = le64_to_cpu(bmp_a->data.non_resident.data_size);
		if (IS_ERR(rl) || bsz > 65536)
			why = "the index bitmap cannot be read";
		else if (!(bits = kvmalloc(bsz + 1, GFP_KERNEL)) || ngf_read_rl(f, rl, 0, bits, (u32)bsz))
			why = "the index bitmap cannot be read";
		else
			for (b = nblk; b < bsz * 8; b++)
				if (tbit(bits, b)) {
					why = "the index bitmap marks a block past the size";
					break;
				}
		if (!IS_ERR(rl))
			kvfree(rl);
		kvfree(bits);
	}
	return why;
}

/*
 * After pass 1: every file in use whose extended attributes are half there ($EA_INFORMATION without $EA or the reverse, see
 * bad_eas).  Repaired as Windows repairs it (both removed, ngf_ea_fix) only when what is there is resident in the base record.
 */
static void ngf_eas(struct ngf *f)
{
	u64 i;
	if (!f->eafl)
		return;
	for (i = 0; i < f->nrec; i++) {
		u8 fl = f->eafl[i] & (NGF_EA_INFO | NGF_EA_DATA);
		if (fl != NGF_EA_INFO && fl != NGF_EA_DATA)
			continue;
		if (!f->seq[i] || !tbit(f->ok, i))
			continue;
		ngf_fatal(f, "record %llu: %s", i, fl == NGF_EA_INFO ? "$EA_INFORMATION without $EA" : "$EA without $EA_INFORMATION");
		if (f->eafl[i] & NGF_EA_KEEP) {
			f->r->bad_eas_kept++;
			continue;
		}
		f->r->bad_eas++;
		if (!(f->fix & NGC_FSCK_DROP_STALE))
			continue;
		if (!f->eafix || f->neafix >= NGF_MAX_STALE)
			f->eafix_lost = true;
		else
			f->eafix[f->neafix++] = i;
	}
}

/*
 * After pass 1: every file in use with a $REPARSE_POINT whose $STANDARD_INFORMATION lacks the reparse flag (see rp_noflag).
 * Repaired (the flag set, ngf_rpflag_fix) where the $STANDARD_INFORMATION is resident in the base record.
 */
static void ngf_rpflags(struct ngf *f)
{
	u64 i;
	if (!f->eafl)
		return;
	for (i = 0; i < f->nrec; i++) {
		u8 fl = f->eafl[i];
		if (!(fl & NGF_RP_ATTR) || (fl & NGF_RP_FLAG))
			continue;
		if (!f->seq[i] || !tbit(f->ok, i))
			continue;
		ngf_fatal(f, "record %llu: $REPARSE_POINT without the reparse flag", i);
		if (!(fl & NGF_RP_SIRES)) {
			f->r->rp_noflag_kept++;
			continue;
		}
		f->r->rp_noflag++;
		if (!(f->fix & NGC_FSCK_DROP_STALE))
			continue;
		if (!f->rpfix || f->nrpfix >= NGF_MAX_STALE)
			f->rpfix_lost = true;
		else
			f->rpfix[f->nrpfix++] = i;
	}
}

/*
 * After pass 1: every base record with an attribute list, judged against its records (see bad_alists).  A list that does not
 * parse, names a record that is not an extension of this one (or not in use, or another sequence number), or does not list
 * exactly the attributes of the base and extension records, is damage the repair writes again (ngf_alist_fix).
 */
static void ngf_alists(struct ngf *f)
{
	struct ntfs_volume *vol = f->vol;
	u32 rs = vol->mft_record_size;
	u8 *base = kvmalloc(rs, GFP_KERNEL), *xb = kvmalloc((size_t)NGF_AL_MAXEXT * rs, GFP_KERNEL), *val = NULL;
	struct ngf_ale *e = kvmalloc(2 * NGF_AL_MAXENT * sizeof(*e), GFP_KERNEL);
	unsigned int i;
	if (f->next > 1)
		ngf_sort(f->ext, f->next, sizeof(*f->ext), ngf_ext_cmp);
	for (i = 0; base && xb && e && !f->al_lost && i < f->nalb; i++) {
		u64 no = f->alb[i];
		struct mft_record *m = (struct mft_record *)base;
		u32 vlen = 0;
		int nx, nl = -1, k;
		bool bad;
		if (no >= f->nrec || !tbit(f->ok, no) || ngf_rec_read(f, no, base))
			continue;
		kvfree(val);
		/* The list's value through ngf_list_val (accessors; a resident value inside its attribute, a non-resident one capped). */
		{
			int has;
			val = ngf_list_val(f, m, &vlen, &has);
		}
		nx = ngf_al_expected(f, no, m, xb, e);
		if (nx < 0)
			continue;	/* too large or unreadable here: not judged */
		if (val)
			nl = ngf_ale_list(val, vlen, e + NGF_AL_MAXENT, NGF_AL_MAXENT);
		if (nl > 1)
			ngf_sort(e + NGF_AL_MAXENT, nl, sizeof(*e), ngf_ale_cmp);
		bad = nl != nx;
		for (k = 0; !bad && k < nx; k++) {
			const struct ngf_ale *a = &e[k], *b = &e[NGF_AL_MAXENT + k];
			bad = ngf_ale_cmp(a, b) || a->mref != b->mref || a->inst != b->inst;
		}
		/* ... and every attribute's extents must reach the end of its allocation (an extent lost with its record). */
		k = ngf_al_short(f, e, nx, base, rs, false);
		if (!bad && !k)
			continue;
		if (!bad && k == 2) {
			/* An index allocation mapped past its size (see past_extents): cut only where that is exact. */
			const char *why = ngf_past_exact(f, e, nx);
			if (why) {
				ngf_fatal(f, "directory %llu: its index allocation's extents map clusters past its size, not cut: %s", no, why);
				continue;
			}
			ngf_fatal(f, "directory %llu: its index allocation's extents map clusters past its size (a growth torn between records)", no);
			f->r->past_extents++;
			if (ngf_grow((void **)&f->cpast, &f->maxcpast, f->ncpast, sizeof(u64), NGF_MAX_STALE))
				f->cpast[f->ncpast++] = no;
			else
				f->al_lost = true;
			continue;
		}
		if (!bad && k < 0) {
			/*
			 * The list matches its records, and an attribute's extents do not match its allocation in a way no repair
			 * covers (past the size of anything but an index allocation, a gap, short in an attribute that is not an
			 * index allocation): reported, nothing written; the core stays away from it (badal).
			 */
			ngf_fatal(f, "record %llu: an attribute's extents have a gap, or do not match its size where no cut is exact: "
				  "not repaired", no);
			if (ngf_grow((void **)&f->badal, &f->maxbadal, f->nbadal, sizeof(u64), NGF_MAX_STALE))
				f->badal[f->nbadal++] = no;
			else
				f->al_lost = true;
			continue;
		}
		if (bad)
			ngf_fatal(f, "record %llu: its attribute list does not match its records", no);
		else
			ngf_fatal(f, "record %llu: an attribute's extents end before its allocation (an extent record was lost)", no);
		/*
		 * A security descriptor the list names and no record holds (its extension record was lost): it cannot come back.
		 * Without a descriptor of its own the file is answered with its $Secure entry if its standard information names one,
		 * else as owned by the administrators with only SYSTEM and the administrators allowed (the NT layer's default): never
		 * more open than before.
		 */
		if (nl > 0) {
			int a2, b2;
			bool listed = false, held = false;
			for (a2 = 0; a2 < nl; a2++)
				listed |= e[NGF_AL_MAXENT + a2].type == le32_to_cpu(AT_SECURITY_DESCRIPTOR);
			for (b2 = 0; b2 < nx; b2++)
				held |= e[b2].type == le32_to_cpu(AT_SECURITY_DESCRIPTOR);
			if (listed && !held)
				printk(KERN_WARNING "CHECK: record %llu: its security descriptor was in an extension record that was lost: after the repair the file is answered with its $Secure entry, or as SYSTEM and administrators only\n",
				       no);
		}
		f->r->bad_alists++;
		/* Listed even without a repair: the walk keeps the core away from such a directory (ngf_dir). */
		if (ngf_grow((void **)&f->badal, &f->maxbadal, f->nbadal, sizeof(u64), NGF_MAX_STALE))
			f->badal[f->nbadal++] = no;
		else
			f->al_lost = true;
	}
	if (!base || !xb || !e)
		f->al_lost = true;
	kvfree(val);
	kvfree(e);
	kvfree(xb);
	kvfree(base);
}

/*
 * Writes the attribute list of base record @no again from its records: the entries of ngf_al_expected, as a resident
 * $ATTRIBUTE_LIST in the base record (its instance kept; a non-resident list's clusters become a leak the next run frees).
 * Through the $MFT page cache, as the core formats a record (the journal holds it as any record write); first in its run,
 * before anything opens the file.  Needs the room in the base record.
 */
static void ngf_alist_fix(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	u32 rs = vol->mft_record_size;
	struct inode *mvi = vol->mft_ino;
	struct folio *folio;
	u8 *rec = kvmalloc(rs, GFP_KERNEL), *xb = kvmalloc((size_t)NGF_AL_MAXEXT * rs, GFP_KERNEL), *val = NULL, *addr;
	struct ngf_ale *e = kvmalloc(NGF_AL_MAXENT * sizeof(*e), GFP_KERNEL);
	struct mft_record *m = (struct mft_record *)rec;
	u32 used, ofs, vlen = 0, alen = 0, aofs = 0, nalen, o;
	int n = 0, k, done = 0;
	bool changed = false, sd_lost = false;
	__le16 inst = 0;
	if (!rec || !xb || !e)
		goto out;
	folio = read_mapping_folio(mvi->i_mapping, NTFS_MFT_NR_TO_PIDX(vol, no), NULL);
	if (IS_ERR(folio))
		goto out;
	folio_lock(folio);
	addr = kmap_local_folio(folio, 0);
	memcpy(rec, addr + NTFS_MFT_NR_TO_POFS(vol, no), rs);
	/* As ngf_rec_read: a record pass 1 rejected, or one that does not validate whole now, is not parsed. */
	if (!ntfs_is_file_record(m->magic) || post_read_mst_fixup((struct ntfs_record *)rec, rs) ||
	    !(m->flags & MFT_RECORD_IN_USE) || ngf_rec_is_ext(m) || no >= f->nrec || !tbit(f->ok, no) ||
	    !ngf_rec_valid(m, rs))
		goto unlock;
	n = ngf_al_expected(f, no, m, xb, e);
	if (n <= 0)
		goto unlock;
	/*
	 * Whether the list names a $SECURITY_DESCRIPTOR that no record holds now (it was in a record that was lost): the file then
	 * reads with the default descriptor (said below, when the list is written).
	 */
	{
		int has, on, j;
		u32 ovl = 0;
		u8 *ov = ngf_list_val(f, m, &ovl, &has);
		struct ngf_ale *oe = ov ? kvmalloc(NGF_AL_MAXENT * sizeof(*oe), GFP_KERNEL) : NULL;
		on = oe ? ngf_ale_list(ov, ovl, oe, NGF_AL_MAXENT) : 0;
		for (j = 0; j < on; j++)
			if (oe[j].type == le32_to_cpu(AT_SECURITY_DESCRIPTOR))
				sd_lost = true;
		for (j = 0; sd_lost && j < n; j++)
			if (e[j].type == le32_to_cpu(AT_SECURITY_DESCRIPTOR))
				sd_lost = false;
		kvfree(oe);
		kvfree(ov);
	}
	/* An attribute whose last extents were lost: its sizes cut to what its extents map (in the base record). */
	k = ngf_al_short(f, e, n, rec, rs, true);
	if (k < 0)
		goto unlock;
	changed = k == 1;	/* 2 (mapped past the size) is ngf_cut_past's, not this record's */
	for (k = 0; k < n; k++)
		vlen += (offsetof(struct attr_list_entry, name) + 2u * e[k].nlen + 7) & ~7u;
	val = kvzalloc(vlen, GFP_KERNEL);
	if (!val)
		goto unlock;
	for (k = 0, o = 0; k < n; k++) {
		struct attr_list_entry *le = (struct attr_list_entry *)(val + o);
		u32 l = (offsetof(struct attr_list_entry, name) + 2u * e[k].nlen + 7) & ~7u;
		le->type = cpu_to_le32(e[k].type);
		le->length = cpu_to_le16(l);
		le->name_length = e[k].nlen;
		le->name_offset = offsetof(struct attr_list_entry, name);
		le->lowest_vcn = cpu_to_le64(e[k].lvcn);
		le->mft_reference = cpu_to_le64(e[k].mref);
		le->instance = cpu_to_le16(e[k].inst);
		if (e[k].nlen)
			memcpy(le->name, e[k].name, 2u * e[k].nlen);
		o += l;
	}
	if (!ngf_rec_hdr(m, rs, &used, &ofs))
		goto unlock;
	{
		struct attr_record *a;
		u32 at = ofs;
		bool bad;
		while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
			if (a->type == AT_ATTRIBUTE_LIST) {
				aofs = at;
				alen = le32_to_cpu(a->length);
				inst = a->instance;
				break;
			}
			at = ofs;
		}
	}
	if (!alen)
		goto unlock;
	if (((struct attr_record *)(rec + aofs))->non_resident) {
		/*
		 * A non-resident list stays so: its clusters get the entries (straight to the device: nothing else holds them),
		 * and only when its size changes the record does (sizes in place, the record does not grow).
		 */
		struct attr_record *a = (struct attr_record *)(rec + aofs);
		size_t cnt = 0;
		struct runlist_element *rl = ntfs_mapping_pairs_decompress(vol, a, NULL, &cnt), *x;
		u64 asz = le64_to_cpu(a->data.non_resident.allocated_size);
		u32 wlen = (vlen + vol->cluster_size - 1) & ~(vol->cluster_size - 1);
		s64 wcl = wlen >> vol->cluster_size_bits;
		bool safe = !IS_ERR(rl) && vlen <= asz && wlen <= asz && f->ref && !r->clusters_skipped;
		u8 *w;
		int werr = -EIO;
		/*
		 * The clusters written are the ones the list's own runs name: only when the cluster map was checked (a cluster two
		 * records name is damage that keeps the repair off), each run inside the volume, and every cluster written referenced
		 * - by this list alone, then.  Otherwise the list is written resident if the record has room, or not at all.
		 */
		for (x = safe ? rl : NULL; x && x->length && x->vcn < wcl; x++) {
			s64 c;
			if (x->lcn < 0 || x->lcn + x->length > vol->nr_clusters) {
				safe = false;
				break;
			}
			for (c = x->lcn; c < x->lcn + x->length && x->vcn + (c - x->lcn) < wcl; c++)
				if (!tbit(f->ref, (u64)c)) {
					safe = false;
					break;
				}
			if (!safe)
				break;
		}
		if (!safe) {
			if (!IS_ERR(rl))
				kvfree(rl);
			goto resident;
		}
		w = kvzalloc(wlen, GFP_KERNEL);
		if (w) {
			memcpy(w, val, vlen);
			werr = ngf_write_rl(f, rl, 0, w, wlen);
			kvfree(w);
		}
		if (!IS_ERR(rl))
			kvfree(rl);
		if (werr)
			goto unlock;
		if (le64_to_cpu(a->data.non_resident.data_size) == vlen &&
		    le64_to_cpu(a->data.non_resident.initialized_size) == vlen) {
			if (changed)
				goto write;
			done = 1;
			goto unlock;
		}
		a->data.non_resident.data_size = cpu_to_le64(vlen);
		a->data.non_resident.initialized_size = cpu_to_le64(vlen);
		goto write;
	}
resident:
	nalen = (0x18 + vlen + 7) & ~7u;	/* a resident attribute header is 0x18 bytes, its value after it */
	/*
	 * Room: bounded by the record buffer's real size (@rs), never by the bytes_allocated on the medium alone, which a damaged
	 * record can claim larger than the record.  used - alen >= 0: the list attribute lies inside the bytes in use.
	 */
	if (vlen > rs || used - alen > min_t(u32, rs, le32_to_cpu(m->bytes_allocated)) ||
	    nalen > min_t(u32, rs, le32_to_cpu(m->bytes_allocated)) - (used - alen))
		goto unlock;	/* no room: left (reported) */
	{
		struct attr_record *a = (struct attr_record *)(rec + aofs);
		memmove(rec + aofs + nalen, rec + aofs + alen, used - aofs - alen);
		memset(a, 0, nalen);
		a->type = AT_ATTRIBUTE_LIST;
		a->length = cpu_to_le32(nalen);
		a->non_resident = 0;
		a->name_length = 0;
		a->name_offset = cpu_to_le16(0x18);
		a->flags = 0;
		a->instance = inst;
		a->data.resident.value_length = cpu_to_le32(vlen);
		a->data.resident.value_offset = cpu_to_le16(0x18);
		memcpy((u8 *)a + 0x18, val, vlen);
		m->bytes_in_use = cpu_to_le32(used - alen + nalen);
	}
write:
	if (!pre_write_mst_fixup((struct ntfs_record *)rec, rs)) {
		memcpy(addr + NTFS_MFT_NR_TO_POFS(vol, no), rec, rs);
		ntfs_mft_mark_dirty(folio);
		done = 1;
	}
unlock:
	kunmap_local(addr);
	folio_unlock(folio);
	folio_put(folio);
out:
	kvfree(val);
	kvfree(e);
	kvfree(xb);
	kvfree(rec);
	if (done) {
		r->fixed_alists++;
		printk(KERN_WARNING "CHECK (repair): record %llu: its attribute list written again from its records (%d attributes)\n",
		       no, n);
		if (sd_lost) {
			r->sd_replaced++;
			printk(KERN_WARNING "CHECK (repair): record %llu: its security descriptor was in a record that was lost: the default "
			       "descriptor replaces it (SYSTEM and Administrators only; a directory passes it on to what is created in it)\n",
			       no);
		}
	} else {
		ngf_rfail(f, "record %llu: its attribute list could not be written again", no);
	}
}

/*
 * A broken extended attribute pair of base record @no removed (see bad_eas): what is there of $EA and $EA_INFORMATION,
 * resident in the record (ngf_eas checked it), taken out of the record, as Windows' repair removes both (measured).  The
 * record is written whole or not at all; a file with an attribute list then gets its list written again (ngf_alist_fix).
 */
static void ngf_ea_fix(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	u32 rs = vol->mft_record_size;
	struct inode *mvi = vol->mft_ino;
	struct folio *folio;
	u8 *rec = kvmalloc(rs, GFP_KERNEL), *addr;
	struct mft_record *m = (struct mft_record *)rec;
	u32 used, ofs, at, removed = 0;
	struct attr_record *a;
	bool bad, other = false, has_al = false;
	int done = 0;
	if (!rec)
		goto out;
	folio = read_mapping_folio(mvi->i_mapping, NTFS_MFT_NR_TO_PIDX(vol, no), NULL);
	if (IS_ERR(folio))
		goto out;
	folio_lock(folio);
	addr = kmap_local_folio(folio, 0);
	memcpy(rec, addr + NTFS_MFT_NR_TO_POFS(vol, no), rs);
	if (!ntfs_is_file_record(m->magic) || post_read_mst_fixup((struct ntfs_record *)rec, rs) ||
	    !(m->flags & MFT_RECORD_IN_USE) || ngf_rec_is_ext(m) || no >= f->nrec || !tbit(f->ok, no) ||
	    !ngf_rec_valid(m, rs) || !ngf_rec_hdr(m, rs, &used, &ofs))
		goto unlock;
	/* Again, on the record as it is now: what is there resident; otherwise nothing is changed. */
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if ((a->type == AT_EA || a->type == AT_EA_INFORMATION) && a->non_resident)
			other = true;
		if (a->type == AT_ATTRIBUTE_LIST)
			has_al = true;
	}
	if (bad || other)
		goto unlock;
	/* Out of the record, one at a time (each removal moves what follows it). */
	for (;;) {
		ofs = le16_to_cpu(m->attrs_offset);
		at = 0;
		while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
			if (a->type == AT_EA || a->type == AT_EA_INFORMATION) {
				at = (u32)((u8 *)a - rec);
				break;
			}
		}
		if (bad)
			goto unlock;
		if (!at)
			break;
		{
			u32 alen = le32_to_cpu(((struct attr_record *)(rec + at))->length);
			memmove(rec + at, rec + at + alen, used - at - alen);
			used -= alen;
			memset(rec + used, 0, alen);
			m->bytes_in_use = cpu_to_le32(used);
			removed++;
		}
	}
	/*
	 * The names (and their index entries) are left as they are: which packed EA size Windows' repair leaves in them is not
	 * measured (VERIFY ON ORACLE); the Windows row after this repair says whether it accepts them.
	 */
	if (!removed)
		goto unlock;
	if (!pre_write_mst_fixup((struct ntfs_record *)rec, rs)) {
		memcpy(addr + NTFS_MFT_NR_TO_POFS(vol, no), rec, rs);
		ntfs_mft_mark_dirty(folio);
		done = 1;
	}
unlock:
	kunmap_local(addr);
	folio_unlock(folio);
	folio_put(folio);
out:
	kvfree(rec);
	if (done) {
		f->r->fixed_eas++;
		printk(KERN_WARNING "CHECK (repair): record %llu: its broken extended attribute pair removed (%u attributes)\n", no,
		       removed);
		/* Its attribute list still names what was removed: written again from the records as they are now. */
		if (has_al)
			ngf_alist_fix(f, no);
	} else {
		ngf_rfail(f, "record %llu: its broken extended attribute pair could not be removed", no);
	}
}

/*
 * The reparse flag of base record @no set (see rp_noflag): FILE_ATTR_REPARSE_POINT in its resident $STANDARD_INFORMATION, the
 * reparse point kept, as a Windows repair leaves it (measured).  The names and their index entries are left as they are: the
 * core writes them from the inode's flags at the next change of the file.  The record is written whole or not at all.
 */
static void ngf_rpflag_fix(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	u32 rs = vol->mft_record_size;
	struct inode *mvi = vol->mft_ino;
	struct folio *folio;
	u8 *rec = kvmalloc(rs, GFP_KERNEL), *addr;
	struct mft_record *m = (struct mft_record *)rec;
	u32 used, ofs;
	struct attr_record *a;
	struct standard_information *sinf = NULL;
	bool bad;
	int done = 0;
	if (!rec)
		goto out;
	folio = read_mapping_folio(mvi->i_mapping, NTFS_MFT_NR_TO_PIDX(vol, no), NULL);
	if (IS_ERR(folio))
		goto out;
	folio_lock(folio);
	addr = kmap_local_folio(folio, 0);
	memcpy(rec, addr + NTFS_MFT_NR_TO_POFS(vol, no), rs);
	if (!ntfs_is_file_record(m->magic) || post_read_mst_fixup((struct ntfs_record *)rec, rs) ||
	    !(m->flags & MFT_RECORD_IN_USE) || ngf_rec_is_ext(m) || no >= f->nrec || !tbit(f->ok, no) ||
	    !ngf_rec_valid(m, rs) || !ngf_rec_hdr(m, rs, &used, &ofs))
		goto unlock;
	/* Again, on the record as it is now: a resident $STANDARD_INFORMATION large enough for the attributes. */
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_STANDARD_INFORMATION && !a->non_resident && !sinf) {
			u32 vl;
			sinf = (struct standard_information *)ngf_res_val(a, &vl);
			if (sinf && vl < offsetof(struct standard_information, file_attributes) + sizeof(__le32))
				sinf = NULL;
		}
	}
	/* The $REPARSE_POINT may be in an extension record (pass 1 saw it there): only the flag is written here. */
	if (bad || !sinf || (sinf->file_attributes & FILE_ATTR_REPARSE_POINT))
		goto unlock;
	sinf->file_attributes |= FILE_ATTR_REPARSE_POINT;
	if (!pre_write_mst_fixup((struct ntfs_record *)rec, rs)) {
		memcpy(addr + NTFS_MFT_NR_TO_POFS(vol, no), rec, rs);
		ntfs_mft_mark_dirty(folio);
		done = 1;
	}
unlock:
	kunmap_local(addr);
	folio_unlock(folio);
	folio_put(folio);
out:
	kvfree(rec);
	if (done) {
		f->r->fixed_rpflags++;
		printk(KERN_WARNING "CHECK (repair): record %llu: the reparse flag of its reparse point set\n", no);
	} else {
		ngf_rfail(f, "record %llu: the reparse flag of its reparse point could not be set", no);
	}
}

/*
 * The index allocation of directory @dir cut back to its allocated size (see past_extents; ngf_past_exact said it is exact):
 * through the core, as its own shrink does - the whole run list mapped, the clusters at and past the size freed in $Bitmap,
 * the run list truncated there and the mapping pairs written again over the base and extension records.
 */
static void ngf_cut_past(struct ngf *f, u64 dir)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(vol->sb, dir), *ia;
	struct ntfs_inode *ni, *ani;
	struct ntfs_attr_search_ctx *ctx;
	s64 first, freed = 0;
	int err = -EIO;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "directory %llu: could not be opened to cut its index allocation back (%ld)", dir, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ia = ntfs_index_iget(vi, I30, 4);
	if (!IS_ERR(ia)) {
		ani = NTFS_I(ia);
		first = (s64)(ani->allocated_size >> vol->cluster_size_bits);
		down_write(&ani->runlist.lock);
		err = ntfs_attr_map_whole_runlist(ani);
		if (!err) {
			ctx = ntfs_attr_get_search_ctx(ni, NULL);
			freed = ctx ? ntfs_cluster_free(ani, first, -1, ctx) : -ENOMEM;
			if (ctx)
				ntfs_attr_put_search_ctx(ctx);
			err = freed < 0 ? (int)freed : ntfs_rl_truncate_nolock(vol, &ani->runlist, first);
			if (!err)
				err = ntfs_attr_update_mapping_pairs_locked(ani, 0, ani);
		}
		up_write(&ani->runlist.lock);
		iput(ia);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (err) {
		ngf_rfail(f, "directory %llu: its index allocation could not be cut back to its size (%d)", dir, err);
		return;
	}
	r->cut_pasts++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: its index allocation cut back to its size, %lld clusters past it freed\n",
	       dir, (long long)freed);
}

/*
 * An orphan extension record (see orphan_exts) marked not in use, through the $MFT page cache as ngf_alist_fix writes; still
 * an extension record of a free base (it may have become another file's meanwhile: then it is left).
 */
static void ngf_ext_free(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	u32 rs = vol->mft_record_size;
	struct folio *folio = read_mapping_folio(vol->mft_ino->i_mapping, NTFS_MFT_NR_TO_PIDX(vol, no), NULL);
	u8 *rec = kvmalloc(rs, GFP_KERNEL), *addr;
	struct mft_record *m = (struct mft_record *)rec;
	int done = 0;
	if (IS_ERR(folio) || !rec) {
		if (!IS_ERR(folio))
			folio_put(folio);
		goto out;
	}
	folio_lock(folio);
	addr = kmap_local_folio(folio, 0);
	memcpy(rec, addr + NTFS_MFT_NR_TO_POFS(vol, no), rs);
	if (ntfs_is_file_record(m->magic) && !post_read_mst_fixup((struct ntfs_record *)rec, rs) &&
	    (m->flags & MFT_RECORD_IN_USE) && ngf_rec_is_ext(m)) {
		/* The base it names, read again: in use with that sequence number, and not itself an extension, means it is live. */
		u64 base = MREF_LE(m->base_mft_record);
		u16 bseq = MSEQNO_LE(m->base_mft_record);
		u8 *b = kvmalloc(rs, GFP_KERNEL);
		struct mft_record *bm = (struct mft_record *)b;
		struct ngf_ale *le = kvmalloc(NGF_AL_MAXENT * sizeof(*le), GFP_KERNEL);
		bool live = !b || !le || base >= f->nrec;
		if (b && le && base < f->nrec) {
			int e = ngf_rec_read(f, base, b);
			if (e && e != -ENOENT)
				live = true;	/* unreadable now: not judged, left */
			else if (!e && (bm->flags & MFT_RECORD_IN_USE) && !ngf_rec_is_ext(bm) &&
				 (!bseq || le16_to_cpu(bm->sequence_number) == bseq))
				/* In use: live unless its list on the medium does not name this record (or it has none). */
				live = ngf_list_names(f, bm, no, le) != 0;
		}
		kvfree(le);
		kvfree(b);
		if (live) {
			printk(KERN_ERR "CHECK (repair): record %llu: its base record %llu is in use and its list names it (or could not be "
			       "read): left alone\n", no, base);
			goto unlock;
		}
		m->flags &= ~MFT_RECORD_IN_USE;
		/* A free record names no base: the $MFT writeback skips an extension record whose base it has not loaded. */
		m->base_mft_record = 0;
		if (!pre_write_mst_fixup((struct ntfs_record *)rec, rs)) {
			memcpy(addr + NTFS_MFT_NR_TO_POFS(vol, no), rec, rs);
			ntfs_mft_mark_dirty(folio);
			done = 1;
		}
	}
unlock:
	kunmap_local(addr);
	folio_unlock(folio);
	folio_put(folio);
out:
	kvfree(rec);
	if (done) {
		f->r->freed_exts++;
		printk(KERN_WARNING "CHECK (repair): record %llu: an orphan extension record (its base free, or its base's list does "
		       "not name it), marked not in use\n", no);
	} else {
		ngf_rfail(f, "record %llu: an orphan extension record could not be marked not in use", no);
	}
}

/*
 * Empties the $I30 index of directory @vi (its record lock held): the root becomes an empty small index (its collation and
 * block geometry kept) and every bit of the index $BITMAP is cleared.  The allocation keeps its clusters; its blocks are free
 * and the core's next index write takes them again from the first.  0 or -errno.
 */
static int ngf_rebuild_reset(struct inode *vi)
{
	struct ntfs_inode *ni = NTFS_I(vi);
	struct ntfs_attr_search_ctx *ctx = ntfs_attr_get_search_ctx(ni, NULL);
	struct inode *bm;
	struct index_root *ir;
	struct index_entry_header *end;
	const u32 nsize = sizeof(struct index_root) + sizeof(struct index_entry_header);
	int err = -EIO;
	if (!ctx)
		return -ENOMEM;
	if (ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) || ctx->attr->non_resident ||
	    le32_to_cpu(ctx->attr->data.resident.value_length) < sizeof(struct index_root) ||
	    ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize))
		goto out;
	ir = (struct index_root *)((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset));
	ir->index.entries_offset = cpu_to_le32(sizeof(struct index_header));
	ir->index.index_length = cpu_to_le32(sizeof(struct index_header) + sizeof(struct index_entry_header));
	ir->index.allocated_size = ir->index.index_length;
	ir->index.flags = SMALL_INDEX;
	memset(ir->index.reserved, 0, sizeof(ir->index.reserved));
	end = (struct index_entry_header *)((u8 *)&ir->index + sizeof(struct index_header));
	memset(end, 0, sizeof(*end));
	end->length = cpu_to_le16(sizeof(struct index_entry_header));
	end->flags = INDEX_ENTRY_END;
	ni->data_size = nsize;
	ni->initialized_size = nsize;
	ni->allocated_size = (nsize + 7) & ~7;
	NInoClearIndexAllocPresent(ni);
	mark_mft_record_dirty(ctx->ntfs_ino);
	err = 0;
out:
	ntfs_attr_put_search_ctx(ctx);
	if (err)
		return err;
	bm = ntfs_attr_iget(vi, AT_BITMAP, I30, 4);
	if (!IS_ERR_OR_NULL(bm)) {
		s64 bsize = i_size_read(bm);
		u8 *z = bsize > 0 && bsize <= 65536 ? kvzalloc(bsize, GFP_KERNEL) : NULL;
		if (!z || ntfs_inode_attr_pwrite(bm, 0, bsize, z, false) != bsize)
			err = -EIO;
		kvfree(z);
		iput(bm);
	}
	return err;
}

/*
 * The rebuild (see rebuild_dirs): the index of every directory recorded is emptied, then ONE pass over $MFT (raw reads, as the
 * check's) enters through the core every $FILE_NAME of a record in use (base or extension: the names of an extension belong to
 * its base record, which must be in use with that sequence number) whose parent is one of them with its current sequence
 * number: every namespace, every hard link.  Constant memory: the names go in as they are read.  A name another record already
 * holds in that directory (two records in use claiming one name): the later record goes into @homeless (the caller moves it,
 * with all its names, into a found directory).  Nothing else is repaired in this run; the caller commits and checks again.  The file
 * records are not changed, only the directories' indexes: a rebuild cut short leaves an index the next check rebuilds again.
 */
static void ngf_rebuild(struct ngf *f)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct ntfs_inode *mni = NTFS_I(vol->mft_ino);
	u32 rs = vol->mft_record_size;
	struct inode *dvi[NGF_MAX_REBUILD];
	unsigned int nadd[NGF_MAX_REBUILD];
	unsigned int i, j, nd = 0;
	u64 c;
	int err = 0;
	/* Every directory must open, with its index attributes, before any is emptied. */
	for (i = 0; i < f->nrbd; i++) {
		struct inode *vi = ntfs_iget(vol->sb, f->rbd[i]);
		if (IS_ERR(vi) || !S_ISDIR(vi->i_mode)) {
			if (!IS_ERR(vi))
				iput(vi);
			printk(KERN_ERR "CHECK (rebuild): directory %llu cannot be opened: not rebuilt\n", f->rbd[i]);
			err = -EIO;
			break;
		}
		dvi[nd] = vi;
		nadd[nd++] = 0;
	}
	for (i = 0; !err && i < nd; i++) {
		mutex_lock(&NTFS_I(dvi[i])->mrec_lock);
		err = ngf_rebuild_reset(dvi[i]);
		mutex_unlock(&NTFS_I(dvi[i])->mrec_lock);
		if (err)
			printk(KERN_ERR "CHECK (rebuild): directory %llu: its index could not be emptied (%d)\n", f->rbd[i], err);
	}
	for (c = 0; !err && c < f->nrec; c += NGF_CHUNK / rs) {
		u64 n = min_t(u64, NGF_CHUNK / rs, f->nrec - c), k;
		down_read(&mni->runlist.lock);
		err = ngf_read_rl(f, mni->runlist.rl, c * rs, f->chunk, (u32)(n * rs));
		up_read(&mni->runlist.lock);
		for (k = 0; !err && k < n; k++) {
			u64 no = c + k, base;
			struct mft_record *m = (struct mft_record *)f->rec;
			u32 used, ofs;
			u16 bseq;
			if (!f->seq[no])
				continue;
			memcpy(f->rec, f->chunk + k * rs, rs);
			if (!ntfs_is_file_record(m->magic) || !(m->flags & MFT_RECORD_IN_USE) ||
			    post_read_mst_fixup((struct ntfs_record *)m, rs))
				continue;
			base = ngf_rec_is_ext(m) ? MREF_LE(m->base_mft_record) : no;
			bseq = ngf_rec_is_ext(m) ? MSEQNO_LE(m->base_mft_record) : le16_to_cpu(m->sequence_number);
			if (base >= f->nrec || !f->seq[base] || (bseq ? bseq : 0xffff) != f->seq[base])
				continue;
			/* A record pass 1 rejected is never parsed again; the others through the accessors. */
			if (!tbit(f->ok, no) || !ngf_rec_hdr(m, rs, &used, &ofs))
				continue;
			for (;;) {
				bool bad;
				struct attr_record *a = err ? NULL : ngf_attr_next(m, used, &ofs, &bad);
				u32 vlen;
				struct file_name_attr *fn;
				u64 p;
				if (!a)
					break;
				if (a->type != AT_FILE_NAME || a->non_resident)
					continue;
				fn = (struct file_name_attr *)ngf_res_val(a, &vlen);
				if (!ngf_fn_ok(fn, vlen))
					continue;
				p = MREF_LE(fn->parent_directory);
				for (j = 0; j < nd && f->rbd[j] != p; j++)
					;
				if (j == nd || p >= f->nrec ||
				    (MSEQNO_LE(fn->parent_directory) && MSEQNO_LE(fn->parent_directory) != f->seq[p]))
					continue;
				mutex_lock(&NTFS_I(dvi[j])->mrec_lock);
				err = ntfs_index_add_filename(NTFS_I(dvi[j]), fn, MK_MREF(base, bseq));
				mutex_unlock(&NTFS_I(dvi[j])->mrec_lock);
				if (err == -EEXIST) {
					/* Another record holds the name here: this one goes into a found directory with all its names. */
					unsigned int h;
					err = 0;
					for (h = 0; h < r->nhomeless && r->homeless[h] != base; h++)
						;
					if (h == r->nhomeless) {
						if (r->nhomeless >= NGC_FSCK_MAX_HOMELESS) {
							err = -ENOSPC;
							break;
						}
						r->homeless[r->nhomeless++] = base;
						printk(KERN_WARNING "CHECK (rebuild): directory %llu: record %llu: its name is taken by another file (moved to a found directory)\n",
						       p, base);
					}
				} else if (!err) {
					nadd[j]++;
				}
			}
		}
	}
	for (i = 0; i < nd; i++) {
		if (!err)
			printk(KERN_WARNING "CHECK (rebuild): directory %llu: index rebuilt from the file records, %u names\n", f->rbd[i],
			       nadd[i]);
		iput(dvi[i]);
	}
	if (err) {
		ngf_rfail(f, "the index rebuild of %u directories (directory %llu first) from the file records failed (%d)", f->nrbd,
			  f->rbd[0], err);
		return;
	}
	r->rebuilt = nd;
}

/*
 * Gives record @s->mref, which holds no $FILE_NAME, the name its entry in directory @s->dir has: the entry's key is a whole copy
 * of the $FILE_NAME (parent, times, sizes, flags, namespace, name).  As the core's link does (ntfs_attr_add, the link count),
 * without touching the index (the entry is there).  A key the record already holds (a second entry of the same name) is skipped.
 * A record that holds names (the long name lost beside its DOS alias, ngf_long_lost) gets the name only if that is still so now:
 * a Win32 key, a DOS name of the record in @s->dir and no Win32 (or Win32 and DOS) name there.  The link count: the record's
 * names that are not DOS aliases, at least (a count that still includes the lost name is not raised).
 */
static void ngf_name_restore(struct ngf *f, struct ngf_stale *s)
{
	struct ngc_fsck_res *r = f->r;
	u64 no = MREF_LE(s->mref);
	struct inode *vi;
	struct ntfs_inode *ni;
	struct ntfs_attr_search_ctx *ctx;
	struct file_name_attr *key = (struct file_name_attr *)s->key;
	struct mft_record *m;
	int err = 0, held = 0;
	u32 names = 0, links = 0;
	bool dos_here = false, win_here = false;
	if (s->amb) {
		ngf_rfail(f, "record %llu: more than one entry in directory %llu could be its lost long name: none given back", no,
			  s->dir);
		return;
	}
	if (s->keylen < sizeof(*key) || !ngf_fn_ok(key, s->keylen)) {
		ngf_rfail(f, "record %llu: the entry in directory %llu does not hold a whole name", no, s->dir);
		return;
	}
	vi = ntfs_iget(f->vol->sb, no);
	if (IS_ERR(vi)) {
		ngf_rfail(f, "record %llu: could not be opened to give it its name again (%ld)", no, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	if (ni->seq_no != MSEQNO_LE(s->mref) || NInoAttr(ni)) {
		err = -ESTALE;
		goto unlock;
	}
	ctx = ntfs_attr_get_search_ctx(ni, NULL);
	if (!ctx) {
		err = -ENOMEM;
		goto unlock;
	}
	while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
		u32 vl;
		struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, f->vol->mft_record_size, &vl);
		if (!fn || !ngf_fn_ok(fn, vl)) {
			held = 1;	/* a name that does not parse: nothing is added beside it */
			continue;
		}
		if (ngf_fn_same(fn, key))
			held = 1;
		names++;
		links += fn->file_name_type != FILE_NAME_DOS;
		if (MREF_LE(fn->parent_directory) == s->dir) {
			dos_here |= fn->file_name_type == FILE_NAME_DOS;
			win_here |= fn->file_name_type == FILE_NAME_WIN32 || fn->file_name_type == FILE_NAME_WIN32_AND_DOS;
		}
	}
	ntfs_attr_put_search_ctx(ctx);
	/* A record with names: only the long name of a DOS alias that stands alone here (checked again now). */
	if (names && (key->file_name_type != FILE_NAME_WIN32 || !dos_here || win_here))
		held = 1;
	if (held)
		goto unlock;
	err = ntfs_attr_add(ni, AT_FILE_NAME, AT_UNNAMED, 0, (u8 *)key, sizeof(*key) + 2u * key->file_name_length);
	if (!err) {
		m = map_mft_record(ni);
		if (IS_ERR(m)) {
			err = PTR_ERR(m);
		} else {
			links += key->file_name_type != FILE_NAME_DOS;
			if (le16_to_cpu(m->link_count) < links)
				m->link_count = cpu_to_le16(links);
			mark_mft_record_dirty(ni);
			unmap_mft_record(ni);
		}
	}
unlock:
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (err) {
		ngf_rfail(f, "record %llu: its name in directory %llu could not be given back (%d)", no, s->dir, err);
		return;
	}
	if (held)
		return;
	r->restored_names++;
	printk(KERN_WARNING "CHECK (repair): record %llu: its name in directory %llu given back from the directory's entry\n", no,
	       s->dir);
}

static void ngf_drop_stale(struct ngf *f)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct ngf_stale **ra = NULL;
	unsigned int i, nra = 0;
	/*
	 * A directory whose index structure is damaged is rebuilt from the file records first, alone in its run: every name in it
	 * comes back from the records, so nothing else found in it is to be repaired before the check after the rebuild.  Before
	 * even that, attribute lists that do not match their records are written again: no file can be opened before.
	 */
	if (r->bad_alists || r->orphan_exts || r->past_extents || r->bad_eas || r->rp_noflag) {
		if (!NGC_FSCK_REPAIRABLE(r) || f->al_lost || f->nbadal != r->bad_alists || f->oext_lost || f->noext != r->orphan_exts ||
		    f->ncpast != r->past_extents || f->eafix_lost || f->neafix != r->bad_eas || f->rpfix_lost ||
		    f->nrpfix != r->rp_noflag)
			return;
		for (i = 0; i < f->neafix && r->repair_errors < NGF_MAX_RFAIL; i++)
			ngf_ea_fix(f, f->eafix[i]);
		for (i = 0; i < f->nrpfix && r->repair_errors < NGF_MAX_RFAIL; i++)
			ngf_rpflag_fix(f, f->rpfix[i]);
		/*
		 * Each of these writes one file's records and is complete or not done: one that fails does not stop the others
		 * (that file is then what the check after the repair finds and names).
		 */
		for (i = 0; i < f->noext && r->repair_errors < NGF_MAX_RFAIL; i++)
			ngf_ext_free(f, f->oext[i]);
		for (i = 0; i < f->nbadal && r->repair_errors < NGF_MAX_RFAIL; i++)
			ngf_alist_fix(f, f->badal[i]);
		for (i = 0; i < f->ncpast && r->repair_errors < NGF_MAX_RFAIL; i++)
			ngf_cut_past(f, f->cpast[i]);
		return;		/* the caller checks again */
	}
	if (r->rebuild_dirs) {
		if (NGC_FSCK_REPAIRABLE(r) && !f->rbd_lost && f->nrbd == r->rebuild_dirs)
			ngf_rebuild(f);
		return;
	}
	if (!NGC_FSCK_REPAIRABLE(r) || f->stale_lost || f->nstale != r->stale_entries || f->orph_lost || f->norph != r->orphans ||
	    f->lostib_lost || f->nlostib != r->lost_iblocks)
		return;
	/*
	 * Order: what only adds first, removals last, and no removal unless every addition worked (a commit after a failure then
	 * holds additions only: no name is ever removed whose file did not get its name back).  A lost block held no valid name
	 * (its contents never arrived), so writing it again empty removes nothing that could be read; it comes first because the
	 * entries entered again may go into that block, and before any lookup (a lookup that reads it is a core error).  Then,
	 * before anything is entered again, the copies of names a lookup finds elsewhere are removed: they lose nothing (the copy
	 * a lookup finds stays), and an entry going in must not land in a block that still holds names out of key order (the old
	 * block of a split cut short): its split would carry such a copy up into a node.  First of all, node splits cut short are
	 * trimmed as their pass would have trimmed them: what they cut holds only copies of what the new node holds, and every
	 * lookup after it must see one tree.  Before even that, the index blocks a lookup reads whose bit is clear are marked in
	 * use: any index write (a trim's, an entry's) could otherwise allocate one of them again over the entries it holds.
	 */
	if (f->trims_lost || (f->trims ? f->ntrims : 0) != r->half_splits)
		return;
	if (f->umib_lost || (f->umib ? f->numib : 0) != r->unmarked_iblocks)
		return;
	if (f->pbd_lost || f->npbd != r->past_bits)
		return;
	if (f->nless_lost || f->nnless != r->nameless)
		return;
	if (f->outn_lost || ((r->outside_subtrees || r->empty_leaves) && !f->noutn))
		return;
	/*
	 * Each step below writes one directory.  One that fails marks its directory (ngf_dir_fail): nothing more is written there
	 * in this run (an index block whose mark failed could be allocated again over its entries), and the other directories go
	 * on; the removals then wait (no removal in a run where an addition failed).  NGF_FAILED_AT: the step for @d failed.
	 */
#define NGF_STEP(d, call) do {								\
		unsigned int e0_ = r->repair_errors;					\
		if (r->repair_errors < NGF_MAX_RFAIL && !ngf_dir_failed(f, (d))) {	\
			call;								\
			if (r->repair_errors != e0_)					\
				ngf_dir_fail(f, (d));					\
		}									\
	} while (0)
	for (i = 0; i < f->numib; i++)
		NGF_STEP(f->umib[i][0], ngf_mark_iblock(f, f->umib[i][0], f->umib[i][1]));
	/* Bits past the end of an index allocation: no block there, nothing an index write could take; cleared. */
	for (i = 0; i < f->npbd; i++)
		NGF_STEP(f->pbd[i], ngf_clear_past_bits(f, f->pbd[i]));
	/*
	 * Index bitmaps initialized short of their size: zeros written up to it, no bit changes.  Only from a whole list: the step
	 * changes no bit, so a list that ran out holds back this step alone, never the repairs around it.
	 */
	if (!f->ubd_lost && f->nubd == r->uninit_bits)
		for (i = 0; i < f->nubd; i++)
			NGF_STEP(f->ubd[i], ngf_init_bits(f, f->ubd[i]));
	/*
	 * Then the subtrees outside the allocation (a lookup that descends there fails) and the empty leaves are cut out of their
	 * nodes, and the names that went with them are entered again once no node points outside (below, with the lookups' tree
	 * whole).
	 */
	if (f->noutn) {
		ra = kvmalloc(NGF_MAX_STALE * sizeof(*ra), GFP_KERNEL);
		if (!ra) {
			ngf_rfail(f, "no memory for the names to enter again");
			return;
		}
	}
	for (i = 0; i < f->noutn; i++)
		NGF_STEP(f->outn[i][0], ngf_cut_node(f, f->outn[i][0], f->outn[i][1], ra, &nra));
	for (i = 0; i < f->ntrims; i++)
		NGF_STEP(f->trims[i].dir, ngf_trim_node(f, &f->trims[i]));
	for (i = 0; i < f->nlostib; i++)
		NGF_STEP(f->lostib[i][0], ngf_replace_iblock(f, f->lostib[i][0], f->lostib[i][1]));
	/* A name not entered again here is a record no entry names: the check after the repair finds it (nothing is lost). */
	for (i = 0; i < nra; i++)
		NGF_STEP(ra[i]->dir, ngf_readd(f, ra[i]));
	while (nra)
		kfree(ra[--nra]);
	kvfree(ra);
	for (i = 0; i < f->ndups; i++)
		NGF_STEP(f->dups[i].dir, ngf_drop_dup(f, &f->dups[i], NGF_DUP_EARLY));
	/* An orphan touches the directories its names say: ngf_reconnect leaves it when one of them failed. */
	for (i = 0; i < f->norph && r->repair_errors < NGF_MAX_RFAIL; i++)
		ngf_reconnect(f, f->orph[i]);
	/* A record that lost all its names gets them back from the entries that name it (additions: before any removal). */
	for (i = 0; i < f->nnless; i++)
		NGF_STEP(f->nless[i]->dir, ngf_name_restore(f, f->nless[i]));
#undef NGF_STEP
	/* Orphans that go into a found directory are moved by the caller first; the removals wait for the next run. */
	if (r->repair_errors || r->nhomeless)
		return;
	/*
	 * A removal that fails ends the removals in that directory only (each removal loses nothing: the entry names no record of
	 * that name); the other directories' go on.  The check after the repair finds what is left and names it.
	 */
	for (i = 0; i < f->nstale && r->repair_errors < NGF_MAX_RFAIL; i++) {
		struct ngf_stale *s = f->stale[i];
		struct inode *vi;
		struct ntfs_inode *ni;
		int err;
		if (ngf_dir_failed(f, s->dir))
			continue;
		vi = ntfs_iget(vol->sb, s->dir);
		if (IS_ERR(vi)) {
			ngf_rfail(f, "directory %llu: could not be opened to remove the entry naming record %llu (%ld)", s->dir,
				  (unsigned long long)MREF_LE(s->mref), PTR_ERR(vi));
			ngf_dir_fail(f, s->dir);
			continue;
		}
		ni = NTFS_I(vi);
		mutex_lock(&ni->mrec_lock);
		err = ngf_rm_key(vi, ni, s->key, s->keylen, s->mref);
		mutex_unlock(&ni->mrec_lock);
		if (err == -ENOENT || err == -ESTALE) {
			/* Already gone (removed when an orphan took its name back); if not, the check after the repair finds it. */
			iput(vi);
			continue;
		}
		iput(vi);
		if (err) {
			ngf_rfail(f, "directory %llu: the entry naming record %llu could not be removed (%d)", s->dir,
				  (unsigned long long)MREF_LE(s->mref), err);
			ngf_dir_fail(f, s->dir);
			continue;
		}
		r->dropped_entries++;
		if (r->dropped_entries <= NGF_MAX_REPORT)
			printk(KERN_WARNING "CHECK (repair): directory %llu: stale entry naming record %llu removed\n",
			       s->dir, (unsigned long long)MREF_LE(s->mref));
	}
	/*
	 * Last, the copies left above (duplicate names, unreachable entries): every record they name is reachable by now (it
	 * was, or it was just entered again), so ngf_drop_dup finds the copy to keep.
	 */
	for (i = 0; i < f->ndups && !r->repair_errors; i++)
		if (!f->dups[i].done)
			ngf_drop_dup(f, &f->dups[i], NGF_DUP_LEAVES);
	for (i = 0; i < f->ndups && !r->repair_errors; i++)
		if (!f->dups[i].done)
			ngf_drop_dup(f, &f->dups[i], NGF_DUP_NODES);
	/* The directories where a copy could not be removed exactly: rebuilt from the records (the caller checks again). */
	if (f->nrbd && !r->repair_errors) {
		ngf_rebuild(f);
		return;
	}
	/*
	 * Very last, the unlinked index blocks: each held only copies of names a lookup finds elsewhere (or a name its orphan
	 * record just got back above, a removal that only ran because every addition worked), and those copies are gone now.
	 * Its bit is cleared; nothing a lookup reads changes.  Not after a failure, and not from a list that ran out.
	 */
	if (!r->repair_errors && !f->ulb_lost && f->nulb == r->unlinked_iblocks)
		for (i = 0; i < f->nulb && !r->repair_errors; i++)
			if (!ngf_dir_failed(f, f->ulb[i][0]))
				ngf_clear_iblock(f, f->ulb[i][0], f->ulb[i][1]);
}

/*
 * Enters record @no again under every one of its $FILE_NAMEs (any number, every namespace) that no entry has, in the
 * directory that name says (what the record itself says: the state before a rename whose record did not reach the disk, the
 * state after one whose record did; a hard link whose entry was lost).  Per name: an entry for this record is already there:
 * nothing to do; a stale entry has the key (it names a record not in use, or of another sequence number): it is removed and
 * this record's entry goes in; another file's entry has the key: taken; the directory is not a directory in use: gone.  A
 * record with no name that can go back (all gone or taken) is listed for a found directory (the caller moves it); a record with some
 * names there or going back and others that cannot is reported and the repair counts as failed (the volume stays read-only).
 */
#define NGF_MAX_RECNAMES 64
static void ngf_reconnect(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(vol->sb, no);
	struct ntfs_inode *ni;
	struct ntfs_attr_search_ctx *ctx;
	const u32 slot = (sizeof(struct file_name_attr) + 2 * 255 + 7) & ~7u;
	u8 *names = NULL, st[NGF_MAX_RECNAMES];
	u32 nlen[NGF_MAX_RECNAMES], nn = 0, k, nadd = 0, npresent = 0, dead = 0, taken = 0, odd = 0;
	u64 mref;
	int err = 0;
	if (IS_ERR(vi)) {
		ngf_rfail(f, "record %llu could not be opened to enter it in its directory again (%ld)", no, PTR_ERR(vi));
		return;
	}
	ni = NTFS_I(vi);
	mref = MK_MREF(no, ni->seq_no);
	/* Copy the names out first: the record is not held while the directories are changed. */
	names = kvmalloc(NGF_MAX_RECNAMES * slot, GFP_KERNEL);
	mutex_lock(&ni->mrec_lock);
	ctx = names ? ntfs_attr_get_search_ctx(ni, NULL) : NULL;
	if (!ctx) {
		err = -ENOMEM;
	} else {
		while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
			u32 vl, l;
			struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
			if (nn == NGF_MAX_RECNAMES || !fn || !ngf_fn_ok(fn, vl)) {
				err = -E2BIG;
				break;
			}
			l = sizeof(*fn) + 2u * fn->file_name_length;	/* <= slot: a name of at most 255 characters */
			memcpy(names + nn * slot, fn, l);
			nlen[nn++] = l;
		}
		ntfs_attr_put_search_ctx(ctx);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!err && !nn)
		err = -ENOENT;
	/* A directory where a repair of this run failed is not written again in this run (what it holds is not known). */
	for (k = 0; !err && k < nn; k++)
		if (ngf_dir_failed(f, MREF_LE(((struct file_name_attr *)(names + k * slot))->parent_directory)))
			err = -EAGAIN;
	if (!err) {
		/* st[k]: 0 goes in, 1 is there, 2 its directory is gone, 3 taken by another file, 4 its entry's key differs. */
		for (k = 0; k < nn; k++) {
			struct file_name_attr *fn = (struct file_name_attr *)(names + k * slot);
			u64 p = MREF_LE(fn->parent_directory);
			struct inode *pvi;
			struct ntfs_index_context *icx;
			st[k] = 0;
			if (p >= f->nrec || !f->seq[p] || !tbit(f->isdir, p) ||
			    (MSEQNO_LE(fn->parent_directory) && MSEQNO_LE(fn->parent_directory) != f->seq[p])) {
				st[k] = 2;
				dead++;
				continue;
			}
			pvi = ntfs_iget(vol->sb, p);
			if (IS_ERR(pvi))
				continue;	/* the add below reports it */
			mutex_lock(&NTFS_I(pvi)->mrec_lock);
			icx = ntfs_index_ctx_get(NTFS_I(pvi), I30, 4);
			if (icx && ntfs_index_lookup(fn, nlen[k], icx)) {
				ntfs_index_ctx_put(icx);	/* not there: goes in */
				icx = NULL;
			} else if (icx && MREF_LE(icx->entry->data.dir.indexed_file) == no && ngf_ie_same(icx->entry, fn)) {
				st[k] = 1;	/* this name of this record is there (exactly this key) */
				npresent++;
			} else if (icx && MREF_LE(icx->entry->data.dir.indexed_file) == no) {
				/* This record under a key only collation-equal to this name: not decided here (reported below). */
				st[k] = 4;
				odd++;
			} else if (icx) {
				/*
				 * The name is there.  A stale entry (it names a record that is not in use, or in use for another
				 * file under another sequence number) does not keep the orphan out: it is removed here and the
				 * orphan's own entry goes in below.  Any other entry: the name is taken (a found directory).
				 */
				__le64 m = icx->entry->data.dir.indexed_file;
				u64 t = MREF_LE(m);
				u16 s = MSEQNO_LE(m);
				/*
				 * The stale entry is removed by ITS key (the lookup matched by collation: its key can differ from
				 * this name, e.g. in case), copied while the lookup holds it; ngf_rm_key removes only that key
				 * naming exactly @m.
				 */
				u32 el = le16_to_cpu(icx->entry->length), ekl = le16_to_cpu(icx->entry->key_length);
				void *sk = NULL;
				if (el >= sizeof(struct index_entry_header) && ekl <= el - sizeof(struct index_entry_header) &&
				    ngf_fn_ok(&icx->entry->key.file_name, ekl)) {
					sk = kmalloc(ekl, GFP_KERNEL);
					if (sk)
						memcpy(sk, &icx->entry->key.file_name, ekl);
				}
				ntfs_index_ctx_put(icx);
				icx = NULL;
				if (sk && t < f->nrec && (!f->seq[t] || (s && s != f->seq[t])) &&
				    !ngf_rm_key(pvi, NTFS_I(pvi), sk, ekl, m)) {
					kfree(sk);
					r->dropped_entries++;
				} else {
					kfree(sk);
					st[k] = 3;
					taken++;
				}
			}
			if (icx)
				ntfs_index_ctx_put(icx);
			mutex_unlock(&NTFS_I(pvi)->mrec_lock);
			iput(pvi);
			if (!st[k])
				nadd++;
		}
		if (odd) {
			/* Its entry and its name differ in more than collation sees (case, namespace): not decided, reported. */
			printk(KERN_ERR "CHECK (repair): record %llu: %u of its names have an entry of it whose key differs\n", no, odd);
			err = -EEXIST;
		} else if (!npresent && (dead || taken)) {
			/*
			 * A record named by nothing, one of whose names cannot go back (its directory is gone, or another file took
			 * the name; a Win32 name taken while its DOS alias is free counts): the whole record goes into a found directory
			 * under its names, rather than under some of them in its old directory.
			 */
			if (r->nhomeless >= NGC_FSCK_MAX_HOMELESS) {
				/* More than one run lists: left as it is (nothing written for it), for the next run. */
				r->homeless_more++;
			} else {
				r->homeless[r->nhomeless++] = no;
				printk(KERN_WARNING "CHECK (repair): record %llu: %s (moved to a found directory)\n", no,
				       taken ? "its name is taken by another file" : "its directory is not in use");
			}
			kvfree(names);
			return;
		} else if (dead || taken) {
			/* Some names are there or can go back, others cannot: reported, not decided here. */
			printk(KERN_ERR "CHECK (repair): record %llu: %u of its names cannot go back (directory gone %u, taken %u)\n",
			       no, dead + taken, dead, taken);
			err = -EEXIST;
		}
	}
	for (k = 0; !err && k < nn; k++) {
		struct file_name_attr *fn = (struct file_name_attr *)(names + k * slot);
		u64 p = MREF_LE(fn->parent_directory);
		struct inode *pvi;
		struct ntfs_inode *pni;
		if (st[k])
			continue;
		pvi = ntfs_iget(vol->sb, p);
		if (IS_ERR(pvi)) {
			err = PTR_ERR(pvi);
			ngf_dir_fail(f, p);
			break;
		}
		pni = NTFS_I(pvi);
		mutex_lock(&pni->mrec_lock);
		err = ntfs_index_add_filename(pni, fn, mref);
		mutex_unlock(&pni->mrec_lock);
		iput(pvi);
		if (err)
			ngf_dir_fail(f, p);
	}
	kvfree(names);
	if (err) {
		ngf_rfail(f, "record %llu could not be entered in its directory again (%d)", no, err);
		return;
	}
	r->reconnected++;
	if (r->reconnected <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (repair): record %llu: %u of its %u names entered again\n", no, nadd, nn);
}

/*
 * Repairs that cannot cause a double allocation, after a check that found no damage: clusters marked used in
 * $Bitmap that no record references are freed, and records marked in $MFT:$BITMAP that are not in use are freed.
 * Both only ever make something allocatable that nothing refers to.  The caller holds the volume lock, so no
 * allocation runs between the check and the repair.  Cluster leaks are repaired only when every record of $MFT
 * was read (a record that was not could own clusters) and the cluster map was checked.
 */
static void ngf_repair(struct ngf *f)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	u64 i, c, run = 0, first = 0, nc = (u64)vol->nr_clusters;
	if (r->fatal)
		return;
	/*
	 * In use but free in its bitmap: the bit is set, so nothing can be handed out twice.  This loses nothing (what the record
	 * or the clusters hold stays where it is); at worst a record or a cluster that should have been free stays allocated,
	 * a leak a later check frees.  The bitmaps are written through the core, so the caller's commit puts them on disk.
	 */
	if ((f->fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS)) && f->unmrec && r->unmarked_records) {
		down_write(&vol->mftbmp_lock);
		for (i = 0; i < f->nrec; i++) {
			if (!tbit(f->unmrec, i))
				continue;
			if (ntfs_bitmap_set_bit(vol->mftbmp_ino, (s64)i)) {
				ngf_rfail(f, "record %llu could not be marked in use in $MFT:$BITMAP", (unsigned long long)i);
				break;
			}
			ntfs_dec_free_mft_records(vol, 1);
			r->marked_records++;
			if (r->marked_records <= NGF_MAX_REPORT)
				printk(KERN_WARNING "CHECK (repair): record %llu marked in use in $MFT:$BITMAP\n", i);
		}
		up_write(&vol->mftbmp_lock);
	}
	if ((f->fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS)) && r->unmarked_clusters && f->ref && !r->repair_errors) {
		down_write(&vol->lcnbmp_lock);
		for (c = 0; c <= nc; c++) {
			if (c < nc && tbit(f->ref, c) && !tbit(f->lcnbmp, c)) {
				if (!run++)
					first = c;
				continue;
			}
			if (run) {
				if (ntfs_bitmap_set_run(vol->lcnbmp_ino, (s64)first, (s64)run)) {
					ngf_rfail(f, "clusters %llu+%llu could not be marked in use in $Bitmap",
						  (unsigned long long)first, (unsigned long long)run);
					break;
				}
				ntfs_dec_free_clusters(vol, (s64)run);
				r->marked_clusters += run;
				printk(KERN_WARNING "CHECK (repair): clusters %llu+%llu marked in use in $Bitmap\n", first, run);
				run = 0;
			}
		}
		run = 0;
		up_write(&vol->lcnbmp_lock);
	}
	if (!(f->fix & NGC_FSCK_FIX) || !r->leaks || r->repair_errors)
		return;
	if (f->leakrec && r->leaked_records) {
		down_write(&vol->mftbmp_lock);
		for (i = 24; i < f->nrec; i++) {
			if (!tbit(f->leakrec, i))
				continue;
			if (ntfs_bitmap_clear_bit(vol->mftbmp_ino, (s64)i)) {
				ngf_rfail(f, "record %llu could not be freed in $MFT:$BITMAP", (unsigned long long)i);
				break;
			}
			ntfs_inc_free_mft_records(vol, 1);
			if ((s64)i < vol->mft_data_pos)
				vol->mft_data_pos = (s64)i;
			r->fixed_records++;
			printk(KERN_WARNING "CHECK (repair): record %llu freed in $MFT:$BITMAP\n", i);
		}
		up_write(&vol->mftbmp_lock);
	}
	if (f->tail_leaks && !r->repair_errors) {
		/* Past the end of $MFT: not counted free (the growth that reaches the record counts it), so only the bit is cleared. */
		down_write(&vol->mftbmp_lock);
		for (i = f->nrec; i < f->mftbmp_bits; i++) {
			if (!tbit(f->mftbmp, i))
				continue;
			if (ntfs_bitmap_clear_bit(vol->mftbmp_ino, (s64)i)) {
				ngf_rfail(f, "record %llu could not be freed in $MFT:$BITMAP", (unsigned long long)i);
				break;
			}
			r->fixed_records++;
			printk(KERN_WARNING "CHECK (repair): record %llu (past the end of $MFT) freed in $MFT:$BITMAP\n", i);
		}
		up_write(&vol->mftbmp_lock);
	}
	if (!r->leaked_clusters)
		return;
	if (!f->ref || !f->mft_whole) {
		r->repair_refused = 1;
		return;
	}
	down_write(&vol->lcnbmp_lock);
	for (c = 0; c <= nc; c++) {
		if (c < nc && tbit(f->lcnbmp, c) && !tbit(f->ref, c)) {
			if (!run++)
				first = c;
			continue;
		}
		if (run) {
			if (ntfs_bitmap_clear_run(vol->lcnbmp_ino, (s64)first, (s64)run)) {
				ngf_rfail(f, "clusters %llu+%llu could not be freed in $Bitmap", (unsigned long long)first,
					  (unsigned long long)run);
				break;
			}
			ntfs_drain_clusters(vol, (s64)first, (s64)run);
			ntfs_inc_free_clusters(vol, (s64)run);
			r->fixed_clusters += run;
			printk(KERN_WARNING "CHECK (repair): clusters %llu+%llu freed in $Bitmap\n", first, run);
			run = 0;
		}
	}
	up_write(&vol->lcnbmp_lock);
}

int ngc_fsck(struct ntfs_volume *vol, struct block_device *b, struct ngc_fsck_res *r)
{
	return ngc_fsck_ex(vol, b, r, 0);
}

int ngc_fsck_ex(struct ntfs_volume *vol, struct block_device *b, struct ngc_fsck_res *r, int fix)
{
	struct ngf f = { .vol = vol, .b = b, .r = r };
	u64 mftsize = 0, lcnsize = 0, i, cbytes;
	u32 rs = vol->mft_record_size;
	struct ntfs_inode *mni = NTFS_I(vol->mft_ino);
	int pass, err = 0;
	long long s0, s1;
	long n0, n1;

	memset(r, 0, sizeof(*r));
	ngos_time(&s0, &n0);
	f.rec = kmalloc(rs, GFP_KERNEL);
	f.chunk = kmalloc(NGF_CHUNK, GFP_KERNEL);
	f.ib = kmalloc(65536, GFP_KERNEL);
	if (!f.rec || !f.chunk || !f.ib) {
		err = -ENOMEM;
		goto out;
	}
	f.mftbmp = ngf_read_inode(&f, vol->mftbmp_ino, &f.mftbmp_bits, &err);
	if (err == -EIO)
		ngf_fatal(&f, "$MFT:$BITMAP unreadable");
	if (!err) {
		f.lcnbmp = ngf_read_inode(&f, vol->lcnbmp_ino, &lcnsize, &err);
		if (err == -EIO)
			ngf_fatal(&f, "$Bitmap unreadable");
	}
	if (err) {
		/* An unreadable bitmap is damage (reported); no memory means the check could not run. */
		if (err == -EIO)
			err = 0;
		goto out;
	}
	f.mftbmp_bits *= 8;
	mftsize = (u64)i_size_read(vol->mft_ino);
	f.nrec = min_t(u64, mftsize / rs, f.mftbmp_bits);
	r->records = f.nrec;
	if (f.nrec > (4u << 20) || rs > NGF_CHUNK) {
		err = -EFBIG;
		goto out;
	}
	f.mft_whole = f.nrec == mftsize / rs;
	f.seq = kvmalloc((size_t)f.nrec * sizeof(u16), GFP_KERNEL);
	f.isdir = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	f.ok = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	f.fix = fix;
	f.marks = !!(fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS | NGC_FSCK_DEFER_MARKS));
	if (fix & NGC_FSCK_FIX)
		f.leakrec = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	if (f.marks)
		f.unmrec = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	if (fix & NGC_FSCK_DROP_STALE)
	{
		f.stale = kvmalloc(NGF_MAX_STALE * sizeof(*f.stale), GFP_KERNEL);	/* none: nothing is removed */
		f.orph = kvmalloc(NGF_MAX_STALE * sizeof(*f.orph), GFP_KERNEL);
		f.lostib = kvmalloc(NGF_MAX_STALE * sizeof(*f.lostib), GFP_KERNEL);
		f.dups = kvmalloc(NGF_MAX_STALE * sizeof(*f.dups), GFP_KERNEL);
		f.trims = kvmalloc(NGF_MAX_STALE * sizeof(*f.trims), GFP_KERNEL);
		f.umib = kvmalloc(NGF_MAX_STALE * sizeof(*f.umib), GFP_KERNEL);
		f.outn = kvmalloc(NGF_MAX_STALE * sizeof(*f.outn), GFP_KERNEL);
		f.eafix = kvmalloc(NGF_MAX_STALE * sizeof(*f.eafix), GFP_KERNEL);
		f.rpfix = kvmalloc(NGF_MAX_STALE * sizeof(*f.rpfix), GFP_KERNEL);
	}
	/* The extended attribute pair check (a byte per record) is left out when there is no memory. */
	f.eafl = kvmalloc((size_t)f.nrec, GFP_KERNEL);
	if (f.eafl)
		memset(f.eafl, 0, (size_t)f.nrec);
	/* The unlinked index block check (3 x 8 KiB) is left out when there is no memory. */
	f.lrefb = kvzalloc(NGF_ULB_BITS / 8, GFP_KERNEL);
	f.lokb = kvzalloc(NGF_ULB_BITS / 8, GFP_KERNEL);
	f.ldupb = kvzalloc(NGF_ULB_BITS / 8, GFP_KERNEL);
	if (!f.lrefb || !f.lokb || !f.ldupb) {
		kvfree(f.lrefb);
		kvfree(f.lokb);
		kvfree(f.ldupb);
		f.lrefb = f.lokb = f.ldupb = NULL;
	}
	/*
	 * The name check (per record 2 bits + 4 bytes of index, per name 16 bytes; at most NGF_MAX_NAMES names) is left out when
	 * there is no memory.
	 */
	f.named = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	f.skipped = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	f.names_on = f.named && f.skipped;
	if (!f.names_on) {
		kvfree(f.named);
		kvfree(f.skipped);
		f.named = f.skipped = NULL;
	} else {
		memset(f.named, 0, (size_t)(f.nrec + 7) / 8);
		memset(f.skipped, 0, (size_t)(f.nrec + 7) / 8);
	}
	if (!f.seq || !f.isdir || !f.ok || ((fix & NGC_FSCK_FIX) && !f.leakrec) || (f.marks && !f.unmrec)) {
		err = -ENOMEM;
		goto out;
	}
	memset(f.seq, 0, (size_t)f.nrec * sizeof(u16));
	memset(f.isdir, 0, (size_t)(f.nrec + 7) / 8);
	memset(f.ok, 0, (size_t)(f.nrec + 7) / 8);
	if (f.leakrec)
		memset(f.leakrec, 0, (size_t)(f.nrec + 7) / 8);
	if (f.unmrec)
		memset(f.unmrec, 0, (size_t)(f.nrec + 7) / 8);
	cbytes = ((u64)vol->nr_clusters + 7) / 8;
	if (cbytes <= NGF_MAX_CBMP && lcnsize >= cbytes) {
		f.ref = kvmalloc((size_t)cbytes, GFP_KERNEL);
		if (f.ref)
			memset(f.ref, 0, (size_t)cbytes);
	}
	if (!f.ref)
		r->clusters_skipped = 1;
	down_write(&mni->runlist.lock);
	err = ntfs_attr_map_whole_runlist(mni);
	up_write(&mni->runlist.lock);
	if (err) {
		ngf_fatal(&f, "$MFT runlist unreadable (%d)", err);
		err = 0;
		goto out;
	}
	/* Pass 0: sequence numbers of in-use records.  Pass 1: records, then directory indexes. */
	for (pass = 0; pass < 3 && !err; pass++) {
		long long ps0, ps1;
		long pn0, pn1;
		ngos_time(&ps0, &pn0);
		/*
		 * Pass 1 gathered every record's names: those of extension records their base's list does not name dropped
		 * (ngf_ext_listing), then sorted and indexed by record for the directory pass.
		 */
		if (pass == 2) {
			ngf_ext_listing(&f);
			ngf_names_unlisted(&f);
		}
		if (pass == 2 && f.names_on)
			ngf_names_index(&f);
		/*
		 * Attribute lists against the records they describe, before the directory pass: a directory with an attribute
		 * list is walked through the core, which must not meet a list that names records it cannot follow.
		 */
		if (pass == 2 && r->fatal <= 1000) {
			ngf_eas(&f);
			ngf_rpflags(&f);
			ngf_orphan_exts(&f);
			ngf_alists(&f);
		}
		for (i = 0; i < f.nrec; i += NGF_CHUNK / rs) {
			u64 n = min_t(u64, NGF_CHUNK / rs, f.nrec - i), k;
			/* Passes 0 and 2 need only chunks with records marked in use; pass 1 reads everything. */
			if (pass != 1) {
				for (k = 0; k < n && !tbit(f.mftbmp, i + k); k++)
					;
				if (k == n)
					continue;
			}
			down_read(&mni->runlist.lock);
			err = ngf_read_rl(&f, mni->runlist.rl, i * rs, f.chunk, (u32)(n * rs));
			up_read(&mni->runlist.lock);
			if (err) {
				/* Damage, not a check that could not run (a chunk may be reported by more than one pass). */
				ngf_fatal(&f, "$MFT %s at record %llu (pass %d)", ngf_rerr(err), i, pass);
				err = 0;
				continue;
			}
			for (k = 0; k < n; k++) {
				u64 no = i + k;
				struct mft_record *m = (struct mft_record *)f.rec;
				int inbmp = tbit(f.mftbmp, no), inuse;
				memcpy(f.rec, f.chunk + k * rs, rs);
				inuse = ntfs_is_file_record(m->magic) && (m->flags & MFT_RECORD_IN_USE);
				if (!inuse && !inbmp)
					continue;
				if (pass == 2 && !tbit(f.ok, no))
					continue;
				if (inuse && post_read_mst_fixup((struct ntfs_record *)m, rs)) {
					if (pass == 1)
						ngf_fatal(&f, "record %llu: in use, bad fixups", no);
					continue;
				}
				if (pass == 0) {
					if (inuse)
						f.seq[no] = le16_to_cpu(m->sequence_number) ? le16_to_cpu(m->sequence_number) : 0xffff;
					if (inuse && (m->flags & MFT_RECORD_IS_DIRECTORY))
						sbit(f.isdir, no);
					continue;
				}
				if (pass == 1) {
					if (inuse && !inbmp && f.marks) {
						/* Pass 0 skipped it if its whole chunk is clear: what pass 2 needs of it comes from here. */
						r->unmarked_records++;
						sbit(f.unmrec, no);
						f.seq[no] = le16_to_cpu(m->sequence_number) ? le16_to_cpu(m->sequence_number) : 0xffff;
						if (m->flags & MFT_RECORD_IS_DIRECTORY)
							sbit(f.isdir, no);
						ngf_unmarked(&f, "record %llu: in use but free in $MFT:$BITMAP", no);
					} else if (inuse && !inbmp) {
						ngf_fatal(&f, "record %llu: in use but free in $MFT:$BITMAP", no);
					} else if (!inuse) {
						/* Neither FILE nor zeros (a torn "BAAD" record, garbage) is damage; a free FILE record a leak. */
						if (no >= 24 && !ntfs_is_file_record(m->magic) && *(u32 *)m)
							ngf_fatal(&f, "record %llu: marked in $MFT:$BITMAP but unreadable", no);
						else if (no >= 24) {
							ngf_leak(&f, "record %llu: marked in $MFT:$BITMAP but not in use", no);
							r->leaked_records++;
							if (f.leakrec)
								sbit(f.leakrec, no);
						}
						continue;
					}
					r->inuse++;
					if (ngf_record(&f, no, m)) {
						sbit(f.ok, no);
						ngf_alist_note(&f, no, m);
					}
					if (ngf_rec_is_ext(m)) {
						u64 base = MREF_LE(m->base_mft_record);
						r->ext_records++;
						/*
						 * Whether its base is in use is judged after pass 1 (ngf_orphan_exts): a base in a chunk whose
						 * $MFT:$BITMAP bits are all clear gets its sequence number only when pass 1 reaches it, and an
						 * extension can come first.  An extension pass 1 could not validate is judged here as before.
						 */
						if (!tbit(f.ok, no) && (base >= f.nrec || !f.seq[base]))
							ngf_fatal(&f, "record %llu: extension of free record %llu", no, base);
					}
					continue;
				}
				/* A directory record pass 1 rejected is not parsed again: not walked, its children not judged. */
				if (tbit(f.isdir, no) && !ngf_rec_is_ext(m) && !tbit(f.ok, no)) {
					ngf_skip(&f, no);
					continue;
				}
				if (tbit(f.isdir, no) && !ngf_rec_is_ext(m)) {
					unsigned int twice0;
					r->dirs++;
					/* The whole index, for the lookup check of each entry (only with the name checks). */
					f.dv = f.names_on ? ngf_dir_load(&f, m) : NULL;
					f.ow_deferred = false;
					twice0 = r->fatal;
					/* Held whole: the ordered walk over the blocks in memory (two-parent blocks, node splits cut short). */
					if (f.names_on && f.dv) {
						struct ngf_rd rd = { .dv = f.dv, .nblk = f.dv->nblk, .ibs = f.dv->ibs,
								     .vbits = f.dv->vcn_shift, .cr = f.dv->cr };
						ngf_ow_walk(&f, &rd, no, f.dv->root, f.dv->root_room);
						if (rd.twice) {
							ngf_ow_free(&f);	/* reported as damage: names are not judged in it */
							ngf_dir_free(f.dv);
							f.dv = NULL;
						}
					}
					/* Not held whole: the ordered walk; one that cannot finish leaves the directory not checked. */
					if (f.names_on && !f.dv && r->fatal == twice0) {
						ngf_ow_raw(&f, no, m);
						if (!f.ow_on && !f.ow_deferred)
							ngf_skip(&f, no);
					}
					ngf_dir(&f, no, m);
					ngf_dent_done(&f, no);
					ngf_dir_free(f.dv);
					f.dv = NULL;
					ngf_ow_free(&f);
				}
			}
			if (r->fatal > 1000)
				break;
		}
		ngos_time(&ps1, &pn1);
		r->pass_ms[pass] = (unsigned int)((ps1 - ps0) * 1000 + (pn1 - pn0) / 1000000);
	}
	/*
	 * Orphans: a base record in use (and valid) whose names are known, that no directory entry names.  Only when every
	 * directory index was walked (one that was skipped could hold its name).  A rename between directories, a delete or a
	 * create whose index block did not reach the disk while the record did leaves one; the file is invisible but its record
	 * and clusters are allocated (for a rename, a file that was there before, acknowledged).
	 */
	if (!err && f.names_on && f.nstart && r->fatal <= 1000) {
		for (i = FILE_first_user; i < f.nrec; i++) {
			u32 first, end, k, unseen = 0;
			if (!f.seq[i] || !tbit(f.ok, i))
				continue;
			ngf_names_of(&f, i, &first, &end);
			/*
			 * Every name the record carries (any number, every namespace) needs a reachable entry.  A name in a directory
			 * whose index was not walked (skipped, or its record not valid) may be there: not judged.
			 */
			for (k = first; k < end; k++) {
				u32 p = f.names[k].parent;
				if (f.names[k].seen || tbit(f.skipped, p) || (f.seq[p] && tbit(f.isdir, p) && !tbit(f.ok, p)))
					continue;
				unseen++;
			}
			if (!unseen)
				continue;
			if (tbit(f.named, i)) {
				/* Some names are there, not all (a hard link whose entry was in a block that did not reach the disk). */
				ngf_fatal(&f, "record %llu: %u of its names named by no directory entry", i, unseen);
				r->missing_names += unseen;
			} else {
				ngf_fatal(&f, "record %llu: in use, named by no directory entry", i);
			}
			r->orphans++;
			if (!(fix & NGC_FSCK_DROP_STALE))
				continue;
			if (!f.orph || f.norph >= NGF_MAX_STALE)
				f.orph_lost = true;
			else
				f.orph[f.norph++] = i;
		}
	}
	/*
	 * Bits set in $MFT:$BITMAP past the end of $MFT (a record allocated whose $MFT growth did not reach the disk): no record is
	 * there, so each is a leak.  Left alone, the growth that next reaches it formats the record free under a set bit.
	 */
	if (!err && f.mft_whole) {
		for (i = f.nrec; i < f.mftbmp_bits; i++) {
			if (!tbit(f.mftbmp, i))
				continue;
			ngf_leak(&f, "record %llu: marked in $MFT:$BITMAP past the end of $MFT", i);
			r->leaked_records++;
			f.tail_leaks++;
		}
	}
	/* Clusters marked used that no record references: leaks. */
	if (!err && f.ref) {
		u64 c, run = 0, first = 0;
		for (c = 0; c < (u64)vol->nr_clusters; c++) {
			if (tbit(f.lcnbmp, c) && !tbit(f.ref, c)) {
				if (!run++)
					first = c;
			} else if (run) {
				r->leaked_clusters += run;
				ngf_leak(&f, "clusters %llu+%llu used in $Bitmap, referenced by no record", first, run);
				run = 0;
			}
		}
		if (run) {
			r->leaked_clusters += run;
			ngf_leak(&f, "clusters %llu+%llu used in $Bitmap, referenced by no record", first, run);
		}
	}
	ngf_settle(&f);
	if (!err && (fix & NGC_FSCK_DROP_STALE))
		ngf_drop_stale(&f);
	if (!err && (fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS)))
		ngf_repair(&f);
out:
	while (f.nstale)
		kfree(f.stale[--f.nstale]);
	kvfree(f.stale);
	kvfree(f.orph);
	kvfree(f.lostib);
	kvfree(f.dups);
	kvfree(f.trims);
	kvfree(f.tps);
	kvfree(f.umib);
	kvfree(f.outn);
	kvfree(f.ext);
	kvfree(f.alb);
	kvfree(f.badal);
	kvfree(f.oext);
	kvfree(f.eafl);
	kvfree(f.eafix);
	kvfree(f.rpfix);
	kvfree(f.cpast);
	kvfree(f.pbd);
	kvfree(f.ubd);
	kvfree(f.ulb);
	kvfree(f.lrefb);
	kvfree(f.lokb);
	kvfree(f.ldupb);
	while (f.nnless)
		kfree(f.nless[--f.nnless]);
	kvfree(f.nless);
	ngf_ow_bufs_free(&f);
	kvfree(f.dent);
	kvfree(f.names);
	kvfree(f.nkey);
	kvfree(f.nstart);
	kvfree(f.named);
	kvfree(f.skipped);
	ngos_time(&s1, &n1);
	r->ms = (unsigned int)((s1 - s0) * 1000 + (n1 - n0) / 1000000);
	kvfree(f.ref);
	kvfree(f.seq);
	kvfree(f.isdir);
	kvfree(f.ok);
	kvfree(f.leakrec);
	kvfree(f.unmrec);
	kvfree(f.mftbmp);
	kvfree(f.lcnbmp);
	kfree(f.ib);
	kfree(f.chunk);
	kfree(f.rec);
	return err;
}

/* Whether $FILE_NAME @fn (@l bytes) is free in directory @dni (locked): no entry collates equal to it.  1 free, 0 taken, -errno. */
static int ngf_name_free(struct ntfs_inode *dni, const struct file_name_attr *fn, u32 l)
{
	struct ntfs_index_context *icx = ntfs_index_ctx_get(dni, I30, 4);
	int e;
	if (!icx)
		return -ENOMEM;
	e = ntfs_index_lookup(fn, l, icx);
	ntfs_index_ctx_put(icx);
	return e == -ENOENT ? 1 : e ? e : 0;
}

/*
 * Another name for $FILE_NAME @fn (in a slot of 255 characters) whose name is taken in the found directory: the name, '.', the
 * record number @no (and '-' @a when @a > 0), the name cut so that the whole fits 255 characters; a name that was also the DOS
 * alias (Win32 and DOS) becomes Win32 only.  Returns its length in bytes.
 */
#define NGF_FOUND_TRIES 16
static u32 ngf_found_rename(struct file_name_attr *fn, u64 no, unsigned int a)
{
	char sfx[32];
	int sl = a ? snprintf(sfx, sizeof(sfx), ".%llu-%u", (unsigned long long)no, a) :
		     snprintf(sfx, sizeof(sfx), ".%llu", (unsigned long long)no);
	u32 keep = min_t(u32, fn->file_name_length, 255u - (u32)sl), i;
	for (i = 0; i < (u32)sl; i++)
		fn->file_name[keep + i] = cpu_to_le16(sfx[i]);
	fn->file_name_length = (u8)(keep + sl);
	if (fn->file_name_type == FILE_NAME_WIN32_AND_DOS)
		fn->file_name_type = FILE_NAME_WIN32;
	return sizeof(*fn) + 2u * fn->file_name_length;
}

/*
 * The record part of ngc_fsck_rehome (@ni locked): @write false checks that the record holds exactly the @nn names copied
 * (@names, in that order) and that every renamed one (@st 1) is in the base record with room for its new length; @write true
 * then gives each kept name its place (@tgt: parent, and the new name for a renamed one) and removes the dropped DOS aliases
 * (@st 2).  0 or -errno (with @write false nothing is written).
 */
static int ngf_rehome_record(struct ntfs_volume *vol, struct ntfs_inode *ni, const u8 *names, const u32 *nlen, const u8 *tgt,
			     const u32 *tlen, const u8 *st, u32 nn, u32 slot, bool write)
{
	struct ntfs_attr_search_ctx *ctx = ntfs_attr_get_search_ctx(ni, NULL);
	u32 k = 0, grow = 0, room = 0;
	int err = 0;
	if (!ctx)
		return -ENOMEM;
	while (!err && !ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
		u32 vl;
		struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
		if (!write) {
			/* The same name as copied, in the same order. */
			if (k == nn || !fn || !ngf_fn_ok(fn, vl) || !ngf_fn_same(fn, (const struct file_name_attr *)(names + k * slot))) {
				err = -ESTALE;
				break;
			}
			if (st[k] == 1) {
				u32 alen = le32_to_cpu(ctx->attr->length);
				u32 nalen = (le16_to_cpu(ctx->attr->data.resident.value_offset) + tlen[k] + 7) & ~7u;
				struct mft_record *m = ctx->mrec;
				if (ctx->ntfs_ino != ni) {
					err = -EOPNOTSUPP;	/* a name in an extension record is not renamed here */
					break;
				}
				room = le32_to_cpu(m->bytes_allocated) - le32_to_cpu(m->bytes_in_use);
				if (nalen > alen)
					grow += nalen - alen;
			}
			k++;
			continue;
		}
		if (k == nn) {
			err = -ESTALE;
			break;
		}
		if (st[k] == 0) {
			fn->parent_directory = ((const struct file_name_attr *)(tgt + k * slot))->parent_directory;
			mark_mft_record_dirty(ctx->ntfs_ino);
		} else if (st[k] == 1) {
			err = ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, tlen[k]);
			if (!err) {
				memcpy((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset), tgt + k * slot, tlen[k]);
				mark_mft_record_dirty(ctx->ntfs_ino);
			}
		}
		k++;
	}
	if (!err && k != nn)
		err = -ESTALE;
	if (!err && !write && grow > room)
		err = -ENOSPC;
	/* The dropped DOS aliases: each found again by its exact key (its parent was not changed above) and removed. */
	for (k = 0; !err && write && k < nn; k++) {
		bool found = false;
		if (st[k] != 2)
			continue;
		ntfs_attr_reinit_search_ctx(ctx);
		while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
			u32 vl;
			struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
			if (fn && ngf_fn_ok(fn, vl) && ngf_fn_same(fn, (const struct file_name_attr *)(names + k * slot))) {
				err = ntfs_attr_record_rm(ctx);
				if (!err)
					mark_mft_record_dirty(ctx->ntfs_ino);
				found = true;
				break;
			}
		}
		if (!found && !err)
			err = -ESTALE;
	}
	ntfs_attr_put_search_ctx(ctx);
	return err;
}

int ngc_fsck_rehome(struct ntfs_volume *vol, unsigned long long no, unsigned long long dir, unsigned short dir_seq)
{
	struct inode *vi = ntfs_iget(vol->sb, no), *dvi = NULL;
	struct ntfs_inode *ni, *dni = NULL;
	struct ntfs_attr_search_ctx *ctx;
	const u32 slot = (sizeof(struct file_name_attr) + 2 * 255 + 7) & ~7u;
	u8 *names, *tgt;
	u32 nn = 0, k, nlen[NGF_MAX_RECNAMES], tlen[NGF_MAX_RECNAMES];
	u8 st[NGF_MAX_RECNAMES];	/* 0 kept, 1 renamed (taken in @dir), 2 a DOS alias dropped (taken in @dir) */
	u64 mref;
	int err = 0;
	if (IS_ERR(vi))
		return PTR_ERR(vi);
	ni = NTFS_I(vi);
	mref = MK_MREF(no, ni->seq_no);
	/* names: the record's names as they are; tgt: each as it goes into @dir (parent @dir, maybe another name). */
	names = kvmalloc(2 * NGF_MAX_RECNAMES * slot, GFP_KERNEL);
	tgt = names + NGF_MAX_RECNAMES * slot;
	mutex_lock(&ni->mrec_lock);
	ctx = names ? ntfs_attr_get_search_ctx(ni, NULL) : NULL;
	if (!ctx) {
		err = -ENOMEM;
	} else {
		/* Copied only: nothing is written before every name has its place (below). */
		while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
			u32 vl, l;
			struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
			if (nn == NGF_MAX_RECNAMES || !fn || !ngf_fn_ok(fn, vl)) {
				err = -E2BIG;
				break;
			}
			l = sizeof(*fn) + 2u * fn->file_name_length;	/* <= slot: a name of at most 255 characters */
			memcpy(names + nn * slot, fn, l);
			memcpy(tgt + nn * slot, fn, l);
			((struct file_name_attr *)(tgt + nn * slot))->parent_directory = MK_LE_MREF(dir, dir_seq);
			nlen[nn] = l;
			tlen[nn] = l;
			st[nn++] = 0;
		}
		ntfs_attr_put_search_ctx(ctx);
	}
	mutex_unlock(&ni->mrec_lock);
	if (!err && !nn)
		err = -ENOENT;
	dvi = err ? NULL : ntfs_iget(vol->sb, dir);
	if (IS_ERR(dvi)) {
		err = PTR_ERR(dvi);
		dvi = NULL;
	}
	/*
	 * 1. Every name's place in @dir, decided before anything is written: free there (no entry collates equal to it, nor to
	 * another name of this record going there), or another name: the name, '.', the record number (and '-' and a count when
	 * that is taken too), Win32 namespace; a DOS alias that is taken is dropped (its long name stays the file's name).
	 * No place for a name after NGF_FOUND_TRIES other names: refused, nothing written.
	 */
	if (!err) {
		dni = NTFS_I(dvi);
		mutex_lock(&dni->mrec_lock);
		for (k = 0; !err && k < nn; k++) {
			struct file_name_attr *t = (struct file_name_attr *)(tgt + k * slot);
			unsigned int a;
			for (a = 0; !err; a++) {
				int fr = ngf_name_free(dni, t, tlen[k]);
				u32 j;
				if (fr < 0) {
					err = fr;
					break;
				}
				for (j = 0; fr && j < k; j++)
					if (st[j] != 2 && !ntfs_collate(vol, COLLATION_FILE_NAME, t, tlen[k], tgt + j * slot, tlen[j]))
						fr = 0;
				if (fr)
					break;
				if (t->file_name_type == FILE_NAME_DOS) {
					st[k] = 2;
					break;
				}
				if (a == NGF_FOUND_TRIES) {
					err = -EEXIST;
					break;
				}
				memcpy(t, names + k * slot, nlen[k]);
				t->parent_directory = MK_LE_MREF(dir, dir_seq);
				tlen[k] = ngf_found_rename(t, no, a);
				st[k] = 1;
			}
		}
		mutex_unlock(&dni->mrec_lock);
	}
	/*
	 * 2. The record: checked whole before it is written (the same names as copied; a renamed name in the base record, with
	 * room for it), then each name's parent (and new name) written, then the dropped DOS aliases removed.  A cut after this
	 * leaves names that say @dir without their entries: the next check enters them again there (they are free: 1.).
	 */
	if (!err) {
		mutex_lock(&ni->mrec_lock);
		err = ngf_rehome_record(vol, ni, names, nlen, tgt, tlen, st, nn, slot, false);
		if (!err)
			err = ngf_rehome_record(vol, ni, names, nlen, tgt, tlen, st, nn, slot, true);
		mutex_unlock(&ni->mrec_lock);
		if (!err)
			mark_inode_dirty(vi);
	}
	/* 3. The entries in @dir, one per name kept. */
	if (!err) {
		mutex_lock(&dni->mrec_lock);
		for (k = 0; !err && k < nn; k++)
			if (st[k] != 2)
				err = ntfs_index_add_filename(dni, (struct file_name_attr *)(tgt + k * slot), mref);
		mutex_unlock(&dni->mrec_lock);
	}
	if (dvi)
		iput(dvi);
	iput(vi);
	if (!err) {
		u32 ren = 0, drop = 0;
		for (k = 0; k < nn; k++) {
			ren += st[k] == 1;
			drop += st[k] == 2;
		}
		printk(KERN_WARNING "CHECK (repair): record %llu moved into directory %llu (%u names, %u renamed, %u DOS aliases dropped: taken there)\n",
		       no, dir, nn, ren, drop);
	}
	kvfree(names);
	return err;
}
