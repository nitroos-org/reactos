// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ngfsck_acc_test.c - unit test of the consistency check's bounded accessors (core/ngfsck_acc.h), run on the build host:
 *
 *   gcc -O1 -Wall -Werror -D__KERNEL__ -I drivers/filesystems/ntfsng/shim/include -I drivers/filesystems/ntfsng/fs \
 *       -I drivers/filesystems/ntfsng/core -o ngfsck_acc_test drivers/filesystems/ntfsng/test/ngfsck_acc_test.c && ./ngfsck_acc_test
 *
 * Each case builds a record, an index header or an entry in a buffer, with one field set to a hostile value, and checks that the
 * accessor refuses it (and accepts the well-formed one).  Exit status 0 when every case passes.
 */
#include <stdio.h>
#include <string.h>
#include "ntfs/layout.h"
#include "ngfsck_acc.h"

static int fails, cases;

#define CHECK(cond, what) do { cases++; if (!(cond)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, what); } } while (0)

#define RS 1024u
#define IBS 4096u

static u8 rec[RS];

/* A record: header, $STANDARD_INFORMATION (resident, 72 bytes), $FILE_NAME (resident), $ATTRIBUTE_LIST (resident), end. */
static u32 build_record(void)
{
	struct mft_record *m = (struct mft_record *)rec;
	struct attr_record *a;
	struct file_name_attr *fn;
	u32 o = 56;
	memset(rec, 0, sizeof(rec));
	m->magic = magic_FILE;
	m->attrs_offset = cpu_to_le16(o);
	m->flags = MFT_RECORD_IN_USE;
	m->bytes_allocated = cpu_to_le32(RS);
	/* $STANDARD_INFORMATION */
	a = (struct attr_record *)(rec + o);
	a->type = AT_STANDARD_INFORMATION;
	a->length = cpu_to_le32(24 + 72);
	a->data.resident.value_offset = cpu_to_le16(24);
	a->data.resident.value_length = cpu_to_le32(72);
	o += 24 + 72;
	/* $FILE_NAME "ab" */
	a = (struct attr_record *)(rec + o);
	a->type = AT_FILE_NAME;
	a->length = cpu_to_le32((24 + sizeof(*fn) + 4 + 7) & ~7u);
	a->data.resident.value_offset = cpu_to_le16(24);
	a->data.resident.value_length = cpu_to_le32(sizeof(*fn) + 4);
	fn = (struct file_name_attr *)((u8 *)a + 24);
	fn->file_name_length = 2;
	o += le32_to_cpu(a->length);
	/* $ATTRIBUTE_LIST, resident, 32 bytes */
	a = (struct attr_record *)(rec + o);
	a->type = AT_ATTRIBUTE_LIST;
	a->length = cpu_to_le32(24 + 32);
	a->data.resident.value_offset = cpu_to_le16(24);
	a->data.resident.value_length = cpu_to_le32(32);
	o += 24 + 32;
	*(__le32 *)(rec + o) = AT_END;
	o += 8;
	m->bytes_in_use = cpu_to_le32(o);
	return o;
}

/* The attribute of type @t in the built record. */
static struct attr_record *attr_of(__le32 t)
{
	u32 o = 56;
	for (;;) {
		struct attr_record *a = (struct attr_record *)(rec + o);
		if (a->type == t)
			return a;
		o += le32_to_cpu(a->length);
	}
}

static void test_records(void)
{
	struct mft_record *m = (struct mft_record *)rec;
	struct attr_record *a;
	u32 used = 0, ofs = 0, vl;
	bool bad;
	int n = 0;

	build_record();
	CHECK(ngf_rec_valid(m, RS), "a well-formed record is valid");
	CHECK(ngf_rec_hdr(m, RS, &used, &ofs), "a well-formed header");
	while ((a = ngf_attr_next(m, used, &ofs, &bad)))
		n++;
	CHECK(n == 3 && !bad, "three attributes, then the end marker");

	/* A resident $ATTRIBUTE_LIST whose value_length is 0xFFFFFFFF (value_offset + value_length wraps). */
	build_record();
	attr_of(AT_ATTRIBUTE_LIST)->data.resident.value_length = cpu_to_le32(0xFFFFFFFFu);
	CHECK(!ngf_rec_valid(m, RS), "list value_length 0xFFFFFFFF refused");
	CHECK(!ngf_ctx_val(attr_of(AT_ATTRIBUTE_LIST), RS, &vl), "the core-side value accessor refuses it too");
	build_record();
	attr_of(AT_ATTRIBUTE_LIST)->data.resident.value_offset = cpu_to_le16(0xFFFF);
	CHECK(!ngf_rec_valid(m, RS), "value_offset past the attribute refused");
	build_record();
	attr_of(AT_ATTRIBUTE_LIST)->data.resident.value_length = cpu_to_le32(33);
	CHECK(!ngf_rec_valid(m, RS), "a value one byte past its attribute refused");

	/* Attribute lengths. */
	build_record();
	attr_of(AT_FILE_NAME)->length = cpu_to_le32(0);
	CHECK(!ngf_rec_valid(m, RS), "attribute length 0 refused");
	build_record();
	attr_of(AT_FILE_NAME)->length = cpu_to_le32(0xFFFFFFF8u);
	CHECK(!ngf_rec_valid(m, RS), "attribute length 0xFFFFFFF8 refused");
	build_record();
	attr_of(AT_FILE_NAME)->length = cpu_to_le32(le32_to_cpu(attr_of(AT_FILE_NAME)->length) + 4);
	CHECK(!ngf_rec_valid(m, RS), "attribute length not a multiple of 8 refused");

	/* Names. */
	build_record();
	attr_of(AT_FILE_NAME)->name_length = 255;
	attr_of(AT_FILE_NAME)->name_offset = cpu_to_le16(24);
	CHECK(!ngf_rec_valid(m, RS), "a name past its attribute refused");

	/* Non-resident: mapping pairs offset. */
	build_record();
	a = attr_of(AT_ATTRIBUTE_LIST);
	a->non_resident = 1;
	CHECK(!ngf_rec_valid(m, RS), "a non-resident attribute shorter than its header refused");

	/* The header. */
	build_record();
	m->bytes_in_use = cpu_to_le32(RS + 8);
	CHECK(!ngf_rec_valid(m, RS), "bytes_in_use past the record refused");
	build_record();
	m->attrs_offset = cpu_to_le16(0xFFF8);
	CHECK(!ngf_rec_valid(m, RS), "attrs_offset past the bytes in use refused");
	build_record();
	m->attrs_offset = cpu_to_le16(8);
	CHECK(!ngf_rec_valid(m, RS), "attrs_offset inside the header refused");
	build_record();
	*(__le32 *)(rec + le32_to_cpu(m->bytes_in_use) - 8) = AT_STANDARD_INFORMATION;
	CHECK(!ngf_rec_valid(m, RS), "no end marker refused");

	/* $FILE_NAME values and keys. */
	{
		struct file_name_attr fn = { 0 };
		fn.file_name_length = 255;
		CHECK(!ngf_fn_ok(&fn, sizeof(fn) + 2), "a name longer than its value refused");
		CHECK(ngf_fn_ok(&fn, sizeof(fn) + 510), "a 255-character name in its value");
		CHECK(!ngf_fn_ok(&fn, 4), "a value shorter than a $FILE_NAME refused");
		CHECK(!ngf_key_ok(COLLATION_FILE_NAME, &fn, sizeof(fn) + 2), "a key whose name is longer is not collated");
		CHECK(!ngf_key_ok(COLLATION_FILE_NAME, &fn, 0), "an empty key is not collated as a name");
		CHECK(ngf_key_ok(COLLATION_FILE_NAME, &fn, sizeof(fn) + 510), "a key that holds its name is collated");
		CHECK(ngf_key_ok(COLLATION_NTOFS_ULONG, &fn, 4), "the other rules bound their keys by the length");
	}
}

static u8 blk[IBS];

/* An index block: header, one leaf entry with a 0x52-byte key, the end entry. */
static struct index_header *build_block(void)
{
	struct index_block *ib = (struct index_block *)blk;
	struct index_header *ih = &ib->index;
	struct index_entry *ie;
	u32 o = sizeof(struct index_header);
	memset(blk, 0, sizeof(blk));
	ib->magic = magic_INDX;
	ih->entries_offset = cpu_to_le32(o);
	ie = (struct index_entry *)((u8 *)ih + o);
	ie->length = cpu_to_le16(0x68);
	ie->key_length = cpu_to_le16(0x52);
	o += 0x68;
	ie = (struct index_entry *)((u8 *)ih + o);
	ie->length = cpu_to_le16(sizeof(struct index_entry_header));
	ie->flags = INDEX_ENTRY_END;
	o += sizeof(struct index_entry_header);
	ih->index_length = cpu_to_le32(o);
	ih->allocated_size = cpu_to_le32(IBS - offsetof(struct index_block, index));
	return ih;
}

static void test_index(void)
{
	struct index_header *ih;
	struct index_entry *ie;
	u32 room = IBS - offsetof(struct index_block, index), len, end;

	ih = build_block();
	CHECK(ngf_ib_ok((struct index_block *)blk, IBS), "a well-formed block");
	end = le32_to_cpu(ih->index_length);
	ie = ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), end, &len);
	CHECK(ie && len == 0x68, "its first entry");
	ie = ngf_ie_at(ih, le32_to_cpu(ih->entries_offset) + len, end, &len);
	CHECK(ie && (ie->flags & INDEX_ENTRY_END), "its end entry");
	CHECK(!ngf_leaf_noentry(ih, IBS), "a leaf with an entry is not empty");

	/* A block whose index_length is 0xFFFFFFF0 (e.g. the held-whole sibling block of a node split cut short). */
	ih = build_block();
	ih->index_length = cpu_to_le32(0xFFFFFFF0u);
	CHECK(!ngf_ib_ok((struct index_block *)blk, IBS), "block index_length 0xFFFFFFF0 refused");
	CHECK(!ngf_ih_ok(ih, room), "the header accessor refuses it");
	ih = build_block();
	ih->entries_offset = cpu_to_le32(0xFFFFFFF0u);
	CHECK(!ngf_ih_ok(ih, room), "entries_offset past index_length refused");
	ih = build_block();
	ih->entries_offset = cpu_to_le32(8);
	CHECK(!ngf_ih_ok(ih, room), "entries_offset inside the header refused");
	ih = build_block();
	ih->index_length = cpu_to_le32(room + 8);
	CHECK(!ngf_ih_ok(ih, room), "index_length one entry past the block refused");
	ih = build_block();
	((struct index_block *)blk)->magic = magic_FILE;
	CHECK(!ngf_ib_ok((struct index_block *)blk, IBS), "no INDX magic refused");

	/* Entries. */
	ih = build_block();
	end = le32_to_cpu(ih->index_length);
	ie = (struct index_entry *)((u8 *)ih + le32_to_cpu(ih->entries_offset));
	ie->length = cpu_to_le16(0);
	CHECK(!ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), end, &len), "entry length 0 refused");
	ie->length = cpu_to_le16(0xFFF8);
	CHECK(!ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), end, &len), "entry length past the entries refused");
	ie->length = cpu_to_le16(0x68);
	ie->key_length = cpu_to_le16(0x60);
	CHECK(!ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), end, &len), "a key past its entry refused");
	ie->key_length = cpu_to_le16(0x52);
	ie->flags = INDEX_ENTRY_NODE;
	CHECK(!ngf_ie_at(ih, le32_to_cpu(ih->entries_offset), end, &len), "a node entry whose VCN overlaps its key refused");
	CHECK(!ngf_ie_at(ih, 0xFFFFFFF8u, end, &len), "an entry offset that would wrap refused");
	CHECK(!ngf_ie_at(ih, end - 8, end, &len), "an entry header past the entries refused");

	/* An empty leaf. */
	ih = build_block();
	ie = (struct index_entry *)((u8 *)ih + le32_to_cpu(ih->entries_offset));
	ie->length = cpu_to_le16(sizeof(struct index_entry_header));
	ie->key_length = 0;
	ie->flags = INDEX_ENTRY_END;
	ih->index_length = cpu_to_le32(le32_to_cpu(ih->entries_offset) + sizeof(struct index_entry_header));
	CHECK(ngf_leaf_noentry(ih, IBS), "an empty leaf");
	ih->index_length = cpu_to_le32(0xFFFFFFF0u);
	CHECK(!ngf_leaf_noentry(ih, IBS), "an empty-leaf test on a bad header is false");
}

static void test_grow_and_vcns(void)
{
	u32 room = IBS - offsetof(struct index_block, index);
	s64 pos;

	/* allocated_size 0xFFFFFFFF on the medium: the room is the block's, not that value. */
	u32 r2 = room < 0xFFFFFFFFu ? room : 0xFFFFFFFFu;
	CHECK(!ngf_ih_grow_ok(r2, room - 16, 24, 1024), "a predecessor that does not fit the block refused");
	CHECK(ngf_ih_grow_ok(r2, 200, 24, 104), "a predecessor that fits");
	CHECK(!ngf_ih_grow_ok(r2, 16, 24, 8), "an entry longer than the entries refused");
	CHECK(!ngf_ih_grow_ok(r2, 200, 24, 0xFFFFFFF0u), "a grown length that would wrap refused");

	CHECK(!ngf_vcn_pos(-1, 12, IBS, 1 << 20, &pos), "a negative VCN refused");
	CHECK(!ngf_vcn_pos(1LL << 60, 12, IBS, 1 << 20, &pos), "a VCN whose shift overflows refused");
	CHECK(!ngf_vcn_pos(256, 12, IBS, 1 << 20, &pos), "a VCN at the end of the allocation refused");
	CHECK(ngf_vcn_pos(255, 12, IBS, 1 << 20, &pos) && pos == 255 << 12, "the last block");
	CHECK(!ngf_vcn_pos(0, 12, IBS, 100, &pos), "an allocation smaller than a block refused");
	CHECK(ngf_vcn_bn(1LL << 62, 12, IBS) == ~0ULL, "a block number whose shift overflows refused");
	CHECK(ngf_vcn_bn(-5, 12, IBS) == ~0ULL, "a negative block number refused");
	CHECK(ngf_vcn_bn(3, 12, IBS) == 3, "VCN 3 of 4 KiB blocks is block 3");
}

/* Block sizes no index can have: nothing is divided by them. */
static void test_block_sizes(void)
{
	static const u32 bad[] = { 0, 1, 256, 511, 513, 4095, 4097, 6144, 65535, 65537, 131072, 0x80000000u, 0xFFFFFFFFu };
	u32 i, ibs;
	s64 pos;

	for (i = 0; i < ARRAY_SIZE(bad); i++) {
		CHECK(!ngf_ibs_ok(bad[i]), "a block size that is not a power of two from 512 to 65536 refused");
		CHECK(ngf_vcn_bn(0, 9, bad[i]) == ~0ULL, "no block number with such a size");
		CHECK(ngf_vcn_bn(8, 12, bad[i]) == ~0ULL, "no block number with such a size, a later block");
		CHECK(!ngf_vcn_pos(0, 9, bad[i], 1LL << 40, &pos), "no position with such a size");
	}
	for (ibs = 512; ibs <= 65536; ibs *= 2) {
		CHECK(ngf_ibs_ok(ibs), "a valid block size");
		CHECK(ngf_vcn_bn(2 * (ibs / 512), 9, ibs) == 2, "block 2 of a valid size");
		CHECK(ngf_vcn_pos(ibs / 512, 9, ibs, 2 * ibs, &pos) && pos == ibs, "the last block of a valid size");
	}
}

/* Subnode pointers of a root: found in the entries inside the header, nowhere else. */
static void test_node_entries(void)
{
	u8 buf[256];
	struct index_header *ih = (struct index_header *)buf;
	struct index_entry *a = (struct index_entry *)(buf + 16), *b = (struct index_entry *)(buf + 16 + 24);
	memset(buf, 0, sizeof(buf));
	ih->entries_offset = cpu_to_le32(16);
	ih->index_length = cpu_to_le32(16 + 24 + 24);
	ih->allocated_size = cpu_to_le32(16 + 24 + 24);
	a->length = cpu_to_le16(24);
	a->key_length = cpu_to_le16(0);
	b->length = cpu_to_le16(24);
	b->flags = INDEX_ENTRY_END;
	CHECK(!ngf_ih_has_node(ih, 16 + 48), "a root of leaf entries has no subnode");
	a->flags = INDEX_ENTRY_NODE;
	CHECK(ngf_ih_has_node(ih, 16 + 48), "a node entry before the end entry");
	a->flags = 0;
	b->flags = INDEX_ENTRY_END | INDEX_ENTRY_NODE;
	CHECK(ngf_ih_has_node(ih, 16 + 48), "the end entry points at a subnode");
	CHECK(!ngf_ih_has_node(ih, 16 + 40), "a header outside its room is not searched");
	a->length = 0;
	CHECK(!ngf_ih_has_node(ih, 16 + 48), "an entry of length 0 ends the search");
	a->length = cpu_to_le16(24);
	a->flags = INDEX_ENTRY_END;
	CHECK(!ngf_ih_has_node(ih, 16 + 48), "entries after the end entry are not looked at");
}

/* A $FILE_NAME of @name (ASCII) in directory record 5 sequence 5, namespace @type, in @buf. */
static struct file_name_attr *build_name(u8 *buf, const char *name, u8 type)
{
	struct file_name_attr *fn = (struct file_name_attr *)buf;
	u32 i, n = strlen(name);
	memset(buf, 0, sizeof(*fn) + 2 * n);
	fn->parent_directory = cpu_to_le64(5 | (5ULL << 48));
	fn->file_name_type = type;
	fn->file_name_length = n;
	for (i = 0; i < n; i++)
		fn->file_name[i] = cpu_to_le16(name[i]);
	return fn;
}

/* Identity of a name by its whole key, the hash only a filter. */
static void test_keys(void)
{
	u8 b1[600], b2[600], b3[600], pk[NGF_KEY_MAX];
	struct file_name_attr *x = build_name(b1, "a9t4y", FILE_NAME_WIN32);
	struct file_name_attr *y = build_name(b2, "bh2md", FILE_NAME_WIN32);
	struct file_name_attr *z = build_name(b3, "a9t4y", FILE_NAME_WIN32);

	/* Two different names in one directory whose 32-bit hashes are equal: taken for one, a clean volume went read-only. */
	CHECK(ngf_fnhash(x) == ngf_fnhash(y), "a9t4y and bh2md in record 5 have the same hash");
	CHECK(!ngf_fn_same(x, y), "two names with the same hash are not the same name");
	CHECK(ngf_fn_same(x, z), "the same name is the same name");
	CHECK(ngf_key_pack(x, pk) == NGF_KEY_LEN(5), "a packed key is 10 + 2 * length bytes");
	CHECK(ngf_fn_key_eq(x, pk), "a name equals its own packed key");
	CHECK(!ngf_fn_key_eq(y, pk), "a name with the same hash does not equal the packed key");
	z->file_name_type = FILE_NAME_DOS;
	CHECK(!ngf_fn_key_eq(z, pk) && !ngf_fn_same(x, z), "another namespace is another name");
	z->file_name_type = FILE_NAME_WIN32;
	z->parent_directory = cpu_to_le64(5 | (6ULL << 48));
	CHECK(!ngf_fn_key_eq(z, pk) && !ngf_fn_same(x, z), "another parent sequence number is another name");
	build_name(b3, "a9t4", FILE_NAME_WIN32);
	CHECK(!ngf_fn_key_eq(z, pk) && !ngf_fn_same(x, z), "a prefix is another name");
	build_name(b3, "a9t4Y", FILE_NAME_WIN32);
	CHECK(!ngf_fn_key_eq(z, pk), "case differs: another key");
	CHECK(NGF_KEY_MAX == 520, "the longest key fits NGF_KEY_MAX");
}

/* Entries' keys compared by name, code unit by code unit (the test's stand-in for the $I30 collation). */
static int cmp_names(void *ctx, const struct index_entry *a, const struct index_entry *b)
{
	const struct file_name_attr *x = &a->key.file_name, *y = &b->key.file_name;
	u32 i, n = x->file_name_length < y->file_name_length ? x->file_name_length : y->file_name_length;
	(void)ctx;
	for (i = 0; i < n; i++)
		if (le16_to_cpu(x->file_name[i]) != le16_to_cpu(y->file_name[i]))
			return le16_to_cpu(x->file_name[i]) < le16_to_cpu(y->file_name[i]) ? -1 : 1;
	return x->file_name_length < y->file_name_length ? -1 : x->file_name_length > y->file_name_length;
}

/* As cmp_names, but a key equal to the name @ctx (ASCII) does not collate (the core's collation returning -EINVAL). */
static int cmp_bad_on(void *ctx, const struct index_entry *a, const struct index_entry *b)
{
	const char *bad = ctx;
	const struct file_name_attr *x = &a->key.file_name;
	u32 i;
	if (x->file_name_length == strlen(bad)) {
		for (i = 0; i < x->file_name_length && le16_to_cpu(x->file_name[i]) == (u8)bad[i]; i++)
			;
		if (i == x->file_name_length)
			return NGF_KCMP_BAD;
	}
	return cmp_names(NULL, a, b);
}

/* An index entry holding the key @name (alone, in @buf). */
static struct index_entry *build_key(u8 *buf, const char *name)
{
	struct index_entry *ie = (struct index_entry *)buf;
	u32 kl = sizeof(struct file_name_attr) + 2 * strlen(name);
	memset(buf, 0, 16);
	build_name((u8 *)&ie->key.file_name, name, FILE_NAME_WIN32);
	ie->key_length = cpu_to_le16(kl);
	ie->length = cpu_to_le16((16 + kl + 7) & ~7u);
	return ie;
}

/* A leaf block holding the keys @names (sorted), then the end entry. */
static struct index_header *build_leaf(const char *const *names, int n)
{
	struct index_block *ib = (struct index_block *)blk;
	struct index_header *ih = &ib->index;
	u32 o = sizeof(struct index_header);
	int i;
	memset(blk, 0, sizeof(blk));
	ib->magic = magic_INDX;
	ih->entries_offset = cpu_to_le32(o);
	for (i = 0; i < n; i++) {
		struct index_entry *ie = build_key((u8 *)ih + o, names[i]);
		o += le16_to_cpu(ie->length);
	}
	((struct index_entry *)((u8 *)ih + o))->length = cpu_to_le16(sizeof(struct index_entry_header));
	((struct index_entry *)((u8 *)ih + o))->flags = INDEX_ENTRY_END;
	o += sizeof(struct index_entry_header);
	ih->index_length = cpu_to_le32(o);
	ih->allocated_size = cpu_to_le32(IBS - offsetof(struct index_block, index));
	return ih;
}

/*
 * A block two node entries name: a leaf whose keys lie wholly in one entry's range and wholly outside the other's decides which
 * entry is stale; anything else is not decided.  (The shape of a split or a merge half done: a block freed and used again.)
 */
static void test_two_parents(void)
{
	static const char *const keys[] = { "NT3REN-549931", "NT3REN-6", "NUOLPL~1.I7Q" };
	u8 l1[600], h1[600], l2[600], h2[600];
	struct index_entry *lo1 = build_key(l1, "NT3REN-546263"), *hi1 = build_key(h1, "NVE-AR~1");
	struct index_entry *lo2 = build_key(l2, "XZGIU_~1.I0Y"), *hi2 = build_key(h2, "X~~UBS~1");
	struct index_header *ih = build_leaf(keys, 3);
	int in, out;

	in = ngf_leaf_side(ih, IBS, lo1, hi1, cmp_names, NULL);
	out = ngf_leaf_side(ih, IBS, lo2, hi2, cmp_names, NULL);
	CHECK(in == 1, "every key inside the true parent's range");
	CHECK(out == -1, "every key outside the stale parent's range");
	CHECK(ngf_two_parent_stale(in, out) == 2, "the second parent is the stale one");
	CHECK(ngf_two_parent_stale(out, in) == 1, "the first parent is the stale one");
	CHECK(ngf_leaf_side(ih, IBS, NULL, hi1, cmp_names, NULL) == 1, "open lower bound");
	CHECK(ngf_leaf_side(ih, IBS, lo2, NULL, cmp_names, NULL) == -1, "open upper bound, keys below it");
	/* A key on the bound is not inside (the separator itself is in the parent). */
	CHECK(ngf_leaf_side(ih, IBS, build_key(l2, "NT3REN-549931"), hi1, cmp_names, NULL) == 0, "a key equal to the lower bound: mixed");
	/* Keys on both sides of a bound: not decided. */
	CHECK(ngf_leaf_side(ih, IBS, lo1, build_key(h2, "NT3REN-7"), cmp_names, NULL) == 0, "keys on both sides: mixed");
	CHECK(ngf_two_parent_stale(1, 0) == 0 && ngf_two_parent_stale(0, -1) == 0 && ngf_two_parent_stale(1, 1) == 0 &&
	      ngf_two_parent_stale(-1, -1) == 0, "both inside, both outside, or mixed: not decided");
	/* A node, an empty leaf, a header out of its block: 0. */
	ih->flags |= INDEX_NODE;
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_names, NULL) == 0, "a node is not decided");
	ih = build_leaf(keys, 0);
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_names, NULL) == 0, "an empty leaf is not decided");
	ih = build_leaf(keys, 3);
	ih->index_length = cpu_to_le32(0xFFFFFFF0u);
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_names, NULL) == 0, "a header past its block is not decided");
	ih = build_leaf(keys, 3);
	((struct index_entry *)((u8 *)ih + sizeof(struct index_header)))->length = cpu_to_le16(0xFFF8);
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_names, NULL) == 0, "an entry past its block is not decided");
	/* A key the collation cannot place (NGF_KCMP_BAD from either bound): not decided, whatever the other keys say. */
	ih = build_leaf(keys, 3);
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_bad_on, (void *)"NT3REN-6") == 0, "a key that does not collate: not decided");
	CHECK(ngf_leaf_side(ih, IBS, lo2, hi2, cmp_bad_on, (void *)"NT3REN-6") == 0, "the same against the other range: not decided");
	CHECK(ngf_leaf_side(ih, IBS, lo1, hi1, cmp_bad_on, (void *)"NOT-IN-LEAF") == 1, "the bad key absent: decided as before");
}

/*
 * Base or extension record: the whole base reference decides. An extension record of $MFT names base record 0 with sequence 1
 * (record number 0 alone would take it for a base record, and the check then found $MFT's attribute list not matching).
 */
static void test_ext_records(void)
{
	struct mft_record *m = (struct mft_record *)rec;

	build_record();
	m->base_mft_record = 0;
	CHECK(!ngf_rec_is_ext(m), "a base reference of zero: a base record");
	m->base_mft_record = MK_LE_MREF(0, 1);
	CHECK(ngf_rec_is_ext(m), "an extension of $MFT (base record 0, sequence 1): an extension record");
	m->base_mft_record = MK_LE_MREF(0, 7);
	CHECK(ngf_rec_is_ext(m), "base record 0 with another sequence number: an extension record");
	m->base_mft_record = MK_LE_MREF(5, 3);
	CHECK(ngf_rec_is_ext(m), "an extension of record 5: an extension record");
	m->base_mft_record = MK_LE_MREF(5, 0);
	CHECK(ngf_rec_is_ext(m), "base record 5 with sequence 0: an extension record");
}

int main(void)
{
	test_records();
	test_ext_records();
	test_index();
	test_grow_and_vcns();
	test_block_sizes();
	test_node_entries();
	test_keys();
	test_two_parents();
	printf("ngfsck_acc_test: %d cases, %d failed\n", cases, fails);
	return fails != 0;
}
