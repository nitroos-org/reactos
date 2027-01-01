/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ngfsck_acc.h - the bounded accessors of the consistency check and its repairs (ngfsck.c).
 *
 * Every on-disk structure the check and the repair parse goes through these: each length, offset and count is checked against
 * its container BEFORE it is used, by subtraction from the container's size (never a sum of two on-disk values, which can wrap).
 * A structure one of them refuses is not parsed any further by its caller.  They depend on the on-disk layout only (no state of
 * the check), so that a test can call them on a buffer it builds (test/ngfsck_acc_test.c).
 */
#ifndef NGFSCK_ACC_H
#define NGFSCK_ACC_H

/*
 * Whether record @m is an extension record: its base reference, as a whole (number and sequence), is not zero. An extension
 * record of $MFT names base record 0 with sequence 1: its record number alone is 0, the reference is not.
 */
static inline bool ngf_rec_is_ext(const struct mft_record *m)
{
	return le64_to_cpu(m->base_mft_record) != 0;
}

/* A record header (fixups applied, @rs bytes): the bytes in use inside the record and the first attribute inside them. */
static inline bool ngf_rec_hdr(const struct mft_record *m, u32 rs, u32 *used, u32 *first)
{
	u32 u = le32_to_cpu(m->bytes_in_use), o = le16_to_cpu(m->attrs_offset);
	if (u > rs || o > u || o < sizeof(struct mft_record) || (o & 7))
		return false;
	*used = u;
	*first = o;
	return true;
}

/*
 * The attribute at *@ofs of a record whose first @used bytes are in use (ngf_rec_hdr): NULL at the end marker (*@bad false) or
 * when anything of it lies outside the record (*@bad true); else the attribute, whose header, name and value (resident) or
 * mapping pairs offset (non-resident) lie inside its own length, and *@ofs moved past it.
 */
static inline struct attr_record *ngf_attr_next(const struct mft_record *m, u32 used, u32 *ofs, bool *bad)
{
	struct attr_record *a;
	u32 alen;
	*bad = true;
	if (*ofs > used || used - *ofs < 8)
		return NULL;
	a = (struct attr_record *)((u8 *)m + *ofs);
	if (a->type == AT_END) {
		*bad = false;
		return NULL;
	}
	alen = le32_to_cpu(a->length);
	if (alen < 24 || (alen & 7) || alen > used - *ofs)
		return NULL;
	if (a->name_length && (le16_to_cpu(a->name_offset) > alen || 2u * a->name_length > alen - le16_to_cpu(a->name_offset)))
		return NULL;
	if (a->non_resident) {
		if (alen < 64 || le16_to_cpu(a->data.non_resident.mapping_pairs_offset) >= alen)
			return NULL;
	} else {
		u32 vo = le16_to_cpu(a->data.resident.value_offset), vl = le32_to_cpu(a->data.resident.value_length);
		if (vo > alen || vl > alen - vo)
			return NULL;
	}
	*ofs += alen;
	*bad = false;
	return a;
}

/* The value of a resident attribute ngf_attr_next returned, and its length in *@vl. */
static inline u8 *ngf_res_val(struct attr_record *a, u32 *vl)
{
	*vl = le32_to_cpu(a->data.resident.value_length);
	return (u8 *)a + le16_to_cpu(a->data.resident.value_offset);
}

/*
 * The value of a resident attribute the core's attribute lookup returned (the core bounds an attribute's length and name inside
 * its record, not a resident value): NULL unless the value lies inside the attribute and the attribute inside @rs bytes.
 */
static inline u8 *ngf_ctx_val(struct attr_record *a, u32 rs, u32 *vl)
{
	u32 alen = le32_to_cpu(a->length), vo = le16_to_cpu(a->data.resident.value_offset);
	*vl = le32_to_cpu(a->data.resident.value_length);
	if (a->non_resident || alen > rs || vo > alen || *vl > alen - vo)
		return NULL;
	return (u8 *)a + vo;
}

/* A $FILE_NAME (an attribute value or an index key) of @len bytes: its name inside @len. */
static inline bool ngf_fn_ok(const struct file_name_attr *fn, u32 len)
{
	return len >= sizeof(*fn) && fn->file_name_length <= (len - sizeof(*fn)) / 2;
}

/* Whether a key of @len bytes can be collated by rule @cr: the file name collation reads as many characters as the name says. */
static inline bool ngf_key_ok(__le32 cr, const void *key, u32 len)
{
	return cr != COLLATION_FILE_NAME || ngf_fn_ok(key, len);
}

/*
 * An index header with @room bytes after its start (the rest of the root's value, or of the block): its entries start after the
 * header, end inside @room, and leave room for the end entry.  Its allocated_size is never trusted as a bound: @room is.
 */
static inline bool ngf_ih_ok(const struct index_header *ih, u32 room)
{
	u32 eo = le32_to_cpu(ih->entries_offset), il = le32_to_cpu(ih->index_length);
	return il <= room && eo <= il && eo >= sizeof(struct index_header) && il - eo >= sizeof(struct index_entry_header);
}

/*
 * The index entry at @ofs of entries ending at @end (both from an ngf_ih_ok header): NULL unless its length lies inside
 * [@ofs, @end), its key inside its length, and a node entry's subnode VCN after the key; *@len its length.
 */
static inline struct index_entry *ngf_ie_at(const struct index_header *ih, u32 ofs, u32 end, u32 *len)
{
	struct index_entry *ie;
	u32 l, kl;
	if (ofs > end || end - ofs < sizeof(struct index_entry_header))
		return NULL;
	ie = (struct index_entry *)((u8 *)ih + ofs);
	l = le16_to_cpu(ie->length);
	kl = le16_to_cpu(ie->key_length);
	if (l < sizeof(struct index_entry_header) || l > end - ofs || kl > l - sizeof(struct index_entry_header))
		return NULL;
	if ((ie->flags & INDEX_ENTRY_NODE) && (l < sizeof(struct index_entry_header) + 8 ||
					       kl > l - sizeof(struct index_entry_header) - 8))
		return NULL;
	*len = l;
	return ie;
}

/*
 * Whether an entry of the header @ih (@room bytes after its start) points at a subnode.  Only the entries inside the header are
 * looked at: a header or an entry that is not well formed ends the search.
 */
static inline bool ngf_ih_has_node(const struct index_header *ih, u32 room)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length), len;
	struct index_entry *ie;
	if (!ngf_ih_ok(ih, room))
		return false;
	while ((ie = ngf_ie_at(ih, ofs, end, &len))) {
		if (ie->flags & INDEX_ENTRY_NODE)
			return true;
		if (ie->flags & INDEX_ENTRY_END)
			break;
		ofs += len;
	}
	return false;
}

/* An index block size from disk: a power of two from 512 bytes to 64 KiB.  Any other value is not divided by. */
static inline bool ngf_ibs_ok(u32 ibs)
{
	return ibs >= 512 && ibs <= 65536 && !(ibs & (ibs - 1));
}

/*
 * A subnode VCN from disk to the byte position of its block in an allocation of @size bytes (@ibs-byte blocks, a VCN is
 * 1 << @vbits bytes): false unless the block size is valid and the block lies wholly inside the allocation (no shift or sum
 * that can overflow).
 */
static inline bool ngf_vcn_pos(s64 vcn, u8 vbits, u32 ibs, s64 size, s64 *pos)
{
	if (!ngf_ibs_ok(ibs) || vcn < 0 || size < (s64)ibs || vcn > ((size - ibs) >> vbits))
		return false;
	*pos = vcn << vbits;
	return !(*pos % ibs);
}

/*
 * A subnode VCN from disk to its block number (@ibs-byte blocks), or ~0 when it is negative, the shift would overflow or the
 * block size is not valid (a directory without an index allocation is walked whatever its root says the block size is).
 */
static inline u64 ngf_vcn_bn(s64 vcn, u8 vbits, u32 ibs)
{
	if (!ngf_ibs_ok(ibs) || vcn < 0 || (u64)vcn > (~0ULL >> vbits))
		return ~0ULL;
	return ((u64)vcn << vbits) / ibs;
}

/* A whole record (fixups applied, @rs bytes): its header and every attribute up to the end marker pass the accessors. */
static inline bool ngf_rec_valid(const struct mft_record *m, u32 rs)
{
	u32 used, ofs;
	bool bad;
	if (!ngf_rec_hdr(m, rs, &used, &ofs))
		return false;
	while (ngf_attr_next(m, used, &ofs, &bad))
		;
	return !bad;
}

/* A leaf index block's header (in a block of @ibs bytes) whose first entry is the end entry: an empty leaf. */
static inline bool ngf_leaf_noentry(const struct index_header *ih, u32 ibs)
{
	u32 len;
	struct index_entry *ie;
	if ((ih->flags & INDEX_NODE) || ibs <= offsetof(struct index_block, index) ||
	    !ngf_ih_ok(ih, ibs - offsetof(struct index_block, index)))
		return false;
	ie = ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), le32_to_cpu(ih->index_length), &len);
	return ie && (ie->flags & INDEX_ENTRY_END);
}

/* An index block (fixups applied) of @ibs bytes: INDX magic and a header inside the block. */
static inline bool ngf_ib_ok(const struct index_block *ib, u32 ibs)
{
	return ntfs_is_indx_record(ib->magic) && ibs > offsetof(struct index_block, index) &&
	       ngf_ih_ok(&ib->index, ibs - offsetof(struct index_block, index));
}

/*
 * Room left in an index node of @room bytes (min of the block's real room and the allocated_size it claims) for replacing an
 * entry of @len bytes by one of @nlen bytes in entries ending at @end: true when the grown entries fit (no sum that can wrap).
 */
static inline bool ngf_ih_grow_ok(u32 room, u32 end, u32 len, u32 nlen)
{
	return len <= end && end - len <= room && nlen <= room - (end - len);
}

/*
 * Hash of what an index entry and the $FILE_NAME it copies have in common: parent reference, namespace, the name.  32 bits:
 * different names can have the same hash (test/ngfsck_acc_test.c has two), so it only picks candidates; a name is matched by
 * its whole key (ngf_fn_key_eq, ngf_fn_same).
 */
static inline u32 ngf_fnhash(const struct file_name_attr *fn)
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

/*
 * A name's whole key, packed: what an index entry's key and the $FILE_NAME it copies have in common, the identity of a name in a
 * directory: the parent reference (8 bytes as on disk), the namespace, the length in characters, the name.  @fn has passed
 * ngf_fn_ok.  Its length in bytes is NGF_KEY_LEN(@fn->file_name_length), at most NGF_KEY_MAX.
 */
#define NGF_KEY_LEN(n) (10u + 2u * (n))
#define NGF_KEY_MAX NGF_KEY_LEN(255)
static inline u32 ngf_key_pack(const struct file_name_attr *fn, u8 *out)
{
	memcpy(out, &fn->parent_directory, 8);
	out[8] = fn->file_name_type;
	out[9] = fn->file_name_length;
	memcpy(out + 10, fn->file_name, 2u * fn->file_name_length);
	return NGF_KEY_LEN(fn->file_name_length);
}

/* Whether $FILE_NAME @fn (it passed ngf_fn_ok) is the name of packed key @pk: every byte of the key equal (never a hash). */
static inline bool ngf_fn_key_eq(const struct file_name_attr *fn, const u8 *pk)
{
	return !memcmp(pk, &fn->parent_directory, 8) && pk[8] == fn->file_name_type && pk[9] == fn->file_name_length &&
	       !memcmp(pk + 10, fn->file_name, 2u * fn->file_name_length);
}

/* Whether two $FILE_NAMEs (both passed ngf_fn_ok) are the same name: parent reference, namespace, length and name equal. */
static inline bool ngf_fn_same(const struct file_name_attr *a, const struct file_name_attr *b)
{
	return !memcmp(&a->parent_directory, &b->parent_directory, 8) && a->file_name_type == b->file_name_type &&
	       a->file_name_length == b->file_name_length && !memcmp(a->file_name, b->file_name, 2u * a->file_name_length);
}

/* A collation of two index entries' keys: <0, 0, >0, or NGF_KCMP_BAD when it cannot tell. */
#define NGF_KCMP_BAD 0x7fffffff
typedef int (*ngf_kcmp_fn)(void *ctx, const struct index_entry *a, const struct index_entry *b);

/*
 * How the keys of the leaf @ih (in a block of @ibs bytes) lie against the range after @lo and before @hi (NULL: open), by @cmp:
 * 1 every key inside, -1 every key outside, 0 some of each, no key, a node, a header or entry outside the block, or a key that
 * does not collate.
 */
static inline int ngf_leaf_side(struct index_header *ih, u32 ibs, const struct index_entry *lo, const struct index_entry *hi,
				ngf_kcmp_fn cmp, void *ctx)
{
	u32 ofs = le32_to_cpu(ih->entries_offset), end = le32_to_cpu(ih->index_length), nin = 0, nout = 0;
	if ((ih->flags & INDEX_NODE) || ibs <= offsetof(struct index_block, index) ||
	    !ngf_ih_ok(ih, ibs - offsetof(struct index_block, index)))
		return 0;
	for (;;) {
		u32 len;
		struct index_entry *ie = ngf_ie_at(ih, ofs, end, &len);
		int a, b;
		if (!ie)
			return 0;
		if (ie->flags & INDEX_ENTRY_END)
			break;
		a = lo ? cmp(ctx, ie, lo) : 1;
		b = hi ? cmp(ctx, ie, hi) : -1;
		if (a == NGF_KCMP_BAD || b == NGF_KCMP_BAD)
			return 0;
		if (a > 0 && b < 0)
			nin++;
		else
			nout++;
		ofs += len;
	}
	return nin && !nout ? 1 : nout && !nin ? -1 : 0;
}

/*
 * A block two node entries name: @first and @second are where its keys lie against each entry's range (ngf_leaf_side).  2: the
 * second entry is stale (every key in the first's range, none in the second's); 1: the first is; 0: not decided.
 */
static inline int ngf_two_parent_stale(int first, int second)
{
	return first == 1 && second == -1 ? 2 : first == -1 && second == 1 ? 1 : 0;
}

#endif
