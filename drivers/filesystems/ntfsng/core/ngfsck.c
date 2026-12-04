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
 * The same name of the same record twice in one directory (an index split cut short whose old block was not trimmed: one
 * copy out of key order) is not damage: it is counted, and a repair removes the copy a lookup does not reach.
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
#include "ntfs/dir.h"
#include "ntfs/index.h"
#include "ngfsck.h"
#include "ngfsck_acc.h"
#include <ngos.h>

int kshim_dev_rw(struct block_device *b, int write, u64 off, void *buf, size_t len);

/* Cluster bitmaps above this size (16 MB: 512 GB of 4 KB clusters) are not checked cluster by cluster. */
#define NGF_MAX_CBMP (16u << 20)
#define NGF_CHUNK (256u << 10)
#define NGF_MAX_REPORT 12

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
	int fix;		/* the NGC_FSCK_* bits of the caller */
	bool marks;		/* unmarked records and clusters are counted (and maybe repaired), not damage */
	bool mft_whole;	/* every record of $MFT was checked (the record count is the $MFT size) */
	u64 nrec;
	u8 *rec;		/* one record */
	u8 *chunk;		/* records being walked */
	u8 *ib;			/* one index block */
	/*
	 * Duplicate names: the entries of the directory being walked (a hash of the key, the reference, the key itself in dkey),
	 * sorted at the end of the directory by hash and reference; two of them whose keys are equal byte for byte are the same
	 * name of the same record twice (two names that only share a hash are two names).  With a repair, each is recorded in
	 * dups with a copy of its key.
	 */
	struct ngf_dent { u32 h; u32 key; __le64 mref; } *dent;	/* key: offset of the entry's $FILE_NAME key in dkey */
	unsigned int ndent, maxdent;
	bool dent_lost;
	u8 *dkey;		/* the keys of the directory being walked */
	u32 dkeylen, maxdkey;
	struct ngf_dup { u64 dir; __le64 mref; u32 h; u32 done; struct file_name_attr *key; } *dups;	/* key: kmalloc'd */
	unsigned int ndups;
	bool dups_over;		/* more than NGF_MAX_DUPS: none is removed */
};

/* At most this many duplicate names are recorded for a repair; more and the repair removes none of them. */
#define NGF_MAX_DUPS 1024

static void ngf_fatal(struct ngf *f, const char *fmt, ...)
{
	va_list ap;
	char line[160];
	f->r->fatal++;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (f->r->fatal <= NGF_MAX_REPORT)
		printk(KERN_ERR "CHECK: %s\n", line);
	if (!f->r->why[0])
		strscpy(f->r->why, line, sizeof(f->r->why));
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
		if (r->lcn > vol->nr_clusters || r->length > vol->nr_clusters - r->lcn) {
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

/*
 * Validates one in-use record (fixups already applied) and walks its attributes; false when the
 * record is malformed (pass 2 then leaves it alone).  Ranges are checked by subtraction.
 */
static bool ngf_record(struct ngf *f, u64 mft_no, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs, at;
	struct attr_record *a;
	bool bad;
	if (ntfs_mft_record_check(vol, m, mft_no) || !ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs)) {
		ngf_fatal(f, "record %llu: corrupt header", mft_no);
		return false;
	}
	for (at = ofs; (a = ngf_attr_next(m, used, &ofs, &bad)); at = ofs) {
		if (a->type == AT_REPARSE_POINT)
			f->r->reparse++;
		if (a->non_resident)
			ngf_runs(f, mft_no, a);
	}
	if (bad) {
		if (used - at < 8)
			ngf_fatal(f, "record %llu: no end marker", mft_no);
		else
			ngf_fatal(f, "record %llu: attribute at %u lies outside the record (length %u)", mft_no, at,
				  le32_to_cpu(((struct attr_record *)((u8 *)m + at))->length));
		return false;
	}
	return true;
}

/* A hash of a name key: the parent reference, the namespace and the name. */
static u32 ngf_fnhash(const struct file_name_attr *fn)
{
	const u8 *p = (const u8 *)&fn->parent_directory;
	u32 h = 2166136261u, i;
	for (i = 0; i < sizeof(fn->parent_directory); i++)
		h = (h ^ p[i]) * 16777619u;
	h = (h ^ fn->file_name_type) * 16777619u;
	h = (h ^ fn->file_name_length) * 16777619u;
	p = (const u8 *)fn->file_name;
	for (i = 0; i < 2u * fn->file_name_length; i++)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

/* At most this many bytes of keys per directory (more: duplicates are not looked for there). */
#define NGF_MAX_DKEY (256u << 20)

/* Whether index key @k is the name @fn (the same parent, namespace and name). */
static bool ngf_same_name(const struct file_name_attr *k, const struct file_name_attr *fn)
{
	return k->parent_directory == fn->parent_directory && k->file_name_type == fn->file_name_type &&
	       k->file_name_length == fn->file_name_length &&
	       !memcmp(k->file_name, fn->file_name, 2u * fn->file_name_length);
}

/* One entry of the directory being walked that names a record in use. */
static void ngf_dent_add(struct ngf *f, struct index_entry *ie, u32 len)
{
	u32 kl = le16_to_cpu(ie->key_length), nl;
	if (f->dent_lost || len < sizeof(struct index_entry_header) || kl < sizeof(struct file_name_attr) ||
	    kl > len - sizeof(struct index_entry_header) ||
	    ie->key.file_name.file_name_length > (kl - sizeof(struct file_name_attr)) / 2)
		return;
	/* The key, kept for the comparison at the end of the directory. */
	nl = sizeof(struct file_name_attr) + 2u * ie->key.file_name.file_name_length;
	if (f->maxdkey - f->dkeylen < nl) {
		u32 n = f->maxdkey ? 2 * f->maxdkey : (64u << 10);
		u8 *p = n <= NGF_MAX_DKEY ? kvmalloc(n, GFP_KERNEL) : NULL;
		if (!p) {
			f->dent_lost = true;
			return;
		}
		if (f->dkey)
			memcpy(p, f->dkey, f->dkeylen);
		kvfree(f->dkey);
		f->dkey = p;
		f->maxdkey = n;
	}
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
	f->dent[f->ndent].h = ngf_fnhash(&ie->key.file_name);
	f->dent[f->ndent].key = f->dkeylen;
	f->dent[f->ndent++].mref = ie->data.dir.indexed_file;
	memcpy(f->dkey + f->dkeylen, &ie->key.file_name, nl);
	f->dkeylen += nl;
}

/* The key of entry @d of the directory being walked. */
static inline const struct file_name_attr *ngf_dent_key(struct ngf *f, const struct ngf_dent *d)
{
	return (const struct file_name_attr *)(f->dkey + d->key);
}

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
 * Heapsort: the check sorts one entry per name of a directory (hundreds of thousands), at every mount; the shim's sort() is an
 * insertion sort, quadratic, meant for the core's short arrays.  O(n log n), in place, no allocation.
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
	if (x->mref != y->mref)
		return le64_to_cpu(x->mref) < le64_to_cpu(y->mref) ? -1 : 1;
	return 0;
}

/*
 * End of a directory: among the entries of equal hash and reference (sorted next to each other), one whose key equals an earlier
 * one's byte for byte is the same name of the same record twice; equal hashes alone are not.
 */
static void ngf_dent_done(struct ngf *f, u64 dir)
{
	unsigned int i, j;
	if (!f->dent_lost && f->ndent > 1) {
		ngf_sort(f->dent, f->ndent, sizeof(*f->dent), ngf_dent_cmp);
		for (i = 1; i < f->ndent; i++) {
			bool same = false;
			for (j = i; j-- > 0 && !ngf_dent_cmp(&f->dent[j], &f->dent[i]) && !same;)
				same = ngf_same_name(ngf_dent_key(f, &f->dent[j]), ngf_dent_key(f, &f->dent[i]));
			if (!same)
				continue;
			f->r->dup_entries++;
			if (f->r->dup_entries <= NGF_MAX_REPORT)
				printk(KERN_WARNING "CHECK (duplicate): directory %llu: record %llu named twice by the same name\n",
				       dir, (unsigned long long)MREF_LE(f->dent[i].mref));
			if (!f->dups)
				continue;
			if (f->ndups >= NGF_MAX_DUPS) {
				f->dups_over = true;
				f->r->repair_refused = 1;
				continue;
			}
			{
				const struct file_name_attr *k = ngf_dent_key(f, &f->dent[i]);
				u32 kl = sizeof(*k) + 2u * k->file_name_length;
				struct file_name_attr *c = kmalloc(kl, GFP_KERNEL);
				if (!c) {
					f->dups_over = true;	/* no memory for its key: none is removed */
					f->r->repair_refused = 1;
					continue;
				}
				memcpy(c, k, kl);
				f->dups[f->ndups].key = c;
			}
			f->dups[f->ndups].dir = dir;
			f->dups[f->ndups].mref = f->dent[i].mref;
			f->dups[f->ndups].done = 0;
			f->dups[f->ndups++].h = f->dent[i].h;
		}
	}
	f->ndent = 0;
	f->dkeylen = 0;
	f->dent_lost = false;
}

/* One index entry list (in the root or in an index block): every entry must name an in-use record. */
static void ngf_entries(struct ngf *f, u64 dir, struct index_header *ih, u32 room)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
	if (!ngf_ih_ok(ih, room)) {
		ngf_fatal(f, "directory %llu: index header out of bounds", dir);
		return;
	}
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		u64 t;
		u16 s;
		if (!ie) {
			ngf_fatal(f, "directory %llu: index entry at %u lies outside its index or has no end entry", dir, ofs);
			return;
		}
		if (ie->flags & INDEX_ENTRY_END)
			return;
		t = MREF_LE(ie->data.dir.indexed_file);
		s = MSEQNO_LE(ie->data.dir.indexed_file);
		f->r->ientries++;
		if (t >= f->nrec || !f->seq[t])
			ngf_fatal(f, "directory %llu: entry names free record %llu", dir, t);
		else if (s && s != f->seq[t])
			ngf_fatal(f, "directory %llu: entry names record %llu seq %u, record has seq %u", dir, t, s, f->seq[t]);
		else
			ngf_dent_add(f, ie, len);
		ofs += len;
	}
}

/* Checks the $I30 index of directory @dir (record @m, fixups applied). */
static void ngf_dir_walk(struct ngf *f, u64 dir, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used, ofs;
	u32 ibs = 0, blen = 0;
	int rerr;
	struct attr_record *alloc = NULL, *bmp = NULL, *a;
	u8 *bits = NULL;
	bool alist = false, bad;
	/* Pass 1 validated this record (only those reach here); the accessors still bound every field read below. */
	if (!ngf_rec_hdr(m, vol->mft_record_size, &used, &ofs))
		return;
	while ((a = ngf_attr_next(m, used, &ofs, &bad))) {
		if (a->type == AT_ATTRIBUTE_LIST)
			alist = true;
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			u32 vlen;
			struct index_root *ir = (struct index_root *)ngf_res_val(a, &vlen);
			if (vlen < sizeof(*ir)) {
				ngf_fatal(f, "directory %llu: $INDEX_ROOT too small", dir);
				return;
			}
			ibs = le32_to_cpu(ir->index_block_size);
			ngf_entries(f, dir, &ir->index, vlen - offsetof(struct index_root, index));
		} else if (a->name_length == 4 && a->type == AT_INDEX_ALLOCATION && a->non_resident &&
			   !(s64)le64_to_cpu(a->data.non_resident.lowest_vcn)) {
			alloc = a;
		} else if (a->name_length == 4 && a->type == AT_BITMAP) {
			bmp = a;
		}
	}
	if (alist && (!alloc || !bmp)) {
		/* With an attribute list the allocation or its bitmap may live in an extension record. */
		f->r->dirs_skipped++;
		return;
	}
	if (alloc && ibs >= 512 && ibs <= 65536 && !(ibs & (ibs - 1))) {
		size_t cnt = 0;
		u64 size = le64_to_cpu(alloc->data.non_resident.data_size), pos, limit;
		u64 asize = le64_to_cpu(alloc->data.non_resident.allocated_size);
		struct runlist_element *rl;
		if (size > asize) {
			ngf_fatal(f, "directory %llu: index data size %llu beyond its allocation %llu", dir, size, asize);
			return;
		}
		s64 hv = (s64)le64_to_cpu(alloc->data.non_resident.highest_vcn);
		u64 nv = asize >> vol->cluster_size_bits;
		/* hv + 1 < nv, without the sum (hv is from disk). */
		if (nv && (hv < 0 || (u64)hv < nv - 1)) {
			/* The allocation continues in extension records: its blocks are not walked here. */
			f->r->dirs_skipped++;
			return;
		}
		/* Only blocks whose bit is set in the index $BITMAP are in use; freed blocks keep stale entries. */
		if (!bmp) {
			ngf_fatal(f, "directory %llu: $INDEX_ALLOCATION without $BITMAP", dir);
			return;
		}
		if (!bmp->non_resident) {
			bits = ngf_res_val(bmp, &blen);	/* inside the attribute: ngf_attr_next */
		} else {
			struct runlist_element *brl;
			u64 bsz = le64_to_cpu(bmp->data.non_resident.data_size);
			if (bsz > 65536 || (s64)le64_to_cpu(bmp->data.non_resident.lowest_vcn)) {
				f->r->dirs_skipped++;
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
					f->r->dirs_skipped++;
				else
					ngf_fatal(f, "directory %llu: index $BITMAP %s", dir, ngf_rerr(rerr));
				return;
			}
			kvfree(brl);
			blen = (u32)bsz;
		}
		rl = ntfs_mapping_pairs_decompress(vol, alloc, NULL, &cnt);
		if (IS_ERR(rl)) {
			if (bmp->non_resident)
				kfree(bits);
			return;		/* reported by the record pass */
		}
		/* Every index block needs a bit, as the core requires when it loads the index. */
		if ((u64)blen * 8 < size / ibs) {
			ngf_fatal(f, "directory %llu: index bitmap of %u bytes too small for %llu bytes of index", dir, blen, size);
			if (bmp->non_resident)
				kfree(bits);
			kvfree(rl);
			return;
		}
		limit = size;
		for (pos = 0; limit >= ibs && pos <= limit - ibs; pos += ibs) {
			struct index_block *ib = (struct index_block *)f->ib;
			u64 bn = pos / ibs;
			if (!tbit(bits, bn))
				continue;
			rerr = ngf_read_rl(f, rl, pos, f->ib, ibs);
			if (rerr) {
				ngf_fatal(f, "directory %llu: index block at %llu %s", dir, pos, ngf_rerr(rerr));
				break;
			}
			if (!ntfs_is_indx_record(ib->magic)) {
				ngf_fatal(f, "directory %llu: index block at %llu in use but has no INDX magic", dir, pos);
				continue;
			}
			if (post_read_mst_fixup((struct ntfs_record *)ib, ibs)) {
				ngf_fatal(f, "directory %llu: index block at %llu has bad fixups", dir, pos);
				continue;
			}
			ngf_entries(f, dir, &ib->index, ibs - offsetof(struct index_block, index));
		}
		kvfree(rl);
		if (bmp->non_resident)
			kfree(bits);
	}
}

static void ngf_dir(struct ngf *f, u64 dir, struct mft_record *m)
{
	f->ndent = 0;
	f->dkeylen = 0;
	f->dent_lost = false;
	ngf_dir_walk(f, dir, m);
	ngf_dent_done(f, dir);
}

/*
 * Removes from directory @dni (locked) the first leaf entry, in an index block marked in use other than the block at VCN
 * @skip, that names @mref by the name @fn; the block is written through the core.  1 removed, 0 none found, -EIO.
 */
static int ngf_scan_remove(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *fn, s64 skip)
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
		if ((s64)le64_to_cpu(ib->index_block_vcn) == skip)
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
			    ngf_fn_ok(&ie->key.file_name, kl) && ngf_same_name(&ie->key.file_name, fn)) {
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
 * The other copy of a duplicate name is a node entry: it carries a subtree, so a leaf scan does not remove it.  When the copies
 * in leaves are gone, the subtree under a node copy a lookup does not reach can be what is left of a block that held nothing
 * but moved names: one leaf with no entry.  Such a node entry is cut out of its block and its empty leaf is freed in the
 * index $BITMAP; the entries around it keep their subtrees, and nothing a lookup reaches changes.  A copy in the index root, or
 * one whose subtree still holds entries, is left.  The reached copy is at block VCN @skip_vcn (-1: the root), @skip_ofs bytes
 * into its index header.  1 removed, 0 none, -EIO.
 */
static int ngf_drop_node_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *fn,
			      s64 skip_vcn, u32 skip_ofs)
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
		    post_read_mst_fixup((struct ntfs_record *)ib, ibs) || !(ih->flags & INDEX_NODE) || !ngf_ib_ok(ib, ibs))
			continue;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		for (;;) {
			u32 len, kl;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			struct index_block *cb = (struct index_block *)cbuf;
			s64 cvcn, cpos;
			u64 cbn;
			if (!ie || len < sizeof(struct index_entry_header) + 8 || (ie->flags & INDEX_ENTRY_END))
				break;
			kl = le16_to_cpu(ie->key_length);
			if (!(ie->flags & INDEX_ENTRY_NODE) || ie->data.dir.indexed_file != mref ||
			    ((s64)le64_to_cpu(ib->index_block_vcn) == skip_vcn && ofs == skip_ofs) ||
			    !ngf_fn_ok(&ie->key.file_name, kl) || !ngf_same_name(&ie->key.file_name, fn)) {
				ofs += len;
				continue;
			}
			/* Its subtree: one leaf block in use, inside the allocation, whose first entry is the end entry. */
			cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
			if (!ngf_vcn_pos(cvcn, vbits, ibs, size, &cpos))
				break;
			cbn = (u64)(cpos / ibs);
			if (cbn >= (u64)bsize * 8 || !tbit(bits, cbn) ||
			    ntfs_inode_attr_pread(ia, cpos, ibs, cbuf) != ibs || !ntfs_is_indx_record(cb->magic) ||
			    post_read_mst_fixup((struct ntfs_record *)cb, ibs) || !ngf_leaf_noentry(&cb->index, ibs))
				break;
			memmove(ie, (u8 *)ie + len, end - ofs - len);
			ih->index_length = cpu_to_le32(end - len);
			if (pre_write_mst_fixup((struct ntfs_record *)ib, ibs) || ntfs_inode_attr_pwrite(ia, pos, ibs, buf, false) != ibs) {
				done = -EIO;
				break;
			}
			bits[cbn >> 3] &= (u8)~(1u << (cbn & 7));
			done = ntfs_inode_attr_pwrite(bm, (s64)(cbn >> 3), 1, &bits[cbn >> 3], false) == 1 ? 1 : -EIO;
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
 * of the root): an entry of the $INDEX_ROOT that names @mref by the name @fn, other than the one a lookup reached (@skip_ofs
 * bytes into the root's index header, -1: the reached copy is not in the root), whose subtree is a leaf block in use with no
 * entry, is cut out of the root (the resident value shrinks, as the core does when the root loses entries) and the empty leaf
 * is freed in the index $BITMAP.  The root is looked at twice, with its record released while the leaf is read.  1 removed,
 * 0 none, -EIO.
 */
static int ngf_drop_root_copy(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, const struct file_name_attr *fn,
			      s64 skip_ofs)
{
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct inode *ia, *bm = NULL;
	struct index_root *ir;
	struct index_header *ih;
	u8 *cbuf = NULL, *bits = NULL;
	u32 ibs = dni->itype.index.block_size, vlen, ofs, end, cofs = 0;
	u8 vbits = dni->itype.index.vcn_size_bits;
	s64 size, bsize, cvcn = -1;
	u64 cbn = 0;
	int done = 0, pass;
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
	for (pass = 0; pass < 2 && !done; pass++) {
		ctx = ntfs_attr_get_search_ctx(dni, NULL);
		if (!ctx || ntfs_attr_lookup(AT_INDEX_ROOT, I30, 4, CASE_SENSITIVE, 0, NULL, 0, ctx) || ctx->attr->non_resident)
			break;
		/* The root's value inside its attribute (the core bounds the attribute, not a resident value), its header inside it. */
		ir = (struct index_root *)ngf_ctx_val(ctx->attr, dni->vol->mft_record_size, &vlen);
		if (!ir || vlen < sizeof(*ir) || !ngf_ih_ok(&ir->index, vlen - offsetof(struct index_root, index)))
			break;
		ih = &ir->index;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		for (;;) {
			u32 len, kl, nsize;
			struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
			if (!ie || len < sizeof(struct index_entry_header) + 8 || (ie->flags & INDEX_ENTRY_END))
				break;
			kl = le16_to_cpu(ie->key_length);
			if (!(ie->flags & INDEX_ENTRY_NODE) || ie->data.dir.indexed_file != mref || (s64)ofs == skip_ofs ||
			    !ngf_fn_ok(&ie->key.file_name, kl) ||
			    !ngf_same_name(&ie->key.file_name, fn) || (pass && (ofs != cofs ||
			    (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8)) != cvcn))) {
				ofs += len;
				continue;
			}
			if (!pass) {
				cofs = ofs;
				cvcn = (s64)le64_to_cpu(*(__le64 *)((u8 *)ie + len - 8));
				break;
			}
			memmove(ie, (u8 *)ie + len, end - ofs - len);
			ih->index_length = cpu_to_le32(end - len);
			ih->allocated_size = ih->index_length;
			nsize = offsetof(struct index_root, index) + end - len;
			if (ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, nsize)) {
				done = -EIO;
				break;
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
			struct index_block *cb = (struct index_block *)cbuf;
			s64 cpos;
			/* The subtree: one leaf block in use, inside the allocation, whose first entry is the end entry. */
			if (!ngf_vcn_pos(cvcn, vbits, ibs, size, &cpos))
				break;
			cbn = (u64)(cpos / ibs);
			if (cbn >= (u64)bsize * 8 || !tbit(bits, cbn) ||
			    ntfs_inode_attr_pread(ia, cpos, ibs, cbuf) != ibs || !ntfs_is_indx_record(cb->magic) ||
			    post_read_mst_fixup((struct ntfs_record *)cb, ibs) || !ngf_leaf_noentry(&cb->index, ibs))
				break;
		}
	}
	if (done == 1) {
		bits[cbn >> 3] &= (u8)~(1u << (cbn & 7));
		done = ntfs_inode_attr_pwrite(bm, (s64)(cbn >> 3), 1, &bits[cbn >> 3], false) == 1 ? 1 : -EIO;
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
 * A duplicate name: the same name of the same record in two entries of one directory.  The key is the record's own
 * $FILE_NAME in that directory with that hash; the copy a lookup of it reaches (the core's descent, as every reader that
 * looks names up) is kept, and the other one, in a leaf of an index block marked in use, is removed from that block.  When
 * the other copy is a node entry or an entry of the index root, ngf_drop_node_copy / ngf_drop_root_copy remove it if its
 * subtree is an empty leaf (@nodes: the second round, once every copy in a leaf is gone); without @nodes such a duplicate
 * waits for the second round.  The caller holds the volume lock and commits.
 */
static void ngf_drop_dup(struct ngf *f, struct ngf_dup *d, bool nodes)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi, *dvi = NULL;
	struct ntfs_inode *ni, *dni;
	struct ntfs_attr_search_ctx *ctx;
	struct ntfs_index_context *icx;
	struct file_name_attr *key = NULL;
	u32 klen = 0;
	s64 reach = -2;
	u32 reach_ofs = 0;
	int err = 0;
	vi = ntfs_iget(vol->sb, MREF_LE(d->mref));
	if (IS_ERR(vi))
		goto out;
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ctx = ntfs_attr_get_search_ctx(ni, NULL);
	while (ctx && !ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
		u32 vl, l;
		/* The value inside the attribute (the core bounds the attribute, not a resident value), the name inside it. */
		struct file_name_attr *fn = (struct file_name_attr *)ngf_ctx_val(ctx->attr, vol->mft_record_size, &vl);
		if (!fn || !ngf_fn_ok(fn, vl))
			continue;
		l = sizeof(*fn) + 2u * fn->file_name_length;
		/* The record's name whose key is the duplicate's, byte for byte (never by its hash alone). */
		if (MREF_LE(fn->parent_directory) != d->dir || !d->key || !ngf_same_name(fn, d->key))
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
	/* The copy kept: the entry a lookup lands on, if it names this record by exactly this key (the lookup collates). */
	if (icx && !ntfs_index_lookup(key, klen, icx) && icx->entry->data.dir.indexed_file == d->mref &&
	    le16_to_cpu(icx->entry->length) >= sizeof(struct index_entry_header) &&
	    le16_to_cpu(icx->entry->key_length) <= le16_to_cpu(icx->entry->length) - sizeof(struct index_entry_header) &&
	    le16_to_cpu(icx->entry->key_length) >= sizeof(struct file_name_attr) &&
	    icx->entry->key.file_name.file_name_length <=
		(le16_to_cpu(icx->entry->key_length) - sizeof(struct file_name_attr)) / 2 &&
	    ngf_same_name(&icx->entry->key.file_name, key)) {
		reach = icx->is_in_root ? -1 : (s64)le64_to_cpu(icx->ib->index_block_vcn);
		reach_ofs = icx->is_in_root ? (u32)((u8 *)icx->entry - (u8 *)&icx->ir->index) :
					      (u32)((u8 *)icx->entry - (u8 *)&icx->ib->index);
	}
	if (icx)
		ntfs_index_ctx_put(icx);
	if (reach != -2) {
		err = ngf_scan_remove(dvi, dni, d->mref, key, reach);
		if (!err && nodes)
			err = ngf_drop_node_copy(dvi, dni, d->mref, key, reach, reach_ofs);
		if (!err && nodes)
			err = ngf_drop_root_copy(dvi, dni, d->mref, key, reach == -1 ? (s64)reach_ofs : -1);
	}
	mutex_unlock(&dni->mrec_lock);
out:
	if (dvi)
		iput(dvi);
	kfree(key);
	if (!err && !nodes)
		return;		/* the second round */
	d->done = 1;
	if (err > 0) {
		r->dropped_dups++;
		printk(KERN_WARNING "CHECK (repair): directory %llu: the copy of record %llu's name a lookup does not reach removed\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
	} else if (err < 0) {
		r->repair_errors++;
	} else {
		printk(KERN_WARNING "CHECK (repair): directory %llu: duplicate name of record %llu left (in the index root or a node)\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
	}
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
				r->repair_errors++;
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
					r->repair_errors++;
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
				r->repair_errors++;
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
				r->repair_errors++;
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
	if (fix & (NGC_FSCK_FIX | NGC_FSCK_DROP_DUPS)) {
		f.dups = kvmalloc(NGF_MAX_DUPS * sizeof(*f.dups), GFP_KERNEL);
		if (!f.dups) {
			err = -ENOMEM;
			goto out;
		}
	}
	f.marks = !!(fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS | NGC_FSCK_DEFER_MARKS));
	if (fix & NGC_FSCK_FIX)
		f.leakrec = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	if (f.marks)
		f.unmrec = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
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
					if (ngf_record(&f, no, m))
						sbit(f.ok, no);
					if (MREF_LE(m->base_mft_record)) {
						u64 base = MREF_LE(m->base_mft_record);
						r->ext_records++;
						if (base >= f.nrec || !f.seq[base])
							ngf_fatal(&f, "record %llu: extension of free record %llu", no, base);
					}
					continue;
				}
				if (tbit(f.isdir, no) && !MREF_LE(m->base_mft_record)) {
					r->dirs++;
					ngf_dir(&f, no, m);
				}
			}
			if (r->fatal > 1000)
				break;
		}
		ngos_time(&ps1, &pn1);
		r->pass_ms[pass] = (unsigned int)((ps1 - ps0) * 1000 + (pn1 - pn0) / 1000000);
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
	if (!err && (fix & (NGC_FSCK_FIX | NGC_FSCK_MARKS)))
		ngf_repair(&f);
	/*
	 * The copies of names a lookup does not reach: removing one loses nothing (the copy a lookup finds stays).  First every
	 * copy in a leaf, then the node copies whose subtree that left empty.
	 */
	if (!err && f.dups && !f.dups_over && !r->fatal && !r->repair_errors) {
		for (i = 0; i < f.ndups && !r->repair_errors; i++)
			ngf_drop_dup(&f, &f.dups[i], false);
		for (i = 0; i < f.ndups && !r->repair_errors; i++)
			if (!f.dups[i].done)
				ngf_drop_dup(&f, &f.dups[i], true);
	}
out:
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
	kvfree(f.dent);
	kvfree(f.dkey);
	if (f.dups)
		for (i = 0; i < f.ndups; i++)
			kfree(f.dups[i].key);
	kvfree(f.dups);
	return err;
}
