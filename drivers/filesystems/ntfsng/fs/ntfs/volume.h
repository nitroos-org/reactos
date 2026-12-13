/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Defines for volume structures in NTFS Linux kernel driver.
 *
 * Copyright (c) 2001-2006 Anton Altaparmakov
 * Copyright (c) 2002 Richard Russon
 * Copyright (c) 2025 LG Electronics Co., Ltd.
 */

#ifndef _LINUX_NTFS_VOLUME_H
#define _LINUX_NTFS_VOLUME_H

#include <linux/rwsem.h>
#include <linux/sched.h>
#include <linux/wait.h>
#include <linux/uidgid.h>
#include <linux/workqueue.h>
#include <linux/errseq.h>

#include "layout.h"

#define NTFS_VOL_UID	BIT(1)
#define NTFS_VOL_GID	BIT(2)

/*
 * The NTFS in memory super block structure.
 *
 * @sb: Pointer back to the super_block.
 * @nr_blocks: Number of sb->s_blocksize bytes sized blocks on the device.
 * @flags: Miscellaneous flags, see below.
 * @uid: uid that files will be mounted as.
 * @gid: gid that files will be mounted as.
 * @fmask: The mask for file permissions.
 * @dmask: The mask for directory permissions.
 * @mft_zone_multiplier: Initial mft zone multiplier.
 * @on_errors: What to do on filesystem errors.
 * @wb_err: Writeback error tracking.
 * @sector_size: in bytes
 * @sector_size_bits: log2(sector_size)
 * @cluster_size: in bytes
 * @cluster_size_mask: cluster_size - 1
 * @cluster_size_bits: log2(cluster_size)
 * @mft_record_size: in bytes
 * @mft_record_size_mask: mft_record_size - 1
 * @mft_record_size_bits: log2(mft_record_size)
 * @index_record_size: in bytes
 * @index_record_size_mask: index_record_size - 1
 * @index_record_size_bits: log2(index_record_size)
 * @nr_clusters: Volume size in clusters == number of bits in lcn bitmap.
 * @mft_lcn: Cluster location of mft data.
 * @mftmirr_lcn: Cluster location of copy of mft.
 * @serial_no: The volume serial number.
 * @upcase_len: Number of entries in upcase[].
 * @upcase: The upcase table.
 * @attrdef_size: Size of the attribute definition table in bytes.
 * @attrdef: Table of attribute definitions. Obtained from FILE_AttrDef.
 * @mft_data_pos: Mft record number at which to allocate the next mft record.
 * @mft_record_reserve_pos: First record in the in-memory MFT metadata reserve
 *                         (protected by mftbmp_lock).
 * @mft_record_reserve_end: First record beyond the MFT metadata reserve
 *                         (protected by mftbmp_lock).
 * @mft_zone_start: First cluster of the mft zone.
 * @mft_zone_end: First cluster beyond the mft zone.
 * @mft_zone_pos: Current position in the mft zone.
 * @data1_zone_pos: Current position in the first data zone.
 * @data2_zone_pos: Current position in the second data zone.
 * @mft_ino: The VFS inode of $MFT.
 * @mftbmp_ino: Attribute inode for $MFT/$BITMAP.
 * @mftbmp_lock: Lock for serializing accesses to the mft record bitmap.
 * @mftmirr_ino: The VFS inode of $MFTMirr.
 * @mftmirr_size: Size of mft mirror in mft records.
 * @logfile_ino: The VFS inode of LogFile.
 * @lcnbmp_ino: The VFS inode of $Bitmap.
 * @lcnbmp_lock: Lock for serializing accesses to the cluster bitmap
 * @vol_ino: The VFS inode of $Volume.
 * @vol_flags: Volume flags.
 * @major_ver: Ntfs major version of volume.
 * @minor_ver: Ntfs minor version of volume.
 * @volume_label_lock: protects @volume_label.
 * @volume_label: volume label.
 * @root_ino: The VFS inode of the root directory.
 * @secure_ino: The VFS inode of $Secure (NTFS3.0+ only, otherwise NULL).
 * @extend_ino: The VFS inode of $Extend (NTFS3.0+ only, otherwise NULL).
 * @nls_map: NLS (National Language Support) table.
 * @nls_utf8: NLS table for UTF-8.
 * @free_waitq: Wait queue for threads waiting for free clusters or MFT records.
 * @free_clusters: Track the number of free clusters.
 * @free_mft_records: Track the free mft records.
 * @dirty_clusters: Number of clusters that are dirty.
 * @sparse_compression_unit: Size of compression/sparse unit in clusters.
 * @lcn_empty_bits_per_page: Number of empty bits per page in the LCN bitmap.
 * @precalc_work: Work structure for background pre-calculation tasks.
 * @preallocated_size: reallocation size (in bytes).
 */
struct ntfs_volume {
	struct super_block *sb;
	s64 nr_blocks;
	unsigned long flags;
	kuid_t uid;
	kgid_t gid;
	umode_t fmask;
	umode_t dmask;
	u8 mft_zone_multiplier;
	u8 on_errors;
	errseq_t wb_err;
	u16 sector_size;
	u8 sector_size_bits;
	u32 cluster_size;
	u32 cluster_size_mask;
	u8 cluster_size_bits;
	u32 mft_record_size;
	u32 mft_record_size_mask;
	u8 mft_record_size_bits;
	u32 index_record_size;
	u32 index_record_size_mask;
	u8 index_record_size_bits;
	s64 nr_clusters;
	s64 mft_lcn;
	s64 mftmirr_lcn;
	u64 serial_no;
	u32 upcase_len;
	__le16 *upcase;
	s32 attrdef_size;
	struct attr_def *attrdef;
	s64 mft_data_pos;
	s64 mft_record_reserve_pos;
	s64 mft_record_reserve_end;
	s64 mft_zone_start;
	s64 mft_zone_end;
	s64 mft_zone_pos;
	s64 data1_zone_pos;
	s64 data2_zone_pos;
	struct inode *mft_ino;
	struct inode *mftbmp_ino;
	struct rw_semaphore mftbmp_lock;
	struct inode *mftmirr_ino;
	int mftmirr_size;
	struct inode *logfile_ino;
	struct inode *lcnbmp_ino;
	struct rw_semaphore lcnbmp_lock;
	struct mutex volume_label_lock;
	struct inode *vol_ino;
	__le16 vol_flags;
	u8 major_ver;
	u8 minor_ver;
	unsigned char *volume_label;
	struct inode *root_ino;
	struct inode *secure_ino;
	struct inode *extend_ino;
	struct nls_table *nls_map;
	bool nls_utf8;
	wait_queue_head_t free_waitq;
	atomic64_t free_clusters;
	atomic64_t free_mft_records;
	atomic64_t dirty_clusters;
	/*
	 * Clusters kept for the removal of names (ntfs_clusters_avail): only the thread in @reserve_user (set for the time of
	 * a removal, under the volume lock) may take them.
	 */
	s64 delete_reserve;
	void *reserve_user;
	/*
	 * The system boot volume (ngc_set_boot_volume): its boot sector reads the root's index blocks only through the run
	 * list of the first $INDEX_ALLOCATION extent in record 5, so the root keeps that extent as large as it gets there.
	 */
	bool boot_volume;
	/*
	 * Clusters kept for new index blocks of names (ntfs_clusters_avail): only the thread in @index_user (set for the time of
	 * an index split or a growth of an index root that adds a name, under the volume lock) may take them, besides a removal.
	 */
	s64 name_reserve;
	s64 name_used;		/* the part of it index blocks took on a nearly full volume (ntfs_name_reserve_charge) */
	void *index_user;
	u8 sparse_compression_unit;
	unsigned int *lcn_empty_bits_per_page;
	struct work_struct precalc_work;
	loff_t preallocated_size;
	/* The volume was marked dirty on request (FSCTL_MARK_VOLUME_DIRTY): only a mount-time check clears the flag. */
	bool keep_dirty;
};

/*
 * Defined bits for the flags field in the ntfs_volume structure.
 *
 * NV_Errors			Volume has errors, prevent remount rw.
 * NV_ShowSystemFiles		Return system files in ntfs_readdir().
 * NV_CaseSensitive		Treat file names as case sensitive and
 *				create filenames in the POSIX namespace.
 *				Otherwise be case insensitive but still
 *				create file names in POSIX namespace.
 * NV_LogFileEmpty		LogFile journal is empty.
 * NV_UsnJrnlStamped		UsnJrnl has been stamped.
 * NV_ReadOnly			Volume is mounted read-only.
 * NV_Compression		Volume supports compression.
 * NV_FreeClusterKnown		Free cluster count is known and up-to-date.
 * NV_Shutdown			Volume is in shutdown state
 * NV_SysImmutable		Protect system files from deletion.
 * NV_ShowHiddenFiles		Return hidden files in ntfs_readdir().
 * NV_HideDotFiles		Hide names beginning with a dot (".").
 * NV_CheckWindowsNames		Refuse creation/rename of files with
 *				Windows-reserved names (CON, AUX, NUL, COM1,
 *				LPT1, etc.) or invalid characters.
 *
 * NV_Discard			Issue discard/TRIM commands for freed clusters.
 * NV_DisableSparse		Disable creation of sparse regions.
 * NV_NativeSymlinkRel		Translate absolute Windows reparse targets (native_symlink=rel).
 * NV_MftBootstrap		Mount is still assembling $MFT's own runlist.
 */
enum {
	NV_Errors,
	NV_ShowSystemFiles,
	NV_CaseSensitive,
	NV_LogFileEmpty,
	NV_UsnJrnlStamped,
	NV_ReadOnly,
	NV_Compression,
	NV_FreeClusterKnown,
	NV_Shutdown,
	NV_SysImmutable,
	NV_ShowHiddenFiles,
	NV_HideDotFiles,
	NV_CheckWindowsNames,
	NV_Discard,
	NV_DisableSparse,
	NV_NativeSymlinkRel,
	NV_SymlinkNative,
	NV_MftBootstrap,
};

/*
 * Macro tricks to expand the NVolFoo(), NVolSetFoo(), and NVolClearFoo()
 * functions.
 */
#define DEFINE_NVOL_BIT_OPS(flag)					\
static inline int NVol##flag(struct ntfs_volume *vol)		\
{								\
	return test_bit(NV_##flag, &(vol)->flags);		\
}								\
static inline void NVolSet##flag(struct ntfs_volume *vol)	\
{								\
	set_bit(NV_##flag, &(vol)->flags);			\
}								\
static inline void NVolClear##flag(struct ntfs_volume *vol)	\
{								\
	clear_bit(NV_##flag, &(vol)->flags);			\
}

/* Emit the ntfs volume bitops functions. */
DEFINE_NVOL_BIT_OPS(Errors)

/*
 * A step of a multi-step change failed for lack of memory (or an I/O error): the steps done before it are not all rolled back
 * (or the roll back ignores its own errors), so the volume is marked for repair, whether or not the roll back succeeded.
 * Returns @err.
 */
static inline int ntfs_mark_if_failed(struct ntfs_volume *vol, int err)
{
	if (err == -ENOMEM || err == -EIO)
		NVolSetErrors(vol);
	return err;
}

DEFINE_NVOL_BIT_OPS(ShowSystemFiles)
DEFINE_NVOL_BIT_OPS(CaseSensitive)
DEFINE_NVOL_BIT_OPS(LogFileEmpty)
DEFINE_NVOL_BIT_OPS(UsnJrnlStamped)
DEFINE_NVOL_BIT_OPS(ReadOnly)
DEFINE_NVOL_BIT_OPS(Compression)
DEFINE_NVOL_BIT_OPS(FreeClusterKnown)
DEFINE_NVOL_BIT_OPS(Shutdown)
DEFINE_NVOL_BIT_OPS(SysImmutable)
DEFINE_NVOL_BIT_OPS(ShowHiddenFiles)
DEFINE_NVOL_BIT_OPS(HideDotFiles)
DEFINE_NVOL_BIT_OPS(CheckWindowsNames)
DEFINE_NVOL_BIT_OPS(Discard)
DEFINE_NVOL_BIT_OPS(DisableSparse)
DEFINE_NVOL_BIT_OPS(NativeSymlinkRel)
DEFINE_NVOL_BIT_OPS(SymlinkNative)
DEFINE_NVOL_BIT_OPS(MftBootstrap)

/*
 * ntfsng: every free of clusters calls this for each run it frees (under the bitmap lock, which keeps the clusters from being
 * allocated again): data transfers in flight to or from those clusters, outside the volume lock, land before anyone can reuse
 * them.  Only the transfers that touch these clusters are waited for; the others (other files, on other clusters) cannot be
 * affected by the free.
 */
void kshim_resv_note(struct block_device *b, u64 lcn, u64 nr, u64 tag);
u64 kshim_resv_skip(struct block_device *b, u64 lcn, u64 *next);
int kshim_resv_any(struct block_device *b);
void kshim_resv_mark(struct block_device *b, u64 first, u64 nbits, u8 *bits);
unsigned long kshim_watch_count(atomic64_t *v);

static inline void ntfs_drain_clusters_only(struct ntfs_volume *vol, s64 lcn, s64 nr)
{
	if (nr > 0)
		kshim_dio_drain_range(vol->sb->s_bdev, (u64)lcn << vol->cluster_size_bits, (u64)nr << vol->cluster_size_bits);
}

/*
 * The same call notes the free for the allocator: until the journal commit that covers it, these clusters are not handed out
 * again (kshim_resv_note).  The tag is the number the free-cluster count's watch reaches when the caller raises the count
 * right after (ntfs_inc_free_clusters), which is what the journal's aux_done is compared with.  The allocator's own undo of a
 * failed allocation uses ntfs_drain_clusters_only: those clusters were free in the committed state and still are.
 */
static inline void ntfs_drain_clusters(struct ntfs_volume *vol, s64 lcn, s64 nr)
{
	ntfs_drain_clusters_only(vol, lcn, nr);
	if (nr > 0)
		kshim_resv_note(vol->sb->s_bdev, (u64)lcn, (u64)nr, (u64)kshim_watch_count(&vol->free_clusters) + 1);
}

static inline void ntfs_name_reserve_rearm(struct ntfs_volume *vol);

static inline void ntfs_inc_free_clusters(struct ntfs_volume *vol, s64 nr)
{
	if (!NVolFreeClusterKnown(vol))
		wait_event(vol->free_waitq, NVolFreeClusterKnown(vol));
	atomic64_add(nr, &vol->free_clusters);
	ntfs_name_reserve_rearm(vol);
}

static inline void ntfs_dec_free_clusters(struct ntfs_volume *vol, s64 nr)
{
	if (!NVolFreeClusterKnown(vol))
		wait_event(vol->free_waitq, NVolFreeClusterKnown(vol));
	atomic64_sub(nr, &vol->free_clusters);
}

/*
 * The delete reserve.  Removing a name can need a new index block: the entry that moves up into an index node in place of the
 * removed one (its successor) can be longer than it, and a full node then splits.  A delete is done at the last close, after
 * the caller was told it succeeded, so it must not fail for want of space: every other allocation leaves these clusters
 * free.  A few blocks per level of a deep index, and an MFT extension when the directory's record overflows.
 */
#define NTFS_DELETE_RESERVE_BYTES (256 * 1024)
#define NTFS_DELETE_RESERVE_MIN 16	/* clusters */

static inline s64 ntfs_delete_reserve_size(struct ntfs_volume *vol)
{
	s64 r = max_t(s64, NTFS_DELETE_RESERVE_MIN, NTFS_DELETE_RESERVE_BYTES >> vol->cluster_size_bits);

	return min_t(s64, r, vol->nr_clusters / 64);
}

/*
 * The name reserve.  Adding a name to a full index node needs a new index block (a split, or the index root moved out of the
 * record), on a full volume as well: a file deleted and another created there, under the same name or another, must find that
 * block.  On Windows such creates succeed with no free space reported (orameas11 W09), so some clusters are kept from file data
 * there too (how Windows keeps them: VERIFY ON ORACLE).  The same size as the delete reserve; the two are separate, so that
 * creates never take what a delete at the last close needs.
 *
 * A block taken while the clusters other allocations may use are fewer than the reserve is charged to the reserve
 * (@name_used): otherwise the block would take the cluster the delete just gave back, and the new file's data, which needs
 * that cluster, would fail instead.  Once those clusters are at least the reserve again, the charge is dropped (the reserve
 * is whole again).
 */
static inline s64 ntfs_name_reserve_size(struct ntfs_volume *vol)
{
	return ntfs_delete_reserve_size(vol);
}

/* What is left of the name reserve. */
static inline s64 ntfs_name_reserve_left(struct ntfs_volume *vol)
{
	return max_t(s64, READ_ONCE(vol->name_reserve) - READ_ONCE(vol->name_used), 0);
}

/*
 * Clusters a new file's record leaves free above the delete reserve when it grows $MFT: half the delete reserve, room for the
 * directory index growth of creates that reuse records freed by deletes (ntfs_mft_data_extend_allocation_nolock).
 */
static inline s64 ntfs_create_slack(struct ntfs_volume *vol)
{
	return READ_ONCE(vol->delete_reserve) / 2;
}

/*
 * Clusters the calling thread must leave free: the delete and what is left of the name reserve; only the delete reserve while
 * it grows an index to add a name (ntfs_index_reserve_begin); none while it is removing a name (ntfs_reserve_begin).
 */
static inline s64 ntfs_clusters_reserved(struct ntfs_volume *vol)
{
	void *me = ngos_current_thread();

	if (READ_ONCE(vol->reserve_user) == me)
		return 0;
	if (READ_ONCE(vol->index_user) == me)
		return READ_ONCE(vol->delete_reserve);
	return READ_ONCE(vol->delete_reserve) + ntfs_name_reserve_left(vol);
}

/* The allocator took @nr clusters (the free count is already lower): charge them to the name reserve, see above. */
static inline void ntfs_name_reserve_charge(struct ntfs_volume *vol, s64 nr)
{
	void *me = ngos_current_thread();
	s64 others;

	if (READ_ONCE(vol->index_user) != me || READ_ONCE(vol->reserve_user) == me)
		return;
	/* what the other allocations may take, as before this one */
	others = atomic64_read(&vol->free_clusters) + nr - atomic64_read(&vol->dirty_clusters) -
		 READ_ONCE(vol->delete_reserve) - ntfs_name_reserve_left(vol);
	if (others >= READ_ONCE(vol->name_reserve))
		WRITE_ONCE(vol->name_used, 0);
	else
		WRITE_ONCE(vol->name_used, min_t(s64, READ_ONCE(vol->name_used) + nr, READ_ONCE(vol->name_reserve)));
}

/*
 * Clusters came back (a free, or delayed allocations released): once the clusters other allocations may take are at least
 * the reserve again, the reserve is whole again, as ntfs_name_reserve_charge decides on an allocation.  Without this a reserve
 * spent while the volume filled stayed spent until an index grew on a volume that was no longer full.
 */
static inline void ntfs_name_reserve_rearm(struct ntfs_volume *vol)
{
	if (!READ_ONCE(vol->name_used))
		return;
	if (atomic64_read(&vol->free_clusters) - atomic64_read(&vol->dirty_clusters) - READ_ONCE(vol->delete_reserve) -
	    ntfs_name_reserve_left(vol) >= READ_ONCE(vol->name_reserve))
		WRITE_ONCE(vol->name_used, 0);
}

/*
 * At a mount the reserve starts whole, while the volume may already be full (filled before, by this driver or by another
 * system): the free clusters then do not cover the delete reserve and the name reserve, and every allocation for file data was
 * refused until frees had given back the whole missing part, where main refuses none (the root row: 27, and 4 with the $MFT
 * slack, of 500 creates refused).  So the part the free clusters do not cover counts as taken (@name_used), as if index blocks
 * had taken it while the volume filled; it is made whole again as any taken part is (ntfs_name_reserve_rearm).  Nothing promised
 * to delayed allocations and nothing of the delete reserve is counted as room.  Once the free count is known
 * (get_nr_free_clusters) and once the reserve is set (ngc_mount_pass), whichever comes last does it.
 */
static inline void ntfs_name_reserve_settle(struct ntfs_volume *vol)
{
	s64 room;

	if (!NVolFreeClusterKnown(vol) || !READ_ONCE(vol->name_reserve))
		return;
	room = atomic64_read(&vol->free_clusters) - atomic64_read(&vol->dirty_clusters) - READ_ONCE(vol->delete_reserve);
	if (room < ntfs_name_reserve_left(vol))
		WRITE_ONCE(vol->name_used, READ_ONCE(vol->name_reserve) - max_t(s64, room, 0));
}

/* Free clusters an allocation by the calling thread may take: not promised to delayed allocations, not reserved. */
static inline s64 ntfs_clusters_avail(struct ntfs_volume *vol)
{
	return atomic64_read(&vol->free_clusters) - atomic64_read(&vol->dirty_clusters) - ntfs_clusters_reserved(vol);
}

/* Under the volume lock, for the time of a removal of a name: the calling thread may use the delete reserve. */
static inline void *ntfs_reserve_begin(struct ntfs_volume *vol)
{
	void *prev = vol->reserve_user;

	WRITE_ONCE(vol->reserve_user, ngos_current_thread());
	return prev;
}

static inline void ntfs_reserve_end(struct ntfs_volume *vol, void *prev)
{
	WRITE_ONCE(vol->reserve_user, prev);
}

/* Under the volume lock, for the time an index grows to take a new name: the calling thread may use the name reserve. */
static inline void *ntfs_index_reserve_begin(struct ntfs_volume *vol)
{
	void *prev = vol->index_user;

	WRITE_ONCE(vol->index_user, ngos_current_thread());
	return prev;
}

static inline void ntfs_index_reserve_end(struct ntfs_volume *vol, void *prev)
{
	WRITE_ONCE(vol->index_user, prev);
}

static inline void ntfs_inc_free_mft_records(struct ntfs_volume *vol, s64 nr)
{
	atomic64_add(nr, &vol->free_mft_records);
}

static inline void ntfs_dec_free_mft_records(struct ntfs_volume *vol, s64 nr)
{
	atomic64_sub(nr, &vol->free_mft_records);
}

static inline void ntfs_set_lcn_empty_bits(struct ntfs_volume *vol, unsigned long index,
		u8 val, unsigned int count)
{
	if (!NVolFreeClusterKnown(vol))
		wait_event(vol->free_waitq, NVolFreeClusterKnown(vol));

	if (val)
		vol->lcn_empty_bits_per_page[index] -= count;
	else
		vol->lcn_empty_bits_per_page[index] += count;
}

static __always_inline void ntfs_hold_dirty_clusters(struct ntfs_volume *vol, s64 nr_clusters)
{
	atomic64_add(nr_clusters, &vol->dirty_clusters);
}

static __always_inline void ntfs_release_dirty_clusters(struct ntfs_volume *vol, s64 nr_clusters)
{
	if (atomic64_read(&vol->dirty_clusters) < nr_clusters)
		atomic64_set(&vol->dirty_clusters, 0);
	else
		atomic64_sub(nr_clusters, &vol->dirty_clusters);
	ntfs_name_reserve_rearm(vol);
}

s64 ntfs_available_clusters_count(struct ntfs_volume *vol, s64 nr_clusters);
s64 get_nr_free_clusters(struct ntfs_volume *vol);
#endif /* _LINUX_NTFS_VOLUME_H */
