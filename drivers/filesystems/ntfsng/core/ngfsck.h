/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ngfsck.h - the fast mount-time consistency check (ngfsck.c). */
#ifndef NGFSCK_H
#define NGFSCK_H

struct ngc_fsck_res {
	unsigned long long records, inuse, dirs, ientries, clusters, leaked_clusters;
	unsigned int fatal, leaks, dirs_skipped, clusters_skipped, ms;
	unsigned int leaked_records;	/* records marked in $MFT:$BITMAP that are not in use (also counted in leaks) */
	unsigned int pass_ms[3];	/* time of each pass: sequence numbers, records, directory indexes */
	unsigned int fixed_records, repair_errors, repair_refused;
	unsigned long long fixed_clusters;
	unsigned long long ext_records, reparse, sys_clusters, log_clusters, index_clusters;
	/*
	 * Unmarked: an in-use record whose $MFT:$BITMAP bit is clear, a cluster referenced (once) by an in-use record and free
	 * in $Bitmap.  Either can be handed out again; the repair sets the bit, which loses nothing.  Counted here instead of
	 * as damage only when the caller asked for it (NGC_FSCK_MARKS, NGC_FSCK_DEFER_MARKS).
	 */
	unsigned int unmarked_records, marked_records;
	unsigned long long unmarked_clusters, marked_clusters;
	/*
	 * Stale names: a directory index entry that names a record that does not exist, that was read and is not in use, that is
	 * in use with another sequence number, or that is in use and has no such name (no $FILE_NAME with this directory and
	 * this name).  Orphans: a file record in use that no directory entry names.  Both are counted in @fatal as well;
	 * @dropped_entries stale names were removed and @reconnected orphans were entered again in the directory their own
	 * $FILE_NAME names (NGC_FSCK_DROP_STALE).
	 */
	unsigned int stale_entries, dropped_entries, orphans, reconnected;
	unsigned int missing_names;	/* names (of records that keep other names) whose entry is missing; their records are in @orphans */
	/*
	 * Lost index blocks: a block marked in use in a directory's index bitmap whose contents are not a valid index block (it
	 * never reached the disk: a split cut short).  Counted in @fatal; @replaced_iblocks were written again as empty leaf
	 * blocks (NGC_FSCK_DROP_STALE): the names they held show as orphans and are entered again from the records.
	 */
	unsigned int lost_iblocks, replaced_iblocks;
	/*
	 * Orphans that cannot go back under their own names: their directory is not a directory in use (created in the same pass,
	 * its record did not reach the disk), or the name is taken there by another file: not entered again by
	 * NGC_FSCK_DROP_STALE but listed here for the caller to move into a found directory (ngc_fsck_rehome).  At most
	 * NGC_FSCK_MAX_HOMELESS per run: the others are counted in @homeless_more and left as they are (not a failure) for the next
	 * run, which lists them once these are moved.
	 */
	/*
	 * Duplicate names: one name of one record in two entries of a directory (one of them out of key order: a split whose
	 * old block was not trimmed).  Not damage (a lookup finds the record either way) and not counted in @fatal;
	 * @dropped_dups copies that a lookup does not reach were removed (NGC_FSCK_DROP_STALE).
	 */
	unsigned int dup_entries, dropped_dups;
	/*
	 * A node split cut short (the ordered in-place pass of a node split, its last group not written): the parent points at
	 * the new node, and the old node still holds the separator and the moved node entries, with the same subtrees as the new
	 * node.  Not damage, not counted in @fatal; @trimmed_nodes were trimmed (NGC_FSCK_DROP_STALE) as the pass would have.
	 */
	unsigned int half_splits, trimmed_nodes;
	/*
	 * Unmarked index blocks: a block a node entry points at (on the path of a lookup), an index block of that place (INDX
	 * magic, good fixups, its own VCN), whose bit in the directory's index $BITMAP is clear: the bitmap lives in the
	 * directory record, which a cut can lose while the node blocks that point at the new block were kept.  Its entries are
	 * judged as those of any block in use.  Not damage, not counted in @fatal; @marked_iblocks were marked in use
	 * (NGC_FSCK_DROP_STALE) before anything else is repaired: an index write must not allocate it again.
	 */
	unsigned int unmarked_iblocks, marked_iblocks;
	/*
	 * Subtrees outside the allocation: a node entry of an index block (on the path of a lookup) whose subtree VCN lies at or
	 * past the end of the directory's $INDEX_ALLOCATION.  The pass that allocated that block extended the allocation in the
	 * directory record; a cut that kept the node block and lost the record leaves the entry pointing past the end, and a
	 * lookup that descends there fails.  Counted in @fatal (a lookup fails); @cut_outside node blocks were rewritten
	 * (NGC_FSCK_DROP_STALE) without those subtrees: an entry whose subtree is outside goes (the end entry takes the subtree of
	 * the entry before it, which goes instead), and every name that goes with them and names a record in use by that name is
	 * entered again at once.  The names the lost blocks held are orphans, entered again from their records.
	 */
	unsigned int outside_subtrees, cut_outside;
	/*
	 * Stale pointers (counted in @outside_subtrees too): an index block two node entries name, a leaf whose keys all lie in
	 * the range of one of them and none in the other's (a split or a merge half done, a block freed and used again): the other
	 * is stale.  @two_parent_cut such entries were cut out as subtrees outside are (the block stays where its keys belong); an
	 * end entry that is its node's only entry goes with that node (the entry naming the node goes, the empty node is freed).
	 * The directory's names are judged in the next run.  Two parents that the keys do not decide stay damage (rebuild_dirs).
	 */
	unsigned int two_parent_stale, two_parent_cut;
	/*
	 * Empty leaves: an index block a node entry points at (on the path of a lookup) that is a leaf with no entry.  Valid for a
	 * lookup, but an enumeration that meets one stops, and other checkers count it as an error.  Not counted in @fatal; the
	 * repair (NGC_FSCK_DROP_STALE, at every mount that finds one) cuts the node entry that points at it as for a subtree
	 * outside the allocation and frees the block: @dropped_leaves.
	 */
	unsigned int empty_leaves, dropped_leaves;
	/*
	 * Directories whose index STRUCTURE is damaged in a way no exact repair covers (a block two node entries point at, an
	 * index header or entry out of bounds, index attributes whose sizes do not agree, an index block that cannot be read):
	 * @rebuild_dirs directories, @rebuild_fatal findings (counted in @fatal).  NGC_FSCK_DROP_STALE rebuilds their indexes from
	 * the file records (every $FILE_NAME naming the directory) and does nothing else in that run: @rebuilt directories; the
	 * caller checks again.  A name another file already holds: the record goes into @homeless.
	 */
	unsigned int rebuild_dirs, rebuild_fatal, rebuilt;
	/*
	 * Attribute lists that do not match their records: a base record's $ATTRIBUTE_LIST whose entries are not exactly the
	 * attributes of the base record and of the extension records that name it as their base (a cut that kept the records but
	 * not the list's own clusters, or kept a list naming an extension record the cut did not keep).  The core cannot open such
	 * a file.  Counted in @fatal; NGC_FSCK_DROP_STALE writes the list again from the records (resident, in the base record):
	 * @fixed_alists.  @sd_replaced of them named a $SECURITY_DESCRIPTOR no record holds any more (lost with a record): the
	 * file reads with the default descriptor (SYSTEM and Administrators; a directory's is inherited by new children).
	 */
	unsigned int bad_alists, fixed_alists, sd_replaced;
	/*
	 * Orphan extension records: an extension record in use whose base record is not in use or is in use for another file (a
	 * cut kept the extension and lost its base, or the base was freed and used again).  Nothing reaches it.  Counted in @fatal;
	 * NGC_FSCK_DROP_STALE marks it not in use (@freed_exts): its $MFT:$BITMAP bit and its clusters are then leaks the next run
	 * frees.
	 */
	unsigned int orphan_exts, freed_exts;
	/*
	 * Index allocations mapped past their size: a directory whose $INDEX_ALLOCATION extents map clusters past its allocated
	 * size (a growth torn between records: the extension record with the new runs reached the medium, the base record's sizes
	 * and the index's bitmap did not), where cutting is exact (the cluster map checked, no index block past the size in use).
	 * Counted in @fatal; NGC_FSCK_DROP_STALE cuts the mapping back to the size and frees the clusters past it (@cut_pasts).
	 */
	unsigned int past_extents, cut_pasts;
	/*
	 * Index bitmaps that mark blocks at or past the end of their directory's index allocation (an allocation cut short by a
	 * repair whose bitmap is not in the same record, or by a cut): the core never reads those blocks, another system that
	 * enumerates the blocks by the bitmap fails on them.  Not counted in @fatal; NGC_FSCK_DROP_STALE clears those bits
	 * (@cleared_bits directories), at every mount that finds them.
	 */
	unsigned int past_bits, cleared_bits;
	/*
	 * Index bitmaps initialized short: a directory whose non-resident index $BITMAP has an initialized size below its data
	 * size (earlier versions of the driver initialized it only up to the last byte they wrote).  The bytes past the initialized
	 * size read as zero, so nothing the core reads is wrong, but Windows' chkdsk reports such a directory as an error in its
	 * index.  Not counted in @fatal; NGC_FSCK_DROP_STALE writes zeros up to the data size (@inited_bits directories), at every
	 * mount that finds them.
	 */
	unsigned int uninit_bits, inited_bits;
	/*
	 * Nameless records: a directory entry names a base record in use (its sequence number) that holds no $FILE_NAME at all
	 * (the extension record that held its names was lost: the list repair leaves the file without them).  Another system
	 * cannot open such a file or directory.  Counted in @fatal; NGC_FSCK_DROP_STALE adds the entry's key - a whole copy of
	 * the $FILE_NAME - to the record again (@restored_names names).
	 */
	unsigned int nameless, restored_names;
	/*
	 * Extended attributes whose pair is broken: a file with $EA_INFORMATION and no $EA, or $EA and no $EA_INFORMATION (an EA
	 * removal that failed between its two attributes).  Windows' check reports it as damage and its repair deletes both
	 * (measured).  Counted in @fatal.  @bad_eas: what is there is resident in the base record: NGC_FSCK_DROP_STALE removes
	 * it, as Windows does (@fixed_eas), and writes the file's attribute list again if it has one.  @bad_eas_kept:
	 * non-resident or in an extension record, not repaired.
	 */
	unsigned int bad_eas, fixed_eas, bad_eas_kept;
	/*
	 * Reparse points without the reparse flag: a file with a $REPARSE_POINT whose $STANDARD_INFORMATION does not carry
	 * FILE_ATTR_REPARSE_POINT.  Windows' check reports it as damage; after its repair the reparse point is kept and the flag
	 * set (measured).  Counted in @fatal.  @rp_noflag: the $STANDARD_INFORMATION is resident in the base record:
	 * NGC_FSCK_DROP_STALE sets the flag there (@fixed_rpflags); the reparse point and the names are left as they are.
	 * @rp_noflag_kept: no such $STANDARD_INFORMATION, not repaired.
	 */
	unsigned int rp_noflag, fixed_rpflags, rp_noflag_kept;
	/*
	 * Damage that no repair here covers (counted in @fatal), each reported as damage by Windows' check (measured): the
	 * attribute records of a record out of type order or the same attribute twice (@attr_order), a base record in use that
	 * holds no $STANDARD_INFORMATION (@no_stdinfo), a non-resident attribute whose data size is larger than its allocated
	 * size (@size_past_alloc).
	 */
	unsigned int attr_order, no_stdinfo, size_past_alloc;
	/*
	 * Entries that name a record by one of its names but that a lookup does not reach (out of key order, or in a block no node
	 * points to): not names of the record (it may then be an orphan); removed by the same repair as duplicates.
	 */
	unsigned int unreach_entries;
	/*
	 * Unlinked index blocks: a block marked in use in its directory's index $BITMAP, with INDX magic and good fixups, that no
	 * node entry of the root or of a block in use points at (a merge or a removal whose bitmap write did not reach the disk;
	 * Windows' check reports it as an error in the index).  No lookup reads it.  Not counted in @fatal.  When every entry it
	 * holds is a copy of a name a lookup finds elsewhere or a name whose record is entered again (unreach_entries, removed by
	 * the same run), NGC_FSCK_DROP_STALE clears its bit as the run's last step (@freed_iblocks blocks); its clusters stay in
	 * the index allocation.  Otherwise reported and left.
	 */
	unsigned int unlinked_iblocks, freed_iblocks;
#define NGC_FSCK_MAX_HOMELESS 1024
	unsigned long long homeless[NGC_FSCK_MAX_HOMELESS];
	unsigned int nhomeless, homeless_more;
	char why[128];		/* the first fatal finding */
	char rwhy[128];		/* the first repair that failed (counted in @repair_errors): what it was repairing, the error */
	char bwhy[128];		/* the first finding of damage that no repair covers (what keeps the volume read-only) */
};

/* ngc_fsck_ex @fix bits */
#define NGC_FSCK_FIX		1	/* free the leaks and set the bits of what is unmarked (FSCTL check with repair) */
#define NGC_FSCK_MARKS		2	/* set the bits of what is unmarked, leave the leaks */
#define NGC_FSCK_DEFER_MARKS	4	/* count what is unmarked without repairing it and without calling it damage: the caller
					   repairs it once the volume is writable (the mount-time check of the read-only pass) */
#define NGC_FSCK_DROP_STALE	8	/* when every finding that damages the volume is a stale name or an orphan (see
					   stale_entries), remove those index entries and reconnect the orphans; nothing else is
					   repaired in that run (the caller checks again) */

/* The only damage found is stale names and orphans: what NGC_FSCK_DROP_STALE repairs. */
#define NGC_FSCK_NAMES_ONLY(r)	((r)->fatal && (r)->fatal == (r)->stale_entries + (r)->orphans + (r)->lost_iblocks + \
							(r)->outside_subtrees + (r)->rebuild_fatal + (r)->bad_alists + \
							(r)->orphan_exts + (r)->past_extents + (r)->nameless + (r)->bad_eas + \
							(r)->rp_noflag)
/* ... or no damage and duplicate names, node splits cut short or unmarked index blocks (not damage, repaired by the same run). */
#define NGC_FSCK_REPAIRABLE(r)	(NGC_FSCK_NAMES_ONLY(r) || \
				 (!(r)->fatal && ((r)->dup_entries || (r)->unreach_entries || (r)->half_splits || \
						  (r)->unmarked_iblocks || (r)->empty_leaves || (r)->past_bits || \
						  (r)->uninit_bits || (r)->unlinked_iblocks)))

/* 0 when the check ran (r->fatal says whether the volume is damaged); a negative errno if it could not run. */
int ngc_fsck(struct ntfs_volume *vol, struct block_device *b, struct ngc_fsck_res *r);

/*
 * As ngc_fsck, with the @fix bits above (the caller holds the volume lock when anything is repaired).  A repair runs only when
 * no damage was found.  Without NGC_FSCK_MARKS / NGC_FSCK_FIX / NGC_FSCK_DEFER_MARKS what is unmarked is damage.
 */
int ngc_fsck_ex(struct ntfs_volume *vol, struct block_device *b, struct ngc_fsck_res *r, int fix);

/*
 * Moves orphan record @no (listed in homeless[] by a run with NGC_FSCK_DROP_STALE) into directory @dir (record and sequence
 * number): every $FILE_NAME of the record gets @dir as its parent and an entry in @dir, under its own name where that is free
 * there, else under the name plus '.' and the record number (a DOS alias taken there is dropped).  Every name's place is decided
 * before anything is written: a record that cannot move whole is not written at all (-EEXIST no free name, -ENOSPC no room in
 * the record for a longer name, -ESTALE the record changed).  The caller holds the volume lock and commits.
 */
int ngc_fsck_rehome(struct ntfs_volume *vol, unsigned long long no, unsigned long long dir, unsigned short dir_seq);

#endif
