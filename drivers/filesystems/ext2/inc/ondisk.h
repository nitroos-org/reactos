/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             ondisk.h
 * PURPOSE:          Bounded readers of on-disk structures
 *
 * Every length, offset and count below comes from the disk. Each is compared
 * with what is left of its container, by one subtraction or a division of
 * values already known to be in range, before it is used: no sum or product of
 * two disk values is formed before it is known not to wrap. The functions use
 * only fixed-size integers and the documented on-disk layouts, so that they can
 * be built and tested outside the kernel.
 */

#ifndef _EXT2_ONDISK_H_
#define _EXT2_ONDISK_H_

#include <stdint.h>

/* The checks return nonzero when the structure may be used. */

/* ---- superblock geometry ------------------------------------------------ */

#define EXT2_ONDISK_MIN_LOG_BLOCK   0           /* 1 KiB */
#define EXT2_ONDISK_MAX_LOG_BLOCK   6           /* 64 KiB, the largest block this driver handles */
#define EXT2_ONDISK_OLD_INODE_SIZE  128
#define EXT2_ONDISK_MAX_LOG_CLUSTER 20          /* a cluster of at most 1 GiB (2^(10 + 20) bytes) */
#define EXT2_ONDISK_RO_COMPAT_BIGALLOC 0x0200

struct ext2_ondisk_geometry {
    /* from the superblock */
    uint32_t log_block_size;
    uint32_t bigalloc;              /* nonzero: RO_COMPAT_BIGALLOC, the bitmaps count clusters */
    uint32_t log_cluster_size;      /* s_log_cluster_size (the old s_log_frag_size), used with bigalloc */
    uint32_t clusters_per_group;    /* s_clusters_per_group (the old s_frags_per_group), used with bigalloc */
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t first_data_block;
    uint32_t inode_size;            /* 0: the old fixed size */
    uint32_t desc_size;             /* group descriptor size in use (32, or the 64-bit size) */
    uint64_t blocks_count;
    /* computed on success */
    uint32_t block_size;
    uint32_t block_bits;
    uint32_t inodes_per_block;
    uint32_t desc_per_block;
    uint32_t groups_count;
    uint32_t gdb_count;             /* blocks of group descriptors */
};

/*
 * The geometry the mount computes from the superblock, checked as Linux
 * checks it (ext4_fill_super): the block size shift at most 6, the inode size
 * a power of two between 128 and the block size, a group's blocks (its
 * clusters with bigalloc, the blocks being that many clusters) and inodes
 * each fit one bitmap block, the data starts inside the volume, and the group
 * and descriptor-block counts fit 32 bits (the descriptor table is sized from
 * gdb_count; max_table_entry is how many entries that table may have).
 */
static __inline int ext2_geometry_ok(struct ext2_ondisk_geometry* g, uint32_t max_table_entries)
{
    uint64_t groups;
    uint32_t bits;

    if (g->log_block_size > EXT2_ONDISK_MAX_LOG_BLOCK)
        return 0;

    g->block_bits = 10 + g->log_block_size;
    g->block_size = (uint32_t)1 << g->block_bits;
    bits = g->block_size * 8;

    if (g->inode_size == 0)
        g->inode_size = EXT2_ONDISK_OLD_INODE_SIZE;

    if (g->inode_size < EXT2_ONDISK_OLD_INODE_SIZE || (g->inode_size & (g->inode_size - 1)) != 0 ||
        g->inode_size > g->block_size)
        return 0;

    g->inodes_per_block = g->block_size / g->inode_size;

    if (g->bigalloc) {
        /* the bitmaps count clusters: Linux (ext4_handle_clustersize) checks the
           clusters of a group, and the blocks of a group against them */
        if (g->log_cluster_size < g->log_block_size || g->log_cluster_size > EXT2_ONDISK_MAX_LOG_CLUSTER)
            return 0;
        if (g->clusters_per_group == 0 || g->clusters_per_group > bits)
            return 0;
        if ((uint64_t)g->blocks_per_group !=
            ((uint64_t)g->clusters_per_group << (g->log_cluster_size - g->log_block_size)))
            return 0;
    } else if (g->blocks_per_group == 0 || g->blocks_per_group > bits) {
        return 0;
    }

    if (g->inodes_per_group < g->inodes_per_block || g->inodes_per_group > bits)
        return 0;

    if (g->desc_size == 0 || g->desc_size > g->block_size)
        return 0;

    g->desc_per_block = g->block_size / g->desc_size;

    if (g->first_data_block >= g->blocks_count)
        return 0;

    /* blocks after the first data block, rounded up to whole groups, without an addition of disk values */
    groups = (g->blocks_count - g->first_data_block - 1) / g->blocks_per_group + 1;

    if (groups > UINT32_MAX)
        return 0;

    g->groups_count = (uint32_t)groups;
    g->gdb_count = (g->groups_count - 1) / g->desc_per_block + 1;

    if (g->gdb_count > max_table_entries)
        return 0;

    return 1;
}

/* ---- features ------------------------------------------------------------- */

#define EXT2_ONDISK_INCOMPAT_64BIT          0x0080
#define EXT2_ONDISK_INCOMPAT_CSUM_SEED      0x2000
#define EXT2_ONDISK_RO_COMPAT_METADATA_CSUM 0x0400
#define EXT2_ONDISK_MAX_BLOCKS_32           0xFFFFFFFFull   /* block numbers stay below 2^32 */

/*
 * The incompatible features of a volume that the driver cannot mount with,
 * out of incompat: those outside supported, but 64bit (the geometry keeps
 * the volume below 2^32 blocks, so every block number fits 32 bits) and
 * metadata_csum_seed when metadata_csum is set too (Linux refuses the seed
 * without it; metadata_csum is a read-only compatible feature the driver
 * does not write, so the volume mounts read-only and the seed, used only to
 * compute checksums, is not needed).
 */
static __inline uint32_t ext2_incompat_unsupported(uint32_t incompat, uint32_t ro_compat, uint32_t supported)
{
    uint32_t left = incompat & ~supported & ~(uint32_t)EXT2_ONDISK_INCOMPAT_64BIT;

    if ((left & EXT2_ONDISK_INCOMPAT_CSUM_SEED) && (ro_compat & EXT2_ONDISK_RO_COMPAT_METADATA_CSUM))
        left &= ~(uint32_t)EXT2_ONDISK_INCOMPAT_CSUM_SEED;

    return left;
}

/* ---- block numbers -------------------------------------------------------- */

/*
 * A run of count blocks from blk, read from the disk (an EA block, an indirect
 * map entry, an extent): it lies after the first data block (which holds the
 * superblock) and before the end of the volume, without wrapping (Linux
 * ext4_inode_block_valid).
 */
static __inline int ext2_blocks_in_volume(uint64_t blk, uint64_t count, uint64_t first_data_block,
                                          uint64_t blocks_count)
{
    return blk > first_data_block && blk < blocks_count && count <= blocks_count - blk;
}

static __inline int ext2_block_in_volume(uint64_t blk, uint64_t first_data_block, uint64_t blocks_count)
{
    return ext2_blocks_in_volume(blk, 1, first_data_block, blocks_count);
}

/* ---- group metadata in the allocators ------------------------------------ */

/*
 * A run of count blocks from blk touches the group's own metadata: its block
 * bitmap, its inode bitmap, or its inode table of itb blocks (Linux refuses
 * to free such blocks: "freeing blocks in system zone").
 */
static __inline int ext2_range_hits_group_meta(uint64_t blk, uint64_t count, uint64_t block_bitmap,
                                               uint64_t inode_bitmap, uint64_t inode_table, uint64_t itb)
{
    if (count == 0)
        return 0;
    if ((block_bitmap >= blk && block_bitmap - blk < count) ||
        (inode_bitmap >= blk && inode_bitmap - blk < count))
        return 1;
    /* [blk, blk + count) and [inode_table, inode_table + itb) overlap */
    if (itb == 0)
        return 0;
    if (blk >= inode_table)
        return blk - inode_table < itb;
    return inode_table - blk < count;
}

/*
 * A group's block bitmap of len bits, the group starting at block first: it
 * marks the group's block bitmap, inode bitmap and inode table in use where
 * they lie in the group (Linux ext4_valid_block_bitmap). The allocator does
 * not take blocks from a group whose bitmap says otherwise.
 */
static __inline int ext2_block_bitmap_ok(const void* bitmap, uint32_t len, uint64_t first,
                                         uint64_t block_bitmap, uint64_t inode_bitmap, uint64_t inode_table,
                                         uint32_t itb)
{
    const uint8_t* bm = (const uint8_t*)bitmap;
    uint64_t b, metas[2];
    uint32_t i;

    metas[0] = block_bitmap;
    metas[1] = inode_bitmap;
    for (i = 0; i < 2; i++) {
        b = metas[i];
        if (b >= first && b - first < len && !(bm[(b - first) >> 3] & (1u << ((b - first) & 7))))
            return 0;
    }
    for (i = 0; i < itb; i++) {
        b = inode_table + i;
        if (b >= first && b - first < len && !(bm[(b - first) >> 3] & (1u << ((b - first) & 7))))
            return 0;
    }
    return 1;
}

/* ---- extent tree --------------------------------------------------------- */

#define EXT4_ONDISK_EXT_MAGIC       0xF30A
#define EXT4_ONDISK_EXT_HDR_SIZE    12          /* struct ext4_extent_header */
#define EXT4_ONDISK_EXT_ENTRY_SIZE  12          /* struct ext4_extent, struct ext4_extent_idx */
#define EXT4_ONDISK_MAX_DEPTH       5

static __inline uint16_t ext2_ondisk_le16(const void* p)
{
    const uint8_t* b = (const uint8_t*)p;
    return (uint16_t)(b[0] | (b[1] << 8));
}

static __inline uint32_t ext2_ondisk_le32(const void* p)
{
    const uint8_t* b = (const uint8_t*)p;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static __inline uint32_t ext2_ondisk_be32(const void* p)
{
    const uint8_t* b = (const uint8_t*)p;
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

/*
 * An extent header at the start of avail bytes (60 for the root in the inode,
 * a block for the nodes below it): the magic, a nonzero eh_max whose entries
 * fit what follows the header, eh_entries at most eh_max, and the depth at
 * most 5. depth < 0: any depth; otherwise the depth this node must have.
 */
static __inline int ext4_ext_header_ok(const void* hdr, uint32_t avail, int depth)
{
    uint16_t magic, entries, max, d;

    if (avail < EXT4_ONDISK_EXT_HDR_SIZE)
        return 0;

    magic = ext2_ondisk_le16((const uint8_t*)hdr + 0);
    entries = ext2_ondisk_le16((const uint8_t*)hdr + 2);
    max = ext2_ondisk_le16((const uint8_t*)hdr + 4);
    d = ext2_ondisk_le16((const uint8_t*)hdr + 6);

    if (magic != EXT4_ONDISK_EXT_MAGIC)
        return 0;

    if (max == 0 || max > (avail - EXT4_ONDISK_EXT_HDR_SIZE) / EXT4_ONDISK_EXT_ENTRY_SIZE)
        return 0;

    if (entries > max)
        return 0;

    if (d > EXT4_ONDISK_MAX_DEPTH || (depth >= 0 && d != (uint16_t)depth))
        return 0;

    return 1;
}

#define EXT4_ONDISK_EXT_INIT_MAX_LEN 32768      /* above: an unwritten extent of (ee_len - 32768) blocks */

/*
 * The entries of an extent node whose header ext4_ext_header_ok accepted, as
 * Linux checks them (ext4_valid_extent_entries): an index node (depth > 0)
 * has at least one entry, each pointing to a block of the volume, in strictly
 * ascending logical order; a leaf's extents have a length, lie in the volume,
 * do not wrap the logical block space, and neither overlap nor go back.
 */
static __inline int ext4_ext_entries_ok(const void* hdr, int depth, uint64_t first_data_block,
                                        uint64_t blocks_count)
{
    const uint8_t* e = (const uint8_t*)hdr + EXT4_ONDISK_EXT_HDR_SIZE;
    uint32_t entries = ext2_ondisk_le16((const uint8_t*)hdr + 2), i;
    uint64_t next = 0;      /* the first logical block the next entry may start at */

    for (i = 0; i < entries; i++, e += EXT4_ONDISK_EXT_ENTRY_SIZE) {
        uint32_t lblk = ext2_ondisk_le32(e);
        uint64_t pblk;

        if (lblk < next)
            return 0;

        if (depth > 0) {
            pblk = ext2_ondisk_le32(e + 4) | ((uint64_t)ext2_ondisk_le16(e + 8) << 32);
            if (!ext2_block_in_volume(pblk, first_data_block, blocks_count))
                return 0;
            next = (uint64_t)lblk + 1;
        } else {
            uint32_t len = ext2_ondisk_le16(e + 4);
            if (len > EXT4_ONDISK_EXT_INIT_MAX_LEN)
                len -= EXT4_ONDISK_EXT_INIT_MAX_LEN;
            pblk = ext2_ondisk_le32(e + 8) | ((uint64_t)ext2_ondisk_le16(e + 6) << 32);
            if (len == 0 || (uint64_t)lblk + len > 0x100000000ull ||
                !ext2_blocks_in_volume(pblk, len, first_data_block, blocks_count))
                return 0;
            next = (uint64_t)lblk + len;
        }
    }

    return depth == 0 || entries > 0;
}

/* ---- symbolic links ------------------------------------------------------ */

#define EXT2_ONDISK_FAST_LINK_MAX   60          /* bytes of i_block */
#define EXT2_ONDISK_PATH_MAX        4096

/*
 * A symbolic link keeps its target in i_block (a fast link) when it has no
 * blocks but its EA block: i_blocks (in 512-byte units) less the EA block's
 * (Linux ext4_inode_is_fast_symlink). A link with an xattr in a block is
 * still a fast link.
 */
static __inline int ext2_symlink_is_fast(uint64_t i_blocks, uint64_t i_file_acl, uint32_t block_size)
{
    return i_blocks == (i_file_acl ? (uint64_t)(block_size >> 9) : 0);
}

/*
 * The length of a link target: a fast link (target kept in i_block, no data
 * blocks) is shorter than i_block; a slow link is shorter than one block and
 * than a path. i_size is the inode's 64-bit size. *len is the target length.
 */
static __inline int ext2_symlink_len_ok(uint64_t i_size, int fast, uint32_t block_size, uint32_t* len)
{
    if (i_size == 0)
        return 0;

    if (fast) {
        if (i_size >= EXT2_ONDISK_FAST_LINK_MAX)
            return 0;
    } else {
        if (i_size >= block_size || i_size >= EXT2_ONDISK_PATH_MAX)
            return 0;
    }

    *len = (uint32_t)i_size;
    return 1;
}

/* ---- directory entries --------------------------------------------------- */

#define EXT2_ONDISK_DIRENT_HDR_SIZE 8           /* inode, rec_len, name_len, file_type */

/*
 * An entry at off in a directory block of size bytes, reached by the rec_len
 * of the entries before it: its header lies in the block, and the name_len
 * bytes of its name follow the header in the block (Linux ext4_search_dir
 * checks both before it compares a name).
 */
static __inline int ext2_dirent_hdr_in(uint32_t off, uint32_t size)
{
    return size >= EXT2_ONDISK_DIRENT_HDR_SIZE && off <= size - EXT2_ONDISK_DIRENT_HDR_SIZE;
}

static __inline int ext2_dirent_name_in(uint32_t off, uint32_t name_len, uint32_t size)
{
    return ext2_dirent_hdr_in(off, size) && name_len <= size - EXT2_ONDISK_DIRENT_HDR_SIZE - off;
}

/* ---- extended attributes ------------------------------------------------- */

#define EXT4_ONDISK_XATTR_MAGIC         0xEA020000
#define EXT4_ONDISK_XATTR_BHDR_SIZE     32      /* struct ext4_xattr_header, at the start of an EA block */
#define EXT4_ONDISK_XATTR_IHDR_SIZE     4       /* struct ext4_xattr_ibody_header, after i_extra_isize */
#define EXT4_ONDISK_XATTR_ENTRY_SIZE    16      /* struct ext4_xattr_entry, the name follows it */
#define EXT4_ONDISK_XATTR_SIZE_MAX      (1u << 24)

/*
 * The in-inode EA area of an inode of inode_size bytes (inode_size > 128 has
 * i_extra_isize at offset 128): Linux (ext4_iget) refuses an inode whose
 * 128 + i_extra_isize passes the inode or is not a multiple of 4. Returns -1
 * then; 0 when the inode has no EA area (an old 128-byte inode, or no room for
 * the area's header and end marker); 1 with *hdr_off, the area's offset in the
 * inode (128 + i_extra_isize), and *area, its bytes up to the end of the inode.
 */
static __inline int ext4_xattr_ibody_area(uint32_t inode_size, uint32_t extra_isize,
                                          uint32_t* hdr_off, uint32_t* area)
{
    if (inode_size <= 128)
        return 0;

    if ((extra_isize & 3) != 0 || extra_isize > inode_size - 128)
        return -1;

    *hdr_off = 128 + extra_isize;
    *area = inode_size - *hdr_off;

    return *area >= EXT4_ONDISK_XATTR_IHDR_SIZE + 4 ? 1 : 0;
}

/*
 * An EA entry table and its values, as Linux checks them
 * (ext4_xattr_check_entries): region is the EA block (first_off 32, values
 * counted from its start: value_base 0) or the in-inode area from its header
 * (first_off 4, values counted from the first entry: value_base 4).
 *  - every entry's header and name lie in the region, the name has no NUL,
 *    and the 4-byte end marker after the last entry lies in it;
 *  - no value is kept in an EA inode (e_value_inum 0, the feature is not
 *    supported), no value is above 16 MiB, and every value, padded to 4 bytes,
 *    lies after the end marker and in the region.
 * Returns the number of entries, or -1.
 */
static __inline int ext4_xattr_entries_ok(const void* region_p, uint32_t size, uint32_t first_off,
                                          uint32_t value_base)
{
    const uint8_t* region = (const uint8_t*)region_p;
    uint32_t off, len, i, table_end;
    int n = 0;

    if (first_off > size || value_base > size)
        return -1;

    /* the entries */
    for (off = first_off;; off += len) {
        if (size - off < 4)
            return -1;
        if (ext2_ondisk_le32(region + off) == 0)
            break;
        if (size - off < EXT4_ONDISK_XATTR_ENTRY_SIZE)
            return -1;
        len = (EXT4_ONDISK_XATTR_ENTRY_SIZE + region[off] + 3) & ~3u;
        if (len > size - off)
            return -1;
        for (i = 0; i < region[off]; i++) {
            if (region[off + EXT4_ONDISK_XATTR_ENTRY_SIZE + i] == 0)
                return -1;
        }
        n++;
    }
    table_end = off + 4;

    /* the values */
    for (off = first_off; ext2_ondisk_le32(region + off) != 0; off += len) {
        uint32_t value_offs = ext2_ondisk_le16(region + off + 2);
        uint32_t value_inum = ext2_ondisk_le32(region + off + 4);
        uint32_t value_size = ext2_ondisk_le32(region + off + 8);
        uint32_t start;

        len = (EXT4_ONDISK_XATTR_ENTRY_SIZE + region[off] + 3) & ~3u;

        if (value_inum != 0 || value_size > EXT4_ONDISK_XATTR_SIZE_MAX)
            return -1;
        if (value_size == 0)
            continue;
        if (value_offs > size - value_base)
            return -1;
        start = value_base + value_offs;
        if (start < table_end || ((value_size + 3) & ~3u) > size - start)
            return -1;
    }

    return n;
}

/* An EA block's header: the magic, and one block (Linux ext4_xattr_check_block). */
static __inline int ext4_xattr_block_ok(const void* block, uint32_t block_size)
{
    if (block_size < EXT4_ONDISK_XATTR_BHDR_SIZE + 4)
        return 0;

    return ext2_ondisk_le32(block) == EXT4_ONDISK_XATTR_MAGIC &&
           ext2_ondisk_le32((const uint8_t*)block + 8) == 1 &&
           ext4_xattr_entries_ok(block, block_size, EXT4_ONDISK_XATTR_BHDR_SIZE, 0) >= 0;
}

/*
 * An htree index node's count and limit (struct dx_countlimit, from the disk):
 * the limit is the room the node has for entries, and the count, at least the
 * one entry every node has, does not pass it (what dx_probe checks of the
 * nodes it reads).
 */
static __inline int ext2_dx_countlimit_ok(uint32_t count, uint32_t limit, uint32_t room)
{
    return limit == room && count >= 1 && count <= limit;
}

/* ---- journal ------------------------------------------------------------- */

#define JBD_ONDISK_REVOKE_HDR_SIZE  16          /* journal_header_t + r_count */

/* A revoke block of blocksize bytes: r_count (big endian, at offset 12) is
 * the bytes used, header included, and lies in the block. */
static __inline int jbd_revoke_count_ok(const void* block, uint32_t blocksize, uint32_t* count)
{
    uint32_t c;

    if (blocksize < JBD_ONDISK_REVOKE_HDR_SIZE)
        return 0;

    c = ext2_ondisk_be32((const uint8_t*)block + 12);

    if (c < JBD_ONDISK_REVOKE_HDR_SIZE || c > blocksize)
        return 0;

    *count = c;
    return 1;
}

/* The journal's extent from its superblock: the log starts after the
 * superblock (s_first >= 1), before its end (s_first < s_maxlen), and the end
 * lies in the journal inode's blocks. */
static __inline int jbd_log_range_ok(uint32_t s_first, uint32_t s_maxlen, uint32_t journal_blocks)
{
    return s_first >= 1 && s_first < s_maxlen && s_maxlen <= journal_blocks;
}

#endif /* _EXT2_ONDISK_H_ */
