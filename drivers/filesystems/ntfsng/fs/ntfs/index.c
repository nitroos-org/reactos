// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * NTFS kernel index handling.
 *
 * Copyright (c) 2004-2005 Anton Altaparmakov
 * Copyright (c) 2025 LG Electronics Co., Ltd.
 *
 * Part of this file is based on code from the NTFS-3G.
 * and is copyrighted by the respective authors below:
 * Copyright (c) 2004-2005 Anton Altaparmakov
 * Copyright (c) 2004-2005 Richard Russon
 * Copyright (c) 2005-2006 Yura Pakhuchiy
 * Copyright (c) 2005-2008 Szabolcs Szakacsits
 * Copyright (c) 2007-2021 Jean-Pierre Andre
 */

#include <linux/overflow.h>

#include "collate.h"
#include "index.h"
#include "ntfs.h"
#include "attrlist.h"
#include <kshim_jnl.h>

/*
 * ntfs_index_entry_inconsistent - Check the consistency of an index entry
 *
 * Make sure data and key do not overflow from entry.
 * As a side effect, an entry with zero length is rejected.
 * This entry must be a full one (no INDEX_ENTRY_END flag), and its
 * length must have been checked beforehand to not overflow from the
 * index record.
 */
static int ntfs_index_entry_inconsistent(const struct ntfs_volume *vol,
					 const struct index_entry *ie,
					 __le32 collation_rule, u64 inum)
{
	if (ie->key_length &&
	    ((le16_to_cpu(ie->key_length) + offsetof(struct index_entry, key)) >
	     le16_to_cpu(ie->length))) {
		ntfs_error(vol->sb, "Overflow from index entry in inode %lld\n",
				(long long)inum);
		return -EIO;

	} else {
		if (collation_rule == COLLATION_FILE_NAME) {
			if (le16_to_cpu(ie->key_length) <
			    offsetof(struct file_name_attr, file_name) ||
			    (offsetof(struct file_name_attr, file_name) +
			     ie->key.file_name.file_name_length * sizeof(__le16)) >
					le16_to_cpu(ie->key_length)) {
				ntfs_error(vol->sb,
					"File name overflow from index entry in inode %lld\n",
					(long long)inum);
				return -EIO;
			}
		} else {
			/*
			 * Every view-index entry, also one without data: its data_offset is read by the callers (the $SII
			 * lookup reads a descriptor header there), so it may not point past the entry.
			 */
			if ((le16_to_cpu(ie->data.vi.data_offset) +
			     le16_to_cpu(ie->data.vi.data_length)) >
			    le16_to_cpu(ie->length)) {
				ntfs_error(vol->sb,
					"Data overflow from index entry in inode %lld\n",
					(long long)inum);
				return -EIO;
			}
		}
	}

	return 0;
}

/*
 * ntfs_index_entry_mark_dirty - mark an index entry dirty
 * @ictx:	ntfs index context describing the index entry
 *
 * Mark the index entry described by the index entry context @ictx dirty.
 *
 * If the index entry is in the index root attribute, simply mark the inode
 * containing the index root attribute dirty.  This ensures the mftrecord, and
 * hence the index root attribute, will be written out to disk later.
 *
 * If the index entry is in an index block belonging to the index allocation
 * attribute, set ib_dirty to true, thus index block will be updated during
 * ntfs_index_ctx_put.
 */
void ntfs_index_entry_mark_dirty(struct ntfs_index_context *ictx)
{
	if (ictx->is_in_root)
		mark_mft_record_dirty(ictx->actx->ntfs_ino);
	else if (ictx->ib)
		ictx->ib_dirty = true;
}

static s64 ntfs_ib_vcn_to_pos(struct ntfs_index_context *icx, s64 vcn)
{
	return vcn << icx->vcn_size_bits;
}

static s64 ntfs_ib_pos_to_vcn(struct ntfs_index_context *icx, s64 pos)
{
	return pos >> icx->vcn_size_bits;
}

/* Open the index allocation inode if no earlier step of the operation did. */
static int ntfs_icx_ia_ensure(struct ntfs_index_context *icx)
{
	if (!icx->ia_ni) {
		icx->ia_ni = ntfs_ia_open(icx, icx->idx_ni);
		if (!icx->ia_ni)
			return -EIO;
	}
	/* Without $INDEX_ALLOCATION the index inode is an empty resident stub. */
	if (!NInoNonResident(icx->ia_ni))
		return -EIO;
	return 0;
}

static int ntfs_ib_write(struct ntfs_index_context *icx, struct index_block *ib)
{
	s64 ret, vcn = le64_to_cpu(ib->index_block_vcn);

	ntfs_debug("vcn: %lld\n", vcn);

	ret = ntfs_icx_ia_ensure(icx);
	if (ret)
		return ret;

	ret = pre_write_mst_fixup((struct ntfs_record *)ib, icx->block_size);
	if (ret)
		return -EIO;

	ret = ntfs_inode_attr_pwrite(VFS_I(icx->ia_ni),
			ntfs_ib_vcn_to_pos(icx, vcn), icx->block_size,
			(u8 *)ib, icx->sync_write);

	/* Perform data restoration before returning */
	post_write_mst_fixup((struct ntfs_record *)ib, icx->block_size);

	if (ret != icx->block_size) {
		ntfs_debug("Failed to write index block %lld, inode %llu",
				vcn, (unsigned long long)icx->idx_ni->mft_no);
		return ret;
	}

	return 0;
}

static int ntfs_icx_ib_write(struct ntfs_index_context *icx)
{
	int err;

	err = ntfs_ib_write(icx, icx->ib);
	if (err)
		return err;

	icx->ib_dirty = false;

	return 0;
}

int ntfs_icx_ib_sync_write(struct ntfs_index_context *icx)
{
	int ret;

	if (icx->ib_dirty == false)
		return 0;

	icx->sync_write = true;

	ret = ntfs_ib_write(icx, icx->ib);
	if (!ret) {
		kvfree(icx->ib);
		icx->ib = NULL;
		icx->ib_dirty = false;
	} else {
		icx->sync_write = false;
	}

	return ret;
}

/*
 * ntfs_index_ctx_get - allocate and initialize a new index context
 * @ni:		ntfs inode with which to initialize the context
 * @name:	name of the which context describes
 * @name_len:	length of the index name
 *
 * Allocate a new index context, initialize it with @ni and return it.
 * Return NULL if allocation failed.
 */
struct ntfs_index_context *ntfs_index_ctx_get(struct ntfs_inode *ni,
		__le16 *name, u32 name_len)
{
	struct ntfs_index_context *icx;

	ntfs_debug("Entering\n");

	if (!ni)
		return NULL;

	if (ni->nr_extents == -1)
		ni = ni->ext.base_ntfs_ino;

	icx = kmem_cache_alloc(ntfs_index_ctx_cache, GFP_NOFS);
	if (icx)
		*icx = (struct ntfs_index_context) {
			.idx_ni = ni,
			.name = name,
			.name_len = name_len,
		};
	return icx;
}

static void ntfs_index_ctx_free(struct ntfs_index_context *icx)
{
	ntfs_debug("Entering\n");

	if (icx->actx) {
		ntfs_attr_put_search_ctx(icx->actx);
		icx->actx = NULL;
	}

	if (!icx->is_in_root) {
		if (icx->ib_dirty)
			ntfs_ib_write(icx, icx->ib);
		kvfree(icx->ib);
		icx->ib = NULL;
	}

	if (icx->ia_ni) {
		iput(VFS_I(icx->ia_ni));
		icx->ia_ni = NULL;
	}
}

/*
 * ntfs_index_ctx_put - release an index context
 * @icx:	index context to free
 *
 * Release the index context @icx, releasing all associated resources.
 */
void ntfs_index_ctx_put(struct ntfs_index_context *icx)
{
	ntfs_index_ctx_free(icx);
	kmem_cache_free(ntfs_index_ctx_cache, icx);
}

/*
 * ntfs_index_ctx_reinit - reinitialize an index context
 * @icx:	index context to reinitialize
 *
 * Reinitialize the index context @icx so it can be used for ntfs_index_lookup.
 */
void ntfs_index_ctx_reinit(struct ntfs_index_context *icx)
{
	ntfs_debug("Entering\n");

	ntfs_index_ctx_free(icx);

	*icx = (struct ntfs_index_context) {
		.idx_ni = icx->idx_ni,
		.name = icx->name,
		.name_len = icx->name_len,
		.in_takeout = icx->in_takeout,
		.may_retry = icx->may_retry,
		.presplits = icx->presplits,
	};
}

static __le64 *ntfs_ie_get_vcn_addr(struct index_entry *ie)
{
	return (__le64 *)((u8 *)ie + le16_to_cpu(ie->length) - sizeof(s64));
}

/*
 *  Get the subnode vcn to which the index entry refers.
 */
static s64 ntfs_ie_get_vcn(struct index_entry *ie)
{
	return le64_to_cpup(ntfs_ie_get_vcn_addr(ie));
}

static int ntfs_index_entry_vcn_inconsistent(const struct ntfs_volume *vol,
					     struct index_entry *ie,
					     u8 vcn_size_bits, u64 inum)
{
	s64 vcn, pos;

	if (le16_to_cpu(ie->length) <
	    sizeof(struct index_entry_header) + sizeof(s64)) {
		ntfs_error(vol->sb,
			   "Index entry with node flag has no VCN in inode %llu.",
			   (unsigned long long)inum);
		return -EIO;
	}

	vcn = ntfs_ie_get_vcn(ie);
	if (vcn < 0 ||
	    check_shl_overflow(vcn, vcn_size_bits, &pos)) {
		ntfs_error(vol->sb,
			   "Invalid index entry VCN %lld in inode %llu.",
			   vcn, (unsigned long long)inum);
		return -EIO;
	}

	return 0;
}

static struct index_entry *ntfs_ie_get_first(struct index_header *ih)
{
	return (struct index_entry *)((u8 *)ih + le32_to_cpu(ih->entries_offset));
}

static struct index_entry *ntfs_ie_get_next(struct index_entry *ie)
{
	return (struct index_entry *)((char *)ie + le16_to_cpu(ie->length));
}

static u8 *ntfs_ie_get_end(struct index_header *ih)
{
	return (u8 *)ih + le32_to_cpu(ih->index_length);
}

static int ntfs_ie_end(struct index_entry *ie)
{
	return ie->flags & INDEX_ENTRY_END || !ie->length;
}

static int ntfs_index_header_inconsistent(struct ntfs_volume *vol,
					  const struct index_header *ih,
					  u32 bytes_available, u64 inum)
{
	u32 entries_offset, index_length, allocated_size;

	if (bytes_available < sizeof(struct index_header)) {
		ntfs_error(vol->sb,
			   "index block in inode %llu is smaller than an index header.",
			   (unsigned long long)inum);
		return -EIO;
	}

	entries_offset = le32_to_cpu(ih->entries_offset);
	index_length = le32_to_cpu(ih->index_length);
	allocated_size = le32_to_cpu(ih->allocated_size);

	if (entries_offset < sizeof(struct index_header) ||
	    entries_offset > bytes_available) {
		ntfs_error(vol->sb,
			   "Invalid index entry offset in inode %llu.",
			   (unsigned long long)inum);
		return -EIO;
	}

	if (index_length <= entries_offset) {
		ntfs_error(vol->sb,
			   "No space for index entries in inode %llu.",
			   (unsigned long long)inum);
		return -EIO;
	}

	if (allocated_size < index_length) {
		ntfs_error(vol->sb,
			   "Index entries overflow in inode %llu.",
			   (unsigned long long)inum);
		return -EIO;
	}

	if (allocated_size > bytes_available || index_length > bytes_available) {
		ntfs_error(vol->sb,
			   "Index entries in inode %llu exceed the available buffer.",
			   (unsigned long long)inum);
		return -EIO;
	}

	return 0;
}

int ntfs_index_entries_inconsistent(const struct ntfs_volume *vol,
				    const struct index_header *ih,
				    u32 block_size,
				    __le32 collation_rule, u64 inum)
{
	struct index_entry *ie;
	u8 *index_end = (u8 *)ih + le32_to_cpu(ih->index_length);
	u8 vcn_size_bits = vol->cluster_size <= block_size ?
			vol->cluster_size_bits : NTFS_BLOCK_SIZE_BITS;

	for (ie = ntfs_ie_get_first((struct index_header *)ih);
	      ; ie = ntfs_ie_get_next(ie)) {
		if ((u8 *)ie + sizeof(struct index_entry_header) > index_end ||
		    (u8 *)ie + le16_to_cpu(ie->length) > index_end) {
			ntfs_error(vol->sb,
				   "Index entry out of bounds in inode %llu.",
				   (unsigned long long)inum);
			return -EIO;
		}

		if (le16_to_cpu(ie->length) < sizeof(struct index_entry_header)) {
			ntfs_error(vol->sb,
				   "Index entry too small in inode %llu.",
				   inum);
			return -EIO;
		}

		if ((ie->flags & INDEX_ENTRY_NODE) &&
		    ntfs_index_entry_vcn_inconsistent(vol, ie,
						      vcn_size_bits, inum))
			return -EIO;

		if (ntfs_ie_end(ie))
			break;

		if (!ie->key_length)
			return -EIO;

		if (ntfs_index_entry_inconsistent(vol, ie,
						  collation_rule, inum))
			return -EIO;
	}

	return 0;
}

/*
 *  Find the last entry in the index block
 */
static struct index_entry *ntfs_ie_get_last(struct index_entry *ie, char *ies_end)
{
	ntfs_debug("Entering\n");

	while ((char *)ie < ies_end && !ntfs_ie_end(ie))
		ie = ntfs_ie_get_next(ie);

	return ie;
}

static struct index_entry *ntfs_ie_get_by_pos(struct index_header *ih, int pos)
{
	struct index_entry *ie;

	ntfs_debug("pos: %d\n", pos);

	ie = ntfs_ie_get_first(ih);

	while (pos-- > 0)
		ie = ntfs_ie_get_next(ie);

	return ie;
}

static struct index_entry *ntfs_ie_prev(struct index_header *ih, struct index_entry *ie)
{
	struct index_entry *ie_prev = NULL;
	struct index_entry *tmp;

	ntfs_debug("Entering\n");

	tmp = ntfs_ie_get_first(ih);

	while (tmp != ie) {
		ie_prev = tmp;
		tmp = ntfs_ie_get_next(tmp);
	}

	return ie_prev;
}

static int ntfs_ih_numof_entries(struct index_header *ih)
{
	int n;
	struct index_entry *ie;
	u8 *end;

	ntfs_debug("Entering\n");

	end = ntfs_ie_get_end(ih);
	ie = ntfs_ie_get_first(ih);
	for (n = 0; !ntfs_ie_end(ie) && (u8 *)ie < end; n++)
		ie = ntfs_ie_get_next(ie);
	return n;
}

static int ntfs_ih_one_entry(struct index_header *ih)
{
	return (ntfs_ih_numof_entries(ih) == 1);
}

static int ntfs_ih_zero_entry(struct index_header *ih)
{
	return (ntfs_ih_numof_entries(ih) == 0);
}

static void ntfs_ie_delete(struct index_header *ih, struct index_entry *ie)
{
	u32 new_size;

	ntfs_debug("Entering\n");

	new_size = le32_to_cpu(ih->index_length) - le16_to_cpu(ie->length);
	ih->index_length = cpu_to_le32(new_size);
	memmove(ie, (u8 *)ie + le16_to_cpu(ie->length),
			new_size - ((u8 *)ie - (u8 *)ih));
}

static void ntfs_ie_set_vcn(struct index_entry *ie, s64 vcn)
{
	*ntfs_ie_get_vcn_addr(ie) = cpu_to_le64(vcn);
}

/*
 *  Insert @ie index entry at @pos entry. Used @ih values should be ok already.
 */
static void ntfs_ie_insert(struct index_header *ih, struct index_entry *ie,
		struct index_entry *pos)
{
	int ie_size = le16_to_cpu(ie->length);

	ntfs_debug("Entering\n");

	ih->index_length = cpu_to_le32(le32_to_cpu(ih->index_length) + ie_size);
	memmove((u8 *)pos + ie_size, pos,
			le32_to_cpu(ih->index_length) - ((u8 *)pos - (u8 *)ih) - ie_size);
	memcpy(pos, ie, ie_size);
}

static struct index_entry *ntfs_ie_dup(struct index_entry *ie)
{
	ntfs_debug("Entering\n");

	return kmemdup(ie, le16_to_cpu(ie->length), GFP_NOFS);
}

static struct index_entry *ntfs_ie_dup_novcn(struct index_entry *ie)
{
	struct index_entry *dup;
	int size = le16_to_cpu(ie->length);

	ntfs_debug("Entering\n");

	if (ie->flags & INDEX_ENTRY_NODE)
		size -= sizeof(s64);

	dup = kmemdup(ie, size, GFP_NOFS);
	if (dup) {
		dup->flags &= ~INDEX_ENTRY_NODE;
		dup->length = cpu_to_le16(size);
	}
	return dup;
}

/* Offset of the first entry in an index block created by ntfs_ib_alloc(). */
static u32 ntfs_ib_canonical_entries_offset(u32 block_size)
{
	u32 usa_count = block_size / NTFS_BLOCK_SIZE + 1;

	return (sizeof(struct index_header) + usa_count * 2 + 7) & ~7;
}

/*
 * Check the consistency of an index block
 *
 * Make sure the index block does not overflow from the index record.
 * The size of block is assumed to have been checked to be what is
 * defined in the index root.
 *
 * Returns 0 if no error was found, -EIO otherwise
 *
 * |<--->|  offsetof(struct index_block, index)
 * |     |<--->|  sizeof(struct index_header)
 * |     |     |
 * |     |     | seq          index entries         unused
 * |=====|=====|=====|===========================|==============|
 * |     |           |                           |              |
 * |     |<--------->| entries_offset            |              |
 * |     |<---------------- index_length ------->|              |
 * |     |<--------------------- allocated_size --------------->|
 * |<--------------------------- block_size ------------------->|
 *
 * size(struct index_header) <= ent_offset < ind_length <= alloc_size < bk_size
 */
int ntfs_index_block_inconsistent(struct ntfs_volume *vol,
				  const struct index_block *ib,
				  u32 block_size, s64 vcn, __le32 cr,
				  u64 inum)
{
	u32 ib_size = (unsigned int)le32_to_cpu(ib->index.allocated_size) +
		offsetof(struct index_block, index);
	struct super_block *sb = vol->sb;

	ntfs_debug("Entering\n");

	if (!ntfs_is_indx_record(ib->magic)) {
		ntfs_error(sb, "Corrupt index block signature: vcn %lld inode %llu\n",
			   vcn, (unsigned long long)inum);
		return -EIO;
	}

	if (le64_to_cpu(ib->index_block_vcn) != vcn) {
		ntfs_error(sb,
			"Corrupt index block: s64 (%lld) is different from expected s64 (%lld) in inode %llu\n",
			(long long)le64_to_cpu(ib->index_block_vcn),
			vcn, inum);
		return -EIO;
	}

	if (ib_size != block_size) {
		ntfs_error(sb,
			   "Corrupt index block : s64 (%lld) of inode %llu has a size (%u) differing from the index specified size (%u)\n",
			   vcn, inum, ib_size, block_size);
		return -EIO;
	}

	if (ntfs_index_header_inconsistent(vol, &ib->index,
					   block_size -
					   offsetof(struct index_block, index),
					   inum))
		return -EIO;

	if (le32_to_cpu(ib->index.entries_offset) <
	    ntfs_ib_canonical_entries_offset(block_size)) {
		ntfs_error(sb,
			   "Index block: entries offset %u is below the minimum for a %u-byte block: vcn %lld inode %llu\n",
			   le32_to_cpu(ib->index.entries_offset), block_size,
			   vcn, inum);
		return -EIO;
	}

	if (ntfs_index_entries_inconsistent(vol, &ib->index, block_size,
					    cr, inum))
		return -EIO;
	return 0;
}

int ntfs_index_root_inconsistent(struct ntfs_volume *vol,
				 const struct attr_record *a,
				 const struct index_root *ir, u64 inum)
{
	u32 value_length = le32_to_cpu(a->data.resident.value_length);

	if (value_length < offsetof(struct index_root, index)) {
		ntfs_error(vol->sb, "$INDEX_ROOT in inode %llu is too small.",
			   (unsigned long long)inum);
		return -EIO;
	}

	return ntfs_index_header_inconsistent(vol, &ir->index,
					      value_length -
					      offsetof(struct index_root, index),
					      inum);
}

static struct index_root *ntfs_ir_lookup(struct ntfs_inode *ni, __le16 *name,
		u32 name_len, struct ntfs_attr_search_ctx **ctx)
{
	struct attr_record *a;
	struct index_root *ir = NULL;

	ntfs_debug("Entering\n");
	*ctx = ntfs_attr_get_search_ctx(ni, NULL);
	if (!*ctx) {
		ntfs_error(ni->vol->sb, "%s, Failed to get search context", __func__);
		return NULL;
	}

	if (ntfs_attr_lookup(AT_INDEX_ROOT, name, name_len, CASE_SENSITIVE,
				0, NULL, 0, *ctx)) {
		ntfs_error(ni->vol->sb, "Failed to lookup $INDEX_ROOT");
		goto err_out;
	}

	a = (*ctx)->attr;
	if (a->non_resident) {
		ntfs_error(ni->vol->sb, "Non-resident $INDEX_ROOT detected");
		goto err_out;
	}

	ir = (struct index_root *)((char *)a + le16_to_cpu(a->data.resident.value_offset));
err_out:
	if (!ir) {
		ntfs_attr_put_search_ctx(*ctx);
		*ctx = NULL;
	}
	return ir;
}

static struct index_root *ntfs_ir_lookup2(struct ntfs_inode *ni, __le16 *name, u32 len)
{
	struct ntfs_attr_search_ctx *ctx;
	struct index_root *ir;

	ir = ntfs_ir_lookup(ni, name, len, &ctx);
	if (ir)
		ntfs_attr_put_search_ctx(ctx);
	return ir;
}

/* The device offset of byte @pos of @ni's attribute data (its run list mapped as needed), or -1. */
static s64 ntfs_index_dev(struct ntfs_volume *vol, struct ntfs_inode *ni, u64 pos)
{
	s64 lcn;

	down_read(&ni->runlist.lock);
	lcn = ntfs_attr_vcn_to_lcn_nolock(ni, (s64)(pos >> vol->cluster_size_bits), false);
	up_read(&ni->runlist.lock);
	if (lcn < 0)
		return -1;
	return ((s64)lcn << vol->cluster_size_bits) + (s64)(pos & vol->cluster_size_mask);
}

/*
 * The index whose moves the in-place pass orders: the one a reader without our replay must read whole to start the machine - the
 * root directory's $I30 (record 5): the boot sector looks the loader up there, before any journal can be shown.  The loader
 * itself shows committed transactions over the disk.  $Extend's $I30 and the indexes of its files ($ObjId's $O, $Reparse's $R,
 * $Quota's $O and $Q) are not read by the boot sector or the loader, and ntfs-3g opens them only to change a reparse point or an
 * object id, not to mount.  Every other index is written as main writes it: in the transaction's final group, with no class, no
 * stage and no room rule; after a cut and another system's session the repair at our next mount covers it.
 */
static bool ntfs_index_ordered(struct ntfs_index_context *icx)
{
	return icx->idx_ni->mft_no == FILE_root && icx->name_len == 4 && !memcmp(icx->name, I30, 4 * sizeof(__le16));
}

/* The device offset of MFT record @mft_no ($MFT's run list as mapped now), or -1. */
s64 ntfs_index_mft_dev(struct ntfs_volume *vol, u64 mft_no)
{
	return ntfs_index_dev(vol, NTFS_I(vol->mft_ino), mft_no << vol->mft_record_size_bits);
}

/* The device offset of the $MFTMirr copy of MFT record @mft_no (one run from mftmirr_lcn, check_mft_mirror), or -1: no copy. */
static s64 ntfs_index_mirr_dev(struct ntfs_volume *vol, u64 mft_no)
{
	if (mft_no >= (u64)vol->mftmirr_size)
		return -1;
	return NTFS_CLU_TO_B(vol, vol->mftmirr_lcn) + (s64)(mft_no << vol->mft_record_size_bits);
}

/* The hint entries (journal pages) that [@dev, @dev + @len) spans; none for @dev < 0 (not mapped: not classed). */
static u32 ntfs_index_pages(s64 dev, u32 len)
{
	if (dev < 0 || !len)
		return 0;
	return (u32)(((u64)dev % KJ_PAGE + len + KJ_PAGE - 1) / KJ_PAGE);
}

/*
 * Space the root directory @base got in this transaction for its own records: a new extension record, or new clusters of its
 * attribute list.  Nothing on the medium references it yet, so it is written in the pass's first group (KJ_ORD_NEW, the class
 * of a new index block), before the base record or list that names it is written (the second reviewer's EARLY-FINDING-8 for a
 * root with extension records).  A class merge keeps KJ_ORD_NEW for it when the root's records are classed later in the same
 * stage (ntfs_index_order).  Only the ordered index's directory; @dev < 0 (not mapped): nothing.
 */
void ntfs_index_new_space(struct ntfs_inode *base, s64 dev, u32 len)
{
	struct block_device *b = base->vol->sb->s_bdev;

	if (!b->jnl || base->mft_no != FILE_root || dev < 0 || !len)
		return;
	/*
	 * Not every caller is inside an index operation that reserved hint entries (a record of the root can grow for another
	 * attribute): take the entries here; without memory the space goes unordered, counted as an index change outside the order.
	 */
	if (kshim_jnl_order_reserve(b, ntfs_index_pages(dev, len))) {
		kshim_jnl_order_unsafe(b);
		return;
	}
	kshim_jnl_order(b, (u64)dev, len, KJ_ORD_NEW, 0, FILE_root);
}

static struct inode *ntfs_index_list(struct ntfs_inode *base);

/*
 * The hint entries the data of $MFT's non-resident attribute list (@lvi), in whole sectors, takes (ntfs_index_mft_list); its run
 * list is mapped as needed.  -1: a sector of it has no cluster.
 */
static int ntfs_index_mft_list_pages(struct ntfs_volume *vol, struct inode *lvi)
{
	struct ntfs_inode *li = NTFS_I(lvi);
	u64 size = round_up((u64)i_size_read(lvi), 512);
	u32 pages = 0;

	for (u64 pos = 0; pos < size;) {
		u32 n = min_t(u64, vol->cluster_size - (pos & vol->cluster_size_mask), size - pos);
		s64 dev = ntfs_index_dev(vol, li, pos);

		if (dev < 0)
			return -1;
		pages += ntfs_index_pages(dev, n);
		pos += n;
	}
	return (int)pages;
}

/*
 * A new extension record @mft_no of the root directory @base.  The record itself is new space (ntfs_index_new_space).  It may lie
 * in $MFT space allocated in this same transaction: then a reader can map it only once $MFT's own run list is on the medium,
 * which $MFT's base record (record 0) and its extension records hold.  Those are otherwise written in the pass's final group,
 * after the root's record that names the new record (the second reviewer's sysroot rows: "record N in the attribute list of 5
 * bad").  So they take the new space's class too and go in the first group: what they add only makes new records mappable,
 * which nothing names yet.  Record 0's copy in $MFTMirr takes the same class, so record 0 and its copy are written in one group
 * and are equal at every flush boundary, also when the same transaction grows $MFT (kj_ord_merge_s keeps this class over the
 * KJ_ORD_ALLOC ntfs_mft_growth_order gives both); a stage of the root takes the copy from record 0's image.  When $MFT's
 * attribute list is non-resident, its sectors take the class as well (ntfs_index_mft_list): record 0 must not go ahead of its
 * own list (the second reviewer's EARLY-FINDING-9).  All of these go together or not at all: when the extension records' lock
 * is taken by someone else (as in ntfs_mft_growth_order), or the hint entries of record 0, its copy, the list and the extension
 * records cannot be had (no memory, a sector of the list with no cluster), none of them takes the class.  They then stay
 * together in the final group, record 0's sizes with the extent that matches them (counted as an index change outside the
 * order).  The entries are reserved before any of them is classed.
 */
void ntfs_index_new_mft_record(struct ntfs_inode *base, u64 mft_no)
{
	struct ntfs_volume *vol = base->vol;
	struct block_device *b = vol->sb->s_bdev;
	struct ntfs_inode *mft_ni = NTFS_I(vol->mft_ino);
	u32 rs = vol->mft_record_size, pages;
	struct inode *lvi;
	s64 rec0, mirr;
	int lpages;

	if (base->mft_no != FILE_root || !b->jnl)
		return;
	ntfs_index_new_space(base, ntfs_index_mft_dev(vol, mft_no), rs);
	rec0 = ntfs_index_mft_dev(vol, FILE_MFT);
	mirr = ntfs_index_mirr_dev(vol, FILE_MFT);
	/* the list's run list is mapped here, before the extension records' lock is taken */
	lvi = ntfs_index_list(mft_ni);
	lpages = lvi ? ntfs_index_mft_list_pages(vol, lvi) : 0;
	if (lpages < 0 || !mutex_trylock(&mft_ni->extent_lock)) {
		if (lvi)
			iput(lvi);
		kshim_jnl_order_unsafe(b);
		return;
	}
	pages = (u32)lpages + ntfs_index_pages(rec0, rs) + ntfs_index_pages(mirr, rs);
	for (int i = 0; mft_ni->nr_extents > 0 && i < mft_ni->nr_extents; i++)
		pages += ntfs_index_pages(ntfs_index_mft_dev(vol, mft_ni->ext.extent_ntfs_inos[i]->mft_no), rs);
	if (kshim_jnl_order_reserve_more(b, pages)) {
		mutex_unlock(&mft_ni->extent_lock);
		if (lvi)
			iput(lvi);
		kshim_jnl_order_unsafe(b);
		return;
	}
	ntfs_index_new_space(base, rec0, rs);
	ntfs_index_new_space(base, mirr, rs);
	for (int i = 0; mft_ni->nr_extents > 0 && i < mft_ni->nr_extents; i++)
		ntfs_index_new_space(base, ntfs_index_mft_dev(vol, mft_ni->ext.extent_ntfs_inos[i]->mft_no), rs);
	mutex_unlock(&mft_ni->extent_lock);
	if (lvi) {
		ntfs_index_mft_list(vol, lvi, true);
		iput(lvi);
	}
}

/*
 * $MFT's attribute list is non-resident (@lvi: its attribute inode) while record 0 carries the root's KJ_ORD_NEW class
 * (ntfs_index_new_mft_record, this period): the list's data, in whole sectors, takes the same class, so a reader never finds
 * record 0 on the medium ahead of the list it names.  Called when the root gets the record, and after every write of $MFT's
 * list (ntfs_attrlist_update_locked: the list went non-resident, or moved, later in the same period; a move takes the class
 * off the clusters it gave back, ntfs_index_mft_list_moved, so a stage never looks for their image).  Record 0's place is
 * the start of $MFT's first run (mft_lcn): a caller may hold $MFT's run list lock.  The list's run list is mapped as needed
 * (a list inode taken fresh has none mapped); after ntfs_attrlist_update_locked's write of the list it is mapped already, so
 * nothing reads record 0 there.  A sector of the list with no cluster: an index change outside the order (counted).
 * @reserved: the caller reserved the list's hint entries (ntfs_index_mft_list_pages) before it classed record 0.
 */
void ntfs_index_mft_list(struct ntfs_volume *vol, struct inode *lvi, bool reserved)
{
	struct block_device *b = vol->sb->s_bdev;
	struct ntfs_inode *li = NTFS_I(lvi);
	u64 size;

	if (!b->jnl || !NInoNonResident(li) ||
	    !(kshim_jnl_order_has(b, NTFS_CLU_TO_B(vol, vol->mft_lcn), vol->mft_record_size, FILE_root) & (1 << KJ_ORD_NEW)))
		return;
	size = round_up((u64)i_size_read(lvi), 512);
	for (u64 pos = 0; pos < size;) {
		u32 n = min_t(u64, vol->cluster_size - (pos & vol->cluster_size_mask), size - pos);
		s64 dev = ntfs_index_dev(vol, li, pos);

		/* on top of the pool: inside an index operation or a growth step, not the entries those reserved */
		if (dev < 0 || (!reserved && kshim_jnl_order_reserve_more(b, ntfs_index_pages(dev, n)))) {
			kshim_jnl_order_unsafe(b);
			return;
		}
		kshim_jnl_order(b, (u64)dev, n, KJ_ORD_NEW, 0, FILE_root);
		pos += n;
	}
}

/*
 * $MFT's attribute list moved to new clusters (ntfs_attrlist_repack) and is about to give back the clusters of @old_rl (called
 * before they are freed, so they still belong to the list).  ntfs_index_mft_list may have classed them for the root earlier in
 * the period; no source of a stage knows them now, and the root's next stage would fail for want of their image.  They lose that
 * class: freed, they are written as unclassed data.  The list's new clusters are
 * classed after its write (ntfs_attrlist_update_locked), while record 0 carries the class.
 */
void ntfs_index_mft_list_moved(struct ntfs_volume *vol, const struct runlist_element *old_rl)
{
	struct block_device *b = vol->sb->s_bdev;

	if (!b->jnl || !old_rl)
		return;
	for (; old_rl->length; old_rl++)
		if (old_rl->lcn >= 0)
			kshim_jnl_order_drop(b, NTFS_CLU_TO_B(vol, old_rl->lcn), NTFS_CLU_TO_B(vol, old_rl->length), FILE_root);
}

/* ntfs_index_new_space for every allocated run of @rl. */
void ntfs_index_new_runs(struct ntfs_inode *base, const struct runlist_element *rl)
{
	struct ntfs_volume *vol = base->vol;

	if (base->mft_no != FILE_root || !rl)
		return;
	for (; rl->length; rl++)
		if (rl->lcn >= 0)
			for (s64 c = 0; c < rl->length; c++)
				ntfs_index_new_space(base, (rl->lcn + c) << vol->cluster_size_bits, vol->cluster_size);
}

#define NTFS_INDEX_RECORDS 40
static int ntfs_index_records(struct ntfs_index_context *icx, struct ntfs_inode **out, int max);
static struct inode *ntfs_index_list(struct ntfs_inode *base);

/*
 * Tells the journal what an index change does to readers that do not replay it (kshim_jnl_order): @vcn an index block allocated
 * now (KJ_ORD_NEW), or a node that loses a key which still exists elsewhere (KJ_ORD_MOVE) at tree level @lvl (the root 0, its
 * children 1, ...).  @vcn VCN_INDEX_ROOT_PARENT: the MFT record that holds the index root (and the records it depends on).  The
 * hint entries were reserved before the operation changed anything (ntfs_index_begin); a page without a run list is not hinted
 * (a block not allocated on the medium: nothing reads it).
 */
static void ntfs_index_order(struct ntfs_index_context *icx, s64 vcn, int ord, int lvl)
{
	struct ntfs_volume *vol = icx->idx_ni->vol;
	struct block_device *b = vol->sb->s_bdev;
	u32 dir = (u32)icx->idx_ni->mft_no;

	if (!b->jnl || !ntfs_index_ordered(icx))
		return;
	if (vcn == VCN_INDEX_ROOT_PARENT) {
		struct ntfs_inode *recs[NTFS_INDEX_RECORDS];
		int nr = ntfs_index_records(icx, recs, NTFS_INDEX_RECORDS);
		struct inode *lvi;

		/* The record that holds the root, and the records it depends on (attribute list, $MFT): the same class. */
		for (int k = 0; k < nr; k++) {
			s64 dev = ntfs_index_dev(vol, NTFS_I(vol->mft_ino), (u64)recs[k]->mft_no << vol->mft_record_size_bits);

			if (dev >= 0)
				kshim_jnl_order(b, (u64)dev, vol->mft_record_size, ord, lvl, dir);
		}
		/* A non-resident attribute list: its value's sectors (cluster by cluster), the same class. */
		lvi = ntfs_index_list(icx->idx_ni);
		if (lvi) {
			u64 size = round_up((u64)i_size_read(lvi), 512);

			for (u64 pos = 0; pos < size;) {
				u32 n = min_t(u64, vol->cluster_size - (pos & vol->cluster_size_mask), size - pos);
				s64 dev = ntfs_index_dev(vol, NTFS_I(lvi), pos);

				if (dev >= 0)
					kshim_jnl_order(b, (u64)dev, n, ord, lvl, dir);
				pos += n;
			}
			iput(lvi);
		}
		return;
	}
	if (!icx->ia_ni)
		return;
	/* Cluster by cluster: a block of a small-cluster volume need not be contiguous. */
	for (u32 o = 0; o < icx->block_size; o += min_t(u32, vol->cluster_size, icx->block_size)) {
		s64 dev = ntfs_index_dev(vol, icx->ia_ni, ((u64)vcn << icx->vcn_size_bits) + o);

		if (dev >= 0)
			kshim_jnl_order(b, (u64)dev, min_t(u32, vol->cluster_size, icx->block_size), ord, lvl, dir);
	}
}

/*
 * Maps the whole run list of @vi's attribute data (ntfs_index_dev maps what a position needs): an attribute inode taken fresh
 * (ntfs_attr_iget) has none mapped yet, and ntfs_index_rdev reads only what is mapped.
 */
static void ntfs_index_map(struct ntfs_volume *vol, struct inode *vi)
{
	u64 size = (u64)i_size_read(vi);

	for (u64 pos = 0; pos < size; pos += vol->cluster_size)
		ntfs_index_dev(vol, NTFS_I(vi), pos);
}

/* The byte of @ni's attribute data at device offset @dev (its run list as mapped now), or -1. */
static s64 ntfs_index_rdev(struct ntfs_volume *vol, struct ntfs_inode *ni, u64 dev)
{
	struct runlist_element *rl;
	s64 pos = -1;

	down_read(&ni->runlist.lock);
	for (rl = ni->runlist.rl; rl && rl->length; rl++) {
		u64 start = (u64)rl->lcn << vol->cluster_size_bits;

		if (rl->lcn < 0)
			continue;
		if (dev >= start && dev < start + ((u64)rl->length << vol->cluster_size_bits)) {
			pos = ((s64)rl->vcn << vol->cluster_size_bits) + (s64)(dev - start);
			break;
		}
	}
	up_read(&ni->runlist.lock);
	return pos;
}

/*
 * The MFT records a write of the index root's record depends on for a reader that does not replay, besides the index itself: the
 * record that holds the root, the directory's base record and every extension record its attribute list names (the list may
 * have changed with the root's record: they must be on the medium with it).  Never $MFT's record 0: it stays in the final group
 * with $MFTMirr and with what it names itself ($MFT's attribute list and extension records), as main writes them; classed with a
 * directory it went out rounds ahead of its own attribute list (the second reviewer's EARLY-FINDING-9).  Up to @max inodes into
 * @out; how many.  Each record gets the root record's class (ntfs_index_order) and an image in a stage (ntfs_index_stage).  A
 * non-resident attribute list of the directory is not a record: ntfs_index_list adds it.
 */
static int ntfs_index_records(struct ntfs_index_context *icx, struct ntfs_inode **out, int max)
{
	struct ntfs_inode *base = icx->idx_ni, *root = NULL;
	struct ntfs_attr_search_ctx *ctx = NULL;
	int n = 0;

	if (ntfs_ir_lookup(icx->idx_ni, icx->name, icx->name_len, &ctx)) {
		root = ctx->ntfs_ino;
		ntfs_attr_put_search_ctx(ctx);
	}
	if (root && n < max)
		out[n++] = root;
	if (base != root && n < max)
		out[n++] = base;
	for (int i = 0; base->nr_extents > 0 && i < base->nr_extents; i++)
		if (base->ext.extent_ntfs_inos[i] != root && n < max)
			out[n++] = base->ext.extent_ntfs_inos[i];
	return n;
}

/*
 * The directory's attribute list when it is non-resident (its value in clusters of its own, which the base record's list
 * attribute describes): the attribute inode, referenced, or NULL.  Its clusters depend on the records as the records on it (a
 * reader follows the list to the extension records): ntfs_index_order gives them the root record's class, ntfs_index_stage an
 * image from the list's page cache (what its writeback writes).
 */
static struct inode *ntfs_index_list(struct ntfs_inode *base)
{
	struct inode *vi;

	if (!NInoAttrList(base) || !NInoAttrListNonResident(base))
		return NULL;
	vi = ntfs_attr_iget(VFS_I(base), AT_ATTRIBUTE_LIST, AT_UNNAMED, 0);
	if (IS_ERR(vi))
		return NULL;
	if (!NInoNonResident(NTFS_I(vi))) {
		iput(vi);
		return NULL;
	}
	return vi;
}

/*
 * A sector of $MFT record @mft_no (@rofs bytes into the record) just went into the stage: when the record has a copy in $MFTMirr
 * (the first mftmirr_size records; the root's stage takes record 0), the copy's sector goes into the same stage with the same
 * bytes.  A stage is written in place in a round of its own, and the record is not dirty for it: written alone it carried the
 * update sequence number of the stage's image while its copy kept the one before, and the next mount found the two unequal
 * (read-only for good).  The mirror is one run from mftmirr_lcn (check_mft_mirror).
 */
static int ntfs_index_stage_mirror(struct ntfs_volume *vol, u64 mft_no, u32 rofs, const void *data)
{
	if (mft_no >= (u64)vol->mftmirr_size)
		return 0;
	return kshim_jnl_stage_add(vol->sb->s_bdev,
				   NTFS_CLU_TO_B(vol, vol->mftmirr_lcn) + (mft_no << vol->mft_record_size_bits) + rofs, data, 512);
}

/*
 * A stage of the in-place pass (kshim_jnl_stage_end): the sectors the journal holds index-order classes of this index for, as
 * they are now, handed over to be written in place in their own round before what follows.  Only between two operations on the
 * index (the B-tree whole).  Sources: the MFT records of ntfs_index_records (their in-memory copies, with the update sequence
 * protection a write gives them), index blocks and pages of a non-resident index $BITMAP and of a non-resident attribute list
 * of the directory (the page cache holds them as written); for the root also $MFT's records and its non-resident list.
 * Every classed sector of the index gets its image, or there is no stage: 0, or -ENOMEM / -EIO and nothing changed (the caller
 * refuses its operation before it changes anything).
 */
static int ntfs_index_stage(struct ntfs_index_context *icx)
{
	struct ntfs_volume *vol = icx->idx_ni->vol;
	struct block_device *b = vol->sb->s_bdev;
	u32 dir = (u32)icx->idx_ni->mft_no, rs = vol->mft_record_size;
	struct ntfs_inode *recs[NTFS_INDEX_RECORDS];
	s64 rdev[NTFS_INDEX_RECORDS];
	u8 *rimg = NULL, sect[512];
	struct inode *bmp_vi = NULL, *lst_vi = NULL, *mlst_vi = NULL;
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct index_root *ir;
	u64 *off = NULL;
	u32 *len = NULL;
	bool large = false;
	int n, nr, ret = 0;

	n = kshim_jnl_order_ranges(b, dir, NULL, NULL, 0);
	off = kmalloc_array(n ? n : 1, sizeof(*off), GFP_NOFS);
	len = kmalloc_array(n ? n : 1, sizeof(*len), GFP_NOFS);
	nr = ntfs_index_records(icx, recs, NTFS_INDEX_RECORDS - 8);
	/*
	 * $MFT's record 0 and extension records as image sources too, from their in-memory copies: they carry classes when the
	 * root got a new extension record (ntfs_index_new_mft_record), and $MFT's page cache holds them only as last written,
	 * without the run list that maps the new record.  Not classed otherwise, and then not used.  $MFT's non-resident attribute
	 * list likewise, from its page cache (ntfs_attrlist_update_locked writes the list there; classed by ntfs_index_mft_list).
	 */
	if (icx->idx_ni->mft_no == FILE_root) {
		struct ntfs_inode *mft_ni = NTFS_I(vol->mft_ino);

		recs[nr++] = mft_ni;
		if (mutex_trylock(&mft_ni->extent_lock)) {
			for (int i = 0; mft_ni->nr_extents > 0 && i < mft_ni->nr_extents && nr < NTFS_INDEX_RECORDS; i++)
				recs[nr++] = mft_ni->ext.extent_ntfs_inos[i];
			mutex_unlock(&mft_ni->extent_lock);
		}
	}
	rimg = kmalloc_array(nr ? nr : 1, rs, GFP_NOFS);
	if (!off || !len || !rimg) {
		ret = -ENOMEM;
		goto out;
	}
	{
		/* the first count is one per classed sector: room for every run */
		int m = kshim_jnl_order_ranges(b, dir, off, len, n);

		if (m > n) {
			ret = -EIO;
			goto out;
		}
		n = m;
	}
	for (int k = 0; k < nr; k++) {
		struct mft_record *m = map_mft_record(recs[k]);

		rdev[k] = -1;
		if (IS_ERR(m))
			continue;
		memcpy(rimg + (size_t)k * rs, m, rs);
		unmap_mft_record(recs[k]);
		if (!pre_write_mst_fixup((struct ntfs_record *)(rimg + (size_t)k * rs), rs))
			rdev[k] = ntfs_index_dev(vol, NTFS_I(vol->mft_ino), (u64)recs[k]->mft_no << vol->mft_record_size_bits);
	}
	ir = ntfs_ir_lookup(icx->idx_ni, icx->name, icx->name_len, &ctx);
	if (ir) {
		large = (ir->index.flags & NODE_MASK) == LARGE_INDEX;
		ntfs_attr_put_search_ctx(ctx);
	}
	if (!icx->ia_ni && large)
		icx->ia_ni = ntfs_ia_open(icx, icx->idx_ni);
	bmp_vi = ntfs_attr_iget(VFS_I(icx->idx_ni), AT_BITMAP, icx->name, icx->name_len);
	if (IS_ERR(bmp_vi) || !NInoNonResident(NTFS_I(bmp_vi))) {
		if (!IS_ERR(bmp_vi))
			iput(bmp_vi);
		bmp_vi = NULL;
	}
	if (icx->ia_ni)
		ntfs_index_map(vol, VFS_I(icx->ia_ni));
	if (bmp_vi)
		ntfs_index_map(vol, bmp_vi);
	lst_vi = ntfs_index_list(icx->idx_ni);
	if (lst_vi)
		ntfs_index_map(vol, lst_vi);
	if (icx->idx_ni->mft_no == FILE_root)
		mlst_vi = ntfs_index_list(NTFS_I(vol->mft_ino));
	if (mlst_vi)
		ntfs_index_map(vol, mlst_vi);
	for (int i = 0; i < n && !ret; i++)
		for (u64 d = off[i]; d < off[i] + len[i] && !ret; d += 512) {
			bool done = false;
			s64 pos;

			for (int k = 0; k < nr && !done; k++)
				if (rdev[k] >= 0 && d >= (u64)rdev[k] && d < (u64)rdev[k] + rs) {
					const u8 *img = rimg + (size_t)k * rs + (d - (u64)rdev[k]);

					ret = kshim_jnl_stage_add(b, d, img, 512);
					if (!ret)
						ret = ntfs_index_stage_mirror(vol, recs[k]->mft_no, (u32)(d - (u64)rdev[k]), img);
					done = true;
				}
			/* a sector of a record's $MFTMirr copy (record 0's, ntfs_index_new_mft_record): the bytes of the record's image */
			for (int k = 0; k < nr && !done; k++) {
				s64 md = ntfs_index_mirr_dev(vol, recs[k]->mft_no);

				if (rdev[k] >= 0 && md >= 0 && d >= (u64)md && d < (u64)md + rs) {
					ret = kshim_jnl_stage_add(b, d, rimg + (size_t)k * rs + (d - (u64)md), 512);
					done = true;
				}
			}
			if (done)
				continue;
			/*
			 * A sector of another MFT record classed for this index earlier in the period (an extension record the root
			 * left, freed since): its bytes as written, from $MFT's page cache (which holds records in their written form).
			 */
			pos = ntfs_index_rdev(vol, NTFS_I(vol->mft_ino), d);
			if (pos >= 0) {
				struct folio *f = read_mapping_folio(vol->mft_ino->i_mapping, (pgoff_t)(pos >> PAGE_SHIFT), NULL);

				if (!IS_ERR(f)) {
					u8 *addr = kmap_local_folio(f, 0);

					memcpy(sect, addr + (pos & (PAGE_SIZE - 1)), 512);
					kunmap_local(addr);
					folio_put(f);
					ret = kshim_jnl_stage_add(b, d, sect, 512);
					if (!ret)
						ret = ntfs_index_stage_mirror(vol, (u64)pos >> vol->mft_record_size_bits,
									      (u32)(pos & (vol->mft_record_size - 1)), sect);
					continue;
				}
			}
			pos = icx->ia_ni ? ntfs_index_rdev(vol, icx->ia_ni, d) : -1;
			if (pos >= 0 && ntfs_inode_attr_pread(VFS_I(icx->ia_ni), pos, 512, sect) == 512) {
				ret = kshim_jnl_stage_add(b, d, sect, 512);
				continue;
			}
			/*
			 * The bitmap and a non-resident attribute list are classed by whole clusters (a new cluster of the root's
			 * attributes, ntfs_index_new_runs); a sector of such a cluster past their data (a list of 304 bytes in a 4 KiB
			 * cluster) holds nothing of theirs and their writeback does not write it: zeros.  ntfs_index_rdev finds only
			 * allocated clusters of the attribute, and only a sector inside its allocated size is taken: this never stands
			 * in for a sector of something else.
			 */
			pos = bmp_vi ? ntfs_index_rdev(vol, NTFS_I(bmp_vi), d) : -1;
			if (pos >= 0) {
				memset(sect, 0, sizeof(sect));
				if ((pos >= i_size_read(bmp_vi) && pos < NTFS_I(bmp_vi)->allocated_size) ||
				    ntfs_inode_attr_pread(bmp_vi, pos, 512, sect) > 0) {
					ret = kshim_jnl_stage_add(b, d, sect, 512);
					continue;
				}
			}
			/* the directory's own list, then $MFT's (ntfs_index_mft_list) */
			for (int l = 0; l < 2 && !done; l++) {
				struct inode *vi = l ? mlst_vi : lst_vi;

				pos = vi ? ntfs_index_rdev(vol, NTFS_I(vi), d) : -1;
				if (pos < 0)
					continue;
				memset(sect, 0, sizeof(sect));
				if ((pos >= i_size_read(vi) && pos < NTFS_I(vi)->allocated_size) ||
				    ntfs_inode_attr_pread(vi, pos, 512, sect) > 0) {
					ret = kshim_jnl_stage_add(b, d, sect, 512);
					done = true;
				}
			}
			if (!done)
				ret = -EIO;	/* a classed sector of no source this index knows: no stage */
		}
	if (bmp_vi)
		iput(bmp_vi);
	if (lst_vi)
		iput(lst_vi);
	if (mlst_vi)
		iput(mlst_vi);
out:
	if (!ret)
		ret = kshim_jnl_stage_end(b, dir);
	else
		kshim_jnl_stage_abort(b);
	kfree(rimg);
	kfree(off);
	kfree(len);
	/* an operation that has changed something already is never refused (kshim_jnl_stage_fail): 0 then */
	if (ret)
		ret = kshim_jnl_stage_fail(b, ret);
	/*
	 * Room (-ENOSPC) or a sector without an image (-EIO): the core's namespace entry point ends the period and runs the operation
	 * again (KJ_ESTAGE); no memory stays -ENOMEM.
	 */
	return ret == -ENOSPC || ret == -EIO ? KJ_ESTAGE : ret;
}

/*
 * Before a structural change of the index (@down: one that moves a key down into a deeper page, ntfs_ih_takeout), before it
 * changes anything: one round of the in-place pass orders, per index, any number of changes that move keys up or into new
 * blocks, or one change that moves a key down (kshim_jnl.h).  When the journal's current stage of this index cannot take this
 * change too, what it holds becomes a stage of its own first; the hint entries the change needs are reserved.  An error (no
 * memory, a stage that could not be complete or would not fit the journal) and the caller refuses the operation: nothing changed.
 * Inside a takeout (the index not whole) no stage can be taken: the takeout's receiving leaf is split beforehand
 * (ntfs_index_rm_plan) so that this is not reached; a checked build stops there (kshim_jnl_order_unsafe).
 */
/*
 * The classes (mask of 1 << KJ_ORD_*) the journal's current stage holds for page @vcn of the index (VCN_INDEX_ROOT_PARENT: the
 * records of ntfs_index_records), or -1 when that cannot be said.
 */
static int ntfs_index_page_has(struct ntfs_index_context *icx, s64 vcn)
{
	struct ntfs_volume *vol = icx->idx_ni->vol;
	struct block_device *b = vol->sb->s_bdev;
	u32 dir = (u32)icx->idx_ni->mft_no;
	int m = 0;

	if (vcn == VCN_INDEX_ROOT_PARENT) {
		struct ntfs_inode *recs[NTFS_INDEX_RECORDS];
		int nr = ntfs_index_records(icx, recs, NTFS_INDEX_RECORDS);

		for (int k = 0; k < nr; k++) {
			s64 dev = ntfs_index_dev(vol, NTFS_I(vol->mft_ino), (u64)recs[k]->mft_no << vol->mft_record_size_bits);

			if (dev < 0)
				return -1;
			m |= kshim_jnl_order_has(b, (u64)dev, vol->mft_record_size, dir);
		}
		return nr ? m : -1;
	}
	if (vcn < 0 || !icx->ia_ni)
		return -1;
	for (u32 o = 0; o < icx->block_size; o += min_t(u32, vol->cluster_size, icx->block_size)) {
		s64 dev = ntfs_index_dev(vol, icx->ia_ni, ((u64)vcn << icx->vcn_size_bits) + o);

		if (dev < 0)
			return -1;
		m |= kshim_jnl_order_has(b, (u64)dev, min_t(u32, vol->cluster_size, icx->block_size), dir);
	}
	return m;
}

/*
 * May a removal (@down: it moves a key down into leaf @y; @l the leaf a successor moves up from, or -1) share the journal's current
 * stage of this index?  Only when every class the stage holds for the index comes from removals (KJ_OS_UP clear: no split, no root
 * move) and this one cannot close a cycle with them (ORDER-INVARIANT.md 5.3): the leaf it moves a key into is no loser in the stage
 * (no KJ_ORD_MOVE on @y: it is written in group RECV, before every loser), and the leaf a successor leaves received nothing moving
 * down (no KJ_ORD_RECV on @l: it would then be written with the losers at the leaves' level, after the node it received from).
 * The node that gives (a key down, or receives a successor) needs no test: removals move keys down only into leaves, so a node
 * receives only successors, from deeper pages, and is written at its own level, after its receivers and before its givers.
 */
static bool ntfs_index_rm_joins(struct ntfs_index_context *icx, int st, bool down, s64 y, s64 l)
{
	int my = 0, ml = 0;

	if (st & KJ_OS_UP)
		return false;
	if (down) {
		if (y < 0)
			return false;
		my = ntfs_index_page_has(icx, y);
	} else if (l < 0) {
		return false;
	}
	if (l >= 0)
		ml = ntfs_index_page_has(icx, l);
	if (my < 0 || ml < 0)
		return false;
	return !(my & (1 << KJ_ORD_MOVE)) && !(ml & (1 << KJ_ORD_RECV));
}

/*
 * ntfs_index_begin for a removal (@removal: ntfs_index_rm; @y, @l as ntfs_index_rm_joins) or for a split / root move (@removal
 * false, @down false: marks the stage as holding an up move, KJ_OS_UP, which a later move down cannot share).
 */
static int ntfs_index_begin_rm(struct ntfs_index_context *icx, bool down, bool removal, s64 y, s64 l)
{
	struct block_device *b = icx->idx_ni->vol->sb->s_bdev;
	u32 dir = (u32)icx->idx_ni->mft_no;
	int st, ret;

	if (!b->jnl || !ntfs_index_ordered(icx))
		return 0;
	/* the records' and the attribute list's pages besides the index's own (ntfs_index_order) */
	ret = kshim_jnl_order_reserve(b, 64 + 2 * max_t(int, icx->idx_ni->nr_extents, 0) + (icx->idx_ni->attr_list_size >> 12) + 2);
	if (ret)
		return ret;
	st = kshim_jnl_order_state(b, dir);
	if ((st & KJ_OS_DOWN) || (down && (st & KJ_OS_HINTS))) {
		if (removal && ntfs_index_rm_joins(icx, st, down, y, l)) {
			kshim_jnl_order_joined(b);
		} else if (icx->in_takeout) {
			kshim_jnl_order_unsafe(b);
		} else {
			ret = ntfs_index_stage(icx);
			if (ret)
				return ret;
		}
	}
	if (down)
		kshim_jnl_order_down(b, dir);
	else if (!removal)
		kshim_jnl_order_up(b, dir);
	return 0;
}

static int ntfs_index_begin(struct ntfs_index_context *icx, bool down)
{
	return ntfs_index_begin_rm(icx, down, false, -1, -1);
}

static int ntfs_ir_move_to_base(struct ntfs_index_context *icx)
{
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct index_root *ir;
	bool moved = false;
	int ret = 0;

	ir = ntfs_ir_lookup(icx->idx_ni, icx->name, icx->name_len, &ctx);
	if (!ir)
		return -ENOENT;

	if (ctx->ntfs_ino->mft_no != icx->idx_ni->mft_no) {
		ret = ntfs_attr_record_move_to(ctx, icx->idx_ni);
		if (!ret) {
			moved = true;
			ret = ntfs_attrlist_update(icx->idx_ni);
		}
	}

	ntfs_attr_put_search_ctx(ctx);
	if (!ret && moved)
		ret = ntfs_inode_free_empty_extents(icx->idx_ni);
	return ret;
}

/*
 * Find a key in the index block.
 */
static int ntfs_ie_lookup(const void *key, const u32 key_len,
		struct ntfs_index_context *icx, struct index_header *ih,
		s64 *vcn, struct index_entry **ie_out)
{
	struct index_entry *ie;
	u8 *index_end;
	int rc, item = 0;

	ntfs_debug("Entering\n");

	index_end = ntfs_ie_get_end(ih);

	/*
	 * Loop until we exceed valid memory (corruption case) or until we
	 * reach the last entry.
	 */
	for (ie = ntfs_ie_get_first(ih); ; ie = ntfs_ie_get_next(ie)) {
		/* Bounds checks. */
		if ((u8 *)ie + sizeof(struct index_entry_header) > index_end ||
				(u8 *)ie + le16_to_cpu(ie->length) > index_end) {
			ntfs_error(icx->idx_ni->vol->sb,
					"Index entry out of bounds in inode %llu.\n",
					(unsigned long long)icx->idx_ni->mft_no);
			return -ERANGE;
		}

		/*
		 * The last entry cannot contain a key.  It can however contain
		 * a pointer to a child node in the B+tree so we just break out.
		 */
		if (ntfs_ie_end(ie))
			break;

		/*
		 * Not a perfect match, need to do full blown collation so we
		 * know which way in the B+tree we have to go.
		 */
		rc = ntfs_collate(icx->idx_ni->vol, icx->cr, key, key_len, &ie->key,
				le16_to_cpu(ie->key_length));
		if (rc == -EINVAL) {
			ntfs_error(icx->idx_ni->vol->sb,
				"Collation error. Perhaps a filename contains invalid characters?\n");
			return -ERANGE;
		}
		/*
		 * If @key collates before the key of the current entry, there
		 * is definitely no such key in this index but we might need to
		 * descend into the B+tree so we just break out of the loop.
		 */
		if (rc == -1)
			break;

		if (!rc) {
			*ie_out = ie;
			icx->parent_pos[icx->pindex] = item;
			return 0;
		}

		item++;
	}
	/*
	 * We have finished with this index block without success. Check for the
	 * presence of a child node and if not present return with errno ENOENT,
	 * otherwise we will keep searching in another index block.
	 */
	if (!(ie->flags & INDEX_ENTRY_NODE)) {
		ntfs_debug("Index entry wasn't found.\n");
		*ie_out = ie;
		return -ENOENT;
	}

	/* Get the starting vcn of the index_block holding the child node. */
	*vcn = ntfs_ie_get_vcn(ie);
	if (*vcn < 0) {
		ntfs_error(icx->idx_ni->vol->sb, "Negative vcn in inode %llu\n",
				(unsigned long long)icx->idx_ni->mft_no);
		return -EINVAL;
	}

	ntfs_debug("Parent entry number %d\n", item);
	icx->parent_pos[icx->pindex] = item;

	return -EAGAIN;
}

struct ntfs_inode *ntfs_ia_open(struct ntfs_index_context *icx, struct ntfs_inode *ni)
{
	struct inode *ia_vi;

	ia_vi = ntfs_index_iget(VFS_I(ni), icx->name, icx->name_len);
	if (IS_ERR(ia_vi)) {
		ntfs_error(icx->idx_ni->vol->sb,
				"Failed to open index allocation of inode %llu",
				(unsigned long long)ni->mft_no);
		return NULL;
	}

	return NTFS_I(ia_vi);
}

static int ntfs_ib_read(struct ntfs_index_context *icx, s64 vcn, struct index_block *dst)
{
	s64 pos, ret;

	ntfs_debug("vcn: %lld\n", vcn);

	ret = ntfs_icx_ia_ensure(icx);
	if (ret)
		return ret;

	pos = ntfs_ib_vcn_to_pos(icx, vcn);

	ret = ntfs_inode_attr_pread(VFS_I(icx->ia_ni), pos, icx->block_size, (u8 *)dst);
	if (ret != icx->block_size) {
		if (ret == -1)
			ntfs_error(icx->idx_ni->vol->sb, "Failed to read index block");
		else
			ntfs_error(icx->idx_ni->vol->sb,
				"Failed to read full index block at %lld\n", pos);
		return -EIO;
	}

	/* Validate the update-sequence array fits the block before mst fixup walks it. */
	{
		u16 usa_ofs = le16_to_cpu(dst->usa_ofs);
		u16 usa_count = le16_to_cpu(dst->usa_count);

		if ((usa_ofs & 1) || usa_ofs < sizeof(struct ntfs_record) || !usa_count ||
		    usa_count != icx->block_size / NTFS_BLOCK_SIZE + 1 ||
		    (u32)usa_ofs + (u32)usa_count * 2 > icx->block_size) {
			ntfs_error(icx->idx_ni->vol->sb,
				"Corrupt index block update sequence array");
			return -EIO;
		}
	}

	post_read_mst_fixup((struct ntfs_record *)((u8 *)dst), icx->block_size);
	if (ntfs_index_block_inconsistent(icx->idx_ni->vol, dst,
					  icx->block_size, vcn, icx->cr,
					  icx->idx_ni->mft_no))
		return -EIO;
	return 0;
}

static int ntfs_icx_parent_inc(struct ntfs_index_context *icx)
{
	if (icx->pindex >= MAX_PARENT_VCN - 1) {
		ntfs_error(icx->idx_ni->vol->sb, "Index is over %d level deep", MAX_PARENT_VCN);
		return -EOPNOTSUPP;
	}
	icx->pindex++;
	return 0;
}

static int ntfs_icx_parent_dec(struct ntfs_index_context *icx)
{
	icx->pindex--;
	if (icx->pindex < 0) {
		ntfs_error(icx->idx_ni->vol->sb, "Corrupt index pointer (%d)", icx->pindex);
		return -EINVAL;
	}
	return 0;
}

/*
 * ntfs_index_lookup - find a key in an index and return its index entry
 * @key:	key for which to search in the index
 * @key_len:	length of @key in bytes
 * @icx:	context describing the index and the returned entry
 *
 * Before calling ntfs_index_lookup(), @icx must have been obtained from a
 * call to ntfs_index_ctx_get().
 *
 * Look for the @key in the index specified by the index lookup context @icx.
 * ntfs_index_lookup() walks the contents of the index looking for the @key.
 *
 * If the @key is found in the index, 0 is returned and @icx is setup to
 * describe the index entry containing the matching @key.  @icx->entry is the
 * index entry and @icx->data and @icx->data_len are the index entry data and
 * its length in bytes, respectively.
 *
 * If the @key is not found in the index, -ENOENT is returned and
 * @icx is setup to describe the index entry whose key collates immediately
 * after the search @key, i.e. this is the position in the index at which
 * an index entry with a key of @key would need to be inserted.
 *
 * If the index cannot be searched, a negative error code other than -ENOENT
 * is returned and @icx does not describe a valid index entry.
 *
 * When finished with the entry and its data, call ntfs_index_ctx_put() to free
 * the context and other associated resources.
 *
 * If the index entry was modified, call ntfs_index_entry_mark_dirty() before
 * the call to ntfs_index_ctx_put() to ensure that the changes are written
 * to disk.
 */
int ntfs_index_lookup(const void *key, const u32 key_len, struct ntfs_index_context *icx)
{
	s64 old_vcn, vcn;
	struct ntfs_inode *ni = icx->idx_ni;
	struct super_block *sb = ni->vol->sb;
	struct index_root *ir;
	struct index_entry *ie;
	struct index_block *ib = NULL;
	int err = 0;

	ntfs_debug("Entering\n");

	if (!key) {
		ntfs_error(sb, "key: %p  key_len: %d", key, key_len);
		return -EINVAL;
	}

	ir = ntfs_ir_lookup(ni, icx->name, icx->name_len, &icx->actx);
	if (!ir)
		return -EIO;

	icx->block_size = le32_to_cpu(ir->index_block_size);
	if (icx->block_size < NTFS_BLOCK_SIZE) {
		err = -EINVAL;
		ntfs_error(sb,
			"Index block size (%d) is smaller than the sector size (%d)",
			icx->block_size, NTFS_BLOCK_SIZE);
		goto err_out;
	}

	if (ni->vol->cluster_size <= icx->block_size)
		icx->vcn_size_bits = ni->vol->cluster_size_bits;
	else
		icx->vcn_size_bits = ni->vol->sector_size_bits;

	icx->cr = ir->collation_rule;
	if (!ntfs_is_collation_rule_supported(icx->cr)) {
		err = -EOPNOTSUPP;
		ntfs_error(sb, "Unknown collation rule 0x%x",
				(unsigned int)le32_to_cpu(icx->cr));
		goto err_out;
	}

	old_vcn = VCN_INDEX_ROOT_PARENT;
	err = ntfs_ie_lookup(key, key_len, icx, &ir->index, &vcn, &ie);
	if (err == -ERANGE || err == -EINVAL)
		goto err_out;

	icx->ir = ir;
	if (err != -EAGAIN) {
		icx->is_in_root = true;
		icx->parent_vcn[icx->pindex] = old_vcn;
		goto done;
	}

	/* Child node present, descend into it. */
	icx->ia_ni = ntfs_ia_open(icx, ni);
	if (!icx->ia_ni) {
		err = -EIO;
		goto err_out;
	}

	ib = kvzalloc(icx->block_size, GFP_NOFS);
	if (!ib) {
		err = -ENOMEM;
		goto err_out;
	}

descend_into_child_node:
	icx->parent_vcn[icx->pindex] = old_vcn;
	if (ntfs_icx_parent_inc(icx)) {
		err = -EIO;
		goto err_out;
	}
	old_vcn = vcn;

	ntfs_debug("Descend into node with s64 %lld.\n", vcn);

	if (ntfs_ib_read(icx, vcn, ib)) {
		err = -EIO;
		goto err_out;
	}
	err = ntfs_ie_lookup(key, key_len, icx, &ib->index, &vcn, &ie);
	if (err != -EAGAIN) {
		if (err == -EINVAL || err == -ERANGE)
			goto err_out;

		icx->is_in_root = false;
		icx->ib = ib;
		icx->parent_vcn[icx->pindex] = vcn;
		goto done;
	}

	if ((ib->index.flags & NODE_MASK) == LEAF_NODE) {
		ntfs_error(icx->idx_ni->vol->sb,
			"Index entry with child node found in a leaf node in inode 0x%llx.\n",
			(unsigned long long)ni->mft_no);
		goto err_out;
	}

	goto descend_into_child_node;
err_out:
	if (icx->actx) {
		ntfs_attr_put_search_ctx(icx->actx);
		icx->actx = NULL;
	}
	kvfree(ib);
	if (!err)
		err = -EIO;
	return err;
done:
	icx->entry = ie;
	icx->data = (u8 *)ie + offsetof(struct index_entry, key);
	icx->data_len = le16_to_cpu(ie->key_length);
	ntfs_debug("Done.\n");
	return err;

}

static struct index_block *ntfs_ib_alloc(s64 ib_vcn, u32 ib_size,
		u8 node_type)
{
	struct index_block *ib;
	int ih_size = sizeof(struct index_header);

	ntfs_debug("Entering ib_vcn = %lld ib_size = %u\n", ib_vcn, ib_size);

	ib = kvzalloc(ib_size, GFP_NOFS);
	if (!ib)
		return NULL;

	ib->magic = magic_INDX;
	ib->usa_ofs = cpu_to_le16(sizeof(struct index_block));
	ib->usa_count = cpu_to_le16(ib_size / NTFS_BLOCK_SIZE + 1);
	/* Set USN to 1 */
	*(__le16 *)((char *)ib + le16_to_cpu(ib->usa_ofs)) = cpu_to_le16(1);
	ib->lsn = 0;
	ib->index_block_vcn = cpu_to_le64(ib_vcn);
	ib->index.entries_offset =
		cpu_to_le32(ntfs_ib_canonical_entries_offset(ib_size));
	ib->index.index_length = 0;
	ib->index.allocated_size = cpu_to_le32(ib_size -
			(sizeof(struct index_block) - ih_size));
	ib->index.flags = node_type;

	return ib;
}

/*
 *  Find the median by going through all the entries
 */
static struct index_entry *ntfs_ie_get_median(struct index_header *ih)
{
	struct index_entry *ie, *ie_start;
	u8 *ie_end;
	int i = 0, median;

	ntfs_debug("Entering\n");

	ie = ie_start = ntfs_ie_get_first(ih);
	ie_end = (u8 *)ntfs_ie_get_end(ih);

	while ((u8 *)ie < ie_end && !ntfs_ie_end(ie)) {
		ie = ntfs_ie_get_next(ie);
		i++;
	}
	/*
	 * NOTE: this could be also the entry at the half of the index block.
	 */
	median = i / 2 - 1;

	ntfs_debug("Entries: %d  median: %d\n", i, median);

	for (i = 0, ie = ie_start; i <= median; i++)
		ie = ntfs_ie_get_next(ie);

	return ie;
}

static u64 ntfs_ibm_vcn_to_pos(struct ntfs_index_context *icx, s64 vcn)
{
	u64 pos = ntfs_ib_vcn_to_pos(icx, vcn);

	do_div(pos, icx->block_size);
	return pos;
}

static s64 ntfs_ibm_pos_to_vcn(struct ntfs_index_context *icx, s64 pos)
{
	return ntfs_ib_pos_to_vcn(icx, pos * icx->block_size);
}

static int ntfs_ibm_add(struct ntfs_index_context *icx)
{
	u8 bmp[8];
	int ret;

	ntfs_debug("Entering\n");

	/* A lookup that failed is not "not there": that would add a second $BITMAP. */
	ret = ntfs_attr_present(icx->idx_ni, AT_BITMAP, icx->name, icx->name_len);
	if (ret)
		return ret < 0 ? ret : 0;
	/*
	 * AT_BITMAP must be at least 8 bytes.
	 */
	memset(bmp, 0, sizeof(bmp));
	ret = ntfs_attr_add(icx->idx_ni, AT_BITMAP, icx->name, icx->name_len,
			    bmp, sizeof(bmp));
	if (ret) {
		ntfs_error(icx->idx_ni->vol->sb, "Failed to add AT_BITMAP");
		return ret;
	}

	return 0;
}

/* @lvl >= 0 with !@set: the block freed sat at tree level @lvl and its keys moved elsewhere (ntfs_ibm_free). */
static int ntfs_ibm_modify(struct ntfs_index_context *icx, s64 vcn, int set, int lvl)
{
	u8 byte;
	u64 pos = ntfs_ibm_vcn_to_pos(icx, vcn);
	u32 bpos = pos / 8;
	u32 bit = 1 << (pos % 8);
	struct ntfs_inode *bmp_ni;
	struct inode *bmp_vi;
	int ret = 0;

	ntfs_debug("%s vcn: %lld\n", set ? "set" : "clear", vcn);

	bmp_vi = ntfs_attr_iget(VFS_I(icx->idx_ni), AT_BITMAP, icx->name, icx->name_len);
	if (IS_ERR(bmp_vi)) {
		ntfs_error(icx->idx_ni->vol->sb, "Failed to open $BITMAP attribute");
		return PTR_ERR(bmp_vi);
	}

	bmp_ni = NTFS_I(bmp_vi);

	if (set) {
		if (bmp_ni->data_size < bpos + 1) {
			ret = ntfs_attr_truncate(bmp_ni, (bmp_ni->data_size + 8) & ~7);
			if (ret) {
				ntfs_error(icx->idx_ni->vol->sb, "Failed to truncate AT_BITMAP");
				goto err;
			}
			i_size_write(bmp_vi, (loff_t)bmp_ni->data_size);
		}
	}

	if (ntfs_inode_attr_pread(bmp_vi, bpos, 1, &byte) != 1) {
		ret = -EIO;
		ntfs_error(icx->idx_ni->vol->sb, "Failed to read $BITMAP");
		goto err;
	}

	if (set)
		byte |= bit;
	else
		byte &= ~bit;

	if (ntfs_inode_attr_pwrite(bmp_vi, bpos, 1, &byte, false) != 1) {
		ret = -EIO;
		ntfs_error(icx->idx_ni->vol->sb, "Failed to write $Bitmap");
		goto err;
	}
	/*
	 * A non-resident index $BITMAP is initialized up to its data size: the write above initializes it only up to the byte it
	 * wrote, and Windows' chkdsk reports an index whose $BITMAP has a smaller initialized size than its data size as an error
	 * in that index ("Error detected in index $I30").  Zeros from the initialized size up to the data size (bytes there read as
	 * zero already); this also brings a volume written before this change into line at its next index block change.
	 */
	if (NInoNonResident(bmp_ni) && bmp_ni->initialized_size < bmp_ni->data_size) {
		static u8 zeros[64];
		s64 zpos = bmp_ni->initialized_size;

		while (zpos < bmp_ni->data_size) {
			s64 zlen = min_t(s64, bmp_ni->data_size - zpos, sizeof(zeros));

			if (ntfs_inode_attr_pwrite(bmp_vi, zpos, zlen, zeros, false) != zlen) {
				ret = -EIO;
				ntfs_error(icx->idx_ni->vol->sb, "Failed to initialize $Bitmap");
				goto err;
			}
			zpos += zlen;
		}
	}
	/* A block marked in use in a non-resident index $BITMAP: that page goes after the block, before its parent (kshim_jnl_order). */
	if (set && NInoNonResident(bmp_ni) && icx->idx_ni->vol->sb->s_bdev->jnl && ntfs_index_ordered(icx)) {
		s64 dev = ntfs_index_dev(icx->idx_ni->vol, bmp_ni, bpos);

		if (dev >= 0)
			kshim_jnl_order(icx->idx_ni->vol->sb->s_bdev, (u64)dev, 1, KJ_ORD_ALLOC, 0, (u32)icx->idx_ni->mft_no);
	}
	/*
	 * A block taken out of use whose last key moved elsewhere (a successor that moved up): a reader that scans the blocks in use
	 * no longer sees the block, so the bit goes after the page that received the key, as a page that loses it (the $BITMAP page,
	 * or the record that holds a resident one with the index root).
	 */
	if (!set && lvl >= 0 && icx->idx_ni->vol->sb->s_bdev->jnl && ntfs_index_ordered(icx)) {
		if (NInoNonResident(bmp_ni)) {
			s64 dev = ntfs_index_dev(icx->idx_ni->vol, bmp_ni, bpos);

			if (dev >= 0)
				kshim_jnl_order(icx->idx_ni->vol->sb->s_bdev, (u64)dev, 1, KJ_ORD_MOVE, lvl, (u32)icx->idx_ni->mft_no);
		} else {
			ntfs_index_order(icx, VCN_INDEX_ROOT_PARENT, KJ_ORD_MOVE, lvl);
		}
	}

err:
	iput(bmp_vi);
	return ret;
}

static int ntfs_ibm_set(struct ntfs_index_context *icx, s64 vcn)
{
	return ntfs_ibm_modify(icx, vcn, 1, -1);
}

static int ntfs_ibm_clear(struct ntfs_index_context *icx, s64 vcn)
{
	return ntfs_ibm_modify(icx, vcn, 0, -1);
}

/* An index block at tree level @lvl goes out of use (ntfs_index_rm_leaf): its bit after the pages that took its keys. */
static int ntfs_ibm_free(struct ntfs_index_context *icx, s64 vcn, int lvl)
{
	return ntfs_ibm_modify(icx, vcn, 0, lvl);
}

static s64 ntfs_ibm_get_free(struct ntfs_index_context *icx)
{
	u8 *bm;
	int bit;
	int ret;
	s64 vcn, byte, size;

	ntfs_debug("Entering\n");

	bm = ntfs_attr_readall(icx->idx_ni, AT_BITMAP,  icx->name, icx->name_len,
			&size);
	if (IS_ERR(bm))
		return PTR_ERR(bm);

	for (byte = 0; byte < size; byte++) {
		if (bm[byte] == 255)
			continue;

		for (bit = 0; bit < 8; bit++) {
			if (!(bm[byte] & (1 << bit))) {
				vcn = ntfs_ibm_pos_to_vcn(icx, byte * 8 + bit);
				goto out;
			}
		}
	}

	vcn = ntfs_ibm_pos_to_vcn(icx, size * 8);
out:
	ntfs_debug("allocated vcn: %lld\n", vcn);

	ret = ntfs_ibm_set(icx, vcn);

	kvfree(bm);
	if (ret)
		return ret;

	return vcn;
}

static struct index_block *ntfs_ir_to_ib(struct index_root *ir, s64 ib_vcn)
{
	struct index_block *ib;
	struct index_entry *ie_last;
	char *ies_start, *ies_end;
	int i;
	u32 ib_cap;

	ntfs_debug("Entering\n");

	ib = ntfs_ib_alloc(ib_vcn, le32_to_cpu(ir->index_block_size), LEAF_NODE);
	if (!ib)
		return NULL;

	ies_start = (char *)ntfs_ie_get_first(&ir->index);
	ies_end   = (char *)ntfs_ie_get_end(&ir->index);
	ie_last   = ntfs_ie_get_last((struct index_entry *)ies_start, ies_end);
	/*
	 * Copy all entries, including the termination entry
	 * as well, which can never have any data.
	 */
	i = (char *)ie_last - ies_start + le16_to_cpu(ie_last->length);

	/* Entries must fit in the allocated index block */
	ib_cap = le32_to_cpu(ib->index.allocated_size) -
			le32_to_cpu(ib->index.entries_offset);
	if ((u32)i > ib_cap) {
		ntfs_error(NULL, "Entries (%d B) exceed IB capacity", i);
		kvfree(ib);
		return NULL;
	}

	memcpy(ntfs_ie_get_first(&ib->index), ies_start, i);

	ib->index.flags = ir->index.flags;
	ib->index.index_length = cpu_to_le32(i +
			le32_to_cpu(ib->index.entries_offset));
	return ib;
}

static void ntfs_ir_nill(struct index_root *ir)
{
	struct index_entry *ie_last;
	char *ies_start, *ies_end;

	ntfs_debug("Entering\n");

	ies_start = (char *)ntfs_ie_get_first(&ir->index);
	ies_end   = (char *)ntfs_ie_get_end(&ir->index);
	ie_last   = ntfs_ie_get_last((struct index_entry *)ies_start, ies_end);
	/*
	 * Move the index root termination entry forward
	 */
	if ((char *)ie_last > ies_start) {
		memmove((char *)ntfs_ie_get_first(&ir->index),
			(char *)ie_last, le16_to_cpu(ie_last->length));
		ie_last = (struct index_entry *)ies_start;
	}
}

static int ntfs_ib_copy_tail(struct ntfs_index_context *icx, struct index_block *src,
		struct index_entry *median, s64 new_vcn)
{
	u8 *ies_end;
	struct index_entry *ie_head;		/* first entry after the median */
	int tail_size, ret;
	struct index_block *dst;

	ntfs_debug("Entering\n");

	dst = ntfs_ib_alloc(new_vcn, icx->block_size,
			src->index.flags & NODE_MASK);
	if (!dst)
		return -ENOMEM;

	ie_head = ntfs_ie_get_next(median);

	ies_end = (u8 *)ntfs_ie_get_end(&src->index);
	tail_size = ies_end - (u8 *)ie_head;
	memcpy(ntfs_ie_get_first(&dst->index), ie_head, tail_size);

	dst->index.index_length = cpu_to_le32(tail_size +
			le32_to_cpu(dst->index.entries_offset));
	ret = ntfs_ib_write(icx, dst);

	kvfree(dst);
	return ret;
}

static int ntfs_ib_cut_tail(struct ntfs_index_context *icx, struct index_block *ib,
		struct index_entry *ie)
{
	char *ies_start, *ies_end;
	struct index_entry *ie_last;
	int ret;

	ntfs_debug("Entering\n");

	ies_start = (char *)ntfs_ie_get_first(&ib->index);
	ies_end   = (char *)ntfs_ie_get_end(&ib->index);

	ie_last   = ntfs_ie_get_last((struct index_entry *)ies_start, ies_end);
	if (ie_last->flags & INDEX_ENTRY_NODE)
		ntfs_ie_set_vcn(ie_last, ntfs_ie_get_vcn(ie));

	unsafe_memcpy(ie, ie_last, le16_to_cpu(ie_last->length),
			/* alloc is larger than ie_last->length, see ntfs_ie_get_last() */);

	ib->index.index_length = cpu_to_le32(((char *)ie - ies_start) +
			le16_to_cpu(ie->length) + le32_to_cpu(ib->index.entries_offset));

	ret = ntfs_ib_write(icx, ib);
	return ret;
}

static int ntfs_ia_add(struct ntfs_index_context *icx)
{
	int ret;

	ntfs_debug("Entering\n");

	ret = ntfs_ibm_add(icx);
	if (ret)
		return ret;

	/* A lookup that failed is not "not there": that would add a second $INDEX_ALLOCATION. */
	ret = ntfs_attr_present(icx->idx_ni, AT_INDEX_ALLOCATION, icx->name, icx->name_len);
	if (ret < 0)
		return ret;
	if (!ret) {
		ret = ntfs_attr_add(icx->idx_ni, AT_INDEX_ALLOCATION, icx->name,
					icx->name_len, NULL, 0);
		if (ret) {
			ntfs_error(icx->idx_ni->vol->sb, "Failed to add AT_INDEX_ALLOCATION");
			return ret;
		}
	}

	icx->ia_ni = ntfs_ia_open(icx, icx->idx_ni);
	if (!icx->ia_ni)
		return -ENOENT;

	return 0;
}

static int ntfs_ir_reparent(struct ntfs_index_context *icx)
{
	struct ntfs_attr_search_ctx *ctx = NULL;
	struct index_root *ir;
	struct index_entry *ie;
	struct index_block *ib = NULL;
	s64 new_ib_vcn;
	u32 index_length;
	u32 old_value_length;
	int ix_root_size;
	int ret = 0;

	ntfs_debug("Entering\n");

	ret = ntfs_index_begin(icx, false);
	if (ret)
		return ret;
	ir = ntfs_ir_lookup2(icx->idx_ni, icx->name, icx->name_len);
	if (!ir) {
		ret = -ENOENT;
		goto out;
	}

	if ((ir->index.flags & NODE_MASK) == SMALL_INDEX) {
		ret = ntfs_ia_add(icx);
		if (ret)
			goto out;
	}

	new_ib_vcn = ntfs_ibm_get_free(icx);
	if (new_ib_vcn < 0) {
		ret = (int)new_ib_vcn;
		goto out;
	}

	ir = ntfs_ir_lookup2(icx->idx_ni, icx->name, icx->name_len);
	if (!ir) {
		ret = -ENOENT;
		goto clear_bmp;
	}

	ib = ntfs_ir_to_ib(ir, new_ib_vcn);
	if (ib == NULL) {
		ret = -EIO;
		ntfs_error(icx->idx_ni->vol->sb, "Failed to move index root to index block");
		goto clear_bmp;
	}

	ret = ntfs_ib_write(icx, ib);
	if (ret)
		goto clear_bmp;

retry:
	ir = ntfs_ir_lookup(icx->idx_ni, icx->name, icx->name_len, &ctx);
	if (!ir) {
		ret = -ENOENT;
		goto clear_bmp;
	}

	old_value_length = le32_to_cpu(ctx->attr->data.resident.value_length);
	index_length = le32_to_cpu(ir->index.entries_offset) +
		sizeof(struct index_entry_header) + sizeof(s64);
	ix_root_size = offsetof(struct index_root, index) + index_length;
	/* Grow the resident value before publishing the larger root header. */
	if (ix_root_size > old_value_length) {
		ret = ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, ix_root_size);
		if (ret)
			goto resize_failed;

		icx->idx_ni->data_size = ix_root_size;
		icx->idx_ni->initialized_size = ix_root_size;
		icx->idx_ni->allocated_size = (ix_root_size + 7) & ~7;
	}

	ntfs_ir_nill(ir);

	ie = ntfs_ie_get_first(&ir->index);
	ie->flags |= INDEX_ENTRY_NODE;
	ie->length = cpu_to_le16(sizeof(struct index_entry_header) + sizeof(s64));

	ir->index.flags = LARGE_INDEX;
	NInoSetIndexAllocPresent(icx->idx_ni);
	ir->index.index_length = cpu_to_le32(index_length);
	ir->index.allocated_size = ir->index.index_length;

	if (ix_root_size <= old_value_length) {
		ret = ntfs_resident_attr_value_resize(ctx->mrec, ctx->attr, ix_root_size);
		if (ret)
			goto resize_failed;

		icx->idx_ni->data_size = ix_root_size;
		icx->idx_ni->initialized_size = ix_root_size;
		icx->idx_ni->allocated_size = (ix_root_size + 7) & ~7;
	}
	ntfs_ie_set_vcn(ie, new_ib_vcn);
	/*
	 * Every entry of the root moved into the new block: the block first, then the root that points to it.  The root's nodes are
	 * one level deeper from now on.
	 */
	kshim_jnl_order_root_moved(icx->idx_ni->vol->sb->s_bdev, (u32)icx->idx_ni->mft_no);
	ntfs_index_order(icx, new_ib_vcn, KJ_ORD_NEW, 0);
	ntfs_index_order(icx, VCN_INDEX_ROOT_PARENT, KJ_ORD_MOVE, 0);
	goto err_out;

resize_failed:
	/*
	 * When there is no space to build a non-resident
	 * index, we may have to move the root to an extent
	 */
	if (ret == -ENOSPC) {
		if (!ctx->al_entry) {
			ret = ntfs_inode_add_attrlist(icx->idx_ni);
			if (ret)
				goto clear_bmp;

			ntfs_attr_put_search_ctx(ctx);
			ctx = NULL;
			goto retry;
		}

		if (ctx->ntfs_ino->mft_no != icx->idx_ni->mft_no)
			goto clear_bmp;

		ret = ntfs_attr_record_move_away(ctx, ix_root_size -
				le32_to_cpu(ctx->attr->data.resident.value_length));
		if (ret)
			goto clear_bmp;

		ret = ntfs_attrlist_update(icx->idx_ni);
		if (ret) {
			int rollback_ret;

			ntfs_attr_put_search_ctx(ctx);
			ctx = NULL;
			rollback_ret = ntfs_ir_move_to_base(icx);
			if (rollback_ret)
				ntfs_error(icx->idx_ni->vol->sb,
					   "Failed to roll back INDEX_ROOT relocation: %d",
					   rollback_ret);
			goto clear_bmp;
		}

		ntfs_attr_put_search_ctx(ctx);
		ctx = NULL;
		goto retry;
	}
clear_bmp:
	ntfs_ibm_clear(icx, new_ib_vcn);
	goto err_out;
err_out:
	kvfree(ib);
	if (ctx)
		ntfs_attr_put_search_ctx(ctx);
out:
	return ret;
}

/*
 * ntfs_ir_truncate - Truncate index root attribute
 * @icx: index context
 * @data_size: new data size for the index root
 */
static int ntfs_ir_truncate(struct ntfs_index_context *icx, int data_size)
{
	int ret;
	u32 old_allocated_size;
	bool shrink;

	ntfs_debug("Entering\n");

	old_allocated_size = le32_to_cpu(icx->ir->index.allocated_size);
	shrink = data_size < old_allocated_size;
	if (shrink)
		icx->ir->index.allocated_size = cpu_to_le32(data_size);

	/*
	 *  INDEX_ROOT must be resident and its entries can be moved to
	 *  struct index_block, so ENOSPC isn't a real error.
	 */
	ret = ntfs_attr_truncate(icx->idx_ni, data_size + offsetof(struct index_root, index));
	if (!ret) {
		i_size_write(VFS_I(icx->idx_ni), icx->idx_ni->initialized_size);
		icx->ir = ntfs_ir_lookup2(icx->idx_ni, icx->name, icx->name_len);
		if (!icx->ir)
			return -ENOENT;

		if (!shrink)
			icx->ir->index.allocated_size = cpu_to_le32(data_size);
	} else {
		if (shrink)
			icx->ir->index.allocated_size = cpu_to_le32(old_allocated_size);
		if (ret != -ENOSPC)
			ntfs_error(icx->idx_ni->vol->sb, "Failed to truncate INDEX_ROOT");
	}

	return ret;
}

/*
 * ntfs_ir_make_space - Make more space for the index root attribute
 * @icx: index context
 * @data_size: required data size for the index root
 */
static int ntfs_ir_make_space(struct ntfs_index_context *icx, int data_size)
{
	int ret;

	ntfs_debug("Entering\n");

	ret = ntfs_ir_truncate(icx, data_size);
	if (ret == -ENOSPC) {
		ret = ntfs_ir_reparent(icx);
		if (!ret)
			ret = -EAGAIN;
		else
			ntfs_error(icx->idx_ni->vol->sb, "Failed to modify INDEX_ROOT");
	}

	return ret;
}

/*
 * NOTE: 'ie' must be a copy of a real index entry.
 */
static int ntfs_ie_add_vcn(struct index_entry **ie)
{
	struct index_entry *p, *old = *ie;

	old->length = cpu_to_le16(le16_to_cpu(old->length) + sizeof(s64));
	p = krealloc(old, le16_to_cpu(old->length), GFP_NOFS);
	if (!p)
		return -ENOMEM;

	p->flags |= INDEX_ENTRY_NODE;
	*ie = p;
	return 0;
}

/*
 * The median @orig_ie of a split goes into @ih before the entry at @pos, which points at the block that split: that entry now
 * points at the upper half (@new_vcn), the median at the lower half: the block that split, or @left_vcn when that is not negative
 * (a block of the ordered index split by copy, ntfs_ib_split).
 */
static int ntfs_ih_insert(struct index_header *ih, struct index_entry *orig_ie, s64 new_vcn,
		int pos, s64 left_vcn)
{
	struct index_entry *ie_node, *ie;
	int ret = 0;
	s64 old_vcn;

	ntfs_debug("Entering\n");
	ie = ntfs_ie_dup(orig_ie);
	if (!ie)
		return -ENOMEM;

	if (!(ie->flags & INDEX_ENTRY_NODE)) {
		ret = ntfs_ie_add_vcn(&ie);
		if (ret)
			goto out;
	}

	ie_node = ntfs_ie_get_by_pos(ih, pos);
	old_vcn = ntfs_ie_get_vcn(ie_node);
	ntfs_ie_set_vcn(ie_node, new_vcn);

	ntfs_ie_insert(ih, ie, ie_node);
	ntfs_ie_set_vcn(ie_node, left_vcn >= 0 ? left_vcn : old_vcn);
out:
	kfree(ie);
	return ret;
}

static s64 ntfs_icx_parent_vcn(struct ntfs_index_context *icx)
{
	return icx->parent_vcn[icx->pindex];
}

static s64 ntfs_icx_parent_pos(struct ntfs_index_context *icx)
{
	return icx->parent_pos[icx->pindex];
}

static int ntfs_ir_insert_median(struct ntfs_index_context *icx, struct index_entry *median,
		s64 new_vcn, s64 left_vcn)
{
	u32 new_size;
	int ret;

	ntfs_debug("Entering\n");

	icx->ir = ntfs_ir_lookup2(icx->idx_ni, icx->name, icx->name_len);
	if (!icx->ir)
		return -ENOENT;

	new_size = le32_to_cpu(icx->ir->index.index_length) +
		le16_to_cpu(median->length);
	if (!(median->flags & INDEX_ENTRY_NODE))
		new_size += sizeof(s64);

	ret = ntfs_ir_make_space(icx, new_size);
	if (ret)
		return ret;

	icx->ir = ntfs_ir_lookup2(icx->idx_ni, icx->name, icx->name_len);
	if (!icx->ir)
		return -ENOENT;

	return ntfs_ih_insert(&icx->ir->index, median, new_vcn,
			ntfs_icx_parent_pos(icx), left_vcn);
}

static int ntfs_ib_split(struct ntfs_index_context *icx, struct index_block *ib);

struct split_info {
	struct list_head entry;
	s64 new_vcn, head_vcn;
	struct index_block *ib;
};

static int ntfs_ib_insert(struct ntfs_index_context *icx, struct index_entry *ie, s64 new_vcn,
		struct split_info *si, s64 left_vcn)
{
	struct index_block *ib;
	u32 idx_size, allocated_size;
	int err;
	s64 old_vcn;

	ntfs_debug("Entering\n");

	ib = kvzalloc(icx->block_size, GFP_NOFS);
	if (!ib)
		return -ENOMEM;

	old_vcn = ntfs_icx_parent_vcn(icx);

	err = ntfs_ib_read(icx, old_vcn, ib);
	if (err)
		goto err_out;

	idx_size = le32_to_cpu(ib->index.index_length);
	allocated_size = le32_to_cpu(ib->index.allocated_size);
	if (idx_size + le16_to_cpu(ie->length) + sizeof(s64) > allocated_size) {
		si->ib = ib;
		si->new_vcn = new_vcn;
		return -EAGAIN;
	}

	err = ntfs_ih_insert(&ib->index, ie, new_vcn, ntfs_icx_parent_pos(icx), left_vcn);
	if (err)
		goto err_out;

	err = ntfs_ib_write(icx, ib);
	/* The parent block receives the median: before the block that loses it (kshim_jnl_order). */
	if (!err)
		ntfs_index_order(icx, old_vcn, KJ_ORD_RECV, icx->pindex);

err_out:
	kvfree(ib);
	return err;
}

/*
 * The lower half of block @src (the entries before @median; in a node block the median's child as the END entry's) written as a
 * new block @head_vcn: ntfs_ib_split's copy of a block of the ordered index.
 */
static int ntfs_ib_copy_head(struct ntfs_index_context *icx, struct index_block *src, struct index_entry *median,
		s64 head_vcn)
{
	struct index_block *dst = kvmalloc(icx->block_size, GFP_NOFS);
	int ret;

	if (!dst)
		return -ENOMEM;
	memcpy(dst, src, icx->block_size);
	dst->index_block_vcn = cpu_to_le64(head_vcn);
	ret = ntfs_ib_cut_tail(icx, dst, (struct index_entry *)((u8 *)dst + ((u8 *)median - (u8 *)src)));
	kvfree(dst);
	return ret;
}

/*
 * ntfs_ib_split - Split an index block
 * @icx: index context
 * @ib: index block to split
 *
 * In an index the in-place pass does not order: the upper half goes into a new block, the parent gets the median and a pointer to
 * the new block, the leaf loses the upper half.
 *
 * In the ordered index (the root directory) every block, leaf or node, is split by copy.  Splitting a leaf in place would leave a
 * state between the parent's write and the leaf's in which the leaf still holds the names above the median: a reader that only
 * looks names up finds them, but an enumeration that checks the order of the keys (Windows) refuses the directory.
 *
 * Split by copy: both halves go into new blocks, the parent's one write switches
 * from the old block to the two new ones, and the old block, never written, goes out of use after that write (a stage of its own
 * lies between: ntfs_index_begin).  Every child then has exactly one parent at every point of the in-place pass: the old block or,
 * once the parent is written, one of the new ones (written in place in place of the old block, the trim of the old block would
 * come after the parent's write, and a cut between would leave the moved children with two parents; before it, with none).
 */
static int ntfs_ib_split(struct ntfs_index_context *icx, struct index_block *ib)
{
	struct index_entry *median;
	s64 new_vcn, head_vcn, old_vcn;
	int ret;
	struct split_info *si;
	LIST_HEAD(ntfs_cut_tail_list);

	ntfs_debug("Entering\n");

	ret = ntfs_index_begin(icx, false);
	if (ret)
		return ret;
resplit:
	ret = ntfs_icx_parent_dec(icx);
	if (ret)
		goto out;

	median  = ntfs_ie_get_median(&ib->index);
	new_vcn = ntfs_ibm_get_free(icx);
	if (new_vcn < 0) {
		ret = (int)new_vcn;
		goto out;
	}

	ret = ntfs_ib_copy_tail(icx, ib, median, new_vcn);
	if (ret) {
		ntfs_ibm_clear(icx, new_vcn);
		goto out;
	}
	head_vcn = -1;
	if (ntfs_index_ordered(icx)) {
		head_vcn = ntfs_ibm_get_free(icx);
		if (head_vcn < 0) {
			ret = (int)head_vcn;
			ntfs_ibm_clear(icx, new_vcn);
			goto out;
		}
		ret = ntfs_ib_copy_head(icx, ib, median, head_vcn);
		if (ret) {
			ntfs_ibm_clear(icx, head_vcn);
			ntfs_ibm_clear(icx, new_vcn);
			goto out;
		}
		ntfs_index_order(icx, head_vcn, KJ_ORD_NEW, 0);
	}
	/*
	 * The upper half in a block nothing points to yet: on the medium before what makes it part of the index (the directory's
	 * record: the run list of $INDEX_ALLOCATION, a resident index $BITMAP, the root when it is the parent), which goes before a
	 * parent block that points to it.
	 */
	ntfs_index_order(icx, new_vcn, KJ_ORD_NEW, 0);
	ntfs_index_order(icx, VCN_INDEX_ROOT_PARENT, KJ_ORD_ALLOC, 0);

	if (ntfs_icx_parent_vcn(icx) == VCN_INDEX_ROOT_PARENT) {
		ret = ntfs_ir_insert_median(icx, median, new_vcn, head_vcn);
		if (ret) {
			if (head_vcn >= 0)
				ntfs_ibm_clear(icx, head_vcn);
			ntfs_ibm_clear(icx, new_vcn);
			goto out;
		}
	} else {
		si = kzalloc_obj(struct split_info, GFP_NOFS);
		if (!si) {
			if (head_vcn >= 0)
				ntfs_ibm_clear(icx, head_vcn);
			ntfs_ibm_clear(icx, new_vcn);
			ret = -ENOMEM;
			goto out;
		}

		ret = ntfs_ib_insert(icx, median, new_vcn, si, head_vcn);
		if (ret == -EAGAIN) {
			si->head_vcn = head_vcn;
			list_add_tail(&si->entry, &ntfs_cut_tail_list);
			ib = si->ib;
			goto resplit;
		} else if (ret) {
			kvfree(si->ib);
			kfree(si);
			if (head_vcn >= 0)
				ntfs_ibm_clear(icx, head_vcn);
			ntfs_ibm_clear(icx, new_vcn);
			goto out;
		}
		kfree(si);
	}

	old_vcn = le64_to_cpu(ib->index_block_vcn);
	if (head_vcn >= 0) {
		bool waited = !list_empty(&ntfs_cut_tail_list);

		/*
		 * The splits below this one that waited for it (their parent was full) are given up first, their copies out of use, so
		 * that the stage below does not put a copy that nothing points at on the medium as a block in use (its names would be
		 * seen by a reader that scans the blocks in use, and gone again in the next round); the caller splits them again.
		 */
		while (!list_empty(&ntfs_cut_tail_list)) {
			si = list_last_entry(&ntfs_cut_tail_list, struct split_info, entry);
			if (si->head_vcn >= 0)
				ntfs_ibm_clear(icx, si->head_vcn);
			ntfs_ibm_clear(icx, si->new_vcn);
			kvfree(si->ib);
			list_del(&si->entry);
			kfree(si);
		}
		/*
		 * The old node block is out of the tree (its parent points at the two copies): out of use after a stage boundary, so
		 * that its bit goes after the parent's write (with a resident $BITMAP the record also took the copies' bits before).
		 */
		ret = ntfs_index_begin(icx, true);
		if (!ret)
			ret = ntfs_ibm_free(icx, old_vcn, icx->pindex + 1);
		if (!ret && waited)
			ret = -EAGAIN;
		goto out;
	}
	ret = ntfs_ib_cut_tail(icx, ib, median);
	/* The old block loses the half that moved: only after its parent points to the new block (one level below the parent). */
	if (!ret)
		ntfs_index_order(icx, old_vcn, KJ_ORD_MOVE, icx->pindex + 1);

out:
	while (!list_empty(&ntfs_cut_tail_list)) {
		si = list_last_entry(&ntfs_cut_tail_list, struct split_info, entry);
		if (si->head_vcn >= 0)
			ntfs_ibm_clear(icx, si->head_vcn);
		ntfs_ibm_clear(icx, si->new_vcn);
		kvfree(si->ib);
		list_del(&si->entry);
		kfree(si);
		if (!ret)
			ret = -EAGAIN;
	}

	return ret;
}

int ntfs_ie_add(struct ntfs_index_context *icx, struct index_entry *ie)
{
	struct index_header *ih;
	int allocated_size, new_size;
	int ret;
	void *resv;

	while (1) {
		ret = ntfs_index_lookup(&ie->key, le16_to_cpu(ie->key_length), icx);
		if (!ret) {
			ret = -EEXIST;
			ntfs_error(icx->idx_ni->vol->sb, "Index already have such entry");
			goto err_out;
		}
		if (ret != -ENOENT) {
			ntfs_error(icx->idx_ni->vol->sb, "Failed to find place for new entry");
			goto err_out;
		}
		ret = 0;

		if (icx->is_in_root)
			ih = &icx->ir->index;
		else
			ih = &icx->ib->index;

		allocated_size = le32_to_cpu(ih->allocated_size);
		new_size = le32_to_cpu(ih->index_length) + le16_to_cpu(ie->length);

		if (new_size <= allocated_size)
			break;

		ntfs_debug("index block sizes: allocated: %d  needed: %d\n",
				allocated_size, new_size);

		/* The new block may come from the name reserve (ntfs_name_reserve_size). */
		resv = ntfs_index_reserve_begin(icx->idx_ni->vol);
		if (icx->is_in_root)
			ret = ntfs_ir_make_space(icx, new_size);
		else
			ret = ntfs_ib_split(icx, icx->ib);
		ntfs_index_reserve_end(icx->idx_ni->vol, resv);
		if (ret && ret != -EAGAIN)
			goto err_out;

		mark_mft_record_dirty(icx->actx->ntfs_ino);
		ntfs_index_ctx_reinit(icx);
	}

	ntfs_ie_insert(ih, ie, icx->entry);
	ntfs_index_entry_mark_dirty(icx);

err_out:
	ntfs_debug("%s\n", ret ? "Failed" : "Done");
	return ret;
}

/*
 * ntfs_index_add_filename - add filename to directory index
 * @ni:		ntfs inode describing directory to which index add filename
 * @fn:		FILE_NAME attribute to add
 * @mref:	reference of the inode which @fn describes
 */
int ntfs_index_add_filename(struct ntfs_inode *ni, struct file_name_attr *fn, u64 mref)
{
	struct index_entry *ie;
	struct ntfs_index_context *icx;
	int fn_size, ie_size, err;

	ntfs_debug("Entering\n");

	if (!ni || !fn)
		return -EINVAL;

	fn_size = (fn->file_name_length * sizeof(__le16)) +
		sizeof(struct file_name_attr);
	ie_size = (sizeof(struct index_entry_header) + fn_size + 7) & ~7;

	ie = kzalloc(ie_size, GFP_NOFS);
	if (!ie)
		return -ENOMEM;

	ie->data.dir.indexed_file = cpu_to_le64(mref);
	ie->length	 = cpu_to_le16(ie_size);
	ie->key_length	 = cpu_to_le16(fn_size);

	unsafe_memcpy(&ie->key, fn, fn_size,
		      /* "fn_size" was correctly calculated above */);

	icx = ntfs_index_ctx_get(ni, I30, 4);
	if (!icx) {
		err = -ENOMEM;
		goto out;
	}

	err = ntfs_ie_add(icx, ie);
	/* An add that splits the index is not undone when it fails half way. */
	ntfs_mark_if_failed(ni->vol, err);
	ntfs_index_ctx_put(icx);
out:
	kfree(ie);
	return err;
}

static int ntfs_ih_takeout(struct ntfs_index_context *icx, struct index_header *ih,
		struct index_entry *ie, struct index_block *ib)
{
	struct index_entry *ie_roam;
	int freed_space;
	bool full;
	int ret = 0;

	ntfs_debug("Entering\n");

	full = ih->index_length == ih->allocated_size;
	ie_roam = ntfs_ie_dup_novcn(ie);
	if (!ie_roam)
		return -ENOMEM;

	ntfs_ie_delete(ih, ie);
	/* The key moves down into a leaf (ntfs_ie_add below): this node loses it only after the leaf has it. */
	ntfs_index_order(icx, ntfs_icx_parent_vcn(icx), KJ_ORD_MOVE, icx->pindex);

	if (ntfs_icx_parent_vcn(icx) == VCN_INDEX_ROOT_PARENT) {
		/*
		 * Recover the space which may have been freed
		 * while deleting an entry from root index
		 */
		freed_space = le32_to_cpu(ih->allocated_size) -
			le32_to_cpu(ih->index_length);
		if (full && (freed_space > 0) && !(freed_space & 7)) {
			ntfs_ir_truncate(icx, le32_to_cpu(ih->index_length));
			/* do nothing if truncation fails */
		}

		mark_mft_record_dirty(icx->actx->ntfs_ino);
	} else {
		ret = ntfs_ib_write(icx, ib);
		if (ret)
			goto out;
	}

	ntfs_index_ctx_reinit(icx);

	icx->in_takeout = true;
	ret = ntfs_ie_add(icx, ie_roam);
	icx->in_takeout = false;
	/* The leaf that took the key: before the node that lost it (ntfs_index_order above). */
	if (!ret && !icx->is_in_root && icx->ib)
		ntfs_index_order(icx, le64_to_cpu(icx->ib->index_block_vcn), KJ_ORD_RECV, icx->pindex);
out:
	kfree(ie_roam);
	return ret;
}

/*
 *  Used if an empty index block to be deleted has END entry as the parent
 *  in the INDEX_ROOT which is the only one there.
 */
static void ntfs_ir_leafify(struct ntfs_index_context *icx, struct index_header *ih)
{
	struct index_entry *ie;

	ntfs_debug("Entering\n");

	ie = ntfs_ie_get_first(ih);
	ie->flags &= ~INDEX_ENTRY_NODE;
	ie->length = cpu_to_le16(le16_to_cpu(ie->length) - sizeof(s64));

	ih->index_length = cpu_to_le32(le32_to_cpu(ih->index_length) - sizeof(s64));
	ih->flags &= ~LARGE_INDEX;
	NInoClearIndexAllocPresent(icx->idx_ni);

	/* Not fatal error */
	ntfs_ir_truncate(icx, le32_to_cpu(ih->index_length));
}

/*
 *  Used if an empty index block to be deleted has END entry as the parent
 *  in the INDEX_ROOT which is not the only one there.
 */
static int ntfs_ih_reparent_end(struct ntfs_index_context *icx, struct index_header *ih,
		struct index_block *ib)
{
	struct index_entry *ie, *ie_prev;

	ntfs_debug("Entering\n");

	ie = ntfs_ie_get_by_pos(ih, ntfs_icx_parent_pos(icx));
	ie_prev = ntfs_ie_prev(ih, ie);
	if (!ie_prev)
		return -EIO;
	ntfs_ie_set_vcn(ie, ntfs_ie_get_vcn(ie_prev));

	return ntfs_ih_takeout(icx, ih, ie_prev, ib);
}

static int ntfs_index_rm_leaf(struct ntfs_index_context *icx)
{
	struct index_block *ib = NULL;
	struct index_header *parent_ih;
	struct index_entry *ie;
	int ret;

	ntfs_debug("pindex: %d\n", icx->pindex);

	ret = ntfs_icx_parent_dec(icx);
	if (ret)
		return ret;

	ret = ntfs_ibm_free(icx, icx->parent_vcn[icx->pindex + 1], icx->pindex + 1);
	if (ret)
		return ret;

	if (ntfs_icx_parent_vcn(icx) == VCN_INDEX_ROOT_PARENT)
		parent_ih = &icx->ir->index;
	else {
		ib = kvzalloc(icx->block_size, GFP_NOFS);
		if (!ib)
			return -ENOMEM;

		ret = ntfs_ib_read(icx, ntfs_icx_parent_vcn(icx), ib);
		if (ret)
			goto out;

		parent_ih = &ib->index;
	}

	ie = ntfs_ie_get_by_pos(parent_ih, ntfs_icx_parent_pos(icx));
	if (!ntfs_ie_end(ie)) {
		ret = ntfs_ih_takeout(icx, parent_ih, ie, ib);
		goto out;
	}

	if (ntfs_ih_zero_entry(parent_ih)) {
		if (ntfs_icx_parent_vcn(icx) == VCN_INDEX_ROOT_PARENT) {
			ntfs_ir_leafify(icx, parent_ih);
			goto out;
		}

		ret = ntfs_index_rm_leaf(icx);
		goto out;
	}

	ret = ntfs_ih_reparent_end(icx, parent_ih, ib);
out:
	kvfree(ib);
	return ret;
}

static int ntfs_index_rm_node(struct ntfs_index_context *icx)
{
	int entry_pos, pindex;
	s64 vcn;
	struct index_block *ib = NULL;
	struct index_entry *ie_succ, *ie, *entry = icx->entry;
	struct index_header *ih;
	u32 new_size;
	int delta, ret;

	ntfs_debug("Entering\n");

	if (!icx->ia_ni) {
		icx->ia_ni = ntfs_ia_open(icx, icx->idx_ni);
		if (!icx->ia_ni)
			return -EINVAL;
	}

	ib = kvzalloc(icx->block_size, GFP_NOFS);
	if (!ib)
		return -ENOMEM;

	ie_succ = ntfs_ie_get_next(icx->entry);
	entry_pos = icx->parent_pos[icx->pindex]++;
	pindex = icx->pindex;
descend:
	vcn = ntfs_ie_get_vcn(ie_succ);
	ret = ntfs_ib_read(icx, vcn, ib);
	if (ret)
		goto out;

	ie_succ = ntfs_ie_get_first(&ib->index);

	ret = ntfs_icx_parent_inc(icx);
	if (ret)
		goto out;

	icx->parent_vcn[icx->pindex] = vcn;
	icx->parent_pos[icx->pindex] = 0;

	if ((ib->index.flags & NODE_MASK) == INDEX_NODE)
		goto descend;

	if (ntfs_ih_zero_entry(&ib->index)) {
		/*
		 * The successor's leaf holds no entry: an empty leaf, which our driver does not leave but another system or a cut
		 * can.  Drop that leaf from the tree first, as when a leaf loses its last entry (its parent's key goes where
		 * ntfs_index_rm_leaf puts it), then the caller looks the key up again (-EAGAIN) and removes it from the tree as it is
		 * then.  Every round drops one empty leaf, so the retries end.
		 */
		ret = ntfs_index_rm_leaf(icx);
		if (!ret)
			ret = -EAGAIN;
		goto out;
	}

	ie = ntfs_ie_dup(ie_succ);
	if (!ie) {
		ret = -ENOMEM;
		goto out;
	}

	ret = ntfs_ie_add_vcn(&ie);
	if (ret)
		goto out2;

	ntfs_ie_set_vcn(ie, ntfs_ie_get_vcn(icx->entry));

	if (icx->is_in_root)
		ih = &icx->ir->index;
	else
		ih = &icx->ib->index;

	delta = le16_to_cpu(ie->length) - le16_to_cpu(icx->entry->length);
	new_size = le32_to_cpu(ih->index_length) + delta;
	if (delta > 0) {
		if (icx->is_in_root) {
			ret = ntfs_ir_make_space(icx, new_size);
			if (ret != 0)
				goto out2;

			ih = &icx->ir->index;
			entry = ntfs_ie_get_by_pos(ih, entry_pos);

		} else if (new_size > le32_to_cpu(ih->allocated_size)) {
			icx->pindex = pindex;
			ret = ntfs_ib_split(icx, icx->ib);
			if (!ret)
				ret = -EAGAIN;
			goto out2;
		}
	}

	ntfs_ie_delete(ih, entry);
	ntfs_ie_insert(ih, ie, entry);

	if (icx->is_in_root)
		ret = ntfs_ir_truncate(icx, new_size);
	else
		ret = ntfs_icx_ib_write(icx);
	if (ret)
		goto out2;
	/* This node takes the successor: before the leaf that loses it (below). */
	ntfs_index_order(icx, icx->is_in_root ? VCN_INDEX_ROOT_PARENT : le64_to_cpu(icx->ib->index_block_vcn), KJ_ORD_RECV,
			pindex);

	ntfs_ie_delete(&ib->index, ie_succ);

	if (ntfs_ih_zero_entry(&ib->index)) {
		ret = ntfs_index_rm_leaf(icx);
	} else {
		ret = ntfs_ib_write(icx, ib);
		/* The successor moved up into the entry it replaces: the leaf loses it only after that node has it. */
		if (!ret)
			ntfs_index_order(icx, vcn, KJ_ORD_MOVE, icx->pindex);
	}

out2:
	kfree(ie);
out:
	kvfree(ib);
	return ret;
}

/*
 * From the child of @ie down to a leaf, always the first (@right false) or the last child: the leaf's VCN, whether it has no room
 * for @need more bytes, and a copy of the key of its first (last) entry to find it by.
 */
static int ntfs_index_rm_descend(struct ntfs_index_context *icx, struct index_block *ib, struct index_entry *ie, bool right,
		int need, s64 *tvcn, bool *tfull, void **tkey, u32 *tklen)
{
	s64 vcn = ntfs_ie_get_vcn(ie);
	int ret;

	for (int depth = 0;; depth++) {
		if (depth >= MAX_PARENT_VCN)
			return -EIO;
		ret = ntfs_ib_read(icx, vcn, ib);
		if (ret)
			return ret;
		if ((ib->index.flags & NODE_MASK) != INDEX_NODE)
			break;
		ie = ntfs_ie_get_first(&ib->index);
		while (right && !ntfs_ie_end(ie))
			ie = ntfs_ie_get_next(ie);
		vcn = ntfs_ie_get_vcn(ie);
	}
	ie = ntfs_ie_get_first(&ib->index);
	if (ntfs_ie_end(ie))
		return -EIO;
	while (right && !ntfs_ie_end(ntfs_ie_get_next(ie)))
		ie = ntfs_ie_get_next(ie);
	*tvcn = vcn;
	*tfull = le32_to_cpu(ib->index.index_length) + need > le32_to_cpu(ib->index.allocated_size);
	*tklen = le16_to_cpu(ie->key_length);
	*tkey = kmemdup((u8 *)ie + offsetof(struct index_entry, key), *tklen, GFP_NOFS);
	return *tkey ? 0 : -ENOMEM;
}

/*
 * What removing icx->entry will do (ntfs_index_rm_node, ntfs_index_rm_leaf), read before anything changes: *down when a key
 * moves down into a leaf (ntfs_ih_takeout, ntfs_ih_reparent_end: the only moves into a deeper page) or a leaf goes out of use
 * right after its last key moved up (ntfs_ibm_free); for a move down that leaf (*tvcn), whether it lacks the room for the key
 * (*tfull: the takeout would split it while the key is out of the index) and the key of one of its entries to find it by (*tkey,
 * to kfree).
 */
static int ntfs_index_rm_plan(struct ntfs_index_context *icx, bool *down, s64 *tvcn, bool *tfull, void **tkey, u32 *tklen,
		s64 *lvcn, s64 *pvcn)
{
	s64 pv[MAX_PARENT_VCN], vcn;
	int pp[MAX_PARENT_VCN], d = icx->pindex, c = icx->pindex, ent_pos = -1, succ_len = 0, ret = 0;
	bool emptied = false, emptied_node = false;
	struct index_block *ib;
	struct index_entry *ie;

	*down = false;
	*tfull = false;
	*tvcn = -1;
	*tkey = NULL;
	*lvcn = -1;	/* the leaf a successor moves up from, when one does */
	*pvcn = -1;	/* the page whose entry moves down into *tvcn (VCN_INDEX_ROOT_PARENT: the root) */
	if (!(icx->entry->flags & INDEX_ENTRY_NODE) && (icx->is_in_root || !ntfs_ih_one_entry(&icx->ib->index)))
		return 0;
	if (!icx->ia_ni) {
		icx->ia_ni = ntfs_ia_open(icx, icx->idx_ni);
		if (!icx->ia_ni)
			return -EINVAL;
	}
	ib = kvzalloc(icx->block_size, GFP_NOFS);
	if (!ib)
		return -ENOMEM;
	memcpy(pv, icx->parent_vcn, sizeof(pv));
	memcpy(pp, icx->parent_pos, sizeof(pp));
	if (icx->entry->flags & INDEX_ENTRY_NODE) {
		/* The successor (first entry of the leftmost leaf right of the entry) moves up; that leaf may empty. */
		ent_pos = pp[d]++;
		vcn = ntfs_ie_get_vcn(ntfs_ie_get_next(icx->entry));
		for (;;) {
			if (c + 1 >= MAX_PARENT_VCN) {
				ret = -EIO;
				goto out;
			}
			ret = ntfs_ib_read(icx, vcn, ib);
			if (ret)
				goto out;
			pv[++c] = vcn;
			pp[c] = 0;
			if ((ib->index.flags & NODE_MASK) != INDEX_NODE)
				break;
			vcn = ntfs_ie_get_vcn(ntfs_ie_get_first(&ib->index));
		}
		*lvcn = pv[c];
		if (!ntfs_ih_one_entry(&ib->index))
			goto out;
		succ_len = le16_to_cpu(ntfs_ie_get_first(&ib->index)->length);
		/*
		 * The leaf goes out of use right after its last key moved up: for a reader that scans the blocks in use that is a key
		 * leaving a page it is still in (ntfs_ibm_free), ordered as a move down is: a stage of its own.
		 */
		emptied = true;
	}
	/* The leaf at depth c empties and goes; its parent's entry for it decides. */
	for (;;) {
		struct index_header *ph;
		int p = c - 1;

		if (p < 0) {
			ret = -EIO;
			goto out;
		}
		if (p == 0) {
			ph = &icx->ir->index;
		} else {
			ret = ntfs_ib_read(icx, pv[p], ib);
			if (ret)
				goto out;
			ph = &ib->index;
		}
		ie = ntfs_ie_get_by_pos(ph, pp[p]);
		*pvcn = emptied_node ? -1 : p == 0 ? VCN_INDEX_ROOT_PARENT : pv[p];
		if (!ntfs_ie_end(ie)) {
			/* ntfs_ih_takeout: the entry goes into the leftmost leaf right of it */
			int need = le16_to_cpu(ie->length) - sizeof(s64);

			ret = ntfs_index_rm_descend(icx, ib, ntfs_ie_get_next(ie), false, need, tvcn, tfull, tkey, tklen);
			break;
		}
		if (ntfs_ih_zero_entry(ph)) {
			*pvcn = -1;	/* a removal over two levels never shares a stage (ntfs_index_down_joins) */
			emptied_node = true;
			if (p == 0)
				goto out;	/* ntfs_ir_leafify: nothing moves */
			c = p;		/* the parent empties too */
			continue;
		}
		/* ntfs_ih_reparent_end: the entry before END goes into the rightmost leaf of its own child */
		ie = ntfs_ie_prev(ph, ie);
		if (!ie) {
			ret = -EIO;
			goto out;
		}
		ret = ntfs_index_rm_descend(icx, ib, ie, true,
				p == d && pp[p] - 1 == ent_pos ? succ_len : le16_to_cpu(ie->length) - (int)sizeof(s64),
				tvcn, tfull, tkey, tklen);
		break;
	}
	*down = !ret;
out:
	if (!ret && emptied)
		*down = true;
	kvfree(ib);
	return ret;
}

/*
 * ntfs_index_rm - remove entry from the index
 * @icx:	index context describing entry to delete
 *
 * Delete entry described by @icx from the index. Index context is always
 * reinitialized after use of this function, so it can be used for index
 * lookup once again.
 */
int ntfs_index_rm(struct ntfs_index_context *icx)
{
	struct index_header *ih;
	int ret = 0;

	ntfs_debug("Entering\n");

	if (!icx || (!icx->ib && !icx->ir) || ntfs_ie_end(icx->entry)) {
		ret = -EINVAL;
		goto err_out;
	}
	if (icx->is_in_root)
		ih = &icx->ir->index;
	else
		ih = &icx->ib->index;

	if (ntfs_index_ordered(icx) && ((icx->entry->flags & INDEX_ENTRY_NODE) || (!icx->is_in_root && ntfs_ih_one_entry(ih)))) {
		bool down, tfull;
		s64 tvcn, lvcn, pvcn;
		void *tkey;
		u32 tklen;

		ret = ntfs_index_rm_plan(icx, &down, &tvcn, &tfull, &tkey, &tklen, &lvcn, &pvcn);
		if (ret)
			goto err_out;
		if (down && tfull && icx->may_retry && icx->presplits < 4) {
			/*
			 * The takeout would split the leaf it adds the key to, while the key is out of the index (no stage can be
			 * taken there, ntfs_index_begin): split that leaf first, as an operation of its own, and remove again.
			 */
			icx->presplits++;
			ntfs_index_ctx_reinit(icx);
			ret = ntfs_index_lookup(tkey, tklen, icx);
			kfree(tkey);
			if (ret || icx->is_in_root)
				return ret ? ret : -EIO;
			ret = ntfs_ib_split(icx, icx->ib);
			return ret ? ret : -EAGAIN;
		}
		kfree(tkey);
		/*
		 * The rest of this removal is one change of the index for the order of the in-place pass; a move down may share the
		 * stage with the moves down before it (ntfs_index_down_joins: a burst of deletes, one leaf emptied after another).
		 */
		ret = ntfs_index_begin_rm(icx, down, true, tfull ? -1 : tvcn, lvcn);
		(void)pvcn;
		if (ret)
			goto err_out;
		ih = icx->is_in_root ? &icx->ir->index : &icx->ib->index;
	}

	if (icx->entry->flags & INDEX_ENTRY_NODE) {
		ret = ntfs_index_rm_node(icx);
		if (ret)
			goto err_out;
	} else if (icx->is_in_root || !ntfs_ih_one_entry(ih)) {
		ntfs_ie_delete(ih, icx->entry);

		if (icx->is_in_root)
			ret = ntfs_ir_truncate(icx, le32_to_cpu(ih->index_length));
		else
			ret = ntfs_icx_ib_write(icx);
		if (ret)
			goto err_out;
	} else {
		ret = ntfs_index_rm_leaf(icx);
		if (ret)
			goto err_out;
	}

	return 0;
err_out:
	return ret;
}

/*
 * The entry @icx found for @key is file @mref's own entry of that name: 0, or -ENOENT (with a warning) when it is not
 * (ntfs_index_remove_ref says which entries are a file's own).
 */
static int ntfs_index_entry_own(struct ntfs_inode *dir_ni, struct ntfs_index_context *icx, const void *key, u64 mref)
{
	if (MREF_LE(icx->entry->data.dir.indexed_file) != MREF(mref)) {
		ntfs_warning(dir_ni->vol->sb,
			     "Directory %llu: the entry of a name of file %llu names file %llu: left alone",
			     (unsigned long long)dir_ni->mft_no, (unsigned long long)MREF(mref),
			     (unsigned long long)MREF_LE(icx->entry->data.dir.indexed_file));
		return -ENOENT;
	}
	if ((icx->entry->key.file_name.file_name_type == FILE_NAME_DOS) !=
	    (((const struct file_name_attr *)key)->file_name_type == FILE_NAME_DOS)) {
		/*
		 * This record, but on the other side of the 8.3 line: exactly one of the entry and the name is an 8.3-only (DOS)
		 * name.  That is another name of the same file (a hard link in this directory named like this file's lost 8.3
		 * alias, or the reverse), not this name's entry: left for that name.  POSIX, Win32 and Win32+DOS count as the same
		 * name against each other: their types may differ between attribute and entry (an 8.3 name added later changes the
		 * two separately; another system may type them differently).
		 */
		ntfs_warning(dir_ni->vol->sb,
			     "Directory %llu: the entry of a name of file %llu is another of its names (namespace %u, not %u): left alone",
			     (unsigned long long)dir_ni->mft_no, (unsigned long long)MREF(mref),
			     icx->entry->key.file_name.file_name_type,
			     ((const struct file_name_attr *)key)->file_name_type);
		return -ENOENT;
	}
	if (MSEQNO_LE(icx->entry->data.dir.indexed_file) != MSEQNO(mref))
		/*
		 * This record with another sequence number: a stale entry of an earlier use of the record (or a damaged one).
		 * The record's only live owner is this file, so the entry goes with it; left behind it would name a free record,
		 * and an unrelated file once the record's sequence number came round to it.
		 */
		ntfs_warning(dir_ni->vol->sb,
			     "Directory %llu: the entry of a name of file %llu has sequence %u, the file %u: removed",
			     (unsigned long long)dir_ni->mft_no, (unsigned long long)MREF(mref),
			     MSEQNO_LE(icx->entry->data.dir.indexed_file), MSEQNO(mref));
	return 0;
}

/*
 * The one removal loop of ntfs_index_remove and ntfs_index_remove_ref, so that the two cannot drift apart: the entry of @key
 * is looked up and removed, and looked up again whenever ntfs_index_rm asks for it (-EAGAIN: may_retry, a leaf split ahead of
 * a takeout).  With @mref, only that file's own entry (ntfs_index_entry_own, tested again after every new lookup): another
 * entry is -ENOENT, quietly (the caller says what it does then).
 */
static int ntfs_index_remove_entry(struct ntfs_inode *dir_ni, const void *key, const u32 keylen, const u64 *mref)
{
	int ret = 0;
	struct ntfs_index_context *icx;

	icx = ntfs_index_ctx_get(dir_ni, I30, 4);
	if (!icx)
		return -EINVAL;
	icx->may_retry = true;

	while (1) {
		ret = ntfs_index_lookup(key, keylen, icx);
		if (ret)
			goto err_out;
		if (mref) {
			ret = ntfs_index_entry_own(dir_ni, icx, key, *mref);
			if (ret)
				goto err_out;
		}

		ret = ntfs_index_rm(icx);
		if (ret && ret != -EAGAIN)
			goto err_out;
		else if (!ret)
			break;

		mark_mft_record_dirty(icx->actx->ntfs_ino);
		ntfs_index_ctx_reinit(icx);
	}

	mark_mft_record_dirty(icx->actx->ntfs_ino);

	ntfs_index_ctx_put(icx);
	return 0;
err_out:
	ntfs_index_ctx_put(icx);
	if (!mref)
		ntfs_error(dir_ni->vol->sb, "Delete failed");
	return ret;
}

/*
 * ntfs_index_remove_ref - remove the directory entry of @key only if it names file @mref
 *
 * A directory index holds one entry per key, and the key is the name alone: an entry found by key may belong to another file
 * when this file's own entry is missing (a Win32 / 8.3 pair split by a cut or another system, then another file given a name
 * equal to the lost one).  Removing it would take another file's name away.  So an entry naming another RECORD than @mref's
 * counts as no entry for this name: -ENOENT, nothing removed.  So does an entry naming @mref's record when exactly one of its
 * key and @key is an 8.3-only (DOS) name: that is another name of the same file, e.g. a hard link named like the file's lost
 * 8.3 alias.  POSIX, Win32 and Win32+DOS are the same name against each other (their types can differ between a name's
 * attribute and its entry).  An entry naming @mref's record on the same side with another sequence number is a stale entry of
 * that record, whose only live owner is this file: it is removed (with a warning).  Otherwise as ntfs_index_remove, through
 * the same loop (ntfs_index_remove_entry).  @key is a $FILE_NAME value.
 */
int ntfs_index_remove_ref(struct ntfs_inode *dir_ni, const void *key, const u32 keylen, u64 mref)
{
	return ntfs_mark_if_failed(dir_ni->vol, ntfs_index_remove_entry(dir_ni, key, keylen, &mref));
}

int ntfs_index_remove(struct ntfs_inode *dir_ni, const void *key, const u32 keylen)
{
	return ntfs_mark_if_failed(dir_ni->vol, ntfs_index_remove_entry(dir_ni, key, keylen, NULL));
}

/*
 * Removes the entry of @key from the index of @icx (any index: $I30, $Reparse's $R, $ObjId's $O) when it is there, with the
 * restart of ntfs_index_remove: a removal whose takeout would split the leaf it adds a key to splits that leaf first and looks
 * the key up again (ntfs_index_rm, may_retry), so no split happens inside a takeout.  0 also when the key is not there (or cannot
 * be looked up: as the callers did before).
 */
int ntfs_index_rm_key(struct ntfs_index_context *icx, const void *key, const u32 keylen)
{
	int ret;

	icx->may_retry = true;
	for (;;) {
		if (ntfs_index_lookup(key, keylen, icx)) {
			ret = 0;
			break;
		}
		ret = ntfs_index_rm(icx);
		if (ret != -EAGAIN)
			break;
		mark_mft_record_dirty(icx->actx->ntfs_ino);
		ntfs_index_ctx_reinit(icx);
	}
	icx->may_retry = false;
	return ret;
}

/*
 * ntfs_index_walk_down - walk down the index tree (leaf bound)
 * until there are no subnode in the first index entry returns
 * the entry at the bottom left in subnode
 */
struct index_entry *ntfs_index_walk_down(struct index_entry *ie, struct ntfs_index_context *ictx)
{
	struct index_entry *entry;
	struct index_block *ib;
	int err;
	s64 vcn;

	entry = ie;
	do {
		vcn = ntfs_ie_get_vcn(entry);
		if (ictx->is_in_root) {
			ib = kvzalloc(ictx->block_size, GFP_NOFS);
			if (!ib)
				return ERR_PTR(-ENOMEM);
			/*
			 * Descending from root index (level 0) to the first
			 * child level. is_in_root == true implies pindex == 0,
			 * so advance to level 1.
			 */
			ictx->pindex = 1;
			ictx->ir = NULL;
			ictx->ib = ib;
			ictx->is_in_root = false;
		} else {
			/* down from non-zero level */
			err = ntfs_icx_parent_inc(ictx);
			if (err)
				return ERR_PTR(err);
		}

		ictx->parent_pos[ictx->pindex] = 0;
		ictx->parent_vcn[ictx->pindex] = vcn;
		if (!ntfs_ib_read(ictx, vcn, ictx->ib)) {
			ictx->entry = ntfs_ie_get_first(&ictx->ib->index);
			entry = ictx->entry;
		} else
			entry = ERR_PTR(-EIO);
	} while (!IS_ERR(entry) && (entry->flags & INDEX_ENTRY_NODE));

	return entry;
}

/*
 * ntfs_index_walk_up - walk up the index tree (root bound) until
 * there is a valid data entry in parent returns the parent entry
 * or NULL if no more parent.
 * @ie: current index entry
 * @ictx: index context
 */
static struct index_entry *ntfs_index_walk_up(struct index_entry *ie,
		struct ntfs_index_context *ictx)
{
	struct index_entry *entry = ie;
	s64 vcn;

	if (ictx->pindex <= 0)
		return NULL;

	do {
		ictx->pindex--;
		if (!ictx->pindex) {
			/* we have reached the root */
			kfree(ictx->ib);
			ictx->ib = NULL;
			ictx->is_in_root = true;
			/* a new search context is to be allocated */
			if (ictx->actx)
				ntfs_attr_put_search_ctx(ictx->actx);
			ictx->ir = ntfs_ir_lookup(ictx->idx_ni, ictx->name,
						  ictx->name_len, &ictx->actx);
			if (ictx->ir)
				entry = ntfs_ie_get_by_pos(
					&ictx->ir->index,
					ictx->parent_pos[ictx->pindex]);
			else
				entry = ERR_PTR(-EIO);
		} else {
			/* up into non-root node */
			vcn = ictx->parent_vcn[ictx->pindex];
			if (!ntfs_ib_read(ictx, vcn, ictx->ib)) {
				entry = ntfs_ie_get_by_pos(
					&ictx->ib->index,
					ictx->parent_pos[ictx->pindex]);
			} else
				entry = ERR_PTR(-EIO);
		}
		/*
		 * A block (or the root) that cannot be read is an error, not the end of the index: the names beyond it would
		 * otherwise vanish from a listing, and a directory whose only names lie beyond it would be judged empty and freed.
		 */
		if (IS_ERR(entry)) {
			ictx->entry = NULL;
			return entry;
		}
		ictx->entry = entry;
	} while (entry && (ictx->pindex > 0) &&
		 (entry->flags & INDEX_ENTRY_END));
	return entry;
}

/*
 * ntfs_index_next - get next entry in an index according to collating sequence.
 * Returns next entry or NULL if none.
 *
 * Sample layout :
 *
 *                 +---+---+---+---+---+---+---+---+    n ptrs to subnodes
 *                 |   |   | 10| 25| 33|   |   |   |    n-1 keys in between
 *                 +---+---+---+---+---+---+---+---+    no key in last entry
 *                              | A | A
 *                              | | | +-------------------------------+
 *   +--------------------------+ | +-----+                           |
 *   |                            +--+    |                           |
 *   V                               |    V                           |
 * +---+---+---+---+---+---+---+---+ |  +---+---+---+---+---+---+---+---+
 * | 11| 12| 13| 14| 15| 16| 17|   | |  | 26| 27| 28| 29| 30| 31| 32|   |
 * +---+---+---+---+---+---+---+---+ |  +---+---+---+---+---+---+---+---+
 *                               |   |
 *       +-----------------------+   |
 *       |                           |
 *     +---+---+---+---+---+---+---+---+
 *     | 18| 19| 20| 21| 22| 23| 24|   |
 *     +---+---+---+---+---+---+---+---+
 *
 * @ie: current index entry
 * @ictx: index context
 */
struct index_entry *ntfs_index_next(struct index_entry *ie, struct ntfs_index_context *ictx)
{
	struct index_entry *next;
	__le16 flags;

	/*
	 * lookup() may have returned an invalid node
	 * when searching for a partial key
	 * if this happens, walk up
	 */
	if (ie->flags & INDEX_ENTRY_END)
		next = ntfs_index_walk_up(ie, ictx);
	else {
		/*
		 * get next entry in same node
		 * there is always one after any entry with data
		 */
		next = (struct index_entry *)((char *)ie + le16_to_cpu(ie->length));
		++ictx->parent_pos[ictx->pindex];
		flags = next->flags;

		/* walk down if it has a subnode */
		if (flags & INDEX_ENTRY_NODE) {
			if (!ictx->ia_ni) {
				ictx->ia_ni = ntfs_ia_open(ictx, ictx->idx_ni);
				if (!ictx->ia_ni)
					return ERR_PTR(-EIO);
			}

			next = ntfs_index_walk_down(next, ictx);
			if (IS_ERR(next))
				return next;
		} else {

			/* walk up it has no subnode, nor data */
			if (flags & INDEX_ENTRY_END)
				next = ntfs_index_walk_up(next, ictx);
		}
	}

	/*
	 * An END entry below the root is the end of a block with nothing left in it: a leaf with no entry, or a node whose
	 * children were all empty.  That is NOT a valid index: Windows' chkdsk reports an empty leaf as an index error, and our
	 * driver must never leave one.  But a cut plus another system's session can leave one, and the names after it must not
	 * vanish from our listing: go on upward to the entry that follows that subtree, through any chain of such blocks; only
	 * the END of the root ends the index.
	 */
	while (next && !IS_ERR(next) && (next->flags & INDEX_ENTRY_END) && !ictx->is_in_root)
		next = ntfs_index_walk_up(next, ictx);
	if (next && !IS_ERR(next) && (next->flags & INDEX_ENTRY_END))
		next = NULL;

	return next;
}

/*
 * ntfs_index_is_empty - whether the index @name of @ni holds no entry with a key
 *
 * True for a root with its END entry alone, and also for an index whose blocks are all empty leaves (or nodes of them only;
 * an index error our driver never leaves, but one another system or a cut can): a directory in that state has no name and is
 * empty.  Returns 1 empty, 0 not, or a negative error.  The caller holds
 * @ni->mrec_lock, as for any walk of the index.
 */
int ntfs_index_is_empty(struct ntfs_inode *ni, __le16 *name, u32 name_len)
{
	struct ntfs_volume *vol = ni->vol;
	struct ntfs_index_context *ictx;
	struct ntfs_attr_search_ctx *ctx;
	struct index_root *ir;
	struct index_entry *ie;
	int ret;

	ictx = ntfs_index_ctx_get(ni, name, name_len);
	if (!ictx)
		return -ENOMEM;
	ctx = ntfs_attr_get_search_ctx(ni, NULL);
	if (!ctx) {
		ntfs_index_ctx_put(ictx);
		return -ENOMEM;
	}
	if (ntfs_attr_lookup(AT_INDEX_ROOT, name, name_len, CASE_SENSITIVE, 0, NULL, 0, ctx)) {
		ntfs_attr_put_search_ctx(ctx);
		ntfs_index_ctx_put(ictx);
		return -EIO;
	}
	ir = (struct index_root *)((u8 *)ctx->attr + le16_to_cpu(ctx->attr->data.resident.value_offset));
	ictx->ir = ir;
	ictx->actx = ctx;
	ictx->parent_vcn[ictx->pindex] = VCN_INDEX_ROOT_PARENT;
	ictx->is_in_root = true;
	ictx->parent_pos[ictx->pindex] = 0;
	ictx->block_size = le32_to_cpu(ir->index_block_size);
	if (ictx->block_size < NTFS_BLOCK_SIZE) {
		ret = -EIO;
		goto out;
	}
	ictx->vcn_size_bits = vol->cluster_size <= ictx->block_size ? vol->cluster_size_bits : NTFS_BLOCK_SIZE_BITS;
	ictx->cr = ir->collation_rule;
	ie = (struct index_entry *)((u8 *)&ir->index + le32_to_cpu(ir->index.entries_offset));
	if (ie->flags & INDEX_ENTRY_NODE) {
		ictx->ia_ni = ntfs_ia_open(ictx, ictx->idx_ni);
		if (!ictx->ia_ni) {
			ret = -EIO;
			goto out;
		}
		ie = ntfs_index_walk_down(ie, ictx);
	}
	if (ie && !IS_ERR(ie) && (ie->flags & INDEX_ENTRY_END))
		ie = ntfs_index_next(ie, ictx);
	ret = IS_ERR(ie) ? PTR_ERR(ie) : !ie;
out:
	ntfs_index_ctx_put(ictx);
	return ret;
}
