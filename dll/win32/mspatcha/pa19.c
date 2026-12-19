/*
 * PatchAPI PA19 file handlers
 *
 * Copyright 2019 Conor McCarthy
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * ReactOS (local additions, see the sections marked as such below)
 * - The normalization of the old file of a 32-bit PE patch (the CRC in the patch
 *   is that of the file after it) and the transform that moves the addresses
 *   in the old file to where the new file has them (the rift table, the pairs of
 *   values counted by 'unknown_count') are not in Wine. They were derived from the
 *   behaviour of the public API (NormalizeFileForPatchSignature, CreatePatchFile and
 *   ApplyPatchToFile) on files made for the purpose. Parts of the transform that
 *   were not observed (see the notes there) fail the CRC check of the result and
 *   the patch is then rejected with ERROR_PATCH_CORRUPT.
 */

#include <stdarg.h>
#include <stdlib.h>

#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "ndk/rtlfuncs.h"
#include "wine/debug.h"

#include "patchapi.h"

#include "pa19.h"
#include "lzxd_dec.h"

WINE_DEFAULT_DEBUG_CHANNEL(mspatcha);

#define PA19_FILE_MAGIC 0x39314150
#define PATCH_OPTION_EXTRA_FLAGS 0x80000000

static UINT32 compute_zero_crc32(UINT32 crc, INT_PTR len)
{
    static const BYTE zero_buffer[1024];

    while (len)
    {
        crc = RtlComputeCrc32(crc, zero_buffer, min(len, sizeof(zero_buffer)));
        len -= min(len, sizeof(zero_buffer));
    }
    return crc;
}

#ifdef __REACTOS__
/***********************************************************************************
 *  Local addition (not part of Wine's pa19.c): normalization of 32-bit PE files
 *
 *  The old-file CRC in a PA19 header is the CRC of the old file after a
 *  normalization. The rules below were derived by black-box observation of
 *  NormalizeFileForPatchSignature() and of patches made by CreatePatchFile(), both
 *  public APIs, on inputs constructed for the purpose, and each of them is
 *  verified against the CRCs of real patches. Where the observed behaviour for
 *  damaged files is not reproduced the function fails (returns FALSE) or leaves
 *  the field alone; it never reads or writes outside of the buffer.
 *
 *  A file is normalized only if it has a DOS header, a "PE\0\0" signature at
 *  e_lfanew and an optional header with magic 0x10b (the machine is not looked at).
 *  In this order:
 *   1. unless PATCH_OPTION_NO_BINDFIX: the first section named ".idata" (case ignored) gets
 *      the flags readable and writable. In the import descriptors (ended by a
 *      descriptor of zeros) that have an OriginalFirstThunk and a time stamp (bound)
 *      TimeDateStamp and ForwarderChain become 0 and each IAT entry is replaced by the
 *      matching OriginalFirstThunk entry (up to its 0 entry); the bound import
 *      directory (data directory 11) is zeroed (its bytes and its entry).
 *   2. unless PATCH_OPTION_NO_REBASE: the COFF time stamp is set to time if time
 *      is not 0; if base is neither 0 nor the current image base and the base
 *      relocation directory lies completely inside the raw data of the
 *      sections, ImageBase is set to base and each HIGHLOW (3), HIGH (1) and LOW (2)
 *      relocation adds the difference (modulo 2^32); other types are skipped.
 *      A block with SizeOfBlock < 8 or beyond the directory fails.
 *   3. unless PATCH_OPTION_NO_LOCKFIX: every address in the lock prefix table of
 *      the load configuration directory (the table is a list of virtual addresses
 *      ended by 0; ImageBase is the one after step 2) that lies inside the file
 *      gets the byte 0xF0 (lock). A table or entry address below ImageBase fails.
 *   4. the checksum: PATCH_OPTION_NO_CHECKSUM sets it to 0, otherwise it is the
 *      standard PE checksum if anything above changed the file.
 *  Not reproduced: HIGHADJ relocations (type 4, they take the next entry) and a
 *  relocation block whose page is not in the image (Windows applies it at the offset
 *  within the headers); both leave a different file than Windows makes.
 */

#define PE_NORM_MAX_SECTIONS 96

struct pe32_view
{
    BYTE *buf;
    size_t size;
    size_t opt;          /* offset of the optional header */
    size_t coff;         /* offset of the COFF header */
    size_t dd;           /* offset of the data directories */
    UINT32 opt_size;
    unsigned dd_count;
    unsigned nsec;
    size_t sec;          /* offset of the section table */
};

static inline UINT32 pe_get32(const BYTE *p)
{
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}

static inline UINT32 pe_get16(const BYTE *p)
{
    return (UINT32)p[0] | ((UINT32)p[1] << 8);
}

static inline void pe_put32(BYTE *p, UINT32 v)
{
    p[0] = (BYTE)v;
    p[1] = (BYTE)(v >> 8);
    p[2] = (BYTE)(v >> 16);
    p[3] = (BYTE)(v >> 24);
}

static inline void pe_put16(BYTE *p, UINT32 v)
{
    p[0] = (BYTE)v;
    p[1] = (BYTE)(v >> 8);
}

/* Locate the headers of a 32-bit PE image, all offsets checked against the buffer size */
static BOOL pe32_open(BYTE *buf, size_t size, struct pe32_view *v)
{
    UINT32 pe, opt_size, count;

    if (size < 0x40 || buf[0] != 'M' || buf[1] != 'Z')
        return FALSE;
    pe = pe_get32(buf + 0x3c);
    if (pe > size || size - pe < 24 || memcmp(buf + pe, "PE\0\0", 4))
        return FALSE;

    v->buf = buf;
    v->size = size;
    v->coff = pe + 4;
    v->nsec = pe_get16(buf + pe + 6);
    opt_size = pe_get16(buf + pe + 20);
    v->opt = pe + 24;
    if (opt_size > size - v->opt || opt_size < 2 || pe_get16(buf + v->opt) != 0x10b)
        return FALSE;

    v->dd = v->opt + 96;
    v->dd_count = 0;
    if (opt_size >= 96)
    {
        count = pe_get32(buf + v->opt + 92);
        if (count > 16)
            count = 16;
        if (count > (opt_size - 96) / 8)
            count = (opt_size - 96) / 8;
        v->dd_count = count;
    }
    v->opt_size = opt_size;
    v->sec = v->opt + opt_size;
    if (v->nsec > (size - v->sec) / 40)
        v->nsec = (unsigned)((size - v->sec) / 40);
    if (v->nsec > PE_NORM_MAX_SECTIONS)
        v->nsec = PE_NORM_MAX_SECTIONS;
    return TRUE;
}

/* Map an RVA range to a file offset: inside the header area or inside the raw data of a section */
static BOOL pe32_rva_to_offset(const struct pe32_view *v, UINT32 rva, UINT32 len, size_t *off)
{
    unsigned i;
    UINT32 headers = (v->opt_size >= 64) ? pe_get32(v->buf + v->opt + 60) : 0;

    if (rva < headers)
    {
        if ((UINT64)rva + len > headers || (UINT64)rva + len > v->size)
            return FALSE;
        *off = rva;
        return TRUE;
    }
    for (i = 0; i < v->nsec; ++i)
    {
        const BYTE *s = v->buf + v->sec + 40 * i;
        UINT32 va = pe_get32(s + 12), raw_size = pe_get32(s + 16), raw_ptr = pe_get32(s + 20);

        if (rva >= va && rva - va < raw_size)
        {
            UINT64 start = (UINT64)raw_ptr + (rva - va);

            if ((UINT64)(rva - va) + len > raw_size || start + len > v->size)
                return FALSE;
            *off = (size_t)start;
            return TRUE;
        }
    }
    return FALSE;
}

/* The bytes from the file offset of an RVA to the end of the raw data of its section */
static size_t pe32_raw_room(const struct pe32_view *v, UINT32 rva, size_t off)
{
    unsigned i;

    for (i = 0; i < v->nsec; ++i)
    {
        const BYTE *s = v->buf + v->sec + 40 * i;
        UINT32 va = pe_get32(s + 12), raw_size = pe_get32(s + 16), raw_ptr = pe_get32(s + 20);
        UINT64 end = (UINT64)raw_ptr + raw_size;

        if (rva >= va && rva - va < raw_size)
        {
            if (end > v->size)
                end = v->size;
            return end > off ? (size_t)(end - off) : 0;
        }
    }
    return 0;
}

static BOOL pe32_dir(const struct pe32_view *v, unsigned index, UINT32 *rva, UINT32 *size)
{
    if (index >= v->dd_count)
        return FALSE;
    *rva = pe_get32(v->buf + v->dd + 8 * index);
    *size = pe_get32(v->buf + v->dd + 8 * index + 4);
    return TRUE;
}

/* Standard PE image checksum: 16-bit ones-complement sum, the checksum field counted as 0, plus the file size */
static UINT32 pe32_checksum(const BYTE *buf, size_t size, size_t ck_off)
{
    UINT64 sum = 0;
    size_t i;

    for (i = 0; i + 1 < size; i += 2)
    {
        UINT32 lo = buf[i], hi = buf[i + 1];

        if (i >= ck_off && i < ck_off + 4)
            lo = 0;
        if (i + 1 >= ck_off && i + 1 < ck_off + 4)
            hi = 0;
        sum += lo | (hi << 8);
        sum = (sum & 0xffff) + (sum >> 16);
    }
    if (size & 1)
    {
        sum += (size - 1 >= ck_off && size - 1 < ck_off + 4) ? 0 : buf[size - 1];
        sum = (sum & 0xffff) + (sum >> 16);
    }
    sum = (sum & 0xffff) + (sum >> 16);
    return (UINT32)(sum + size);
}

static BOOL pe32_rebase(struct pe32_view *v, UINT32 base, UINT32 time, BOOL *modified)
{
    UINT32 old_base = pe_get32(v->buf + v->opt + 28);
    UINT32 rva, dsize, delta;
    size_t dir, p, end;

    if (time && pe_get32(v->buf + v->coff + 4) != time)
    {
        pe_put32(v->buf + v->coff + 4, time);
        *modified = TRUE;
    }
    if (!base || base == old_base)
        return TRUE;
    if (!pe32_dir(v, 5, &rva, &dsize) || !rva || !dsize || !pe32_rva_to_offset(v, rva, dsize, &dir))
        return TRUE;

    delta = base - old_base;
    pe_put32(v->buf + v->opt + 28, base);
    *modified = TRUE;

    p = dir;
    end = dir + dsize;
    while (p < end)
    {
        UINT32 page, block;
        size_t q, block_end;

        if (end - p < 8)
            return FALSE;
        page = pe_get32(v->buf + p);
        block = pe_get32(v->buf + p + 4);
        if (block < 8 || block > end - p)
            return FALSE;
        block_end = p + block;
        for (q = p + 8; q + 2 <= block_end; q += 2)
        {
            UINT32 entry = pe_get16(v->buf + q), type = entry >> 12, target;
            size_t off;

            target = page + (entry & 0xfff);
            if (type == 3)
            {
                if (pe32_rva_to_offset(v, target, 4, &off))
                    pe_put32(v->buf + off, pe_get32(v->buf + off) + delta);
            }
            else if (type == 1)
            {
                if (pe32_rva_to_offset(v, target, 2, &off))
                    pe_put16(v->buf + off, pe_get16(v->buf + off) + (delta >> 16));
            }
            else if (type == 2)
            {
                if (pe32_rva_to_offset(v, target, 2, &off))
                    pe_put16(v->buf + off, pe_get16(v->buf + off) + delta);
            }
        }
        p = block_end;
    }
    return TRUE;
}

static BOOL pe32_lockfix(struct pe32_view *v, BOOL *modified)
{
    UINT32 rva, dsize, table, base = pe_get32(v->buf + v->opt + 28);
    size_t off;

    if (!pe32_dir(v, 10, &rva, &dsize) || !rva)
        return TRUE;
    if (rva > 0xffffffe0 || !pe32_rva_to_offset(v, rva + 0x20, 4, &off))
        return TRUE;
    table = pe_get32(v->buf + off);
    if (!table)
        return TRUE;
    if (table < base)
        return FALSE;
    table -= base;
    for (;;)
    {
        UINT32 site;
        size_t site_off;

        if (!pe32_rva_to_offset(v, table, 4, &off))
            break;
        site = pe_get32(v->buf + off);
        if (!site)
            break;
        if (site < base)
            return FALSE;
        if (pe32_rva_to_offset(v, site - base, 1, &site_off) && v->buf[site_off] != 0xf0)
        {
            v->buf[site_off] = 0xf0;
            *modified = TRUE;
        }
        table += 4;
        if (!table)
            break;
    }
    return TRUE;
}

static BOOL pe32_bindfix(struct pe32_view *v, BOOL *modified)
{
    static const char idata_name[8] = ".idata";
    UINT32 rva, dsize, i;
    size_t dir, off;

    size_t budget = v->size / 4 + 16;   /* bounds the work for a damaged import table */

    /* the first section named ".idata" (case ignored) is made readable and writable */
    for (i = 0; i < v->nsec; ++i)
    {
        BYTE *s = v->buf + v->sec + 40 * i;
        unsigned k;

        for (k = 0; k < 8; ++k)
        {
            BYTE c = s[k];

            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
            if (c != (BYTE)idata_name[k])
                break;
        }
        if (k == 8)
        {
            if ((s[39] & 0xc0) != 0xc0)
            {
                s[39] |= 0xc0;
                *modified = TRUE;
            }
            break;
        }
    }

    if (pe32_dir(v, 1, &rva, &dsize) && rva && pe32_rva_to_offset(v, rva, 20, &dir))
    {
        for (i = 0;; ++i)
        {
            UINT32 oft, iat, k;
            BOOL bound;
            size_t d, orig_off, iat_off;

            if (!budget || !pe32_rva_to_offset(v, rva + i * 20, 20, &d))
                break;
            --budget;
            if (!pe_get32(v->buf + d) && !pe_get32(v->buf + d + 4) && !pe_get32(v->buf + d + 8)
                && !pe_get32(v->buf + d + 12) && !pe_get32(v->buf + d + 16))
                break;
            oft = pe_get32(v->buf + d);
            if (!oft)
                continue;
            bound = pe_get32(v->buf + d + 4) != 0;
            if (bound || pe_get32(v->buf + d + 8))
            {
                pe_put32(v->buf + d + 4, 0);
                pe_put32(v->buf + d + 8, 0);
                *modified = TRUE;
            }
            iat = pe_get32(v->buf + d + 16);
            if (!iat || !bound)
                continue;
            for (k = 0; k < 0x10000 && budget; ++k, --budget)
            {
                UINT32 value;

                if (!pe32_rva_to_offset(v, oft + 4 * k, 4, &orig_off))
                    break;
                value = pe_get32(v->buf + orig_off);
                if (!value)
                    break;
                if (!pe32_rva_to_offset(v, iat + 4 * k, 4, &iat_off))
                    break;
                if (pe_get32(v->buf + iat_off) != value)
                {
                    pe_put32(v->buf + iat_off, value);
                    *modified = TRUE;
                }
            }
        }
    }
    if (pe32_dir(v, 11, &rva, &dsize) && rva)
    {
        if (!dsize || pe32_rva_to_offset(v, rva, dsize, &off))
        {
            if (dsize)
            {
                memset(v->buf + off, 0, dsize);
            }
            pe_put32(v->buf + v->dd + 8 * 11, 0);
            pe_put32(v->buf + v->dd + 8 * 11 + 4, 0);
            *modified = TRUE;
        }
    }
    return TRUE;
}

/* Normalize a 32-bit PE file in place. Returns FALSE for a damaged file (not normalizable),
 * *is_pe32 tells whether the buffer is a 32-bit PE file at all. */
static BOOL pe32_normalize(BYTE *buf, size_t size, ULONG flags, ULONG base, ULONG time, BOOL *is_pe32)
{
    struct pe32_view v;
    BOOL modified = FALSE, ok = TRUE;

    *is_pe32 = pe32_open(buf, size, &v);
    if (!*is_pe32)
        return TRUE;

    if (!(flags & PATCH_OPTION_NO_BINDFIX))
        ok = pe32_bindfix(&v, &modified);
    if (ok && !(flags & PATCH_OPTION_NO_REBASE))
        ok = pe32_rebase(&v, base, time, &modified);
    if (ok && !(flags & PATCH_OPTION_NO_LOCKFIX))
        ok = pe32_lockfix(&v, &modified);
    if (!ok)
        return FALSE;

    if (v.opt_size >= 68)
    {
        if (flags & PATCH_OPTION_NO_CHECKSUM)
        {
            if (pe_get32(buf + v.opt + 64))
                pe_put32(buf + v.opt + 64, 0);
        }
        else if (modified)
        {
            pe_put32(buf + v.opt + 64, pe32_checksum(buf, size, v.opt + 64));
        }
    }
    return TRUE;
}

/***********************************************************************************
 *  An old file larger than the window (local addition)
 *
 *  The window of PATCH_OPTION_USE_LZX_A and _B is 8 MB, that of _LARGE 32 MB. If the old file
 *  is larger, only its first bytes, as many as the window, are the reference data of the
 *  stream and the new file starts after them (measured with CreatePatchFileW and
 *  ApplyPatchToFileW on files of generated data of 9 MB and 33 MB, and with libcef.dll of
 *  Adobe Reader). The case is not the option PATCH_OPTION_INTERLEAVE_FILES.
 */

/***********************************************************************************
 *  The rift table and its transform of the old file (local addition)
 *
 *  A patch of a 32-bit PE file carries a table of points, each the difference of an
 *  old image address (UVLI) and of the address that the same place has in the new file
 *  (SVLI), both as differences to the previous point. From a point on, an old address
 *  A maps to A + (new - old) of that point. Before the LZX decoder uses the
 *  normalized old file as its dictionary, the addresses in it are moved to where the
 *  new file has them, so that code and tables that only moved are found again by
 *  the decoder:
 *   - the 32-bit operand of each jump, near conditional jump (0F 80 to 0F 8F) and, if
 *     the stream does not have the E8 translation of LZX (which is then doing this for
 *     calls: patches made with the extra option 0x10), call (E8) in the sections with
 *     code: the target moves with its own point, the instruction with the point of the
 *     address after it (rows: a jump ending where a span starts); the target must lie in a
 *     section with code. The instructions are walked one after the other from the start of
 *     the section, with the lengths of the 32-bit x86 instructions: a byte E8 or E9 that is
 *     part of another instruction (a displacement, an operand) is not a call (rows: Onix32.dll);
 *   - the value of each HIGHLOW relocation target that points into the image;
 *   - the export directory: its name, function, name and ordinal table addresses and
 *     every function and name address in the tables;
 *   - the import descriptors and thunks, the data entries of the resources and the
 *     offsets in the resource tree (relative to the tree): the names of the entries
 *     (offsets of strings with the high bit) and the offsets of the sub-directories and data
 *     entries (rows: the names of AcroPDF.dll moved by 0x30);
 *   - the relocation table itself: every address in it is moved, the entries are put
 *     in order and the blocks are made again (one per 4 KiB page, padded to an even
 *     number of entries with a zero entry) from the start of the old table. The new
 *     table can be longer than the old one: it is cut at the end of the raw data of the
 *     section, in the middle of a block if need be (rows: armsvc.exe); if it is shorter
 *     the old bytes stay after it.
 *  Calls and jumps are left alone when
 *   - the instruction overlaps a relocated field (it is data: a pointer table), or its target is
 *     the first byte of one (rows pe32_synth: jump_reloc_target, pe32_rules: ra),
 *   - it ends at the virtual size of its section (found by the differences to the output of Windows
 *     for real patches of Adobe Reader; no synthetic row),
 *   - its end is in the first bytes of a span and the target in the last bytes of the span
 *     before it, and both ranges overlap in the new file by at most 0x1000 bytes (same origin as
 *     the previous rule; the limit is the best fit to the patches that were checked),
 *   - the file offset of its first byte or of its target is in the range of the certificate table
 *     entry of the data directories (rift_skip_range; measured for E8, E9 and 0F 8x, rows pe32_synth: *_cert_*,
 *     rows pe32_rules: c2);
 *  and for the bytes EB 0F 8x the walk goes on at the 0F, so that the conditional jump there is
 *  found (EB 0F is a short jump of two bytes, but the walk of Windows does not skip the 0F
 *  in this case; the other displacements are skipped; found by the output of Windows for real
 *  patches, no synthetic row).
 *  Where the walk of Windows takes other bytes for an instruction than the x86 lengths say (found
 *  by comparing, byte for byte, the old data the LZX stream copies with the output of
 *  ApplyPatchToFileW for four files of Adobe Reader whose patches failed; every byte that differed
 *  was explained by these rules):
 *   - an instruction that has no 32-bit operand of its own (it is not E8 or E9 with an operand, nor 0F 80 to 0F 8F;
 *     a short jump such as EB E9 still takes the rule) and whose second byte is E9 (the ModRM byte E9
 *     of "83 E9 xx xx xx xx", "or ebp, ecx"), or whose last byte before 8B is a ModRM byte 0F (a
 *     short jump with the displacement 0F before 8B), and that jump has its target in a section with
 *     code: the walk goes on at the second byte. An instruction that is a call or a jump with E9 as the
 *     first byte of its operand ("E8 E9 xx xx xx", "E9 E9 ...", "3E E9 ...") is moved once as a whole
 *     (rows: modrm_e9, jcc_8b, c1). Not for 0F 8D, 0F 81 or 0F 89 (the same files, where Windows left
 *     them alone);
 *   - after a return (C3), after a jump (E9) that does not move because its target has the shift of its
 *     end, and after a call (E8) when the stream translates calls, the bytes from the one after the
 *     opcode up to the end of the next instruction are searched for E9 (E8 if calls are not translated) or
 *     0F 80 to 0F 8F with a target in code: the first one found is a jump (moved as any other) and the
 *     walk goes on after it; if there is none the walk goes on with the next instruction (the adjustor
 *     thunks "83 E9 xx E9 rel" after a return or a jump, an E9 in the operand of a call: rows of real
 *     patches only). Measured: a jump that is left alone because of the certificate range does not start
 *     the search (row c4). Not measured: the same for the other rules that leave a jump alone (a relocated
 *     field, the end of the section, the small overlap).
 *  A patch whose second option word has 0x20 (0x10 on all the code patches) does not move the resource
 *  tree. If the address of the relocation table in the data directories is 0, the raw data of every
 *  section is scanned byte by byte for 32-bit values that are the image base plus an RVA inside a section,
 *  each one is moved like a relocated address and the scan goes on after it (a value that is the image base
 *  itself is not taken, the scan goes on at the next byte; rows: the 907 positions of the old data of
 *  AcroRd32Res.dll, rows pe32_rules: s_va0). With an address nothing is scanned (measured: a relocated field moves
 *  once, an unrelocated pointer stays, also with a table size of 0: rows s_rel, s_sz0). Not measured: whether a
 *  file with 0x20 and a relocation table has its resource tree moved.
 *  The relocation table is cut when it is longer than the raw data (see pe32_rift_transform): the block that
 *  the end cuts keeps its whole entries (rows pe32_rules: c_*).
 *  A header that sets PATCH_OPTION_NO_REBASE without PATCH_OPTION_NO_RESTIMEFIX, or an option bit
 *  that is not known (the bits 0x8, 0x08000000 and 0x40000000 were measured), is ERROR_PATCH_CORRUPT.
 *  Found by comparing the output of the decoder with the output of ApplyPatchToFile for files made by
 *  CreatePatchFile (and for those files with other tables in the patch) and for synthetic patches made by a
 *  tool of the project, and checked by the CRCs of 459 patches of a real application (the CRC of the result
 *  decides: a patch whose result is not the new file is ERROR_PATCH_WRONG_FILE; there is no other try).
 */

/* One point of the rift table: from this old address on, addresses of the new file are
 * old + (new_pos - old_pos) (until the next point). Both are RVAs of the image, they are
 * stored in the patch as differences to the previous point. */
struct rift_point
{
    UINT32 old_pos;
    UINT32 new_pos;
};

struct rift_ctx
{
    const struct rift_point *point;
    size_t count;
    unsigned flags;         /* RIFT_* */
    BYTE *reloc_bits;       /* one bit per RVA: the first byte of a relocated 32-bit field (RIFT_RELOC_SKIP) */
    UINT32 reloc_bits_size;
};

#define RIFT_RELOC_SKIP 1   /* do not move a call or jump that overlaps a relocated field, or whose target is inside one */
#define RIFT_EB_JCC     2   /* a short jump EB followed by 0F 8x: the walk goes on at the 0F */
#define RIFT_SEC_END    8   /* no move of a call or jump that ends at the end of the virtual size of its section */
#define RIFT_SMALL_OV   16  /* no move of a jump from the first bytes of a span to the last bytes of the span before it, if
                             * both ranges overlap in the new file by a few bytes */

struct rift_reloc_mark
{
    struct rift_ctx *r;
    const struct pe32_view *v;
};


/* The span of an old address: index of the greatest point at or below it, or -1 */
static ptrdiff_t rift_span(const struct rift_ctx *r, UINT32 rva)
{
    size_t lo = 0, hi = r->count;

    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;

        if (r->point[mid].old_pos <= rva)
            lo = mid + 1;
        else
            hi = mid;
    }
    return (ptrdiff_t)lo - 1;
}

/* Do a site in the first bytes of a span and a target in the last bytes of the span before overlap in the new file
 * by at most 0x1000 bytes */
static BOOL rift_small_overlap(const struct rift_ctx *r, UINT32 site_end, UINT32 target)
{
    ptrdiff_t i = rift_span(r, site_end), j = rift_span(r, target);
    INT64 ov;

    if (i < 1 || j != i - 1)
        return FALSE;
    ov = (INT64)r->point[j].new_pos + (INT64)r->point[i].old_pos - r->point[j].old_pos - r->point[i].new_pos;
    return ov > 0 && ov <= 0x1000 && target + ov >= r->point[i].old_pos && site_end - r->point[i].old_pos < ov;
}

/* Distance by which an old address moves */
static UINT32 rift_shift(const struct rift_ctx *r, UINT32 rva)
{
    size_t lo = 0, hi = r->count;

    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;

        if (r->point[mid].old_pos <= rva)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (!lo)
        return 0;
    return r->point[lo - 1].new_pos - r->point[lo - 1].old_pos;
}

static UINT32 rift_map(const struct rift_ctx *r, UINT32 rva)
{
    return rva + rift_shift(r, rva);
}

struct rift_reloc
{
    UINT32 site;
    UINT16 type;
};

static int __cdecl compare_rift_reloc(const void *a, const void *b)
{
    UINT32 sa = ((const struct rift_reloc *)a)->site, sb = ((const struct rift_reloc *)b)->site;

    return sa < sb ? -1 : sa > sb;
}

/* A walk over the relocation table. For each entry fn is called with the table
 * offset of the 16-bit entry and the RVA of its page. Stops at a damaged block. */
static void pe32_walk_relocs(const struct pe32_view *v, void (*fn)(void *, size_t, UINT32), void *ctx)
{
    UINT32 rva, dsize;
    size_t p, end, dir;

    if (!pe32_dir(v, 5, &rva, &dsize) || !rva || !dsize || !pe32_rva_to_offset(v, rva, dsize, &dir))
        return;
    for (p = dir, end = dir + dsize; end - p >= 8;)
    {
        UINT32 page = pe_get32(v->buf + p), block = pe_get32(v->buf + p + 4);
        size_t q;

        if (block < 8 || block > end - p)
            return;
        for (q = p + 8; q + 2 <= p + block; q += 2)
            fn(ctx, q, page);
        p += block;
    }
}

struct rift_pointers
{
    const struct pe32_view *v;
    const struct rift_ctx *r;
    UINT32 base, image_size;
};

static void rift_pointer_entry(void *ctx, size_t entry_off, UINT32 page)
{
    struct rift_pointers *c = ctx;
    UINT32 entry = pe_get16(c->v->buf + entry_off), value;
    size_t off;

    if ((entry >> 12) != 3 || !pe32_rva_to_offset(c->v, page + (entry & 0xfff), 4, &off))
        return;
    value = pe_get32(c->v->buf + off);
    if (value >= c->base && value - c->base < c->image_size)
        pe_put32(c->v->buf + off, value + rift_shift(c->r, value - c->base));
}

struct rift_collect
{
    const struct pe32_view *v;
    const struct rift_ctx *r;
    struct rift_reloc *list;
    size_t count, capacity;
};

static void rift_collect_entry(void *ctx, size_t entry_off, UINT32 page)
{
    struct rift_collect *c = ctx;
    UINT32 entry = pe_get16(c->v->buf + entry_off), site = page + (entry & 0xfff);

    if (!entry || c->count >= c->capacity)
        return;
    c->list[c->count].site = rift_map(c->r, site);
    c->list[c->count].type = entry >> 12;
    c->count++;
}

static void rift_exports(const struct pe32_view *v, const struct rift_ctx *r)
{
    static const unsigned fields[] = {12, 28, 32, 36};
    UINT32 rva, dsize, count, i;
    size_t dir, off;

    if (!pe32_dir(v, 0, &rva, &dsize) || !rva || !pe32_rva_to_offset(v, rva, 40, &dir))
        return;

    for (i = 0; i < 2; ++i)
    {
        UINT32 table = i ? pe_get32(v->buf + dir + 32) : pe_get32(v->buf + dir + 28);
        UINT32 n = i ? pe_get32(v->buf + dir + 24) : pe_get32(v->buf + dir + 20), k;

        for (k = 0; k < n && k < v->size / 4; ++k)
        {
            UINT32 e;

            if (!pe32_rva_to_offset(v, table + 4 * k, 4, &off))
                break;
            e = pe_get32(v->buf + off);
            pe_put32(v->buf + off, rift_map(r, e));
        }
    }
    for (count = 0; count < sizeof(fields) / sizeof(fields[0]); ++count)
    {
        UINT32 e = pe_get32(v->buf + dir + fields[count]);

        pe_put32(v->buf + dir + fields[count], rift_map(r, e));
    }
}

/* Move an RVA field of the image at the given RVA of the old file, if it is not 0 */
static void rift_rva_field(const struct pe32_view *v, const struct rift_ctx *r, UINT32 field_rva)
{
    size_t off;
    UINT32 value;

    if (!pe32_rva_to_offset(v, field_rva, 4, &off))
        return;
    value = pe_get32(v->buf + off);
    if (value)
        pe_put32(v->buf + off, rift_map(r, value));
}

/* A list of import thunks (0 ended): the RVAs of hint/name entries, not the ordinals (bit 31) */
static void rift_thunks(const struct pe32_view *v, const struct rift_ctx *r, UINT32 rva, size_t *budget)
{
    UINT32 k;

    for (k = 0; *budget && k < 0x10000; ++k, --*budget)
    {
        size_t off;
        UINT32 value;

        if (!pe32_rva_to_offset(v, rva + 4 * k, 4, &off))
            return;
        value = pe_get32(v->buf + off);
        if (!value)
            return;
        if (!(value & 0x80000000))
            pe_put32(v->buf + off, rift_map(r, value));
    }
}

static void rift_imports(const struct pe32_view *v, const struct rift_ctx *r)
{
    UINT32 rva, dsize, i;
    size_t budget = v->size / 4 + 16;

    if (!pe32_dir(v, 1, &rva, &dsize) || !rva)
        return;
    for (i = 0; budget; ++i, --budget)
    {
        UINT32 base = rva + i * 20, oft, iat;
        size_t off;

        if (!pe32_rva_to_offset(v, base, 20, &off))
            return;
        oft = pe_get32(v->buf + off);
        iat = pe_get32(v->buf + off + 16);
        if (!oft && !iat && !pe_get32(v->buf + off + 12))
            return;
        /* the thunks first: they are found by the old addresses */
        if (oft)
            rift_thunks(v, r, oft, &budget);
        if (iat && iat != oft)
            rift_thunks(v, r, iat, &budget);
        rift_rva_field(v, r, base);
        rift_rva_field(v, r, base + 12);
        rift_rva_field(v, r, base + 16);
    }
}

/* An offset in the resource tree (relative to its root) in the new file */
static UINT32 rift_tree_offset(const struct rift_ctx *r, UINT32 root, UINT32 offset)
{
    return (rift_map(r, root + offset) - rift_map(r, root)) & 0x7fffffff;
}

/* The resource data entries hold the RVA of the data (the tree itself uses offsets) */
static void rift_resource_dir(const struct pe32_view *v, const struct rift_ctx *r, UINT32 root,
    UINT32 dir_offset, unsigned depth, size_t *budget)
{
    size_t off;
    UINT32 count, k;

    if (depth > 3 || !*budget || !pe32_rva_to_offset(v, root + dir_offset, 16, &off))
        return;
    count = pe_get16(v->buf + off + 12) + pe_get16(v->buf + off + 14);
    for (k = 0; k < count && *budget; ++k, --*budget)
    {
        UINT32 target;
        size_t entry;

        if (!pe32_rva_to_offset(v, root + dir_offset + 16 + 8 * k, 8, &entry))
            return;
        /* a named entry holds the offset of its name in the tree (rows: the names of AcroPDF.dll moved by 0x30) */
        target = pe_get32(v->buf + entry);
        if (target & 0x80000000)
            pe_put32(v->buf + entry, 0x80000000 | rift_tree_offset(r, root, target & 0x7fffffff));
        target = pe_get32(v->buf + entry + 4);
        if (target & 0x80000000)
            rift_resource_dir(v, r, root, target & 0x7fffffff, depth + 1, budget);
        else
            rift_rva_field(v, r, root + target);
        /* the offsets in the tree are relative to the tree, which moves too */
        pe_put32(v->buf + entry + 4, (target & 0x80000000) | rift_tree_offset(r, root, target & 0x7fffffff));
    }
}

static void rift_resources(const struct pe32_view *v, const struct rift_ctx *r)
{
    UINT32 rva, dsize;
    size_t budget = v->size / 8 + 16;

    if (pe32_dir(v, 2, &rva, &dsize) && rva)
        rift_resource_dir(v, r, rva, 0, 0, &budget);
}

/* Is the address inside a section with code (virtual size, or the raw size if that is more) */
static BOOL pe32_in_code(const struct pe32_view *v, UINT32 rva)
{
    unsigned s;

    for (s = 0; s < v->nsec; ++s)
    {
        const BYTE *sh = v->buf + v->sec + 40 * s;
        UINT32 va = pe_get32(sh + 12), vsize = max(pe_get32(sh + 8), pe_get32(sh + 16));

        if ((pe_get32(sh + 36) & 0x20000020) && rva >= va && rva - va < vsize)
            return TRUE;
    }
    return FALSE;
}

/* Length of one 32-bit x86 instruction (from the public opcode maps of the Intel manual), 0 when the bytes end
 * inside it. *rel is the offset of the 32-bit operand of a call or jump (E8, E9, 0F 80 to 0F 8F), or 0. */
static unsigned x86_length(const BYTE *p, size_t avail, unsigned *rel)
{
    size_t i = 0;
    unsigned imm = 0, opsize = 4, addrsize = 4;
    BOOL modrm = FALSE, two = FALSE, three = FALSE;
    BYTE op;

    *rel = 0;
    for (; i < avail && i < 14; ++i)
    {
        BYTE b = p[i];

        if (b == 0x66)
            opsize = 2;
        else if (b == 0x67)
            addrsize = 2;
        else if (b != 0xf0 && b != 0xf2 && b != 0xf3 && b != 0x2e && b != 0x36 && b != 0x3e && b != 0x26
            && b != 0x64 && b != 0x65)
            break;
    }
    if (i >= avail)
        return 0;
    op = p[i++];
    if (op == 0x0f)
    {
        if (i >= avail)
            return 0;
        op = p[i++];
        two = TRUE;
        if (op == 0x38 || op == 0x3a)
        {
            three = op == 0x3a;
            if (i >= avail)
                return 0;
            op = p[i++];
            modrm = TRUE;
            imm = three ? 1 : 0;
        }
        else if (op >= 0x80 && op <= 0x8f)
        {
            if (opsize == 4)
                *rel = i;
            imm = opsize;
        }
        else if (op == 0x0f)
        {
            modrm = TRUE;
            imm = 1;
        }
        else if (op == 0x70 || op == 0x71 || op == 0x72 || op == 0x73 || op == 0xa4 || op == 0xac || op == 0xba
            || op == 0xc2 || op == 0xc4 || op == 0xc5 || op == 0xc6)
        {
            modrm = TRUE;
            imm = 1;
        }
        else if ((op >= 0x04 && op <= 0x0b) || op == 0x0e || op == 0x30 || op == 0x31 || op == 0x32 || op == 0x33 || op == 0x34
            || op == 0x35 || op == 0x37 || op == 0x77 || op == 0xa0 || op == 0xa1 || op == 0xa2 || op == 0xa8
            || op == 0xa9 || op == 0xaa || (op >= 0xc8 && op <= 0xcf))
        {
            if (op == 0x04 || op == 0x0a)
                return 0;
        }
        else
            modrm = TRUE;
    }
    else if (op < 0x40)
    {
        switch (op & 7)
        {
        case 0: case 1: case 2: case 3: modrm = TRUE; break;
        case 4: imm = 1; break;
        case 5: imm = opsize; break;
        default: break;
        }
    }
    else if (op >= 0x70 && op <= 0x7f)
        imm = 1;
    else if (op >= 0xb0 && op <= 0xb7)
        imm = 1;
    else if (op >= 0xb8 && op <= 0xbf)
        imm = opsize;
    else if (op >= 0xd8 && op <= 0xdf)
        modrm = TRUE;
    else if (op >= 0xe0 && op <= 0xe7)
        imm = 1;
    else
    {
        switch (op)
        {
        case 0x62: case 0x63: case 0x84: case 0x85: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8a:
        case 0x8b: case 0x8c: case 0x8d: case 0x8e: case 0x8f: case 0xc4: case 0xc5: case 0xd0: case 0xd1:
        case 0xd2: case 0xd3: case 0xfe: case 0xff: case 0xf6: case 0xf7:
            modrm = TRUE;
            break;
        case 0x68: imm = opsize; break;
        case 0x69: modrm = TRUE; imm = opsize; break;
        case 0x6a: imm = 1; break;
        case 0x6b: case 0x80: case 0x82: case 0x83: case 0xc0: case 0xc1: case 0xc6:
            modrm = TRUE;
            imm = 1;
            break;
        case 0x81: case 0xc7: modrm = TRUE; imm = opsize; break;
        case 0x9a: case 0xea: imm = opsize + 2; break;
        case 0xa0: case 0xa1: case 0xa2: case 0xa3: imm = addrsize; break;
        case 0xa8: case 0xcd: case 0xd4: case 0xd5: imm = 1; break;
        case 0xa9: imm = opsize; break;
        case 0xc2: case 0xca: imm = 2; break;
        case 0xc8: imm = 3; break;
        case 0xe8: case 0xe9: if (opsize == 4) *rel = i; imm = opsize; break;
        case 0xeb: imm = 1; break;
        default: break;
        }
    }
    if (modrm)
    {
        BYTE m;

        if (i >= avail)
            return 0;
        m = p[i++];
        if ((op == 0xf6 || op == 0xf7) && !two && ((m >> 3) & 7) < 2)
            imm = op == 0xf6 ? 1 : opsize;
        if (addrsize == 4)
        {
            if ((m >> 6) != 3 && (m & 7) == 4)
            {
                if (i >= avail)
                    return 0;
                if ((p[i++] & 7) == 5 && (m >> 6) == 0)
                    i += 4;
            }
            if ((m >> 6) == 0 && (m & 7) == 5)
                i += 4;
            else if ((m >> 6) == 1)
                i += 1;
            else if ((m >> 6) == 2)
                i += 4;
        }
        else
        {
            if ((m >> 6) == 0 && (m & 7) == 6)
                i += 2;
            else if ((m >> 6) == 1)
                i += 1;
            else if ((m >> 6) == 2)
                i += 2;
        }
    }
    i += imm;
    if (i > avail)
        return 0;
    return (unsigned)i;
}

static void rift_mark_reloc(void *ctx, size_t entry_off, UINT32 page)
{
    struct rift_reloc_mark *m = ctx;
    UINT32 entry = pe_get16(m->v->buf + entry_off), rva = page + (entry & 0xfff);

    if ((entry >> 12) == 3 && rva / 8 < m->r->reloc_bits_size)
        m->r->reloc_bits[rva / 8] |= 1 << (rva & 7);
}

static BOOL rift_reloc_overlap(const struct rift_ctx *r, UINT32 first, UINT32 count)
{
    UINT32 rva;

    for (rva = first >= 3 ? first - 3 : 0; rva < first + count; ++rva)
    {
        if (rva / 8 < r->reloc_bits_size && (r->reloc_bits[rva / 8] & (1 << (rva & 7))))
        {
            if (rva + 4 > first)
                return TRUE;
        }
    }
    return FALSE;
}

/* Is the 32-bit operand at code + at the operand of a call or jump of the given length into a section with code */
static BOOL rift_target_in_code(const struct pe32_view *v, const BYTE *code, UINT32 raw_size, UINT32 va, UINT32 at,
    unsigned rel, unsigned length, UINT32 image_size)
{
    UINT32 target;

    if (at + length > raw_size)
        return FALSE;
    target = va + at + length + pe_get32(code + at + rel);
    return target < image_size && pe32_in_code(v, target);
}

/* The file range that is not touched by the moves of calls and jumps: the certificate table entry of the data
 * directories is read as if its address was an RVA (it is a file offset). The range starts at the file offset of that
 * RVA, or at 0 if no section holds it, and is as long as the size of the entry (measured with CreatePatchFileW
 * and ApplyPatchToFileW, see the note of the lane). A call or jump whose first byte or whose target is in it is left as it is. */
static void rift_skip_range(const struct pe32_view *v, UINT64 *lo, UINT64 *hi)
{
    UINT32 cva, csize;
    size_t off;

    *lo = *hi = 0;
    if (v->dd_count <= 4 || v->dd + 8 * 4 + 8 > v->size)
        return;
    cva = pe_get32(v->buf + v->dd + 8 * 4);
    csize = pe_get32(v->buf + v->dd + 8 * 4 + 4);
    if (!cva || !csize)
        return;
    if (!pe32_rva_to_offset(v, cva, 1, &off))
        off = 0;
    *lo = off;
    *hi = (UINT64)off + csize;
}

static BOOL rift_in_skip_range(const struct pe32_view *v, UINT64 lo, UINT64 hi, UINT32 rva)
{
    size_t off;

    return pe32_rva_to_offset(v, rva, 1, &off) && off >= lo && off < hi;
}

static void rift_calls(const struct pe32_view *v, const struct rift_ctx *r, UINT32 image_size, BOOL e8_translated)
{
    unsigned s;
    UINT64 skip_lo, skip_hi;

    rift_skip_range(v, &skip_lo, &skip_hi);

    for (s = 0; s < v->nsec; ++s)
    {
        const BYTE *sh = v->buf + v->sec + 40 * s;
        UINT32 va = pe_get32(sh + 12), raw_size = pe_get32(sh + 16), raw_ptr = pe_get32(sh + 20);
        UINT32 flags = pe_get32(sh + 36), i;
        UINT32 vsize_lim = pe_get32(sh + 8);
        UINT32 search_resume = 0, search_end = 0, search_from = 0;
        BOOL searching = FALSE;
        BYTE *code;

        if (!(flags & 0x20000020) || raw_ptr > v->size || raw_size > v->size - raw_ptr)
            continue;
        code = v->buf + raw_ptr;
        for (i = 0; i < raw_size;)
        {
            UINT32 site, target;
            unsigned length, rel;
            BOOL search_next = FALSE;

            if (searching && i >= search_end)
            {
                /* no call or jump in the bytes searched: the walk goes on with the instruction after the transfer */
                searching = FALSE;
                i = search_resume;
                continue;
            }
            if (searching)
            {
                /* after a transfer (see below): the first byte E9 (E8 if the stream does not translate calls) or
                 * 0F 80 to 0F 8F whose operand points into code is taken as a call or jump */
                rel = 0;
                if (code[i] == 0xe9 || (code[i] == 0xe8 && !e8_translated))
                    rel = 1, length = 5;
                else if (code[i] == 0x0f && i + 1 < raw_size && code[i + 1] >= 0x80 && code[i + 1] <= 0x8f)
                    rel = 2, length = 6;
                if (!rel || !rift_target_in_code(v, code, raw_size, va, i, rel, length, image_size))
                {
                    ++i;
                    continue;
                }
                searching = FALSE;
            }
            else
            {
                /* the instructions are walked one after the other: a call or jump with a 32-bit operand
                 * is E8, E9, or 0F 80 to 0F 8F */
                length = x86_length(code + i, raw_size - i, &rel);
                if (!length)
                {
                    ++i;
                    continue;
                }
                /* a return, a jump that does not move and (when the stream translates calls) a call are followed by
                 * a search for a call or jump in their operand and in the next instruction */
                if (code[i] == 0xc3)
                    search_next = TRUE;
                else if (code[i] == 0xe9 && length == 5)
                {
                    target = va + i + 5 + pe_get32(code + i + 1);
                    search_next = !(target < image_size && pe32_in_code(v, target)
                        && rift_shift(r, target) != rift_shift(r, va + i + 5));
                }
                else if (code[i] == 0xe8 && length == 5 && e8_translated)
                    search_next = TRUE;
                /* an instruction of two or more bytes that has no 32-bit operand of its own (a short jump such as EB E9 is one
                 * of these) and whose second byte is E9 (the ModRM byte of 83 E9 04, 2B E9, D1 E9 ...) and whose four
                 * bytes after it point into code: the walk goes on at the second byte, as a jump. A call or jump ("E8 E9 xx xx xx", "3E E9 ...") is moved once, whole. */
                if (!rel && length >= 2 && code[i + 1] == 0xe9 && code[i] != 0x0f && code[i] != 0x66 && code[i] != 0x67
                    && code[i] != 0xf0 && code[i] != 0xf2 && code[i] != 0xf3
                    && rift_target_in_code(v, code, raw_size, va, i + 1, 1, 5, image_size))
                    length = 1;
                if ((r->flags & RIFT_EB_JCC) && code[i] == 0xeb && length == 2 && raw_size - i >= 4
                    && code[i + 1] == 0x0f && code[i + 2] >= 0x80 && code[i + 2] <= 0x8f)
                    length = 1;
                /* the same for 0F 8B (jump if not parity) after an instruction of an opcode byte and a ModRM byte 0F (8B 0F),
                 * or of 0F, an opcode byte and a ModRM byte 0F without displacement (0F B7 0F) */
                if ((length == 2 || (length == 3 && code[i] == 0x0f)) && raw_size - i >= length + 3
                    && code[i + length - 1] == 0x0f && code[i + length] == 0x8b
                    && rift_target_in_code(v, code, raw_size, va, i + length - 1, 2, 6, image_size))
                    length--;
                if (search_next)
                    search_from = i + 1;
            }
            if (rel)
            {
                site = va + i;
                target = site + length + pe_get32(code + i + rel);
                if (!(e8_translated && code[i + rel - 1] == 0xe8) && target < image_size && pe32_in_code(v, target)
                    && !((UINT64)raw_ptr + i >= skip_lo && (UINT64)raw_ptr + i < skip_hi)
                    && !rift_in_skip_range(v, skip_lo, skip_hi, target)
                    && !((r->flags & RIFT_RELOC_SKIP) && rift_reloc_overlap(r, site, length))
                    && !((r->flags & RIFT_RELOC_SKIP) && rift_reloc_overlap(r, target, 1))   /* target inside a relocated field */
                    && !((r->flags & RIFT_SMALL_OV) && rift_small_overlap(r, site + length, target))
                    && !((r->flags & RIFT_SEC_END) && i + length >= vsize_lim))
                {
                    pe_put32(code + i + rel, pe_get32(code + i + rel) + rift_shift(r, target)
                        - rift_shift(r, site + length));
                }
            }
            i += length;
            if (search_next)
            {
                unsigned next_rel, next = i < raw_size ? x86_length(code + i, raw_size - i, &next_rel) : 0;

                searching = TRUE;
                search_resume = i;
                search_end = i + (next ? next : 1);
                /* a call or jump is searched from the byte after its opcode, a return from the next instruction */
                if (code[search_from - 1] == 0xe8 || code[search_from - 1] == 0xe9)
                    i = search_from;
            }
        }
    }
}

/* Does the LZX stream have the E8 translation: the first bit of the data after the size of the first chunk */
static BOOL stream_has_e8(const BYTE *stream, size_t size)
{
    return stream != NULL && size >= 4 && (pe_get16(stream + 2) & 0x8000);
}

#define RIFT_DEFAULT (RIFT_RELOC_SKIP | RIFT_EB_JCC | RIFT_SEC_END | RIFT_SMALL_OV)


/* The second option word of a patch with this bit: the resource tree is left alone and the addresses of the image
 * are found in the data of the sections by a scan (see rift_address_scan) */
#define PATCH_OPTION2_RIFT_ADDRESS_SCAN 0x20

/* Is an RVA inside the virtual range of a section */
static BOOL pe32_rva_in_section(const struct pe32_view *v, UINT32 rva)
{
    unsigned s;

    for (s = 0; s < v->nsec; ++s)
    {
        const BYTE *sh = v->buf + v->sec + 40 * s;
        UINT32 va = pe_get32(sh + 12), vsize = max(pe_get32(sh + 8), pe_get32(sh + 16));

        if (rva >= va && rva - va < vsize)
            return TRUE;
    }
    return FALSE;
}

/* The raw data of each section is scanned byte by byte for 32-bit values that are the image base plus an RVA inside
 * a section; each one is moved like a relocated address and the scan goes on after it (the values may overlap and
 * are not aligned) */
static void rift_address_scan(const struct pe32_view *v, const struct rift_ctx *r, UINT32 base)
{
    unsigned s;

    for (s = 0; s < v->nsec; ++s)
    {
        const BYTE *sh = v->buf + v->sec + 40 * s;
        UINT32 raw_size = pe_get32(sh + 16), raw_ptr = pe_get32(sh + 20), i;
        BYTE *data;

        if (raw_ptr > v->size || raw_size > v->size - raw_ptr)
            continue;
        data = v->buf + raw_ptr;
        for (i = 0; raw_size >= 4 && i <= raw_size - 4;)
        {
            UINT32 value = pe_get32(data + i);

            if (pe32_rva_in_section(v, value - base))
            {
                pe_put32(data + i, base + rift_map(r, value - base));
                i += 4;
            }
            else
                ++i;
        }
    }
}

/* Move the addresses of the (normalized) old file to the new file, see above */
static BOOL pe32_rift_transform(BYTE *buf, size_t size, const struct rift_point *points, size_t point_count,
    BOOL e8_translated, UINT32 options_2)
{
    struct pe32_view v;
    struct rift_ctx r;
    struct rift_pointers p;
    struct rift_collect c;
    UINT32 rva, dsize;
    size_t dir, i, j, w, room, copy;
    BYTE *tmp;

    if (!points || !pe32_open(buf, size, &v) || v.opt_size < 60)
        return TRUE;

    r.point = points;
    r.count = point_count;
    r.flags = RIFT_DEFAULT;
    r.reloc_bits_size = (pe_get32(buf + v.opt + 56) + 7) / 8 + 1;
    r.reloc_bits = calloc(1, r.reloc_bits_size);
    if (r.reloc_bits == NULL)
        return FALSE;
    {
        struct rift_reloc_mark m;

        m.r = &r;
        m.v = &v;
        pe32_walk_relocs(&v, rift_mark_reloc, &m);
    }
    p.v = &v;
    p.r = &r;
    p.base = pe_get32(buf + v.opt + 28);
    p.image_size = pe_get32(buf + v.opt + 56);

    rift_calls(&v, &r, p.image_size, e8_translated);
    free(r.reloc_bits);
    r.reloc_bits = NULL;
    pe32_walk_relocs(&v, rift_pointer_entry, &p);
    rift_exports(&v, &r);
    rift_imports(&v, &r);
    if (options_2 & PATCH_OPTION2_RIFT_ADDRESS_SCAN)
    {
        /* Measured with ApplyPatchToFileW of Windows 10 19045 on synthetic files: the scan is made only if the address of
         * the relocation table in the data directories is 0 (size 0 or not); with an address the relocated fields move
         * once, by the table above, and the other values are left as they are. The resource tree is not moved in either
         * case (not measured for a file with a relocation table). */
        if (!pe32_dir(&v, 5, &rva, &dsize) || !rva)
            rift_address_scan(&v, &r, p.base);
    }
    else
        rift_resources(&v, &r);

    /* the relocation table: collect, move, sort and write blocks again */
    if (!pe32_dir(&v, 5, &rva, &dsize) || !rva || !dsize || !pe32_rva_to_offset(&v, rva, dsize, &dir))
        return TRUE;
    c.v = &v;
    c.r = &r;
    c.count = 0;
    c.capacity = dsize / 2;
    c.list = malloc((c.capacity + 1) * sizeof(*c.list));
    if (c.list == NULL)
        return FALSE;
    pe32_walk_relocs(&v, rift_collect_entry, &c);
    qsort(c.list, c.count, sizeof(*c.list), compare_rift_reloc);

    /* the new table may be longer than the old one: it is cut at the end of the raw data of the section,
     * in the middle of a block if need be */
    room = pe32_raw_room(&v, rva, dir);
    tmp = malloc(c.count * 12 + 16);
    if (tmp == NULL)
    {
        free(c.list);
        return FALSE;
    }
    w = 0;
    for (i = 0; i < c.count; i = j)
    {
        UINT32 page = c.list[i].site & ~0xfffu;
        size_t header = w, n = 0;

        for (j = i; j < c.count && (c.list[j].site & ~0xfffu) == page; ++j)
            ++n;
        w += 8;
        for (; i < j; ++i, w += 2)
            pe_put16(tmp + w, ((UINT32)c.list[i].type << 12) | (c.list[i].site & 0xfff));
        if (n & 1)
        {
            pe_put16(tmp + w, 0);
            w += 2;
        }
        pe_put32(tmp + header, page);
        pe_put32(tmp + header + 4, (UINT32)(w - header));
    }
    copy = w < room ? w : room;
    if (w > room)
    {
        /* The block that the end of the raw data cuts keeps the entries that fit whole: its size word is 8 plus 2 per
         * entry that fits, and nothing of it is written (the old bytes stay) if not even one entry fits (measured
         * with ApplyPatchToFileW of Windows 10 19045 for room - header = 4..15 bytes of a block of 12 and of 16
         * bytes: 4 to 9 leave the old bytes, 10 and 11 give one entry, 12 and 13 two, 14 and 15 three; 1 to 3 bytes
         * were not measured and are treated like 4 to 9) */
        size_t header = 0, fit;

        while (header + pe_get32(tmp + header + 4) <= room)
            header += pe_get32(tmp + header + 4);
        fit = room - header >= 8 ? (room - header - 8) / 2 : 0;
        if (fit)
        {
            pe_put32(tmp + header + 4, (UINT32)(8 + 2 * fit));
            copy = header + 8 + 2 * fit;
        }
        else
            copy = header;
    }
    memcpy(buf + dir, tmp, copy);
    free(tmp);
    free(c.list);
    return TRUE;
}
#endif /* __REACTOS__ */

/***********************************************************************************
 *  PatchAPI PA19 file header
 *
 *  BYTE magic[4];
 *  UINT32 options;
 *  UINT32 options_2; (present if PATCH_OPTION_EXTRA_FLAGS set)
 *  UINT32 timestamp; (if PATCH_OPTION_NO_TIMESTAMP is SET in options)
 *  UINT16 new_base_high; SVLI/UINT32 new_time; SVLI res_time (present if PATCH_OPTION_NO_REBASE is not set,
 *                    used on 32-bit executables: the high word of the image base of the new file;
 *                    its COFF time stamp as the header time stamp minus a signed variable-length
 *                    integer, or as a UINT32 if the header has no time stamp; unless
 *                    PATCH_OPTION_NO_RESTIMEFIX is set another signed integer)
 *  UVLI unpatched_size;
 *  UINT32 crc32_patched;
 *  BYTE input_file_count;
 *
 *  For each source file:
 *      SVLI (patched_size - unpatched_size);
 *      UINT32 crc32_unpatched;
 *      BYTE ignore_range_count;
 *      For each ignore range:
 *          SVLI OffsetInOldFile;
 *          UVLI LengthInBytes;
 *      BYTE retain_range_count;
 *      For each retain range:
 *          SVLI (OffsetInOldFile - (prevOffsetInOldFile + prevLengthInBytes));
 *          SVLI (OffsetInNewFile - OffsetInOldFile);
 *          UVLI LengthInBytes;
 *      UVLI unknown_count; (a count of pairs UVLI (old distance), SVLI (new distance): the rift
 *                           table of the special processing of 32-bit executables)
 *          pairs follow here
 *      UVLI interleave_count; (present only if PATCH_OPTION_INTERLEAVE_FILES is set in options)
 *          UVLI interleave_values[interleave_count * 3 - 1];
 *      UVLI lzxd_input_size;
 *
 *  For each source file:
 *      UINT16 lzxd_block[lzxd_input_size / 2]; (NOT always 16-bit aligned)
 *
 *  UINT32 crc_hack; (rounds out the entire file crc32 to 0)
*/


#define MAX_RANGES 255

struct input_file_info {
    size_t input_size;
    DWORD crc32;
    BYTE ignore_range_count;
    BYTE retain_range_count;
    PATCH_IGNORE_RANGE ignore_table[MAX_RANGES];
    PATCH_RETAIN_RANGE retain_table[MAX_RANGES];
    size_t unknown_count;
#ifdef __REACTOS__
    struct rift_point *rift; /* the rift table: unknown_count points of the old to new address map, see pe32_rift_map() */
#endif
    size_t stream_size;
    const BYTE *stream_start;
    int next_i;
    int next_r;
};

struct patch_file_header {
    DWORD flags;
    DWORD timestamp;
#ifdef __REACTOS__
    DWORD rebase_base;       /* image base (multiple of 64 KiB) of the new file, 0 if there is no rebase field */
    DWORD rebase_time;       /* COFF time stamp of the new file */
    BOOL has_rebase;
    INT64 res_time_delta;    /* PATCH_OPTION_NO_RESTIMEFIX not set: the new file's COFF time minus its resource time */
    DWORD options_2;         /* the second option word (PATCH_OPTION_EXTRA_FLAGS), 0 if there is none */
#endif
    size_t patched_size;
    DWORD patched_crc32;
    unsigned input_file_count;
    struct input_file_info *file_table;
    const BYTE *src;
    const BYTE *end;
    DWORD err;
};


/* Currently supported options. Some such as PATCH_OPTION_FAIL_IF_BIGGER don't
 * affect decoding but can get recorded in the patch file anyway */
#define PATCH_OPTION_SUPPORTED_FLAGS ( \
      PATCH_OPTION_USE_LZX_A \
    | PATCH_OPTION_USE_LZX_B \
    | PATCH_OPTION_USE_LZX_LARGE \
    | PATCH_OPTION_NO_BINDFIX \
    | PATCH_OPTION_NO_LOCKFIX \
    | PATCH_OPTION_NO_REBASE \
    | PATCH_OPTION_FAIL_IF_SAME_FILE \
    | PATCH_OPTION_FAIL_IF_BIGGER \
    | PATCH_OPTION_NO_CHECKSUM \
    | PATCH_OPTION_NO_RESTIMEFIX \
    | PATCH_OPTION_NO_TIMESTAMP \
    | PATCH_OPTION_EXTRA_FLAGS)


/* read a byte-aligned little-endian UINT32 from input and set error if eof
 */
static inline UINT32 read_raw_uint32(struct patch_file_header *ph)
{
    const BYTE *src = ph->src;

    ph->src += 4;
    if (ph->src > ph->end)
    {
        ph->err = ERROR_PATCH_CORRUPT;
        return 0;
    }
    return (UINT32)src[0]
        | ((UINT32)src[1] << 8)
        | ((UINT32)src[2] << 16)
        | ((UINT32)src[3] << 24);
}

/* Read a variable-length integer from a sequence of bytes terminated by
 * a value with bit 7 set. Set error if invalid or eof */
static UINT64 read_uvli(struct patch_file_header *ph)
{
    const BYTE *vli = ph->src;
    UINT64 n;
    ptrdiff_t i;
    ptrdiff_t limit = min(ph->end - vli, 9);

    if (ph->src >= ph->end)
    {
        ph->err = ERROR_PATCH_CORRUPT;
        return 0;
    }

    n = vli[0] & 0x7F;
    for (i = 1; i < limit && vli[i - 1] < 0x80; ++i)
        n += (UINT64)(vli[i] & 0x7F) << (7 * i);

    if (vli[i - 1] < 0x80)
    {
        TRACE("exceeded maximum vli size\n");
        ph->err = ERROR_PATCH_CORRUPT;
        return 0;
    }

    ph->src += i;

    return n;
}

/* Signed variant of the above. First byte sign flag is 0x40.
 */
static INT64 read_svli(struct patch_file_header *ph)
{
    const BYTE *vli = ph->src;
    INT64 n;
    ptrdiff_t i;
    ptrdiff_t limit = min(ph->end - vli, 9);

    if (ph->src >= ph->end)
    {
        ph->err = ERROR_PATCH_CORRUPT;
        return 0;
    }

    n = vli[0] & 0x3F;
    for (i = 1; i < limit && vli[i - 1] < 0x80; ++i)
        n += (INT64)(vli[i] & 0x7F) << (7 * i - 1);

    if (vli[i - 1] < 0x80)
    {
        TRACE("exceeded maximum vli size\n");
        ph->err = ERROR_PATCH_CORRUPT;
        return 0;
    }

    if (vli[0] & 0x40)
        n = -n;

    ph->src += i;

    return n;
}

static int __cdecl compare_ignored_range(const void *a, const void *b)
{
    LONG delta = ((PATCH_IGNORE_RANGE*)a)->OffsetInOldFile - ((PATCH_IGNORE_RANGE*)b)->OffsetInOldFile;
    if (delta > 0)
        return 1;
    if (delta < 0)
        return -1;
    return 0;
}

static int __cdecl compare_retained_range_old(const void *a, const void *b)
{
    LONG delta = ((PATCH_RETAIN_RANGE*)a)->OffsetInOldFile - ((PATCH_RETAIN_RANGE*)b)->OffsetInOldFile;
    if (delta > 0)
        return 1;
    if (delta < 0)
        return -1;
    return 0;
}

static int __cdecl compare_retained_range_new(const void *a, const void *b)
{
    LONG delta = ((PATCH_RETAIN_RANGE*)a)->OffsetInNewFile - ((PATCH_RETAIN_RANGE*)b)->OffsetInNewFile;
    if (delta > 0)
        return 1;
    if (delta < 0)
        return -1;
    return 0;
}

static int read_header(struct patch_file_header *ph, const BYTE *buf, size_t size)
{
    unsigned fileno;

    ph->src = buf;
    ph->end = buf + size;

    ph->file_table = NULL;
    ph->err = ERROR_SUCCESS;

    if (read_raw_uint32(ph) != PA19_FILE_MAGIC)
    {
        TRACE("no PA19 signature\n");
        ph->err = ERROR_PATCH_CORRUPT;
        return -1;
    }

    ph->flags = read_raw_uint32(ph);
    if ((ph->flags & PATCH_OPTION_SUPPORTED_FLAGS) != ph->flags)
    {
        FIXME("unsupported option flag(s): 0x%08lx\n", ph->flags & ~PATCH_OPTION_SUPPORTED_FLAGS);
#ifdef __REACTOS__
        /* ApplyPatchToFileW of Windows 10 19045 gives ERROR_PATCH_CORRUPT (also with the combination of the next check)
         * for the unknown bits 0x8, 0x08000000 and 0x40000000 (the others were not measured) */
        ph->err = ERROR_PATCH_CORRUPT;
#else
        ph->err = ERROR_PATCH_PACKAGE_UNSUPPORTED;
#endif
        return -1;
    }

#ifdef __REACTOS__
    /* a header that turns off the rebase must also turn off the fix of the resource time (measured: Windows
     * refuses the other combination with ERROR_PATCH_CORRUPT, also in TestApplyPatchToFile) */
    if ((ph->flags & PATCH_OPTION_NO_REBASE) && !(ph->flags & PATCH_OPTION_NO_RESTIMEFIX))
    {
        ph->err = ERROR_PATCH_CORRUPT;
        return -1;
    }
#endif

    /* additional 32-bit flag field */
#ifdef __REACTOS__
    ph->options_2 = 0;
    if (ph->flags & PATCH_OPTION_EXTRA_FLAGS)
        ph->options_2 = read_raw_uint32(ph);
#else
    if (ph->flags & PATCH_OPTION_EXTRA_FLAGS)
    {
        TRACE("skipping extra flag field\n");
        (void)read_raw_uint32(ph);
    }
#endif

    /* the meaning of PATCH_OPTION_NO_TIMESTAMP is inverted for decoding */
    if(ph->flags & PATCH_OPTION_NO_TIMESTAMP)
        ph->timestamp = read_raw_uint32(ph);

#ifdef __REACTOS__
    /* The rebase information: the high word of the image base of the new file, then its COFF time
     * stamp (the time stamp of the patch header minus a signed variable-length integer, or the
     * raw time if the header has no time stamp), then, unless PATCH_OPTION_NO_RESTIMEFIX is set,
     * a signed variable-length integer (COFF time of the new file minus its resource time). */
    ph->has_rebase = FALSE;
    if (!(ph->flags & PATCH_OPTION_NO_REBASE))
    {
        ph->has_rebase = TRUE;
        if (ph->src + 2 > ph->end)
        {
            ph->err = ERROR_PATCH_CORRUPT;
            return -1;
        }
        ph->rebase_base = ((DWORD)ph->src[0] | ((DWORD)ph->src[1] << 8)) << 16;
        ph->src += 2;
        if (ph->flags & PATCH_OPTION_NO_TIMESTAMP)
            ph->rebase_time = (DWORD)((INT64)ph->timestamp - read_svli(ph));
        else
            ph->rebase_time = read_raw_uint32(ph);
        if (!(ph->flags & PATCH_OPTION_NO_RESTIMEFIX))
            ph->res_time_delta = read_svli(ph);
    }
#else
    /* not sure what this value is for, but its absence seems to mean only that timestamps
     * in the decompressed 32-bit exe are not modified */
    if (!(ph->flags & PATCH_OPTION_NO_REBASE))
    {
        TRACE("skipping rebase field\n");
        (void)read_uvli(ph);
    }
#endif

    ph->patched_size = (size_t)read_uvli(ph);
    TRACE("patched file size will be %u\n", (unsigned)ph->patched_size);
    ph->patched_crc32 = read_raw_uint32(ph);

    ph->input_file_count = *ph->src;
    ++ph->src;
    TRACE("patch supports %u old file(s)\n", ph->input_file_count);
    /* if no old file used, input_file_count is still 1 */
    if (ph->input_file_count == 0)
    {
        ph->err = ERROR_PATCH_CORRUPT;
        return -1;
    }

    if (ph->err != ERROR_SUCCESS)
        return -1;

    ph->file_table = calloc(ph->input_file_count, sizeof(struct input_file_info));
    if (ph->file_table == NULL)
    {
        ph->err = ERROR_OUTOFMEMORY;
        return -1;
    }

    for (fileno = 0; fileno < ph->input_file_count; ++fileno) {
        struct input_file_info *fi = ph->file_table + fileno;
        ptrdiff_t delta;
        unsigned i;

        delta = (ptrdiff_t)read_svli(ph);
        fi->input_size = ph->patched_size + delta;

        fi->crc32 = read_raw_uint32(ph);

        fi->ignore_range_count = *ph->src;
        ++ph->src;
        TRACE("found %u range(s) to ignore\n", fi->ignore_range_count);

        for (i = 0; i < fi->ignore_range_count; ++i) {
            PATCH_IGNORE_RANGE *ir = fi->ignore_table + i;

            ir->OffsetInOldFile = (LONG)read_svli(ph);
            ir->LengthInBytes = (ULONG)read_uvli(ph);

            if (i != 0)
            {
                ir->OffsetInOldFile += fi->ignore_table[i - 1].OffsetInOldFile
                    + fi->ignore_table[i - 1].LengthInBytes;
            }
            if (ir->OffsetInOldFile > fi->input_size
                || ir->OffsetInOldFile + ir->LengthInBytes > fi->input_size
                || ir->LengthInBytes > fi->input_size)
            {
                ph->err = ERROR_PATCH_CORRUPT;
                return -1;
            }
        }

        fi->retain_range_count = *ph->src;
        ++ph->src;
        TRACE("found %u range(s) to retain\n", fi->retain_range_count);

        for (i = 0; i < fi->retain_range_count; ++i) {
            PATCH_RETAIN_RANGE *rr = fi->retain_table + i;

            rr->OffsetInOldFile = (LONG)read_svli(ph);
            if (i != 0)
                rr->OffsetInOldFile +=
                    fi->retain_table[i - 1].OffsetInOldFile + fi->retain_table[i - 1].LengthInBytes;

            rr->OffsetInNewFile = rr->OffsetInOldFile + (LONG)read_svli(ph);
            rr->LengthInBytes = (ULONG)read_uvli(ph);

            if (rr->OffsetInOldFile > fi->input_size
                || rr->OffsetInOldFile + rr->LengthInBytes > fi->input_size
                || rr->OffsetInNewFile > ph->patched_size
                || rr->OffsetInNewFile + rr->LengthInBytes > ph->patched_size
                || rr->LengthInBytes > ph->patched_size)
            {
                ph->err = ERROR_PATCH_CORRUPT;
                return -1;
            }

            /* ranges in new file must be equal and in the same order for all source files */
            if (fileno != 0)
            {
                PATCH_RETAIN_RANGE *rr_0 = ph->file_table[0].retain_table + i;
                if (rr->OffsetInNewFile != rr_0->OffsetInNewFile
                    || rr->LengthInBytes != rr_0->LengthInBytes)
                {
                    ph->err = ERROR_PATCH_CORRUPT;
                    return -1;
                }
            }
        }

        fi->unknown_count = (size_t)read_uvli(ph);
#ifdef __REACTOS__
        if (ph->err != ERROR_SUCCESS)
            return -1;
        if (fi->unknown_count)
        {
            size_t n;

            /* each value takes at least one byte */
            if (fi->unknown_count > (size_t)(ph->end - ph->src) / 2)
            {
                ph->err = ERROR_PATCH_CORRUPT;
                return -1;
            }
            fi->rift = malloc(fi->unknown_count * sizeof(*fi->rift));
            if (fi->rift == NULL)
            {
                ph->err = ERROR_OUTOFMEMORY;
                return -1;
            }
            for (n = 0; n < fi->unknown_count; ++n)
            {
                UINT32 old_delta = (UINT32)read_uvli(ph);
                INT32 new_delta = (INT32)read_svli(ph);

                fi->rift[n].old_pos = (n ? fi->rift[n - 1].old_pos : 0) + old_delta;
                fi->rift[n].new_pos = (n ? fi->rift[n - 1].new_pos : 0) + (UINT32)new_delta;
            }
            if (ph->err != ERROR_SUCCESS)
                return -1;
        }
#else
        if (fi->unknown_count)
        {
            FIXME("special processing of 32-bit executables not implemented.\n");
            ph->err = ERROR_PATCH_PACKAGE_UNSUPPORTED;
            return -1;
        }
#endif
        fi->stream_size = (size_t)read_uvli(ph);
    }

    for (fileno = 0; fileno < ph->input_file_count; ++fileno)
    {
        struct input_file_info *fi = ph->file_table + fileno;

        qsort(fi->ignore_table, fi->ignore_range_count, sizeof(fi->ignore_table[0]), compare_ignored_range);
        qsort(fi->retain_table, fi->retain_range_count, sizeof(fi->retain_table[0]), compare_retained_range_old);

        fi->stream_start = ph->src;
        ph->src += fi->stream_size;
    }

    /* skip the crc adjustment field */
    ph->src = min(ph->src + 4, ph->end);

    {
        UINT32 crc = RtlComputeCrc32(0, buf, ph->src - buf) ^ 0xFFFFFFFF;
        if (crc != 0)
        {
            TRACE("patch file crc32 failed\n");
            if (ph->src < ph->end)
                FIXME("probable header parsing error\n");
            ph->err = ERROR_PATCH_CORRUPT;
        }
    }

    return (ph->err == ERROR_SUCCESS) ? 0 : -1;
}

#define TICKS_PER_SEC 10000000
#define SEC_TO_UNIX_EPOCH ((369 * 365 + 89) * (ULONGLONG)86400)

static void posix_time_to_file_time(ULONG timestamp, FILETIME *ft)
{
    UINT64 ticks = ((UINT64)timestamp + SEC_TO_UNIX_EPOCH) * TICKS_PER_SEC;
    ft->dwLowDateTime = (DWORD)ticks;
    ft->dwHighDateTime = (DWORD)(ticks >> 32);
}

/* Get the next range to ignore in the old file.
 * fi->next_i must be initialized before use */
static ULONG next_ignored_range(const struct input_file_info *fi, size_t index, ULONG old_file_size, ULONG *end)
{
    ULONG start = old_file_size;
    *end = old_file_size;
    /* if patching is unnecessary, the ignored ranges are skipped during crc calc */
    if (fi->next_i < fi->ignore_range_count && fi->stream_size != 0)
    {
        start = fi->ignore_table[fi->next_i].OffsetInOldFile;
        *end = max(start + fi->ignore_table[fi->next_i].LengthInBytes, index);
        start = max(start, index);
    }
    return start;
}

/* Get the next range to retain from the old file.
 * fi->next_r must be initialized before use */
static ULONG next_retained_range_old(const struct input_file_info *fi, size_t index, ULONG old_file_size, ULONG *end)
{
    ULONG start = old_file_size;
    *end = old_file_size;
    if (fi->next_r < fi->retain_range_count)
    {
        start = fi->retain_table[fi->next_r].OffsetInOldFile;
        *end = max(start + fi->retain_table[fi->next_r].LengthInBytes, index);
        start = max(start, index);
    }
    return start;
}

/* Get the next range to retain in the new file.
 * fi->next_r must be initialized before use */
static ULONG next_retained_range_new(const struct input_file_info *fi, size_t index, ULONG new_file_size, ULONG *end)
{
    ULONG start = new_file_size;
    *end = new_file_size;
    if (fi->next_r < fi->retain_range_count)
    {
        start = fi->retain_table[fi->next_r].OffsetInNewFile;
        *end = max(start + fi->retain_table[fi->next_r].LengthInBytes, index);
        start = max(start, index);
    }
    return start;
}

/* Find the next range in the old file which must be assumed zero-filled during crc32 calc
 */
static ULONG next_zeroed_range(struct input_file_info *fi, size_t index, ULONG old_file_size, ULONG *end)
{
    ULONG start = old_file_size;
    ULONG end_i;
    ULONG start_i;
    ULONG end_r;
    ULONG start_r;

    *end = old_file_size;

    start_i = next_ignored_range(fi, index, old_file_size, &end_i);
    start_r = next_retained_range_old(fi, index, old_file_size, &end_r);

    if (start_i < start_r)
    {
        start = start_i;
        *end = end_i;
        ++fi->next_i;
    }
    else
    {
        start = start_r;
        *end = end_r;
        ++fi->next_r;
    }
    return start;
}

/* Use the crc32 of the input file to match the file with an entry in the patch file table
 */
struct input_file_info *find_matching_old_file(const struct patch_file_header *ph, const BYTE *old_file_view, ULONG old_file_size)
{
    unsigned i;

    for (i = 0; i < ph->input_file_count; ++i)
    {
        DWORD crc32 = 0;
        ULONG index;

        if (ph->file_table[i].input_size != old_file_size)
            continue;

        ph->file_table[i].next_i = 0;
        for (index = 0; index < old_file_size; )
        {
            ULONG end;
            ULONG start = next_zeroed_range(ph->file_table + i, index, old_file_size, &end);
            crc32 = RtlComputeCrc32(crc32, old_file_view + index, start - index);
            crc32 = compute_zero_crc32(crc32, end - start);
            index = end;
        }
        if (ph->file_table[i].crc32 == crc32)
            return ph->file_table + i;
    }
    return NULL;
}

/* Zero-fill ignored ranges in the old file data for decoder matching
 */
static void zero_fill_ignored_ranges(BYTE *old_file_buf, const struct input_file_info *fi)
{
    size_t i;
    for (i = 0; i < fi->ignore_range_count; ++i)
    {
        memset(old_file_buf + fi->ignore_table[i].OffsetInOldFile,
            0,
            fi->ignore_table[i].LengthInBytes);
    }
}

/* Zero-fill retained ranges in the old file data for decoder matching
 */
static void zero_fill_retained_ranges(BYTE *old_file_buf, BYTE *new_file_buf, const struct input_file_info *fi)
{
    size_t i;
    for (i = 0; i < fi->retain_range_count; ++i)
    {
        memset(old_file_buf + fi->retain_table[i].OffsetInOldFile,
            0,
            fi->retain_table[i].LengthInBytes);
    }
}

/* Copy the retained ranges to the new file buffer
 */
static void apply_retained_ranges(const BYTE *old_file_buf, BYTE *new_file_buf, const struct input_file_info *fi)
{
    size_t i;

    if (old_file_buf == NULL)
        return;

    for (i = 0; i < fi->retain_range_count; ++i)
    {
        memcpy(new_file_buf + fi->retain_table[i].OffsetInNewFile,
            old_file_buf + fi->retain_table[i].OffsetInOldFile,
            fi->retain_table[i].LengthInBytes);
    }
}

/* Compute the crc32 for the new file, assuming zero for the retained ranges
 */
static DWORD compute_target_crc32(struct input_file_info *fi, const BYTE *new_file_buf, ULONG new_file_size)
{
    DWORD crc32 = 0;
    ULONG index;

    qsort(fi->retain_table, fi->retain_range_count, sizeof(fi->retain_table[0]), compare_retained_range_new);
    fi->next_r = 0;

    for (index = 0; index < new_file_size; )
    {
        ULONG end;
        ULONG start = next_retained_range_new(fi, index, new_file_size, &end);
        ++fi->next_r;
        crc32 = RtlComputeCrc32(crc32, new_file_buf + index, start - index);
        crc32 = compute_zero_crc32(crc32, end - start);
        index = end;
    }
    return crc32;
}

DWORD apply_patch_to_file_by_buffers(const BYTE *patch_file_view, const ULONG patch_file_size,
    const BYTE *old_file_view, ULONG old_file_size,
    BYTE **pnew_file_buf, const ULONG new_file_buf_size, ULONG *new_file_size,
    FILETIME *new_file_time,
    const ULONG apply_option_flags,
    PATCH_PROGRESS_CALLBACK *progress_fn, void *progress_ctx,
    const BOOL test_header_only)
{
    DWORD err = ERROR_SUCCESS;
    struct input_file_info *file_info;
    struct patch_file_header ph;
    size_t buf_size;
    BYTE *new_file_buf = NULL;
    BYTE *decode_buf = NULL;
    size_t ref_size = 0;
#ifdef __REACTOS__
    BYTE *norm_buf = NULL;
#endif
    const BYTE *old_ref = old_file_view;

    if (pnew_file_buf == NULL)
    {
        if (!test_header_only && !(apply_option_flags & APPLY_OPTION_TEST_ONLY))
            return ERROR_INVALID_PARAMETER;
    }
    else
    {
        new_file_buf = *pnew_file_buf;
    }

    if (old_file_view == NULL)
        old_file_size = 0;

    if (read_header(&ph, patch_file_view, patch_file_size))
    {
        err = ph.err;
        goto free_patch_header;
    }

    if (new_file_size != NULL)
        *new_file_size = (ULONG)ph.patched_size;

    if (new_file_buf != NULL && new_file_buf_size < ph.patched_size)
    {
        err = ERROR_INSUFFICIENT_BUFFER;
        goto free_patch_header;
    }

#ifdef __REACTOS__
    /* A 32-bit PE file is compared with the patch and used as the old data after the
     * normalization described above. */
    if (old_file_view != NULL && old_file_size != 0)
    {
        BOOL is_pe32;

        norm_buf = malloc(old_file_size);
        if (norm_buf == NULL)
        {
            err = ERROR_OUTOFMEMORY;
            goto free_patch_header;
        }
        memcpy(norm_buf, old_file_view, old_file_size);
        if (!pe32_normalize(norm_buf, old_file_size, ph.flags,
                ph.has_rebase ? ph.rebase_base : 0, ph.has_rebase ? ph.rebase_time : 0, &is_pe32))
        {
            err = ERROR_PATCH_WRONG_FILE;
            goto free_patch_header;
        }
        if (is_pe32)
            old_ref = norm_buf;
    }
#endif

    file_info = find_matching_old_file(&ph, old_ref, old_file_size);
#ifdef __REACTOS__
    /* A patch of identical files has the CRC of the file as it is */
    if (file_info == NULL && old_ref != old_file_view)
    {
        file_info = find_matching_old_file(&ph, old_file_view, old_file_size);
        if (file_info != NULL)
            old_ref = old_file_view;
    }
#endif
#ifdef __REACTOS__
    /* The old file already is the new file (Windows accepts it, the output is that file) */
    if (file_info == NULL && old_file_view != NULL && old_file_size == ph.patched_size
        && ph.file_table[0].retain_range_count == 0
        && RtlComputeCrc32(0, old_file_view, old_file_size) == ph.patched_crc32)
    {
        if (apply_option_flags & APPLY_OPTION_FAIL_IF_EXACT)
        {
            err = ERROR_PATCH_NOT_NECESSARY;
        }
        else if (!test_header_only && !(apply_option_flags & APPLY_OPTION_TEST_ONLY))
        {
            if (new_file_buf == NULL)
            {
                new_file_buf = VirtualAlloc(NULL, old_file_size ? old_file_size : 1, MEM_COMMIT, PAGE_READWRITE);
                if (new_file_buf == NULL)
                {
                    err = GetLastError();
                    goto free_patch_header;
                }
                *pnew_file_buf = new_file_buf;
            }
            memcpy(new_file_buf, old_file_view, old_file_size);
            if (new_file_time != NULL)
            {
                new_file_time->dwLowDateTime = 0;
                new_file_time->dwHighDateTime = 0;
                if (ph.flags & PATCH_OPTION_NO_TIMESTAMP)
                    posix_time_to_file_time(ph.timestamp, new_file_time);
            }
        }
        goto free_patch_header;
    }
#endif
    if (file_info == NULL)
    {
        err = ERROR_PATCH_WRONG_FILE;
        goto free_patch_header;
    }
    if (file_info->input_size != old_file_size)
    {
        err = ERROR_PATCH_CORRUPT;
        goto free_patch_header;
    }
    if (file_info->stream_size == 0 && (apply_option_flags & APPLY_OPTION_FAIL_IF_EXACT))
    {
        err = ERROR_PATCH_NOT_NECESSARY;
        goto free_patch_header;
    }
#ifdef __REACTOS__
    /* An old file larger than the largest window: only its first bytes, as many as the window holds, are the
     * reference data of the stream (measured: libcef.dll of 34089120 bytes, window 32 MB, decoded byte for byte
     * like Windows). The new file starts after them. */
    ref_size = file_info->input_size;
    if (file_info->stream_size != 0
        && ref_size > ((ph.flags & PATCH_OPTION_USE_LZX_LARGE) ? MAX_LARGE_WINDOW : MAX_NORMAL_WINDOW))
        ref_size = (ph.flags & PATCH_OPTION_USE_LZX_LARGE) ? MAX_LARGE_WINDOW : MAX_NORMAL_WINDOW;
#else
    if (file_info->stream_size != 0
        && file_info->input_size > ((ph.flags & PATCH_OPTION_USE_LZX_LARGE) ? MAX_LARGE_WINDOW : MAX_NORMAL_WINDOW))
    {
        /* interleaved by default but not the same as PATCH_OPTION_INTERLEAVE_FILES */
        FIXME("interleaved LZXD decompression is not supported.\n");
        err = ERROR_PATCH_PACKAGE_UNSUPPORTED;
        goto free_patch_header;
    }
    ref_size = file_info->input_size;
#endif

    if (test_header_only)
        goto free_patch_header;

    /* missing lzxd stream means it's a header test extract */
    if (file_info->stream_start + file_info->stream_size > ph.end)
    {
        err = ERROR_PATCH_NOT_AVAILABLE;
        goto free_patch_header;
    }

    /* the sum must not wrap (32-bit size_t): the decoder writes the whole new file */
    if (ph.patched_size > (size_t)-1 - old_file_size)
    {
        err = ERROR_PATCH_CORRUPT;
        goto free_patch_header;
    }

    buf_size = old_file_size + ph.patched_size;
    decode_buf = new_file_buf;
    if (new_file_buf == NULL || new_file_buf_size < buf_size)
    {
        /* decode_buf must have room for both files, so allocate a new buffer if
         * necessary. This will be returned to the caller if new_file_buf == NULL */
        decode_buf = VirtualAlloc(NULL, buf_size, MEM_COMMIT, PAGE_READWRITE);
        if (decode_buf == NULL)
        {
            err = GetLastError();
            goto free_patch_header;
        }
    }

#ifdef __REACTOS__
#endif
    if (old_ref != NULL)
        memcpy(decode_buf, old_ref, file_info->input_size);

    zero_fill_ignored_ranges(decode_buf, file_info);
    zero_fill_retained_ranges(decode_buf, decode_buf + ref_size, file_info);
#ifdef __REACTOS__
    if (norm_buf != NULL && old_ref == norm_buf && file_info->rift != NULL
        && !pe32_rift_transform(decode_buf, file_info->input_size, file_info->rift, file_info->unknown_count,
            stream_has_e8(file_info->stream_start, file_info->stream_size), ph.options_2))
    {
        err = ERROR_OUTOFMEMORY;
        goto free_decode_buf;
    }
#endif

    if (file_info->stream_size != 0)
    {
        err = decode_lzxd_stream(file_info->stream_start, file_info->stream_size,
            decode_buf, ph.patched_size, ref_size,
            ph.flags & PATCH_OPTION_USE_LZX_LARGE,
            progress_fn, progress_ctx);
    }
    else if (file_info->input_size == ph.patched_size)
    {
        /* files are identical so copy old to new. copying is avoidable but rare */
        memcpy(decode_buf + ref_size, decode_buf, ph.patched_size);
    }
    else
    {
        err = ERROR_PATCH_CORRUPT;
        goto free_decode_buf;
    }

    if(err != ERROR_SUCCESS)
    {
        if (err == ERROR_PATCH_DECODE_FAILURE)
            FIXME("decode failure: data corruption or bug.\n");
        goto free_decode_buf;
    }

    apply_retained_ranges(old_file_view, decode_buf + ref_size, file_info);

    if (ph.patched_crc32 != compute_target_crc32(file_info, decode_buf + ref_size, ph.patched_size))
    {
#ifdef __REACTOS__
        /* the data decodes, the result is not the file of the patch: Windows says wrong file, not corrupt */
        err = ERROR_PATCH_WRONG_FILE;
#else
        err = ERROR_PATCH_CORRUPT;
#endif
        goto free_decode_buf;
    }

    /* retained ranges must be ignored for this test */
    if ((apply_option_flags & APPLY_OPTION_FAIL_IF_EXACT)
        && file_info->input_size == ph.patched_size
        && memcmp(decode_buf, decode_buf + ref_size, ph.patched_size) == 0)
    {
        err = ERROR_PATCH_NOT_NECESSARY;
        goto free_decode_buf;
    }

    if (!(apply_option_flags & APPLY_OPTION_TEST_ONLY))
    {
        if (new_file_buf == NULL)
        {
            /* caller will VirtualFree the buffer */
            new_file_buf = decode_buf;
            *pnew_file_buf = new_file_buf;
        }
        memmove(new_file_buf, decode_buf + ref_size, ph.patched_size);
    }

    if (new_file_time != NULL)
    {
        new_file_time->dwLowDateTime = 0;
        new_file_time->dwHighDateTime = 0;

        /* the meaning of PATCH_OPTION_NO_TIMESTAMP is inverted for decoding */
        if (ph.flags & PATCH_OPTION_NO_TIMESTAMP)
            posix_time_to_file_time(ph.timestamp, new_file_time);
    }

free_decode_buf:
    if(decode_buf != NULL && decode_buf != new_file_buf)
        VirtualFree(decode_buf, 0, MEM_RELEASE);

free_patch_header:
#ifdef __REACTOS__
    free(norm_buf);
    if (ph.file_table != NULL)
    {
        unsigned fileno;

        for (fileno = 0; fileno < ph.input_file_count; ++fileno)
            free(ph.file_table[fileno].rift);
    }
#endif
    free(ph.file_table);

    return err;
}

BOOL apply_patch_to_file_by_handles(HANDLE patch_file_hndl, HANDLE old_file_hndl, HANDLE new_file_hndl,
    const ULONG apply_option_flags,
    PATCH_PROGRESS_CALLBACK *progress_fn, void *progress_ctx,
    const BOOL test_header_only)
{
    LARGE_INTEGER patch_size;
    LARGE_INTEGER old_size;
    HANDLE patch_map;
    HANDLE old_map = NULL;
    BYTE *patch_buf;
    const BYTE *old_buf = NULL;
    BYTE *new_buf = NULL;
    ULONG new_size;
    FILETIME new_time;
    BOOL res = FALSE;
    DWORD err = ERROR_SUCCESS;

    /* truncate the output file if required, or set the handle to invalid */
    if (test_header_only || (apply_option_flags & APPLY_OPTION_TEST_ONLY))
    {
        new_file_hndl = INVALID_HANDLE_VALUE;
    }
    else if (SetFilePointer(new_file_hndl, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER
        || !SetEndOfFile(new_file_hndl))
    {
        err = GetLastError();
        return FALSE;
    }

    if (patch_file_hndl == INVALID_HANDLE_VALUE)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    old_size.QuadPart = 0;
    if (!GetFileSizeEx(patch_file_hndl, &patch_size)
        || (old_file_hndl != INVALID_HANDLE_VALUE && !GetFileSizeEx(old_file_hndl, &old_size)))
    {
        /* Last error set by API */
        return FALSE;
    }

    patch_map = CreateFileMappingW(patch_file_hndl, NULL, PAGE_READONLY, 0, 0, NULL);
    if (patch_map == NULL)
    {
        /* Last error set by API */
        return FALSE;
    }

    if (old_file_hndl != INVALID_HANDLE_VALUE)
    {
        old_map = CreateFileMappingW(old_file_hndl, NULL, PAGE_READONLY, 0, 0, NULL);
        if (old_map == NULL)
        {
            err = GetLastError();
            goto close_patch_map;
        }
    }

    patch_buf = MapViewOfFile(patch_map, FILE_MAP_READ, 0, 0, (SIZE_T)patch_size.QuadPart);
    if (patch_buf == NULL)
    {
        err = GetLastError();
        goto close_old_map;
    }

    if (old_size.QuadPart)
    {
        old_buf = MapViewOfFile(old_map, FILE_MAP_READ, 0, 0, (SIZE_T)old_size.QuadPart);
        if (old_buf == NULL)
        {
            err = GetLastError();
            goto unmap_patch_buf;
        }
    }

    err = apply_patch_to_file_by_buffers(patch_buf, (ULONG)patch_size.QuadPart,
        old_buf, (ULONG)old_size.QuadPart,
        &new_buf, 0, &new_size,
        &new_time,
        apply_option_flags, progress_fn, progress_ctx,
        test_header_only);

    if(err)
        goto free_new_buf;

    res = TRUE;

    if(new_file_hndl != INVALID_HANDLE_VALUE)
    {
        DWORD Written = 0;
        res = WriteFile(new_file_hndl, new_buf, new_size, &Written, NULL);

        if (!res)
            err = GetLastError();
        else if (new_time.dwLowDateTime || new_time.dwHighDateTime)
            SetFileTime(new_file_hndl, &new_time, NULL, &new_time);
    }

free_new_buf:
    if (new_buf != NULL)
        VirtualFree(new_buf, 0, MEM_RELEASE);

    if (old_buf != NULL)
        UnmapViewOfFile(old_buf);

unmap_patch_buf:
    UnmapViewOfFile(patch_buf);

close_old_map:
    if (old_map != NULL)
        CloseHandle(old_map);

close_patch_map:
    CloseHandle(patch_map);

    SetLastError(err);

    return res;
}

BOOL apply_patch_to_file(LPCWSTR patch_file_name, LPCWSTR old_file_name, LPCWSTR new_file_name,
    const ULONG apply_option_flags,
    PATCH_PROGRESS_CALLBACK *progress_fn, void *progress_ctx,
    const BOOL test_header_only)
{
    HANDLE patch_hndl;
    HANDLE old_hndl = INVALID_HANDLE_VALUE;
    HANDLE new_hndl = INVALID_HANDLE_VALUE;
    BOOL res = FALSE;
    DWORD err = ERROR_SUCCESS;

    patch_hndl = CreateFileW(patch_file_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (patch_hndl == INVALID_HANDLE_VALUE)
    {
        /* last error set by CreateFileW */
        return FALSE;
    }

    if (old_file_name != NULL)
    {
        old_hndl = CreateFileW(old_file_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (old_hndl == INVALID_HANDLE_VALUE)
        {
            err = GetLastError();
            goto close_patch_file;
        }
    }

    if (!test_header_only && !(apply_option_flags & APPLY_OPTION_TEST_ONLY))
    {
        new_hndl = CreateFileW(new_file_name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (new_hndl == INVALID_HANDLE_VALUE)
        {
            err = GetLastError();
            goto close_old_file;
        }
    }

    res = apply_patch_to_file_by_handles(patch_hndl, old_hndl, new_hndl, apply_option_flags, progress_fn, progress_ctx, test_header_only);
    if(!res)
        err = GetLastError();

    if (new_hndl != INVALID_HANDLE_VALUE)
    {
        CloseHandle(new_hndl);
        if (!res)
            DeleteFileW(new_file_name);
    }

close_old_file:
    if (old_hndl != INVALID_HANDLE_VALUE)
        CloseHandle(old_hndl);

close_patch_file:
    CloseHandle(patch_hndl);

    /* set last error even on success as per windows */
    SetLastError(err);

    return res;
}
