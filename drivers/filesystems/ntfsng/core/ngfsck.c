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
#include "ntfs/dir.h"
#include "ntfs/index.h"
#include "ntfs/collate.h"
#include "ngfsck.h"
#include <ngos.h>

int kshim_dev_rw(struct block_device *b, int write, u64 off, void *buf, size_t len);

/* Cluster bitmaps above this size (16 MB: 512 GB of 4 KB clusters) are not checked cluster by cluster. */
#define NGF_MAX_CBMP (16u << 20)
#define NGF_CHUNK (256u << 10)
#define NGF_MAX_REPORT 12
#define NGF_MAX_STALE 1024	/* stale names, orphans, lost index blocks recorded for a repair (more: nothing is repaired) */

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
	struct ngf_stale **stale;	/* with NGC_FSCK_DROP_STALE: the stale names found, to be removed */
	unsigned int nstale;
	bool stale_lost;	/* a stale name could not be recorded (too many, no memory): none is removed */
	/*
	 * Names of the records (pass 1) against the directory entries (pass 2): per base record in use up to two hashes of its
	 * $FILE_NAMEs (parent reference, namespace, name), fnn = how many (3: more, or names in extension records: not judged),
	 * named = a directory entry with one of its names was seen.  NULL when there is no memory: then neither a name a record
	 * does not carry nor an orphan is looked for.
	 */
	u32 *fnh;
	u8 *fnn;
	u8 *named;
	u32 *fnp;		/* per base record: the parent record numbers of its (up to two) names, for the orphan pass */
	u8 *skipped;		/* directories whose index was not walked (their entries are not known) */
	u64 *orph;		/* with NGC_FSCK_DROP_STALE: the orphans found */
	unsigned int norph;
	bool orph_lost;
	u64 (*lostib)[2];	/* with NGC_FSCK_DROP_STALE: lost index blocks (directory, byte position in $INDEX_ALLOCATION) */
	unsigned int nlostib;
	bool lostib_lost;
	/*
	 * Duplicate names: the entries of the directory being walked that name a record by one of its names (hash, reference),
	 * sorted at the end of the directory: two equal ones are the same name of the same record twice (a split whose old block
	 * was not trimmed yet: one copy out of order).  Not damage; recorded for the repair (ngf_drop_dups).
	 */
	struct ngf_dent { u32 h; u32 pad; __le64 mref; } *dent;
	unsigned int ndent, maxdent;
	bool dent_lost;
	struct ngf_dup { u64 dir; __le64 mref; u32 h; } *dups;
	unsigned int ndups;
	bool dups_lost;
	struct ngf_dirv *dv;	/* the directory being walked, whole (NULL: reachability not judged) */
};

static int ngf_dent_cmp(const void *a, const void *b)
{
	const struct ngf_dent *x = a, *y = b;
	if (x->h != y->h)
		return x->h < y->h ? -1 : 1;
	if (x->mref != y->mref)
		return le64_to_cpu(x->mref) < le64_to_cpu(y->mref) ? -1 : 1;
	return 0;
}

/* One named entry of the directory being walked. */
static void ngf_dent_add(struct ngf *f, u32 h, __le64 mref)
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
	f->dent[f->ndent].pad = 0;
	f->dent[f->ndent++].mref = mref;
}

/* A copy of a name to remove (ngf_drop_dup), recorded only for a repair. */
static void ngf_dup_add(struct ngf *f, u64 dir, __le64 mref, u32 h)
{
	if (!(f->fix & NGC_FSCK_DROP_STALE))
		return;
	if (!f->dups || f->ndups >= NGF_MAX_STALE) {
		f->dups_lost = true;
		return;
	}
	f->dups[f->ndups].dir = dir;
	f->dups[f->ndups].mref = mref;
	f->dups[f->ndups++].h = h;
}

/* End of a directory: equal neighbours after sorting are duplicate names. */
static void ngf_dent_done(struct ngf *f, u64 dir)
{
	unsigned int i;
	if (!f->dent_lost && f->ndent > 1) {
		sort(f->dent, f->ndent, sizeof(*f->dent), ngf_dent_cmp, NULL);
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
			f->dups[f->ndups++].h = f->dent[i].h;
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

/* Hash of what an index entry and the $FILE_NAME it copies have in common: parent reference, namespace, the name. */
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

/* A directory index entry that names a record not in use (or of another sequence number): the directory and the key. */
struct ngf_stale {
	u64 dir;
	__le64 mref;		/* what the entry names, record and sequence number as on disk */
	u32 keylen;
	u8 key[];
};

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

/*
 * Validates one in-use record (fixups already applied) and walks its attributes; false when the
 * record is malformed (pass 2 then leaves it alone).  Ranges are checked by subtraction.
 */
static bool ngf_record(struct ngf *f, u64 mft_no, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used = le32_to_cpu(m->bytes_in_use), ofs = le16_to_cpu(m->attrs_offset);
	if (ntfs_mft_record_check(vol, m, mft_no) || used > vol->mft_record_size || ofs > used) {
		ngf_fatal(f, "record %llu: corrupt header", mft_no);
		return false;
	}
	while (used - ofs >= 8) {
		struct attr_record *a = (struct attr_record *)((u8 *)m + ofs);
		u32 alen;
		if (a->type == AT_END)
			return true;
		alen = le32_to_cpu(a->length);
		if (alen < 24 || (alen & 7) || alen > used - ofs) {
			ngf_fatal(f, "record %llu: attribute at %u has length %u", mft_no, ofs, alen);
			return false;
		}
		if (a->type == AT_REPARSE_POINT)
			f->r->reparse++;
		if (f->fnh && !MREF_LE(m->base_mft_record) && f->fnn[mft_no] != 3) {
			/* The names of a base record; with an attribute list they may be in extension records: not judged. */
			u32 vo = le16_to_cpu(a->data.resident.value_offset), vl = le32_to_cpu(a->data.resident.value_length);
			if (a->type == AT_ATTRIBUTE_LIST) {
				f->fnn[mft_no] = 3;
			} else if (a->type == AT_FILE_NAME && !a->non_resident && vo <= alen && vl <= alen - vo &&
				   vl >= sizeof(struct file_name_attr)) {
				struct file_name_attr *fn = (struct file_name_attr *)((u8 *)a + vo);
				if (vl < sizeof(*fn) + 2u * fn->file_name_length || f->fnn[mft_no] >= 2)
					f->fnn[mft_no] = 3;
				else
				{
					u64 p = MREF_LE(fn->parent_directory);
					f->fnp[2 * mft_no + f->fnn[mft_no]] = p < f->nrec ? (u32)p : 0;
					f->fnh[2 * mft_no + f->fnn[mft_no]++] = ngf_fnhash(fn);
				}
			}
		}
		if (a->non_resident) {
			if (alen < 64 || le16_to_cpu(a->data.non_resident.mapping_pairs_offset) >= alen) {
				ngf_fatal(f, "record %llu: non-resident attribute at %u is truncated", mft_no, ofs);
				return false;
			}
			ngf_runs(f, mft_no, a);
		} else {
			u32 vo = le16_to_cpu(a->data.resident.value_offset), vl = le32_to_cpu(a->data.resident.value_length);
			if (vo > alen || vl > alen - vo) {
				ngf_fatal(f, "record %llu: resident value at %u overruns its attribute", mft_no, ofs);
				return false;
			}
		}
		ofs += alen;
	}
	ngf_fatal(f, "record %llu: no end marker", mft_no);
	return false;
}

static bool ngf_reach(struct ngf *f, struct index_entry *want);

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
	memcpy(s->key, &ie->key, klen);
	f->stale[f->nstale++] = s;
}

/* One index entry list (in the root or in an index block): every entry must name an in-use record. */
static void ngf_entries(struct ngf *f, u64 dir, struct index_header *ih, u32 room)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
	if (end > room || ofs > end) {
		ngf_fatal(f, "directory %llu: index header out of bounds", dir);
		return;
	}
	while (ofs + sizeof(struct index_entry_header) <= end) {
		struct index_entry *ie = (struct index_entry *)((u8 *)ih + ofs);
		u32 len = le16_to_cpu(ie->length);
		u64 t;
		u16 s;
		if (len < sizeof(struct index_entry_header) || ofs + len > end) {
			ngf_fatal(f, "directory %llu: index entry at %u has length %u", dir, ofs, len);
			return;
		}
		if (ie->flags & INDEX_ENTRY_END)
			return;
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
		} else if (f->fnh) {
			/*
			 * The record is in use: the entry must be one of its names.  One that is not (the record says another
			 * directory or another name) is a stale name too: a rename whose two index blocks did not both reach the
			 * disk leaves the file under its old and its new name, with one $FILE_NAME.
			 */
			u32 klen = le16_to_cpu(ie->key_length);
			struct file_name_attr *fn = &ie->key.file_name;
			int n = f->fnn[t];
			if (n == 0 || n == 3 || klen < sizeof(*fn) || klen > len - sizeof(struct index_entry_header) ||
			    klen < sizeof(*fn) + 2u * fn->file_name_length) {
				sbit(f->named, t);	/* not judged */
			} else {
				u32 h = ngf_fnhash(fn);
				if ((h == f->fnh[2 * t] || (n == 2 && h == f->fnh[2 * t + 1])) && f->dv && !ngf_reach(f, ie)) {
					/*
					 * A name of the record that a lookup does not reach: it does not count as naming it (if no
					 * reachable entry does, the record is an orphan and is entered again), and it is removed by the
					 * repair (as a duplicate: the copy a lookup does not reach).  Not damage by itself.
					 */
					f->r->unreach_entries++;
					if (f->r->unreach_entries <= NGF_MAX_REPORT)
						printk(KERN_WARNING "CHECK (unreachable): directory %llu: entry naming record %llu is out of reach of a lookup\n",
						       dir, t);
					ngf_dup_add(f, dir, ie->data.dir.indexed_file, h);
				} else if (h == f->fnh[2 * t] || (n == 2 && h == f->fnh[2 * t + 1])) {
					sbit(f->named, t);
					ngf_dent_add(f, h, ie->data.dir.indexed_file);
				} else {
					ngf_fatal(f, "directory %llu: entry names record %llu, which has no such name", dir, t);
					f->r->stale_entries++;
					ngf_stale_add(f, dir, ie);
				}
			}
		}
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
};

/* The header of block @vcn (a subnode pointer), or NULL. */
static struct index_header *ngf_child(struct ngf *f, struct index_entry *ie)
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
	bn = ((u64)vcn << dv->vcn_shift) / dv->ibs;
	if (bn >= dv->nblk || !dv->blk[bn])
		return NULL;
	return &((struct index_block *)dv->blk[bn])->index;
}

/*
 * Whether a lookup of @ie's key from the root reaches @ie's name of the same record: the descent the core does
 * (ntfs_index_lookup): in each node, the first entry whose key does not collate before the key; equal: found; greater (or the
 * end): its subnode.  An entry a lookup cannot reach is a name nobody can open (a split cut short: names left out of key
 * order in the old block, or a block no node points to).
 */
static bool ngf_reach(struct ngf *f, struct index_entry *want)
{
	struct ngf_dirv *dv = f->dv;
	struct index_header *ih = dv->root;
	u32 room = dv->root_room, klen = le16_to_cpu(want->key_length), depth;
	for (depth = 0; ih && depth < 32; depth++) {
		u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length);
		struct index_header *next = NULL;
		if (end > room || ofs > end)
			return false;
		while (ofs + sizeof(struct index_entry_header) <= end) {
			struct index_entry *ie = (struct index_entry *)((u8 *)ih + ofs);
			u32 len = le16_to_cpu(ie->length), kl = le16_to_cpu(ie->key_length);
			int c;
			if (len < sizeof(struct index_entry_header) || ofs + len > end)
				return false;
			if (ie->flags & INDEX_ENTRY_END) {
				next = ngf_child(f, ie);
				break;
			}
			if (kl > len - sizeof(struct index_entry_header))
				return false;
			c = ntfs_collate(f->vol, dv->cr, &want->key, klen, &ie->key, kl);
			if (c == -EINVAL)
				return true;	/* cannot judge: taken as reachable */
			if (c == 0)
				return ie->data.dir.indexed_file == want->data.dir.indexed_file;
			if (c < 0) {
				next = ngf_child(f, ie);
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
	u32 used = le32_to_cpu(m->bytes_in_use), ofs = le16_to_cpu(m->attrs_offset), ibs = 0, blen = 0;
	struct attr_record *alloc = NULL, *bmp = NULL;
	struct ngf_dirv *dv;
	struct runlist_element *rl;
	u8 *bits = NULL, *bbuf = NULL;
	size_t cnt = 0;
	u64 size, bn;
	dv = kzalloc(sizeof(*dv), GFP_KERNEL);
	if (!dv)
		return NULL;
	while (ofs <= used && used - ofs >= 8) {
		struct attr_record *a = (struct attr_record *)((u8 *)m + ofs);
		u32 alen = le32_to_cpu(a->length);
		if (a->type == AT_END || alen < 24 || (alen & 7) || alen > used - ofs)
			break;
		if (a->type == AT_ATTRIBUTE_LIST)
			goto fail;
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			struct index_root *ir = (struct index_root *)((u8 *)a + le16_to_cpu(a->data.resident.value_offset));
			u32 vlen = le32_to_cpu(a->data.resident.value_length);
			if (vlen < sizeof(*ir) || le16_to_cpu(a->data.resident.value_offset) + vlen > alen)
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
		ofs += alen;
	}
	if (!dv->root || dv->cr != COLLATION_FILE_NAME)
		goto fail;
	if (!alloc)
		return dv;		/* the root holds the whole index */
	if (!bmp || ibs < 512 || ibs > 65536 || (ibs & (ibs - 1)))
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
		if (!ntfs_is_indx_record(((struct index_block *)b)->magic) || post_read_mst_fixup((struct ntfs_record *)b, ibs)) {
			kvfree(b);	/* a lost block: reported by ngf_dir; it holds no names */
			continue;
		}
		dv->blk[bn] = b;
	}
	kvfree(rl);
	kfree(bbuf);
	return dv;
fail:
	kfree(bbuf);
	ngf_dir_free(dv);
	return NULL;
}

/* A directory whose index is not walked: counted, and its children are not judged as orphans. */
static void ngf_skip(struct ngf *f, u64 dir)
{
	f->r->dirs_skipped++;
	if (f->skipped && dir < f->nrec)
		sbit(f->skipped, dir);
}

/* Checks the $I30 index of directory @dir (record @m, fixups applied). */
static void ngf_dir(struct ngf *f, u64 dir, struct mft_record *m)
{
	struct ntfs_volume *vol = f->vol;
	u32 used = le32_to_cpu(m->bytes_in_use), ofs = le16_to_cpu(m->attrs_offset);
	u32 ibs = 0, blen = 0;
	int rerr;
	struct attr_record *alloc = NULL, *bmp = NULL;
	u8 *bits = NULL;
	bool alist = false;
	/* Pass 1 validated this record; the length test only keeps a bug elsewhere from looping. */
	while (ofs <= used && used - ofs >= 8) {
		struct attr_record *a = (struct attr_record *)((u8 *)m + ofs);
		u32 alen = le32_to_cpu(a->length);
		if (a->type == AT_END || alen < 24 || (alen & 7) || alen > used - ofs)
			break;
		if (a->type == AT_ATTRIBUTE_LIST)
			alist = true;
		if (a->name_length == 4 && a->type == AT_INDEX_ROOT && !a->non_resident) {
			struct index_root *ir = (struct index_root *)((u8 *)a + le16_to_cpu(a->data.resident.value_offset));
			u32 vlen = le32_to_cpu(a->data.resident.value_length);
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
		ofs += alen;
	}
	if (alist && (!alloc || !bmp)) {
		/* With an attribute list the allocation or its bitmap may live in an extension record. */
		ngf_skip(f, dir);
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
		if (le64_to_cpu(alloc->data.non_resident.highest_vcn) + 1 < (s64)(asize >> vol->cluster_size_bits)) {
			/* The allocation continues in extension records: its blocks are not walked here. */
			ngf_skip(f, dir);
			return;
		}
		/* Only blocks whose bit is set in the index $BITMAP are in use; freed blocks keep stale entries. */
		if (!bmp) {
			ngf_fatal(f, "directory %llu: $INDEX_ALLOCATION without $BITMAP", dir);
			return;
		}
		if (!bmp->non_resident) {
			bits = (u8 *)bmp + le16_to_cpu(bmp->data.resident.value_offset);
			blen = le32_to_cpu(bmp->data.resident.value_length);
		} else {
			struct runlist_element *brl;
			u64 bsz = le64_to_cpu(bmp->data.non_resident.data_size);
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
				ngf_lost_iblock(f, dir, pos);
				continue;
			}
			if (post_read_mst_fixup((struct ntfs_record *)ib, ibs)) {
				ngf_fatal(f, "directory %llu: index block at %llu has bad fixups", dir, pos);
				ngf_lost_iblock(f, dir, pos);
				continue;
			}
			ngf_entries(f, dir, &ib->index, ibs - offsetof(struct index_block, index));
		}
		kvfree(rl);
		if (bmp->non_resident)
			kfree(bits);
	}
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
 * removed from that block (written through the core).  A copy in the index root or in a node entry is left (not repaired,
 * still not damage).
 */
static int ngf_scan_remove(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, u32 h, s64 skip);

static void ngf_drop_dup(struct ngf *f, struct ngf_dup *d)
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
	int err = -ENOENT, done = 0;
	/* The key: the record's $FILE_NAME in this directory with this hash. */
	vi = ntfs_iget(vol->sb, MREF_LE(d->mref));
	if (IS_ERR(vi))
		goto out;
	ni = NTFS_I(vi);
	mutex_lock(&ni->mrec_lock);
	ctx = ntfs_attr_get_search_ctx(ni, NULL);
	while (ctx && !ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
		struct file_name_attr *fn = (struct file_name_attr *)((u8 *)ctx->attr +
						le16_to_cpu(ctx->attr->data.resident.value_offset));
		u32 l = sizeof(*fn) + 2u * fn->file_name_length;
		if (ctx->attr->non_resident || l > le32_to_cpu(ctx->attr->data.resident.value_length) ||
		    MREF_LE(fn->parent_directory) != d->dir || ngf_fnhash(fn) != d->h)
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
	if (icx && !ntfs_index_lookup(key, klen, icx) && icx->entry->data.dir.indexed_file == d->mref)
		reach = icx->is_in_root ? -1 : (s64)le64_to_cpu(icx->ib->index_block_vcn);
	if (icx)
		ntfs_index_ctx_put(icx);
	if (reach != -2) {
		err = ngf_scan_remove(dvi, dni, d->mref, d->h, reach);
		done = err != 0;
		if (err > 0)
			err = 0;
	}
	mutex_unlock(&dni->mrec_lock);
out:
	if (dvi)
		iput(dvi);
	kfree(key);
	if (done && !err) {
		r->dropped_dups++;
		printk(KERN_WARNING "CHECK (repair): directory %llu: the copy of record %llu's name a lookup does not reach removed\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
	} else if (done) {
		r->repair_errors++;
	} else {
		printk(KERN_WARNING "CHECK (repair): directory %llu: duplicate name of record %llu left (in the root or a node)\n",
		       d->dir, (unsigned long long)MREF_LE(d->mref));
	}
}

/*
 * Removes from directory @dni (locked) the first leaf entry, in a block marked in use other than the block at VCN @skip,
 * that names @mref with a key of hash @h; written through the core.  1 removed, 0 none found, -EIO.
 */
static int ngf_scan_remove(struct inode *dvi, struct ntfs_inode *dni, __le64 mref, u32 h, s64 skip)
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
		    post_read_mst_fixup((struct ntfs_record *)ib, ibs))
			continue;
		if ((s64)le64_to_cpu(ib->index_block_vcn) == skip)
			continue;
		ofs = le32_to_cpu(ih->entries_offset);
		end = le32_to_cpu(ih->index_length);
		if (end > ibs - offsetof(struct index_block, index) || ofs > end)
			continue;
		while (ofs + sizeof(struct index_entry_header) <= end) {
			struct index_entry *ie = (struct index_entry *)((u8 *)ih + ofs);
			u32 len = le16_to_cpu(ie->length), kl = le16_to_cpu(ie->key_length);
			if (len < sizeof(struct index_entry_header) || ofs + len > end || (ie->flags & INDEX_ENTRY_END))
				break;
			if (!(ie->flags & INDEX_ENTRY_NODE) && ie->data.dir.indexed_file == mref &&
			    kl >= sizeof(struct file_name_attr) && kl <= len - sizeof(struct index_entry_header) &&
			    kl >= sizeof(struct file_name_attr) + 2u * ie->key.file_name.file_name_length &&
			    ngf_fnhash(&ie->key.file_name) == h) {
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
		r->repair_errors++;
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
		printk(KERN_ERR "CHECK (repair): directory %llu: the lost index block at %llu could not be written again (%lld)\n",
		       dir, pos, (long long)done);
		r->repair_errors++;
		return;
	}
	r->replaced_iblocks++;
	printk(KERN_WARNING "CHECK (repair): directory %llu: lost index block at %llu written again as an empty leaf\n", dir, pos);
}

static void ngf_drop_stale(struct ngf *f)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	unsigned int i;
	if (!NGC_FSCK_REPAIRABLE(r) || f->stale_lost || f->nstale != r->stale_entries || f->orph_lost || f->norph != r->orphans ||
	    f->lostib_lost || f->nlostib != r->lost_iblocks)
		return;
	for (i = 0; i < f->nlostib && !r->repair_errors; i++)
		ngf_replace_iblock(f, f->lostib[i][0], f->lostib[i][1]);
	for (i = 0; i < f->nstale && !r->repair_errors; i++) {
		struct ngf_stale *s = f->stale[i];
		struct inode *vi = ntfs_iget(vol->sb, s->dir);
		struct ntfs_inode *ni;
		struct ntfs_index_context *icx;
		int err;
		if (IS_ERR(vi)) {
			r->repair_errors++;
			break;
		}
		ni = NTFS_I(vi);
		mutex_lock(&ni->mrec_lock);
		icx = ntfs_index_ctx_get(ni, I30, 4);
		err = icx ? 0 : -ENOMEM;
		while (!err) {
			err = ntfs_index_lookup(s->key, s->keylen, icx);
			if (err)
				break;
			if (icx->entry->data.dir.indexed_file != s->mref) {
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
		if (err == -ENOENT || err == -ESTALE) {
			/* Not where a lookup goes (out of key order, or a block no node points to): found by scanning the blocks. */
			int rm = ngf_scan_remove(vi, ni, s->mref, ngf_fnhash((struct file_name_attr *)s->key), -1);
			err = rm > 0 ? 0 : rm < 0 ? rm : err;
		}
		mutex_unlock(&ni->mrec_lock);
		iput(vi);
		if (err) {
			printk(KERN_ERR "CHECK (repair): directory %llu: the entry naming record %llu could not be removed (%d)\n",
			       s->dir, (unsigned long long)MREF_LE(s->mref), err);
			r->repair_errors++;
			break;
		}
		r->dropped_entries++;
		if (r->dropped_entries <= NGF_MAX_REPORT)
			printk(KERN_WARNING "CHECK (repair): directory %llu: stale entry naming record %llu removed\n",
			       s->dir, (unsigned long long)MREF_LE(s->mref));
	}
	for (i = 0; i < f->norph && !r->repair_errors; i++)
		ngf_reconnect(f, f->orph[i]);
	/*
	 * Last, the copies a lookup does not reach (duplicate names, unreachable entries): every record they name is reachable by
	 * now (it was, or it was just entered again), so ngf_drop_dup finds the copy to keep.
	 */
	for (i = 0; i < f->ndups && !r->repair_errors; i++)
		ngf_drop_dup(f, &f->dups[i]);
}

/*
 * Enters orphan @no in the directories its $FILE_NAMEs name, under those names (what the record itself says: the state
 * before a rename whose record did not reach the disk, the state after one whose record did).  Every name must go in: the
 * parent must be a directory in use with the sequence number the name gives, and no entry with an equal key may be there
 * (another file under that name: then nothing is decided for it and the repair counts as failed).
 */
static void ngf_reconnect(struct ngf *f, u64 no)
{
	struct ntfs_volume *vol = f->vol;
	struct ngc_fsck_res *r = f->r;
	struct inode *vi = ntfs_iget(vol->sb, no);
	struct ntfs_inode *ni;
	struct ntfs_attr_search_ctx *ctx;
	u8 *names = NULL;
	u32 nlen[2], nn = 0, k;
	u64 mref;
	int err = 0;
	if (IS_ERR(vi)) {
		r->repair_errors++;
		return;
	}
	ni = NTFS_I(vi);
	mref = MK_MREF(no, ni->seq_no);
	/* Copy the names out first: the record is not held while the directories are changed. */
	names = kmalloc(2 * sizeof(struct file_name_attr) + 4 * 255 + 16, GFP_KERNEL);
	mutex_lock(&ni->mrec_lock);
	ctx = names ? ntfs_attr_get_search_ctx(ni, NULL) : NULL;
	if (!ctx) {
		err = -ENOMEM;
	} else {
		u32 used = 0;
		while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
			struct file_name_attr *fn = (struct file_name_attr *)((u8 *)ctx->attr +
							le16_to_cpu(ctx->attr->data.resident.value_offset));
			u32 l = sizeof(*fn) + 2u * fn->file_name_length;
			if (nn == 2 || ctx->attr->non_resident || l > le32_to_cpu(ctx->attr->data.resident.value_length)) {
				err = -EINVAL;	/* the check judged only records with at most two resident names */
				break;
			}
			memcpy(names + used, fn, l);
			nlen[nn++] = l;
			used += (l + 7) & ~7u;
		}
		ntfs_attr_put_search_ctx(ctx);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!err && !nn)
		err = -ENOENT;
	if (!err) {
		/*
		 * Its directory is gone (created with it, never on the disk), or one of its names is taken there (while it was
		 * named by nothing, another system made a file of that name): the caller moves it into a found directory.
		 */
		u32 dead = 0, taken = 0;
		for (k = 0; k < nn; k++) {
			struct file_name_attr *fn = (struct file_name_attr *)(names + (k ? ((nlen[0] + 7) & ~7u) : 0));
			u64 p = MREF_LE(fn->parent_directory);
			struct inode *pvi;
			struct ntfs_index_context *icx;
			if (p >= f->nrec || !f->seq[p] || !tbit(f->isdir, p) ||
			    (MSEQNO_LE(fn->parent_directory) && MSEQNO_LE(fn->parent_directory) != f->seq[p])) {
				dead++;
				continue;
			}
			pvi = ntfs_iget(vol->sb, p);
			if (IS_ERR(pvi))
				continue;	/* the add below reports it */
			mutex_lock(&NTFS_I(pvi)->mrec_lock);
			icx = ntfs_index_ctx_get(NTFS_I(pvi), I30, 4);
			if (icx && !ntfs_index_lookup(fn, nlen[k], icx))
				taken++;
			if (icx)
				ntfs_index_ctx_put(icx);
			mutex_unlock(&NTFS_I(pvi)->mrec_lock);
			iput(pvi);
		}
		if ((dead || taken) && r->nhomeless >= NGC_FSCK_MAX_HOMELESS) {
			err = -ENOSPC;
		} else if (dead || taken) {
			r->homeless[r->nhomeless++] = no;
			kfree(names);
			printk(KERN_WARNING "CHECK (repair): record %llu: %s (moved to a found directory)\n", no,
			       taken ? "its name is taken by another file" : "its directory is not in use");
			return;
		}
	}
	for (k = 0; !err && k < nn; k++) {
		struct file_name_attr *fn = (struct file_name_attr *)(names + (k ? ((nlen[0] + 7) & ~7u) : 0));
		u64 p = MREF_LE(fn->parent_directory);
		struct inode *pvi;
		struct ntfs_inode *pni;
		pvi = ntfs_iget(vol->sb, p);
		if (IS_ERR(pvi)) {
			err = PTR_ERR(pvi);
			break;
		}
		pni = NTFS_I(pvi);
		mutex_lock(&pni->mrec_lock);
		err = ntfs_index_add_filename(pni, fn, mref);
		mutex_unlock(&pni->mrec_lock);
		iput(pvi);
	}
	kfree(names);
	if (err) {
		printk(KERN_ERR "CHECK (repair): record %llu could not be entered in its directory again (%d)\n", no, err);
		r->repair_errors++;
		return;
	}
	r->reconnected++;
	if (r->reconnected <= NGF_MAX_REPORT)
		printk(KERN_WARNING "CHECK (repair): record %llu entered again in its directory (%u names)\n", no, nn);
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
	}
	/* The name check (10 bytes per record: 40 MB at the 4M records the check takes) is left out when there is no memory. */
	f.fnh = kvmalloc((size_t)f.nrec * 2 * sizeof(u32), GFP_KERNEL);
	f.fnn = kvmalloc((size_t)f.nrec, GFP_KERNEL);
	f.named = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	f.fnp = kvmalloc((size_t)f.nrec * 2 * sizeof(u32), GFP_KERNEL);
	f.skipped = kvmalloc((size_t)(f.nrec + 7) / 8, GFP_KERNEL);
	if (!f.fnh || !f.fnn || !f.named || !f.fnp || !f.skipped) {
		kvfree(f.fnh);
		kvfree(f.fnn);
		kvfree(f.named);
		kvfree(f.fnp);
		kvfree(f.skipped);
		f.fnh = NULL;
		f.fnp = NULL;
		f.fnn = f.named = f.skipped = NULL;
	} else {
		memset(f.fnn, 0, (size_t)f.nrec);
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
					/* The whole index, for the lookup check of each entry (only with the name checks). */
					f.dv = f.fnh ? ngf_dir_load(&f, m) : NULL;
					ngf_dir(&f, no, m);
					ngf_dent_done(&f, no);
					ngf_dir_free(f.dv);
					f.dv = NULL;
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
	if (!err && f.fnh && r->fatal <= 1000) {
		for (i = FILE_first_user; i < f.nrec; i++) {
			if (!f.seq[i] || !tbit(f.ok, i) || f.fnn[i] == 0 || tbit(f.named, i))
				continue;
			/* A name in a directory whose index was not walked (skipped, or its record not valid) may be there: not judged. */
			if (f.fnn[i] != 3) {
				u32 k, unwalked = 0;
				for (k = 0; k < f.fnn[i]; k++) {
					u32 p = f.fnp[2 * i + k];
					if (tbit(f.skipped, p) || (f.seq[p] && tbit(f.isdir, p) && !tbit(f.ok, p)))
						unwalked++;
				}
				if (unwalked)
					continue;
			}
			if (f.fnn[i] == 3 && r->dirs_skipped)
				continue;
			if (f.fnn[i] == 3) {
				/* More than two names, or names in extension records: not entered again by the repair. */
				ngf_fatal(&f, "record %llu: in use, named by no directory entry (names not checked)", i);
				continue;
			}
			ngf_fatal(&f, "record %llu: in use, named by no directory entry", i);
			r->orphans++;
			if (!(fix & NGC_FSCK_DROP_STALE))
				continue;
			if (!f.orph || f.norph >= NGF_MAX_STALE)
				f.orph_lost = true;
			else
				f.orph[f.norph++] = i;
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
	kvfree(f.dent);
	kvfree(f.fnh);
	kvfree(f.fnn);
	kvfree(f.named);
	kvfree(f.fnp);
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

int ngc_fsck_rehome(struct ntfs_volume *vol, unsigned long long no, unsigned long long dir, unsigned short dir_seq)
{
	struct inode *vi = ntfs_iget(vol->sb, no), *dvi;
	struct ntfs_inode *ni, *dni;
	struct ntfs_attr_search_ctx *ctx;
	u8 *names;
	u32 nlen[2], nn = 0, used = 0, k;
	u64 mref;
	int err = 0;
	if (IS_ERR(vi))
		return PTR_ERR(vi);
	ni = NTFS_I(vi);
	mref = MK_MREF(no, ni->seq_no);
	names = kmalloc(2 * sizeof(struct file_name_attr) + 4 * 255 + 16, GFP_KERNEL);
	mutex_lock(&ni->mrec_lock);
	ctx = names ? ntfs_attr_get_search_ctx(ni, NULL) : NULL;
	if (!ctx) {
		err = -ENOMEM;
	} else {
		/* The record's names now say @dir: changed in place in the record (resident, same size), copied for the index. */
		while (!ntfs_attr_lookup(AT_FILE_NAME, NULL, 0, 0, 0, NULL, 0, ctx)) {
			struct file_name_attr *fn = (struct file_name_attr *)((u8 *)ctx->attr +
							le16_to_cpu(ctx->attr->data.resident.value_offset));
			u32 l = sizeof(*fn) + 2u * fn->file_name_length;
			if (nn == 2 || ctx->attr->non_resident || l > le32_to_cpu(ctx->attr->data.resident.value_length)) {
				err = -EINVAL;
				break;
			}
			fn->parent_directory = MK_LE_MREF(dir, dir_seq);
			mark_mft_record_dirty(ctx->ntfs_ino);
			memcpy(names + used, fn, l);
			nlen[nn++] = l;
			used += (l + 7) & ~7u;
		}
		ntfs_attr_put_search_ctx(ctx);
	}
	mutex_unlock(&ni->mrec_lock);
	iput(vi);
	if (!err && !nn)
		err = -ENOENT;
	if (err) {
		kfree(names);
		return err;
	}
	dvi = ntfs_iget(vol->sb, dir);
	if (IS_ERR(dvi)) {
		kfree(names);
		return PTR_ERR(dvi);
	}
	dni = NTFS_I(dvi);
	mutex_lock(&dni->mrec_lock);
	for (k = 0, used = 0; !err && k < nn; k++) {
		err = ntfs_index_add_filename(dni, (struct file_name_attr *)(names + used), mref);
		used += (nlen[k] + 7) & ~7u;
	}
	mutex_unlock(&dni->mrec_lock);
	iput(dvi);
	kfree(names);
	if (!err)
		printk(KERN_WARNING "CHECK (repair): record %llu moved into directory %llu\n", no, dir);
	return err;
}
