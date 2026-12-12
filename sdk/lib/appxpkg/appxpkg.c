/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reader of app packages (.appx, .msix): the zip container and the block map
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An app package is a zip file whose parts are its payload files and the footprint parts: AppxManifest.xml,
 * AppxBlockMap.xml, [Content_Types].xml, AppxSignature.p7x and optionally AppxMetadata/CodeIntegrity.cat. This
 * library reads the container strictly and the block map with a small XML reader. It is linked into the subject
 * interface package (appxsip.dll), which computes and checks the signature's digests on what it reads.
 *
 * Everything read from the file is untrusted: every length and offset is checked against the file and the
 * enclosing structure, and only bounded amounts are read into memory.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wincrypt.h"
#include "zlib.h"
#include "appxpkg.h"
#include "reader.h"

static WORD get16(const BYTE *p)
{
    return p[0] | (p[1] << 8);
}

static DWORD get32(const BYTE *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24);
}

static ULONGLONG get64(const BYTE *p)
{
    return get32(p) | ((ULONGLONG)get32(p + 4) << 32);
}

BOOL appxpkg_bad_format(void)
{
    SetLastError(ERROR_BAD_FORMAT);
    return FALSE;
}

BOOL appxpkg_read_at(const struct source *src, ULONGLONG offset, void *buffer, DWORD len)
{
    BYTE *p = buffer;
    LARGE_INTEGER pos;

    if (offset > src->size || len > src->size - offset) return appxpkg_bad_format();
    if (src->mem)
    {
        memcpy(buffer, src->mem + offset, len);
        return TRUE;
    }
    pos.QuadPart = offset;
    if (!SetFilePointerEx(src->file, pos, NULL, FILE_BEGIN)) return FALSE;
    while (len)
    {
        DWORD got;

        if (!ReadFile(src->file, p, len, &got, NULL)) return FALSE;
        if (!got) return appxpkg_bad_format();
        p += got;
        len -= got;
    }
    return TRUE;
}

void appxpkg_free_package(struct package *pkg)
{
    free(pkg->dir);
    free(pkg->entries);
    free(pkg->end64_extra);
    free(pkg->comment);
    pkg->dir = NULL;
    pkg->entries = NULL;
    pkg->end64_extra = NULL;
    pkg->comment = NULL;
}

static BOOL name_is(const struct entry *e, const char *name)
{
    DWORD len = strlen(name);

    return e->name_len == len && !memcmp(e->name, name, len);
}

int appxpkg_fold(BYTE c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static int __cdecl compare_names(const void *a, const void *b)
{
    const struct entry *x = *(const struct entry * const *)a, *y = *(const struct entry * const *)b;
    DWORD i, n = min(x->name_len, y->name_len);

    for (i = 0; i < n; i++)
    {
        int d = appxpkg_fold(x->name[i]) - appxpkg_fold(y->name[i]);

        if (d) return d;
    }
    return (x->name_len > y->name_len) - (x->name_len < y->name_len);
}

/* Part names are unique, ignoring ASCII case. */
static BOOL check_unique_names(struct package *pkg)
{
    struct entry **sorted;
    DWORD i;
    BOOL ret = TRUE;

    if (pkg->count < 2) return TRUE;
    if (!(sorted = malloc(pkg->count * sizeof(*sorted))))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    for (i = 0; i < pkg->count; i++) sorted[i] = &pkg->entries[i];
    qsort(sorted, pkg->count, sizeof(*sorted), compare_names);
    for (i = 1; i < pkg->count && ret; i++)
        if (!compare_names(&sorted[i - 1], &sorted[i])) ret = appxpkg_bad_format();
    free(sorted);
    return ret;
}

/* Finds the end of central directory record: the last one whose comment reaches exactly the end of the file or,
 * failing that, the last one that fits in the file. Bytes after the package are not covered by the signature: such
 * a package is recognised (as Windows does) but its signature never verifies. */
static BOOL find_end_record(struct package *pkg, ULONGLONG *end_offset, BYTE *end)
{
    ULONGLONG size = pkg->src.size;
    DWORD n, i, pass;
    BYTE *tail;

    if (size < END_SIZE) return appxpkg_bad_format();
    n = (DWORD)min(size, (ULONGLONG)0xffff + END_SIZE);
    if (!(tail = malloc(n)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (!appxpkg_read_at(&pkg->src, size - n, tail, n))
    {
        free(tail);
        return FALSE;
    }
    for (pass = 0; pass < 2; pass++)
    for (i = n - END_SIZE + 1; i-- > 0;)
    {
        ULONGLONG record_end;

        if (tail[i] != 'P' || tail[i + 1] != 'K' || tail[i + 2] != 5 || tail[i + 3] != 6) continue;
        record_end = (ULONGLONG)i + END_SIZE + get16(tail + i + 20);
        if (pass ? record_end < n : record_end == n)
        {
            pkg->trailing = pass != 0;
            memcpy(end, tail + i, END_SIZE);
            *end_offset = size - n + i;
            pkg->comment_len = get16(tail + i + 20);
            if (pkg->comment_len)
            {
                if (!(pkg->comment = malloc(pkg->comment_len)))
                {
                    free(tail);
                    SetLastError(ERROR_OUTOFMEMORY);
                    return FALSE;
                }
                memcpy(pkg->comment, tail + i + END_SIZE, pkg->comment_len);
            }
            free(tail);
            return TRUE;
        }
    }
    free(tail);
    return appxpkg_bad_format();
}

/* Reads the end records and the central directory. */
static BOOL read_directory(struct package *pkg)
{
    BYTE end[END_SIZE], locator[LOCATOR_SIZE], end64[END64_SIZE];
    ULONGLONG end_offset, dir_end, count, dir_size, dir_offset;
    WORD disk, dir_disk, disk_count, total_count;
    DWORD dir_size32, dir_offset32;

    if (!find_end_record(pkg, &end_offset, end)) return FALSE;
    disk = get16(end + 4);
    dir_disk = get16(end + 6);
    disk_count = get16(end + 8);
    total_count = get16(end + 10);
    dir_size32 = get32(end + 12);
    dir_offset32 = get32(end + 16);

    pkg->zip64 = end_offset >= LOCATOR_SIZE &&
                 appxpkg_read_at(&pkg->src, end_offset - LOCATOR_SIZE, locator, LOCATOR_SIZE) &&
                 !memcmp(locator, "PK\6\7", 4);
    if (pkg->zip64)
    {
        ULONGLONG end64_offset = get64(locator + 8), record;

        pkg->locator_disk = get32(locator + 4);
        pkg->locator_disks = get32(locator + 16);
        if (pkg->locator_disk || pkg->locator_disks > 1) return appxpkg_bad_format();
        if (end64_offset > end_offset - LOCATOR_SIZE || end_offset - LOCATOR_SIZE - end64_offset < END64_SIZE)
            return appxpkg_bad_format();
        if (!appxpkg_read_at(&pkg->src, end64_offset, end64, END64_SIZE)) return FALSE;
        if (memcmp(end64, "PK\6\6", 4)) return appxpkg_bad_format();
        record = get64(end64 + 4);
        /* the record lies directly in front of the locator */
        if (record < END64_SIZE - 12 || record != end_offset - LOCATOR_SIZE - end64_offset - 12)
            return appxpkg_bad_format();
        pkg->end64_extra_len = (DWORD)min(record - (END64_SIZE - 12), (ULONGLONG)MAX_END_EXTRA + 1);
        if (pkg->end64_extra_len > MAX_END_EXTRA) return appxpkg_bad_format();
        if (pkg->end64_extra_len)
        {
            if (!(pkg->end64_extra = malloc(pkg->end64_extra_len)))
            {
                SetLastError(ERROR_OUTOFMEMORY);
                return FALSE;
            }
            if (!appxpkg_read_at(&pkg->src, end64_offset + END64_SIZE, pkg->end64_extra, pkg->end64_extra_len))
                return FALSE;
        }
        pkg->end64_made = get16(end64 + 12);
        pkg->end64_needed = get16(end64 + 14);
        if (get32(end64 + 16) || get32(end64 + 20)) return appxpkg_bad_format();
        count = get64(end64 + 24);
        if (get64(end64 + 32) != count) return appxpkg_bad_format();
        dir_size = get64(end64 + 40);
        dir_offset = get64(end64 + 48);
        /* the classic record repeats the values or marks them as being in the zip64 record */
        if ((disk && disk != 0xffff) || (dir_disk && dir_disk != 0xffff)) return appxpkg_bad_format();
        pkg->count_marker = total_count == 0xffff;
        if ((!pkg->count_marker && total_count != count) || disk_count != total_count) return appxpkg_bad_format();
        pkg->size_marker = dir_size32 == 0xffffffff;
        if (!pkg->size_marker && dir_size32 != dir_size) return appxpkg_bad_format();
        pkg->offset_marker = dir_offset32 == 0xffffffff;
        if (!pkg->offset_marker && dir_offset32 != dir_offset) return appxpkg_bad_format();
        dir_end = end64_offset;
    }
    else
    {
        if (disk || dir_disk || disk_count != total_count) return appxpkg_bad_format();
        count = total_count;
        dir_size = dir_size32;
        dir_offset = dir_offset32;
        dir_end = end_offset;
    }

    if (dir_offset > dir_end || dir_size != dir_end - dir_offset) return appxpkg_bad_format();
    if (dir_size > pkg->limits.max_directory_size || count > pkg->limits.max_entries || count * DIR_HEADER_SIZE > dir_size)
        return appxpkg_bad_format();
    pkg->dir_offset = dir_offset;
    pkg->dir_size = (DWORD)dir_size;
    pkg->count = (DWORD)count;
    if (!(pkg->dir = malloc(pkg->dir_size ? pkg->dir_size : 1)) ||
        !(pkg->entries = calloc(pkg->count ? pkg->count : 1, sizeof(*pkg->entries))))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    return appxpkg_read_at(&pkg->src, dir_offset, pkg->dir, pkg->dir_size);
}

/* The zip64 extra field gives, in this order, the values marked as too large in the fixed part. */
static BOOL read_zip64_extra(struct entry *e, const BYTE *extra, DWORD len, BOOL want_disk)
{
    BOOL want_usize = e->usize == 0xffffffff, want_csize = e->csize == 0xffffffff, want_offset = e->offset == 0xffffffff;

    while (len)
    {
        WORD id, size;
        const BYTE *p;

        if (len < 4) return appxpkg_bad_format();
        id = get16(extra);
        size = get16(extra + 2);
        if (size > len - 4) return appxpkg_bad_format();
        p = extra + 4;
        if (id == 1)
        {
            DWORD need = (want_usize + want_csize + want_offset) * 8 + (want_disk ? 4 : 0);

            if (size < need) return appxpkg_bad_format();
            if (want_usize) { e->usize = get64(p); p += 8; want_usize = FALSE; }
            if (want_csize) { e->csize = get64(p); p += 8; want_csize = FALSE; }
            if (want_offset) { e->offset = get64(p); p += 8; want_offset = FALSE; }
            if (want_disk) { if (get32(p)) return appxpkg_bad_format(); want_disk = FALSE; }
        }
        extra += 4 + size;
        len -= 4 + size;
    }
    return (want_usize || want_csize || want_offset || want_disk) ? appxpkg_bad_format() : TRUE;
}

static BOOL parse_entries(struct package *pkg)
{
    DWORD pos = 0, i;

    pkg->signature = pkg->content_types = pkg->block_map = pkg->code_integrity = pkg->bundle_manifest = -1;
    pkg->manifest = -1;
    for (i = 0; i < pkg->count; i++)
    {
        struct entry *e = &pkg->entries[i];
        const BYTE *p = pkg->dir + pos;
        DWORD name_len, extra_len, comment_len, j;
        WORD disk;

        if (pkg->dir_size - pos < DIR_HEADER_SIZE || memcmp(p, "PK\1\2", 4)) return appxpkg_bad_format();
        name_len = get16(p + 28);
        extra_len = get16(p + 30);
        comment_len = get16(p + 32);
        if (name_len + extra_len + comment_len > pkg->dir_size - pos - DIR_HEADER_SIZE) return appxpkg_bad_format();
        if (!name_len) return appxpkg_bad_format();
        e->flags = get16(p + 8);
        e->method = get16(p + 10);
        e->crc = get32(p + 16);
        e->csize = get32(p + 20);
        e->usize = get32(p + 24);
        disk = get16(p + 34);
        e->offset = get32(p + 42);
        e->name = (const char *)p + DIR_HEADER_SIZE;
        e->name_len = name_len;
        e->dir_pos = pos;
        for (j = 0; j < name_len; j++)
            if (!e->name[j]) return appxpkg_bad_format();
        if (!read_zip64_extra(e, p + DIR_HEADER_SIZE + name_len, extra_len, disk == 0xffff)) return FALSE;
        if (disk && disk != 0xffff) return appxpkg_bad_format();
        pos += DIR_HEADER_SIZE + name_len + extra_len + comment_len;

        if (name_is(e, signature_name)) pkg->signature = i;
        else if (name_is(e, content_types_name)) pkg->content_types = i;
        else if (name_is(e, block_map_name)) pkg->block_map = i;
        else if (name_is(e, code_integrity_name)) pkg->code_integrity = i;
        else if (name_is(e, bundle_manifest_name)) pkg->bundle_manifest = i;
        else if (name_is(e, manifest_name)) pkg->manifest = i;
    }
    if (pos != pkg->dir_size) return appxpkg_bad_format();
    return check_unique_names(pkg);
}

/* The local records lie one after the other from the start of the file, in the order of the central directory,
 * and end where the directory starts; the signature is the last of them. */
static BOOL check_layout(struct package *pkg)
{
    ULONGLONG expected = 0;
    DWORD i;

    for (i = 0; i < pkg->count; i++)
    {
        struct entry *e = &pkg->entries[i];
        ULONGLONG next = (i + 1 < pkg->count) ? pkg->entries[i + 1].offset : pkg->dir_offset, data_end;
        BYTE header[LOCAL_HEADER_SIZE], name[256];
        DWORD name_len, extra_len, done, csize, usize;

        if (e->offset != expected || next < expected) return appxpkg_bad_format();
        if (!appxpkg_read_at(&pkg->src, e->offset, header, LOCAL_HEADER_SIZE)) return FALSE;
        if (memcmp(header, "PK\3\4", 4)) return appxpkg_bad_format();
        if (get16(header + 6) != e->flags || get16(header + 8) != e->method) return appxpkg_bad_format();
        name_len = get16(header + 26);
        extra_len = get16(header + 28);
        if (name_len != e->name_len) return appxpkg_bad_format();
        for (done = 0; done < name_len; done += sizeof(name))
        {
            DWORD n = min(name_len - done, (DWORD)sizeof(name));

            if (!appxpkg_read_at(&pkg->src, e->offset + LOCAL_HEADER_SIZE + done, name, n)) return FALSE;
            if (memcmp(name, e->name + done, n)) return appxpkg_bad_format();
        }
        if (!(e->flags & 8))
        {
            /* without a data descriptor the local header carries the CRC and the sizes (or the zip64 marker) */
            csize = get32(header + 18);
            usize = get32(header + 22);
            if (get32(header + 14) != e->crc) return appxpkg_bad_format();
            if (csize != 0xffffffff && csize != e->csize) return appxpkg_bad_format();
            if (usize != 0xffffffff && usize != e->usize) return appxpkg_bad_format();
        }
        e->data = e->offset + LOCAL_HEADER_SIZE + name_len + extra_len;
        if (e->data > next || e->csize > next - e->data) return appxpkg_bad_format();
        data_end = e->data + e->csize;
        if (e->flags & 8)
        {
            /* the data descriptor fills the space up to the next record: with or without its signature, with
             * 32-bit or 64-bit sizes */
            ULONGLONG len = next - data_end;
            BYTE desc[24];
            const BYTE *p = desc;
            BOOL wide;

            if (len != 12 && len != 16 && len != 20 && len != 24) return appxpkg_bad_format();
            if (!appxpkg_read_at(&pkg->src, data_end, desc, (DWORD)len)) return FALSE;
            if (len == 16 || len == 24)
            {
                if (memcmp(desc, "PK\7\x08", 4)) return appxpkg_bad_format();
                p += 4;
            }
            wide = (len == 20 || len == 24);
            if (get32(p) != e->crc) return appxpkg_bad_format();
            if (wide ? (get64(p + 4) != e->csize || get64(p + 12) != e->usize)
                     : (get32(p + 4) != e->csize || get32(p + 8) != e->usize))
                return appxpkg_bad_format();
        }
        else if (data_end != next) return appxpkg_bad_format();
        expected = next;
    }
    if (expected != pkg->dir_offset) return appxpkg_bad_format();
    if (pkg->signature >= 0 && (DWORD)pkg->signature != pkg->count - 1) return appxpkg_bad_format();
    return TRUE;
}

static BOOL check_block_map(struct package *pkg);

/* a caller's value, or the default when it is 0 or above the library's own ceiling */
static DWORD limit_or(DWORD value, DWORD ceiling)
{
    return (value && value < ceiling) ? value : ceiling;
}

BOOL appxpkg_open_package(struct package *pkg, const struct source *src)
{
    return appxpkg_open_package_ex(pkg, src, NULL);
}

BOOL appxpkg_open_package_ex(struct package *pkg, const struct source *src, const struct appxpkg_limits *limits)
{
    struct appxpkg_limits given = { 0 };

    if (limits) given = *limits;
    memset(pkg, 0, sizeof(*pkg));
    pkg->limits.max_directory_size = limit_or(given.max_directory_size, MAX_DIRECTORY_SIZE);
    pkg->limits.max_entries = limit_or(given.max_entries, MAX_ENTRIES);
    pkg->limits.max_block_map_size = limit_or(given.max_block_map_size, MAX_BLOCK_MAP_SIZE);
    pkg->limits.max_manifest_size = limit_or(given.max_manifest_size, APPXPKG_MAX_MANIFEST_SIZE);
    pkg->limits.max_table_size = (given.max_table_size && given.max_table_size < APPXPKG_MAX_TABLE_SIZE)
                                 ? given.max_table_size : APPXPKG_MAX_TABLE_SIZE;
    pkg->src = *src;
    if (!read_directory(pkg) || !parse_entries(pkg))
    {
        appxpkg_free_package(pkg);
        return FALSE;
    }
    if (pkg->content_types < 0 || pkg->block_map < 0)
    {
        appxpkg_free_package(pkg);
        return appxpkg_bad_format();
    }
    if (!check_layout(pkg) || !check_block_map(pkg))
    {
        appxpkg_free_package(pkg);
        return FALSE;
    }
    return TRUE;
}

/* The hash functions are the CryptoAPI's, unless the program brings its own (APPXPKG_EXTERNAL_HASHER: the package
 * worker runs where crypt32 and its window system dependency cannot load) */
#ifndef APPXPKG_EXTERNAL_HASHER
BOOL appxpkg_hasher_start(struct hasher *h, ALG_ID alg)
{
    h->prov = 0;
    h->hash = 0;
    if (!CryptAcquireContextW(&h->prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return FALSE;
    if (CryptCreateHash(h->prov, alg, 0, 0, &h->hash)) return TRUE;
    CryptReleaseContext(h->prov, 0);
    h->prov = 0;
    return FALSE;
}

BOOL appxpkg_hasher_add(struct hasher *h, const BYTE *data, DWORD len)
{
    return !len || CryptHashData(h->hash, data, len, 0);
}

BOOL appxpkg_hasher_finish(struct hasher *h, BYTE *out, DWORD len)
{
    DWORD got = len;
    BOOL ret = CryptGetHashParam(h->hash, HP_HASHVAL, out, &got, 0) && got == len;

    CryptDestroyHash(h->hash);
    CryptReleaseContext(h->prov, 0);
    h->hash = 0;
    h->prov = 0;
    return ret;
}

void appxpkg_hasher_abort(struct hasher *h)
{
    if (h->hash) CryptDestroyHash(h->hash);
    if (h->prov) CryptReleaseContext(h->prov, 0);
    h->hash = 0;
    h->prov = 0;
}
#endif /* APPXPKG_EXTERNAL_HASHER */

/* The CRC-32 of the inflated bytes is the directory's: a part whose data changed after the zip was written is damaged zip data
 * (Windows: 0x80073CF0 before it looks at any signature digest or block hash) */
struct crc_context
{
    part_sink sink;
    void *context;
    ULONG crc;
};

static BOOL crc_sink(void *context, const BYTE *data, DWORD len)
{
    struct crc_context *c = context;

    c->crc = crc32(c->crc, data, len);
    return c->sink(c->context, data, len);
}

static BOOL read_part_raw(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context);

/* Reads a part, inflating it if it is deflated, and passes the bytes to SINK. The inflated size must be the
 * directory's and at most LIMIT, and the CRC-32 the directory's (checked when the last byte has gone to SINK). */
BOOL appxpkg_read_part(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context)
{
    struct crc_context c;

    c.sink = sink;
    c.context = context;
    c.crc = crc32(0, NULL, 0);
    if (!read_part_raw(pkg, e, limit, crc_sink, &c)) return FALSE;
    if (c.crc != e->crc)
    {
        SetLastError(ERROR_CRC);
        return FALSE;
    }
    return TRUE;
}

static BOOL read_part_raw(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context)
{
    BYTE *in, *out;
    ULONGLONG left, produced = 0;
    z_stream z;
    BOOL ret = FALSE, ended = FALSE;
    int zr;

    if (e->usize > limit || (e->flags & 0x41)) return appxpkg_bad_format(); /* too large, or encrypted */
    if (e->method == 0)
    {
        if (e->csize != e->usize) return appxpkg_bad_format();
    }
    else if (e->method != 8) return appxpkg_bad_format();

    in = malloc(CHUNK);
    out = malloc(CHUNK);
    if (!in || !out)
    {
        free(in);
        free(out);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    left = e->csize;
    if (e->method == 0)
    {
        ULONGLONG offset = e->data;

        ret = TRUE;
        while (left && ret)
        {
            DWORD n = (DWORD)min(left, (ULONGLONG)CHUNK);

            ret = appxpkg_read_at(&pkg->src, offset, in, n) && sink(context, in, n);
            offset += n;
            left -= n;
        }
        free(in);
        free(out);
        return ret;
    }

    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
    {
        free(in);
        free(out);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    {
        ULONGLONG offset = e->data;

        for (;;)
        {
            if (!z.avail_in && left)
            {
                DWORD n = (DWORD)min(left, (ULONGLONG)CHUNK);

                if (!appxpkg_read_at(&pkg->src, offset, in, n)) goto done;
                offset += n;
                left -= n;
                z.next_in = in;
                z.avail_in = n;
            }
            z.next_out = out;
            z.avail_out = CHUNK;
            zr = inflate(&z, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END && zr != Z_BUF_ERROR)
            {
                appxpkg_bad_format();
                goto done;
            }
            if (CHUNK - z.avail_out)
            {
                produced += CHUNK - z.avail_out;
                if (produced > e->usize)
                {
                    appxpkg_bad_format();
                    goto done;
                }
                if (!sink(context, out, CHUNK - z.avail_out)) goto done;
            }
            if (zr == Z_STREAM_END)
            {
                ended = TRUE;
                break;
            }
            if (zr == Z_BUF_ERROR && !z.avail_in && !left)
            {
                /* the compressed data ended before the stream did */
                appxpkg_bad_format();
                goto done;
            }
        }
    }
    /* the stream ends with the part's data and gives exactly the directory's size */
    if (ended && !z.avail_in && !left && produced == e->usize) ret = TRUE;
    else appxpkg_bad_format();
done:
    inflateEnd(&z);
    free(in);
    free(out);
    return ret;
}

/* ---- the block map ----
 *
 * AppxBlockMap.xml lists the files of the package with the hash of every 64 KB block, under the hash method named
 * by its root element. Windows does not recognise a package whose block map does not describe its manifest
 * correctly; the same check is made here: the manifest (AppxManifest.xml, or AppxMetadata\AppxBundleManifest.xml in
 * a bundle) must be listed once, with its size, the size of its local header and the hash of each of its blocks.
 * The hash method is the digest algorithm of the package's signature. The reader is strict and small: XML 1.0 in
 * UTF-8 with namespaces (the block map's elements are those of its namespace), elements, attributes, the five
 * predefined entities and character references, comments and processing instructions; no document type, no CDATA,
 * no text other than white space. What it takes, a conforming reader takes the same way.
 *
 * The same reader walks the manifest (xml_walk with another handler): there it also passes the character data of
 * the elements to the handler; the block map has none. The limits and structures are in reader.h. */

static BOOL xml_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Names are ASCII: the names of the block map are, and the editions of XML disagree on other characters */
static BOOL xml_name_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static BOOL xml_name_char(char c)
{
    return xml_name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

/* A qualified name at P: a name, or a prefix, a colon and a name. Returns its length (0: not a name) and the length
 * of the prefix (0: none). */
static DWORD xml_qname(const char *p, const char *end, DWORD *prefix_len)
{
    const char *start = p;

    *prefix_len = 0;
    if (p == end || !xml_name_start(*p)) return 0;
    for (p++; p < end; p++)
    {
        if (*p == ':')
        {
            if (*prefix_len || end - p < 2 || !xml_name_start(p[1])) return 0;
            *prefix_len = p - start;
        }
        else if (!xml_name_char(*p)) break;
    }
    return p - start;
}

/* The bytes are UTF-8 and every character is one XML allows */
static BOOL xml_valid_char(ULONG c)
{
    return c == '\t' || c == '\n' || c == '\r' || (c >= 0x20 && c <= 0xd7ff) || (c >= 0xe000 && c <= 0xfffd) ||
           (c >= 0x10000 && c <= 0x10ffff);
}

static BOOL xml_check_text(const BYTE *p, DWORD len)
{
    DWORD i = 0, n, k;
    ULONG c;

    while (i < len)
    {
        if (p[i] < 0x80)
        {
            if (!xml_valid_char(p[i])) return FALSE;
            i++;
            continue;
        }
        if ((p[i] & 0xe0) == 0xc0) { c = p[i] & 0x1f; n = 1; }
        else if ((p[i] & 0xf0) == 0xe0) { c = p[i] & 0x0f; n = 2; }
        else if ((p[i] & 0xf8) == 0xf0) { c = p[i] & 0x07; n = 3; }
        else return FALSE;
        if (len - i - 1 < n) return FALSE;
        for (k = 1; k <= n; k++)
        {
            if ((p[i + k] & 0xc0) != 0x80) return FALSE;
            c = (c << 6) | (p[i + k] & 0x3f);
        }
        /* no overlong forms */
        if ((n == 1 && c < 0x80) || (n == 2 && c < 0x800) || (n == 3 && c < 0x10000)) return FALSE;
        if (!xml_valid_char(c)) return FALSE;
        i += n + 1;
    }
    return TRUE;
}

/* The XML declaration between "<?xml" and "?>": version 1.0, then optionally the encoding UTF-8 and standalone */
static BOOL xml_declaration(const char *p, const char *end)
{
    static const char *const names[] = { "version", "encoding", "standalone" };
    DWORD next = 0, k;

    for (;;)
    {
        const char *s = p, *name, *value;
        DWORD name_len, value_len;
        char quote;

        while (p < end && xml_space(*p)) p++;
        if (p == end) break;
        if (p == s) return FALSE;
        for (name = p; p < end && *p >= 'a' && *p <= 'z'; p++) ;
        name_len = p - name;
        for (k = next; k < sizeof(names) / sizeof(names[0]); k++)
            if (strlen(names[k]) == name_len && !memcmp(names[k], name, name_len)) break;
        if (k == sizeof(names) / sizeof(names[0])) return FALSE;
        while (p < end && xml_space(*p)) p++;
        if (p == end || *p++ != '=') return FALSE;
        while (p < end && xml_space(*p)) p++;
        if (p == end || (*p != '"' && *p != '\'')) return FALSE;
        quote = *p++;
        for (value = p; p < end && *p != quote; p++) ;
        if (p == end) return FALSE;
        value_len = p - value;
        p++;
        if (k == 0 && !(value_len == 3 && !memcmp(value, "1.0", 3))) return FALSE;
        if (k == 1 && !(value_len == 5 && (value[0] | 0x20) == 'u' && (value[1] | 0x20) == 't' &&
                        (value[2] | 0x20) == 'f' && value[3] == '-' && value[4] == '8'))
            return FALSE;
        if (k == 2 && !(value_len == 3 && !memcmp(value, "yes", 3)) && !(value_len == 2 && !memcmp(value, "no", 2)))
            return FALSE;
        if (next == 0 && k != 0) return FALSE;
        next = k + 1;
    }
    return next != 0;
}

static const struct xml_attr *xml_find(const struct xml_attr *attrs, DWORD count, const char *name)
{
    DWORD i;

    for (i = 0; i < count; i++)
        if (attrs[i].name_len == strlen(name) && !memcmp(attrs[i].name, name, attrs[i].name_len)) return &attrs[i];
    return NULL;
}

/* Replaces the references in an attribute value (ATTRIBUTE) or in character data by the characters they stand for
 * (in place: never longer) */
static BOOL xml_decode(char *v, DWORD len, DWORD *out_len, BOOL attribute)
{
    DWORD i = 0, o = 0;

    while (i < len)
    {
        DWORD j, n;
        const char *ent;
        ULONG cp = 0;

        if (v[i] == '<') return FALSE;
        /* in a value, white space characters are read as spaces, a line end as one; in character data a line end is
         * one line feed */
        if (v[i] == '\r' || v[i] == '\n' || v[i] == '\t')
        {
            if (v[i] == '\r' && i + 1 < len && v[i + 1] == '\n') i++;
            v[o++] = attribute ? ' ' : v[i] == '\t' ? '\t' : '\n';
            i++;
            continue;
        }
        if (v[i] != '&')
        {
            v[o++] = v[i++];
            continue;
        }
        for (j = i + 1; j < len && j < i + 12 && v[j] != ';'; j++) ;
        if (j >= len || v[j] != ';') return FALSE;
        ent = v + i + 1;
        n = j - i - 1;
        if (n == 3 && !memcmp(ent, "amp", 3)) v[o++] = '&';
        else if (n == 2 && !memcmp(ent, "lt", 2)) v[o++] = '<';
        else if (n == 2 && !memcmp(ent, "gt", 2)) v[o++] = '>';
        else if (n == 4 && !memcmp(ent, "quot", 4)) v[o++] = '"';
        else if (n == 4 && !memcmp(ent, "apos", 4)) v[o++] = '\'';
        else if (n >= 2 && ent[0] == '#')
        {
            DWORD k = 1, digits = 0;
            BOOL hex = ent[1] == 'x';

            if (hex) k = 2;
            for (; k < n; k++, digits++)
            {
                char c = ent[k];
                int d;

                if (c >= '0' && c <= '9') d = c - '0';
                else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else return FALSE;
                cp = cp * (hex ? 16 : 10) + d;
                if (cp > 0x10ffff) return FALSE;
            }
            if (!digits || !xml_valid_char(cp)) return FALSE;
            /* the reference is at least 4 characters long, its UTF-8 form at most as long */
            if (cp < 0x80) v[o++] = (char)cp;
            else if (cp < 0x800)
            {
                v[o++] = (char)(0xc0 | (cp >> 6));
                v[o++] = (char)(0x80 | (cp & 0x3f));
            }
            else if (cp < 0x10000)
            {
                v[o++] = (char)(0xe0 | (cp >> 12));
                v[o++] = (char)(0x80 | ((cp >> 6) & 0x3f));
                v[o++] = (char)(0x80 | (cp & 0x3f));
            }
            else
            {
                v[o++] = (char)(0xf0 | (cp >> 18));
                v[o++] = (char)(0x80 | ((cp >> 12) & 0x3f));
                v[o++] = (char)(0x80 | ((cp >> 6) & 0x3f));
                v[o++] = (char)(0x80 | (cp & 0x3f));
            }
        }
        else return FALSE;
        i = j + 1;
    }
    *out_len = o;
    return TRUE;
}

static BOOL parse_number(const struct xml_attr *a, ULONGLONG *out)
{
    ULONGLONG v = 0;
    DWORD i;

    if (!a || !a->value_len || a->value_len > 20) return FALSE;
    for (i = 0; i < a->value_len; i++)
    {
        if (a->value[i] < '0' || a->value[i] > '9') return FALSE;
        if (v > (~(ULONGLONG)0 - 9) / 10) return FALSE;
        v = v * 10 + (a->value[i] - '0');
    }
    *out = v;
    return TRUE;
}

/* Strict base64 of exactly LEN bytes (padding included, no white space) */
static BOOL base64_decode(const struct xml_attr *a, BYTE *out, DWORD len)
{
    DWORD i, o = 0, bits = 0, acc = 0, pad = 0;

    if (!a || a->value_len != (len + 2) / 3 * 4) return FALSE;
    for (i = 0; i < a->value_len; i++)
    {
        char c = a->value[i];
        DWORD d;

        if (c == '=')
        {
            if (i < a->value_len - 2) return FALSE;
            pad++;
            continue;
        }
        if (pad) return FALSE;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else return FALSE;
        acc = (acc << 6) | d;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            if (o >= len) return FALSE;
            out[o++] = (BYTE)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    return o == len && pad == (3 - len % 3) % 3 && !acc;
}

static BOOL buffer_sink(void *context, const BYTE *data, DWORD len)
{
    struct buffer_sink *b = context;

    if (len > b->cap - b->len) return appxpkg_bad_format();
    memcpy(b->data + b->len, data, len);
    b->len += len;
    return TRUE;
}

/* hashes a part block by block and compares each block's hash */
struct block_sink
{
    struct hasher h;
    BOOL started;
    ALG_ID alg;
    DWORD hash_len, in_block, index, count;
    const BYTE *hashes;
};

static BOOL block_end(struct block_sink *b)
{
    BYTE digest[MAX_HASH];

    b->started = FALSE;
    if (!appxpkg_hasher_finish(&b->h, digest, b->hash_len)) return FALSE;
    if (b->index >= b->count || memcmp(digest, b->hashes + b->index * b->hash_len, b->hash_len))
        return appxpkg_bad_format();
    b->index++;
    b->in_block = 0;
    return TRUE;
}

static BOOL block_sink(void *context, const BYTE *data, DWORD len)
{
    struct block_sink *b = context;

    while (len)
    {
        DWORD n = min(len, BLOCK_SIZE - b->in_block);

        if (!b->started)
        {
            if (!appxpkg_hasher_start(&b->h, b->alg)) return FALSE;
            b->started = TRUE;
        }
        if (!appxpkg_hasher_add(&b->h, data, n)) return FALSE;
        b->in_block += n;
        data += n;
        len -= n;
        if (b->in_block == BLOCK_SIZE && !block_end(b)) return FALSE;
    }
    return TRUE;
}

static BOOL names_equal_nocase(const char *a, DWORD a_len, const char *b)
{
    DWORD i, n = strlen(b);

    if (a_len != n) return FALSE;
    for (i = 0; i < n; i++)
        if (appxpkg_fold(a[i]) != appxpkg_fold(b[i])) return FALSE;
    return TRUE;
}

static BOOL xml_local_name_is(const char *local, DWORD len, const char *name)
{
    return len == strlen(name) && !memcmp(local, name, len);
}

/* An element; LOCAL is its name without the prefix, IN_MAP says whether it is in the block map's namespace */
static BOOL map_element(struct map_state *m, int depth, BOOL in_map, const char *name, DWORD name_len,
                        const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    const struct xml_attr *a;
    ULONGLONG size, lfh;

    if (depth == 0)
    {
        static const char sha256_uri[] = "http://www.w3.org/2001/04/xmlenc#sha256";
        static const char sha384_uri[] = "http://www.w3.org/2001/04/xmldsig-more#sha384";
        static const char sha512_uri[] = "http://www.w3.org/2001/04/xmlenc#sha512";

        if (!in_map || !xml_local_name_is(name, name_len, "BlockMap") || !(a = xml_find(attrs, count, "HashMethod")))
            return FALSE;
        if (a->value_len == sizeof(sha256_uri) - 1 && !memcmp(a->value, sha256_uri, a->value_len))
            m->alg = CALG_SHA_256, m->hash_len = 32;
        else if (a->value_len == sizeof(sha384_uri) - 1 && !memcmp(a->value, sha384_uri, a->value_len))
            m->alg = CALG_SHA_384, m->hash_len = 48;
        else if (a->value_len == sizeof(sha512_uri) - 1 && !memcmp(a->value, sha512_uri, a->value_len))
            m->alg = CALG_SHA_512, m->hash_len = 64;
        else return FALSE;
        if (!(m->hashes = malloc(m->blocks_expected ? m->blocks_expected * m->hash_len : 1))) return FALSE;
        return TRUE;
    }
    if (depth == 1 && in_map && xml_local_name_is(name, name_len, "File"))
    {
        if (!(a = xml_find(attrs, count, "Name"))) return FALSE;
        if (!names_equal_nocase(a->value, a->value_len, m->target_name)) return TRUE;
        if (m->found++) return FALSE;
        if (!parse_number(xml_find(attrs, count, "Size"), &size) || size != m->target->usize) return FALSE;
        if (!parse_number(xml_find(attrs, count, "LfhSize"), &lfh) || lfh != m->target->data - m->target->offset)
            return FALSE;
        m->in_target = !empty;
        return TRUE;
    }
    if (depth == 2 && m->in_target && in_map && xml_local_name_is(name, name_len, "Block"))
    {
        if (m->blocks >= m->blocks_expected) return FALSE;
        if (!base64_decode(xml_find(attrs, count, "Hash"), m->hashes + m->blocks * m->hash_len, m->hash_len))
            return FALSE;
        m->blocks++;
    }
    return TRUE;
}

static BOOL map_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                      const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    BOOL in_map = uri_len == sizeof(block_map_ns) - 1 && !memcmp(uri, block_map_ns, uri_len);

    return map_element(context, depth, in_map, local, local_len, attrs, count, empty);
}

static BOOL map_end(void *context, int depth)
{
    struct map_state *m = context;

    if (depth <= 1) m->in_target = FALSE;
    return TRUE;
}

static const char xml_ns_uri[] = "http://www.w3.org/XML/1998/namespace";
static const char xmlns_ns_uri[] = "http://www.w3.org/2000/xmlns/";

static BOOL xml_resolve(const struct xml_ns *ns, DWORD count, const char *prefix, DWORD prefix_len, const char **uri,
                        DWORD *uri_len)
{
    DWORD i;

    for (i = count; i-- > 0;)
        if (ns[i].prefix_len == prefix_len && !memcmp(ns[i].prefix, prefix, prefix_len))
        {
            *uri = ns[i].uri;
            *uri_len = ns[i].uri_len;
            return TRUE;
        }
    *uri = NULL;
    *uri_len = 0;
    if (!prefix_len) return TRUE;
    if (prefix_len == 3 && !memcmp(prefix, "xml", 3))
    {
        *uri = xml_ns_uri;
        *uri_len = sizeof(xml_ns_uri) - 1;
        return TRUE;
    }
    return FALSE; /* a prefix that is not declared */
}

static BOOL xml_is_xmlns(const struct xml_attr *a)
{
    return (a->name_len == 5 && !memcmp(a->name, "xmlns", 5)) || (a->name_len > 6 && !memcmp(a->name, "xmlns:", 6));
}

/* Takes the namespace declarations of an element's attributes into NS and checks the attributes' names: every
 * prefix declared, no two attributes with the same namespace and local name */
static BOOL xml_namespaces(struct xml_attr *attrs, DWORD count, struct xml_ns *ns, DWORD *ns_count, DWORD max_ns)
{
    DWORD i, j;

    for (i = 0; i < count; i++)
    {
        const struct xml_attr *a = &attrs[i];
        DWORD prefix_len = a->name_len > 5 ? 6 : 5;

        if (!xml_is_xmlns(a)) continue;
        /* the reserved names stay as they are; a prefix is never undeclared */
        if ((a->value_len == sizeof(xml_ns_uri) - 1 && !memcmp(a->value, xml_ns_uri, a->value_len)) ||
            (a->value_len == sizeof(xmlns_ns_uri) - 1 && !memcmp(a->value, xmlns_ns_uri, a->value_len)))
            return FALSE;
        if (a->name_len > 5)
        {
            if (!a->value_len || (a->name_len == 9 && !memcmp(a->name + 6, "xml", 3)) ||
                (a->name_len == 11 && !memcmp(a->name + 6, "xmlns", 5)))
                return FALSE;
        }
        /* a namespace name is a URI: no white space, no characters a URI cannot hold */
        for (j = 0; j < a->value_len; j++)
            if ((BYTE)a->value[j] <= ' ' || strchr("\"<>\\^`{|}", a->value[j])) return FALSE;
        if (*ns_count == max_ns) return FALSE;
        ns[*ns_count].prefix = a->name + prefix_len;
        ns[*ns_count].prefix_len = a->name_len - prefix_len;
        ns[*ns_count].uri = a->value;
        ns[*ns_count].uri_len = a->value_len;
        (*ns_count)++;
    }
    for (i = 0; i < count; i++)
    {
        struct xml_attr *a = &attrs[i];
        DWORD prefix_len = 0;

        DWORD local;

        a->uri = NULL;
        a->uri_len = 0;
        if (xml_is_xmlns(a)) continue;
        while (prefix_len < a->name_len && a->name[prefix_len] != ':') prefix_len++;
        if (prefix_len == a->name_len) continue; /* no prefix: no namespace */
        if (!xml_resolve(ns, *ns_count, a->name, prefix_len, &a->uri, &a->uri_len) || !a->uri_len) return FALSE;
        local = prefix_len + 1;
        for (j = 0; j < i; j++)
            if (attrs[j].uri && attrs[j].uri_len == a->uri_len && !memcmp(attrs[j].uri, a->uri, a->uri_len) &&
                a->name_len - local == attrs[j].name_len - xml_attr_local(&attrs[j]) &&
                !memcmp(a->name + local, attrs[j].name + xml_attr_local(&attrs[j]), a->name_len - local))
                return FALSE;
    }
    return TRUE;
}

/* Walks the document in DATA (LEN bytes, changed in place): UTF-8 XML 1.0 with namespaces; no document type, no
 * CDATA; character data only inside the root and only for a handler that takes it. W: the walker's memory for H's
 * limits. */
static BOOL xml_walk(const struct xml_handler *h, const struct xml_work *w, void *context, char *data, DWORD len)
{
    struct xml_level *stack = w->levels;
    struct xml_attr *attrs = w->attrs;
    struct xml_ns *ns = w->ns;
    char *p = data, *end = data + len, *start;
    DWORD ns_count = 0;
    int depth = 0;
    BOOL root_done = FALSE, root_seen = FALSE;

    if (len >= 3 && (BYTE)p[0] == 0xef && (BYTE)p[1] == 0xbb && (BYTE)p[2] == 0xbf) p += 3;
    if (!xml_check_text((const BYTE *)p, end - p)) return FALSE;
    start = p;
    for (;;)
    {
        const char *name, *uri;
        DWORD name_len, prefix_len, uri_len, count = 0, i, mark;
        BOOL empty = FALSE;

        if (h->text && depth)
        {
            /* character data: no "]]>" in it */
            char *text = p;
            DWORD text_len;

            while (p < end && *p != '<')
            {
                if (*p == '>' && p - text >= 2 && p[-1] == ']' && p[-2] == ']') return FALSE;
                p++;
            }
            if (p > text)
            {
                if (!xml_decode(text, p - text, &text_len, FALSE)) return FALSE;
                if (!h->text(context, depth - 1, text, text_len)) return FALSE;
            }
        }
        else
        {
            while (p < end && *p != '<')
                if (!xml_space(*p++)) return FALSE;
        }
        if (p == end) break;
        if (end - p >= 2 && p[1] == '?')
        {
            /* a processing instruction; the XML declaration only at the very start */
            char *pi = p;
            DWORD target_len = xml_qname(p + 2, end, &prefix_len);
            const char *t = p + 2, *body;

            if (!target_len || prefix_len) return FALSE;
            for (p += 2 + target_len, body = p; end - p >= 2 && (p[0] != '?' || p[1] != '>'); p++) ;
            if (end - p < 2) return FALSE;
            if (p != body && !xml_space(*body)) return FALSE;
            if (target_len == 3 && (t[0] | 0x20) == 'x' && (t[1] | 0x20) == 'm' && (t[2] | 0x20) == 'l')
            {
                if (pi != start || memcmp(t, "xml", 3) || !xml_declaration(body, p)) return FALSE;
            }
            p += 2;
            continue;
        }
        if (end - p >= 4 && !memcmp(p, "<!--", 4))
        {
            /* a comment: "--" only at its end */
            for (p += 4; end - p >= 2 && (p[0] != '-' || p[1] != '-'); p++) ;
            if (end - p < 3 || p[2] != '>') return FALSE;
            p += 3;
            continue;
        }
        if (end - p >= 2 && p[1] == '!') return FALSE;
        if (end - p >= 2 && p[1] == '/')
        {
            p += 2;
            name = p;
            name_len = xml_qname(p, end, &prefix_len);
            p += name_len;
            while (p < end && xml_space(*p)) p++;
            if (p == end || *p != '>' || !depth || !name_len) return FALSE;
            p++;
            depth--;
            /* the start tag's name, measured again (its bytes are never changed in place) */
            if (xml_qname(stack[depth].name, end, &mark) != name_len || memcmp(stack[depth].name, name, name_len))
                return FALSE;
            ns_count = stack[depth].ns_count;
            if (h->end && !h->end(context, depth)) return FALSE;
            if (!depth) root_done = TRUE;
            continue;
        }
        /* a start tag */
        if (root_done) return FALSE;
        p++;
        name = p;
        name_len = xml_qname(p, end, &prefix_len);
        if (!name_len) return FALSE;
        p += name_len;
        for (;;)
        {
            char quote, *value;
            DWORD attr_prefix;

            if (p < end && !xml_space(*p) && *p != '>' && *p != '/') return FALSE;
            while (p < end && xml_space(*p)) p++;
            if (p == end) return FALSE;
            if (*p == '>')
            {
                p++;
                break;
            }
            if (*p == '/')
            {
                if (end - p < 2 || p[1] != '>') return FALSE;
                p += 2;
                empty = TRUE;
                break;
            }
            if (count == h->max_attributes) return FALSE;
            attrs[count].name = p;
            attrs[count].name_len = xml_qname(p, end, &attr_prefix);
            if (!attrs[count].name_len) return FALSE;
            p += attrs[count].name_len;
            while (p < end && xml_space(*p)) p++;
            if (p == end || *p != '=') return FALSE;
            p++;
            while (p < end && xml_space(*p)) p++;
            if (p == end || (*p != '"' && *p != '\'')) return FALSE;
            quote = *p++;
            for (value = p; p < end && *p != quote; p++) ;
            if (p == end) return FALSE;
            if (!xml_decode(value, p - value, &attrs[count].value_len, TRUE)) return FALSE;
            attrs[count].value = value;
            p++;
            for (i = 0; i < count; i++)
                if (attrs[i].name_len == attrs[count].name_len &&
                    !memcmp(attrs[i].name, attrs[count].name, attrs[i].name_len))
                    return FALSE;
            count++;
        }
        /* the element's namespace, with the declarations it makes itself */
        mark = ns_count;
        if (!xml_namespaces(attrs, count, ns, &ns_count, w->max_ns)) return FALSE;
        if (!xml_resolve(ns, ns_count, name, prefix_len, &uri, &uri_len)) return FALSE;
        if (prefix_len) name_len -= prefix_len + 1;
        if (!h->start(context, depth, uri, uri_len, name + (prefix_len ? prefix_len + 1 : 0), name_len, attrs, count,
                      empty))
            return FALSE;
        if (prefix_len) name_len += prefix_len + 1;
        if (!depth) root_seen = TRUE;
        if (empty)
        {
            ns_count = mark;
            if (h->end && !h->end(context, depth)) return FALSE;
            if (!depth) root_done = TRUE;
            continue;
        }
        if (depth == h->max_depth) return FALSE;
        stack[depth].name = name;
        stack[depth].ns_count = mark;
        depth++;
    }
    return root_seen && root_done && !depth;
}

/* Walks a block map with H (whose limits are the block map's, 16 levels and 16 attributes), its memory on the stack */
static BOOL walk_block_map(const struct xml_handler *h, void *context, char *data, DWORD len)
{
    struct xml_level levels[MAX_XML_DEPTH];
    struct xml_attr attrs[MAX_ATTRIBUTES];
    struct xml_ns ns[MAX_XML_NS];
    struct xml_work w = { levels, attrs, ns, MAX_XML_NS };

    return xml_walk(h, &w, context, data, len);
}

/* Reads the block map in DATA (LEN bytes): no text other than white space, at most 16 levels and 16 attributes */
static BOOL parse_block_map(struct map_state *m, char *data, DWORD len)
{
    static const struct xml_handler handler = { MAX_XML_DEPTH, MAX_ATTRIBUTES, map_start, map_end, NULL };

    return walk_block_map(&handler, m, data, len);
}

static BOOL check_block_map(struct package *pkg)
{
    const struct entry *map = &pkg->entries[pkg->block_map];
    struct buffer_sink buf = { NULL, 0, 0 };
    struct map_state m;
    struct block_sink b;
    int target = pkg->bundle_manifest >= 0 ? pkg->bundle_manifest : pkg->manifest;
    BOOL ret = FALSE;

    if (target < 0 || map->usize > pkg->limits.max_block_map_size || pkg->entries[target].usize > MAX_PART_SIZE)
        return appxpkg_bad_format();
    memset(&m, 0, sizeof(m));
    m.target = &pkg->entries[target];
    m.target_name = pkg->bundle_manifest >= 0 ? "AppxMetadata\\AppxBundleManifest.xml" : manifest_name;
    m.blocks_expected = (DWORD)((m.target->usize + BLOCK_SIZE - 1) / BLOCK_SIZE);

    buf.cap = (DWORD)map->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (!appxpkg_read_part(pkg, map, pkg->limits.max_block_map_size, buffer_sink, &buf)) goto done;
    if (buf.len != buf.cap || memchr(buf.data, 0, buf.len) || !parse_block_map(&m, (char *)buf.data, buf.len) ||
        m.found != 1 || m.blocks != m.blocks_expected)
    {
        appxpkg_bad_format();
        goto done;
    }

    /* the manifest's blocks */
    memset(&b, 0, sizeof(b));
    b.alg = m.alg;
    b.hash_len = m.hash_len;
    b.hashes = m.hashes;
    b.count = m.blocks;
    if (!appxpkg_read_part(pkg, m.target, MAX_PART_SIZE, block_sink, &b) || (b.in_block && !block_end(&b)) ||
        b.index != b.count)
    {
        if (b.started) appxpkg_hasher_abort(&b.h);
        if (GetLastError() != ERROR_OUTOFMEMORY) appxpkg_bad_format();
        goto done;
    }
    pkg->map_alg = m.alg;
    pkg->map_hash_len = m.hash_len;
    ret = TRUE;
done:
    free(m.hashes);
    free(buf.data);
    return ret;
}

/* ---- for the deployment's part of the library (deploy.c, through reader.h) ----
 * The reader's own functions stay static (the signature check's code is what it was); deploy.c reaches them here. */

BOOL appxpkg_xml_space(char c)
{
    return xml_space(c);
}

const struct xml_attr *appxpkg_xml_find(const struct xml_attr *attrs, DWORD count, const char *name)
{
    return xml_find(attrs, count, name);
}

BOOL appxpkg_xml_local_name_is(const char *local, DWORD len, const char *name)
{
    return xml_local_name_is(local, len, name);
}

BOOL appxpkg_parse_number(const struct xml_attr *a, ULONGLONG *out)
{
    return parse_number(a, out);
}

BOOL appxpkg_base64_decode(const struct xml_attr *a, BYTE *out, DWORD len)
{
    return base64_decode(a, out, len);
}

BOOL appxpkg_buffer_sink(void *context, const BYTE *data, DWORD len)
{
    return buffer_sink(context, data, len);
}

BOOL appxpkg_map_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                       const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    return map_start(context, depth, uri, uri_len, local, local_len, attrs, count, empty);
}

BOOL appxpkg_map_end(void *context, int depth)
{
    return map_end(context, depth);
}

BOOL appxpkg_xml_walk(const struct xml_handler *h, const struct xml_work *w, void *context, char *data, DWORD len)
{
    return xml_walk(h, w, context, data, len);
}

BOOL appxpkg_walk_block_map(const struct xml_handler *h, void *context, char *data, DWORD len)
{
    return walk_block_map(h, context, data, len);
}

