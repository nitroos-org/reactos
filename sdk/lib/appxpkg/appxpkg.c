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
    if (dir_size > MAX_DIRECTORY_SIZE || count > MAX_ENTRIES || count * DIR_HEADER_SIZE > dir_size)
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

BOOL appxpkg_open_package(struct package *pkg, const struct source *src)
{
    memset(pkg, 0, sizeof(*pkg));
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

/* Reads a part, inflating it if it is deflated, and passes the bytes to SINK. The inflated size must be the
 * directory's and at most LIMIT. */
BOOL appxpkg_read_part(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context)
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
 * the elements to the handler; the block map has none. */

#define MAX_BLOCK_MAP_SIZE  (16 * 1024 * 1024)
#define BLOCK_SIZE          65536
#define MAX_XML_DEPTH       16
#define MAX_ATTRIBUTES      16

/* the manifest's limits (deeper and with more attributes than a block map; its walk has its memory allocated) */
#define XML_DEPTH_CAP       32
#define XML_ATTRIBUTES_CAP  64

/* (pointers first: no padding on 64-bit, the walker keeps 16 of these on the signature check's stack) */
struct xml_attr
{
    const char *name;
    char *value;
    /* set by xml_namespaces: the attribute's namespace (NULL: none, also for declarations) and where its local name
     * starts in NAME */
    const char *uri;
    DWORD name_len;
    DWORD value_len;
    DWORD uri_len, local;
};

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

struct buffer_sink
{
    BYTE *data;
    DWORD len, cap;
};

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

/* The block map's root, and the File and Block elements of the manifest */
struct map_state
{
    const struct entry *target;
    const char *target_name;
    ALG_ID alg;
    DWORD hash_len, found, blocks, blocks_expected;
    BOOL in_target;
    BYTE *hashes;
};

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

static const char block_map_ns[] = "http://schemas.microsoft.com/appx/2010/blockmap";

/* The events of the walker. START: a start tag at DEPTH (0: the root), URI its namespace (NULL or empty: none),
 * LOCAL its name without the prefix; EMPTY: the tag is also its end, END follows at once. DEPTH goes up to
 * MAX_DEPTH itself: a start tag there is reported, then the walk refuses it unless it is empty (as the signature
 * check always did), so a handler that keeps a value per depth needs MAX_DEPTH + 1 of them. END: the end of the
 * element at DEPTH. TEXT: character data of the element at DEPTH, references replaced and line ends made line feeds,
 * in pieces (comments and processing instructions split it); without TEXT, only white space may appear between
 * tags. */
struct xml_handler
{
    DWORD max_depth, max_attributes;
    BOOL (*start)(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                  const struct xml_attr *attrs, DWORD count, BOOL empty);
    BOOL (*end)(void *context, int depth);
    BOOL (*text)(void *context, int depth, const char *text, DWORD len);
};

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

/* Namespace declarations in scope (pointers first: no padding on 64-bit, 272 of these are on the stack) */
struct xml_ns
{
    const char *prefix;
    const char *uri;    /* NULL or empty: no namespace */
    DWORD prefix_len;
    DWORD uri_len;
};

/* declarations in scope at most: for a block map, all it can make within its limits; for a manifest, 512 */
#define MAX_XML_NS ((MAX_XML_DEPTH + 1) * MAX_ATTRIBUTES)
#define MANIFEST_XML_NS 512

/* An element the walker has open */
struct xml_level
{
    const char *name;
    DWORD len;
    DWORD ns_count;
};

/* The walker's memory, given by its caller: LEVELS for the handler's max_depth, ATTRS for its max_attributes, NS for
 * MAX_NS declarations in scope. A block map's walk keeps them on the stack, of the sizes the signature check always
 * had; a manifest's walk (twice as deep, four times the attributes) allocates them. */
struct xml_work
{
    struct xml_level *levels;
    struct xml_attr *attrs;
    struct xml_ns *ns;
    DWORD max_ns;
};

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

        a->uri = NULL;
        a->uri_len = 0;
        a->local = 0;
        if (xml_is_xmlns(a)) continue;
        while (prefix_len < a->name_len && a->name[prefix_len] != ':') prefix_len++;
        if (prefix_len == a->name_len) continue; /* no prefix: no namespace */
        if (!xml_resolve(ns, *ns_count, a->name, prefix_len, &a->uri, &a->uri_len) || !a->uri_len) return FALSE;
        a->local = prefix_len + 1;
        for (j = 0; j < i; j++)
            if (attrs[j].uri && attrs[j].uri_len == a->uri_len && !memcmp(attrs[j].uri, a->uri, a->uri_len) &&
                a->name_len - a->local == attrs[j].name_len - attrs[j].local &&
                !memcmp(a->name + a->local, attrs[j].name + attrs[j].local, a->name_len - a->local))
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
            if (stack[depth].len != name_len || memcmp(stack[depth].name, name, name_len)) return FALSE;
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
        stack[depth].len = name_len;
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

    if (target < 0 || map->usize > MAX_BLOCK_MAP_SIZE || pkg->entries[target].usize > MAX_PART_SIZE)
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
    if (!appxpkg_read_part(pkg, map, MAX_BLOCK_MAP_SIZE, buffer_sink, &buf)) goto done;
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

/* ---- names ----
 *
 * The parts of a package are named by OPC part names: '/'-separated, with bytes outside the URI characters
 * percent-encoded; the block map names the same files with '\'. A part name stands for exactly one file name, and
 * two different zip names may never stand for the same one: a literal '\' and the escapes of the separators (%2F,
 * %5C) are refused. */

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* the next byte of the name, %XX decoded; *ESCAPED says whether it was escaped */
static DWORD name_byte(const char *name, DWORD len, DWORD *i, BYTE *b, BOOL *escaped)
{
    int hi, lo;

    *escaped = name[*i] == '%';
    if (!*escaped)
    {
        *b = name[(*i)++];
        return APPXPKG_OK;
    }
    if (len - *i < 3 || (hi = hex_digit(name[*i + 1])) < 0 || (lo = hex_digit(name[*i + 2])) < 0)
        return APPXPKG_E_NAME_ESCAPE;
    *b = (BYTE)(hi << 4 | lo);
    *i += 3;
    return APPXPKG_OK;
}

DWORD appxpkg_part_to_path(const char *name, DWORD len, WCHAR *out, DWORD *out_len)
{
    DWORD i = 0, o = 0, status;

    while (i < len)
    {
        BYTE b;
        BOOL escaped;
        ULONG c;
        DWORD n, k;

        if ((status = name_byte(name, len, &i, &b, &escaped))) return status;
        if (b == '\\' || (b == '/' && escaped)) return APPXPKG_E_NAME_SEPARATOR;
        if (!b) return APPXPKG_E_NAME_ENCODING;
        if (b < 0x80)
        {
            out[o++] = b == '/' ? '\\' : b;
            continue;
        }
        /* UTF-8: the shortest form, no surrogates, at most U+10FFFF */
        if ((b & 0xe0) == 0xc0) { c = b & 0x1f; n = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; n = 2; }
        else if ((b & 0xf8) == 0xf0) { c = b & 0x07; n = 3; }
        else return APPXPKG_E_NAME_ENCODING;
        for (k = 0; k < n; k++)
        {
            if (i == len) return APPXPKG_E_NAME_ENCODING;
            if ((status = name_byte(name, len, &i, &b, &escaped))) return status;
            if ((b & 0xc0) != 0x80) return APPXPKG_E_NAME_ENCODING;
            c = (c << 6) | (b & 0x3f);
        }
        if ((n == 1 && c < 0x80) || (n == 2 && c < 0x800) || (n == 3 && c < 0x10000) || c > 0x10ffff ||
            (c >= 0xd800 && c <= 0xdfff))
            return APPXPKG_E_NAME_ENCODING;
        if (c < 0x10000) out[o++] = (WCHAR)c;
        else
        {
            /* two units for at least four bytes */
            c -= 0x10000;
            out[o++] = (WCHAR)(0xd800 | (c >> 10));
            out[o++] = (WCHAR)(0xdc00 | (c & 0x3ff));
        }
    }
    out[o] = 0;
    *out_len = o;
    return APPXPKG_OK;
}

/* ---- paths ----
 *
 * A file of a package is created below the package directory under its name, and nowhere else: the name is
 * relative (no root, no drive, no device or UNC prefix), has no stream (':'), no segment "." or "..", and no segment
 * the file system would read as another name (a trailing '.' or ' ' is dropped by the Win32 layer) or as a device. */

ULONG NTAPI RtlIsDosDeviceName_U(PCWSTR name);
WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR c);

/* The device names of every directory, compared without case on the part of the segment before its first '.'
 * without the spaces at its end: CON, PRN, AUX, NUL, CONIN$, CONOUT$, COM and LPT with a digit (0-9 and the
 * superscripts 1, 2, 3, which Windows counts as digits). ntdll's RtlIsDosDeviceName_U is asked as well, so the
 * two never disagree. */
static BOOL is_device_name(const WCHAR *seg, DWORD len)
{
    static const char *const names[] = { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$" };
    static const char *const numbered[] = { "COM", "LPT" };
    WCHAR copy[APPXPKG_MAX_SEGMENT + 1];
    DWORD base = 0, i, k;

    while (base < len && seg[base] != '.') base++;
    while (base && seg[base - 1] == ' ') base--;
    for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
    {
        if (strlen(names[k]) != base) continue;
        for (i = 0; i < base && RtlUpcaseUnicodeChar(seg[i]) == (BYTE)names[k][i]; i++) ;
        if (i == base) return TRUE;
    }
    if (base == 4 && ((seg[3] >= '0' && seg[3] <= '9') || seg[3] == 0xb9 || seg[3] == 0xb2 || seg[3] == 0xb3))
    {
        for (k = 0; k < sizeof(numbered) / sizeof(numbered[0]); k++)
        {
            for (i = 0; i < 3 && RtlUpcaseUnicodeChar(seg[i]) == (BYTE)numbered[k][i]; i++) ;
            if (i == 3) return TRUE;
        }
    }
    if (len > APPXPKG_MAX_SEGMENT) return TRUE;
    memcpy(copy, seg, len * sizeof(WCHAR));
    copy[len] = 0;
    return RtlIsDosDeviceName_U(copy) != 0;
}

DWORD appxpkg_check_path(const WCHAR *path, DWORD len)
{
    DWORD start = 0, i;

    if (len > APPXPKG_MAX_PATH) return APPXPKG_E_PATH_LENGTH;
    if (len && path[0] == '\\') return APPXPKG_E_PATH_ABSOLUTE;
    if (len >= 2 && path[1] == ':') return APPXPKG_E_PATH_DRIVE;
    for (i = 0; i <= len; i++)
    {
        const WCHAR *seg;
        DWORD seg_len;

        if (i < len && path[i] != '\\')
        {
            WCHAR c = path[i];

            if (c < 0x20) return APPXPKG_E_PATH_CONTROL;
            if (c == ':') return APPXPKG_E_PATH_STREAM;
            if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' || c == '/')
                return APPXPKG_E_PATH_RESERVED_CHAR;
            if (c >= 0xdc00 && c <= 0xdfff) return APPXPKG_E_PATH_ENCODING;
            if (c >= 0xd800 && c <= 0xdbff)
            {
                if (i + 1 == len || path[i + 1] < 0xdc00 || path[i + 1] > 0xdfff) return APPXPKG_E_PATH_ENCODING;
                i++;
            }
            continue;
        }
        /* the end of a segment */
        seg = path + start;
        seg_len = i - start;
        if (!seg_len) return APPXPKG_E_PATH_EMPTY_SEGMENT;
        if (seg_len > APPXPKG_MAX_SEGMENT) return APPXPKG_E_PATH_SEGMENT_LENGTH;
        if ((seg_len == 1 && seg[0] == '.') || (seg_len == 2 && seg[0] == '.' && seg[1] == '.'))
            return APPXPKG_E_PATH_DOT_SEGMENT;
        if (is_device_name(seg, seg_len)) return APPXPKG_E_PATH_DEVICE;
        if (seg[seg_len - 1] == '.' || seg[seg_len - 1] == ' ') return APPXPKG_E_PATH_TRAILING;
        start = i + 1;
    }
    return APPXPKG_OK;
}

/* Names compared as the file system compares them. RtlUpcaseUnicodeChar reads the case table of the system's NLS
 * data (media/nls/l_intl.nls, sdk/lib/rtl/nls.c RtlpUpcaseUnicodeChar); it gives, for every UTF-16 unit, the same
 * upper case as the $UpCase table the tree's NTFS format writes (sdk/lib/fslib/ntfslib/data.h UPCASE_TABLE). */
struct folded
{
    const WCHAR *s;
    DWORD len, index;
};

/* The order of the folded names: '\' before every other unit. Then the names below a directory follow the
 * directory's own name at once: a name between "a" and "a\b" would have to start with "a" and go on with a unit
 * that is not after '\' (so it starts with "a\" too), or differ from "a" earlier (so it is not between them). */
static DWORD unit_rank(WCHAR c)
{
    return c == '\\' ? 0 : (DWORD)c + 1;
}

static int __cdecl compare_folded(const void *a, const void *b)
{
    const struct folded *x = a, *y = b;
    DWORD i, n = min(x->len, y->len);

    for (i = 0; i < n; i++)
        if (x->s[i] != y->s[i]) return unit_rank(x->s[i]) < unit_rank(y->s[i]) ? -1 : 1;
    return (x->len > y->len) - (x->len < y->len);
}

DWORD appxpkg_check_unique(const struct appxpkg_path *paths, DWORD count, DWORD *first, DWORD *second)
{
    struct folded *sorted;
    ULONGLONG total = 0;
    WCHAR *pool, *p;
    DWORD i, j, status = APPXPKG_OK;

    if (count < 2) return APPXPKG_OK;
    for (i = 0; i < count; i++) total += paths[i].len;
    if (total > ((size_t)-1) / sizeof(WCHAR) / 2 || count > ((size_t)-1) / sizeof(*sorted) / 2)
        return APPXPKG_E_NO_MEMORY;
    if (!(sorted = malloc(count * sizeof(*sorted)))) return APPXPKG_E_NO_MEMORY;
    if (!(pool = malloc(total ? (size_t)total * sizeof(WCHAR) : 1)))
    {
        free(sorted);
        return APPXPKG_E_NO_MEMORY;
    }
    for (i = 0, p = pool; i < count; i++)
    {
        sorted[i].s = p;
        sorted[i].len = paths[i].len;
        sorted[i].index = i;
        for (j = 0; j < paths[i].len; j++) *p++ = RtlUpcaseUnicodeChar(paths[i].path[j]);
    }
    qsort(sorted, count, sizeof(*sorted), compare_folded);
    for (i = 1; i < count && !status; i++)
    {
        if (compare_folded(&sorted[i - 1], &sorted[i])) continue;
        status = APPXPKG_E_DUPLICATE_NAME;
        if (first) *first = min(sorted[i - 1].index, sorted[i].index);
        if (second) *second = max(sorted[i - 1].index, sorted[i].index);
    }
    /* a name that is a directory of another: in this order, the next name is below it (one pass, no search per
     * directory: the time stays n log n compares however many separators the names have) */
    for (i = 1; i < count && !status; i++)
    {
        const struct folded *dir = &sorted[i - 1], *below = &sorted[i];

        if (below->len <= dir->len || below->s[dir->len] != '\\' ||
            memcmp(dir->s, below->s, dir->len * sizeof(WCHAR)))
            continue;
        status = APPXPKG_E_FILE_IS_DIRECTORY;
        if (first) *first = dir->index;
        if (second) *second = below->index;
    }
    free(pool);
    free(sorted);
    return status;
}

/* ---- the file table ----
 *
 * The same walk as the signature check's (map_start: the manifest's File and Blocks), and in it every File with
 * its Blocks. Names and sizes are taken as text here and checked once the walk is complete. */

struct table_state
{
    struct map_state m;
    DWORD status;
    struct appxpkg_file *files;
    DWORD count, cap;
    BYTE *hashes;
    DWORD blocks, blocks_cap;
    WCHAR *names;
    DWORD names_len, names_cap;
    BOOL in_file;
    ULONGLONG max_file_size;
};

static BOOL table_fail(struct table_state *t, DWORD status)
{
    if (!t->status) t->status = status;
    return FALSE;
}

static BOOL table_grow(void **p, DWORD *cap, DWORD need, DWORD size)
{
    DWORD n = *cap ? *cap : 16;
    void *q;

    while (n < need)
    {
        if (n > 0x7fffffff / size / 2) return FALSE;
        n *= 2;
    }
    if (n == *cap) return TRUE;
    if (!(q = realloc(*p, (size_t)n * size))) return FALSE;
    *p = q;
    *cap = n;
    return TRUE;
}

/* UTF-8 (checked by the reader) to UTF-16, into the name pool; returns the offset of the name */
static BOOL table_add_name(struct table_state *t, const char *s, DWORD len, DWORD *offset)
{
    DWORD i = 0;

    if (len > APPXPKG_MAX_PATH * 3) return table_fail(t, APPXPKG_E_PATH_LENGTH);
    if (!table_grow((void **)&t->names, &t->names_cap, t->names_len + len + 1, sizeof(WCHAR)))
        return table_fail(t, APPXPKG_E_NO_MEMORY);
    *offset = t->names_len;
    while (i < len)
    {
        BYTE b = s[i];
        ULONG c;
        DWORD n, k;

        if (b < 0x80) { c = b; n = 0; }
        else if ((b & 0xe0) == 0xc0) { c = b & 0x1f; n = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; n = 2; }
        else { c = b & 0x07; n = 3; }
        for (k = 1; k <= n && i + k < len; k++) c = (c << 6) | (s[i + k] & 0x3f);
        i += n + 1;
        if (c < 0x10000) t->names[t->names_len++] = (WCHAR)c;
        else
        {
            c -= 0x10000;
            t->names[t->names_len++] = (WCHAR)(0xd800 | (c >> 10));
            t->names[t->names_len++] = (WCHAR)(0xdc00 | (c & 0x3ff));
        }
    }
    t->names[t->names_len++] = 0;
    return TRUE;
}

static BOOL table_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local,
                        DWORD local_len, const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    struct table_state *t = context;
    BOOL in_map = uri_len == sizeof(block_map_ns) - 1 && !memcmp(uri, block_map_ns, uri_len);
    const struct xml_attr *a;

    if (!map_start(&t->m, depth, uri, uri_len, local, local_len, attrs, count, empty))
        return table_fail(t, APPXPKG_E_BLOCK_MAP);
    if (depth == 1 && in_map && xml_local_name_is(local, local_len, "File"))
    {
        struct appxpkg_file *f;
        ULONGLONG lfh;
        DWORD offset;

        if (!table_grow((void **)&t->files, &t->cap, t->count + 1, sizeof(*t->files)))
            return table_fail(t, APPXPKG_E_NO_MEMORY);
        f = &t->files[t->count];
        memset(f, 0, sizeof(*f));
        if (!(a = xml_find(attrs, count, "Name")) || !parse_number(xml_find(attrs, count, "Size"), &f->size) ||
            !parse_number(xml_find(attrs, count, "LfhSize"), &lfh) || lfh > 0xffffffff)
            return table_fail(t, APPXPKG_E_TABLE_ATTRIBUTE);
        if (f->size > t->max_file_size) return table_fail(t, APPXPKG_E_TABLE_FILE_TOO_LARGE);
        if (!table_add_name(t, a->value, a->value_len, &offset)) return FALSE;
        f->name.path = (const WCHAR *)(ULONG_PTR)offset;   /* made a pointer once the pool is complete */
        f->lfh_size = (DWORD)lfh;
        f->first_block = t->blocks;
        t->count++;
        t->in_file = !empty;
        return TRUE;
    }
    if (depth == 2 && t->in_file && in_map && xml_local_name_is(local, local_len, "Block"))
    {
        struct appxpkg_file *f = &t->files[t->count - 1];

        /* never more blocks than the size needs */
        if ((ULONGLONG)f->blocks >= (f->size + BLOCK_SIZE - 1) / BLOCK_SIZE) return table_fail(t, APPXPKG_E_TABLE_BLOCKS);
        if (!table_grow((void **)&t->hashes, &t->blocks_cap, t->blocks + 1, t->m.hash_len))
            return table_fail(t, APPXPKG_E_NO_MEMORY);
        if (!base64_decode(xml_find(attrs, count, "Hash"), t->hashes + (size_t)t->blocks * t->m.hash_len,
                           t->m.hash_len))
            return table_fail(t, APPXPKG_E_TABLE_BLOCKS);
        t->blocks++;
        f->blocks++;
    }
    return TRUE;
}

static BOOL table_end(void *context, int depth)
{
    struct table_state *t = context;

    if (depth <= 1) t->in_file = FALSE;
    return map_end(&t->m, depth);
}

static BOOL is_footprint_name(const WCHAR *path, DWORD len)
{
    static const char *const names[] = { "APPXSIGNATURE.P7X", "APPXBLOCKMAP.XML", "[CONTENT_TYPES].XML",
                                         "APPXMETADATA\\CODEINTEGRITY.CAT" };
    DWORD k, i;

    for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
    {
        if (strlen(names[k]) != len) continue;
        for (i = 0; i < len && RtlUpcaseUnicodeChar(path[i]) == (BYTE)names[k][i]; i++) ;
        if (i == len) return TRUE;
    }
    return FALSE;
}

/* binary order of the names, for the lookup of a zip entry's decoded name */
static int __cdecl compare_file_names(const void *a, const void *b)
{
    const struct appxpkg_file *x = *(const struct appxpkg_file * const *)a, *y = *(const struct appxpkg_file * const *)b;
    DWORD i, n = min(x->name.len, y->name.len);

    for (i = 0; i < n; i++)
        if (x->name.path[i] != y->name.path[i]) return x->name.path[i] < y->name.path[i] ? -1 : 1;
    return (x->name.len > y->name.len) - (x->name.len < y->name.len);
}

/* every zip entry but the footprint parts is one File, and every File one entry */
static DWORD bind_entries(const struct package *pkg, struct appxpkg_table *table)
{
    struct appxpkg_file **sorted, key, *pkey = &key;
    BYTE *bound;
    WCHAR *name;
    DWORD i, status = APPXPKG_OK;

    sorted = malloc((table->count ? table->count : 1) * sizeof(*sorted));
    bound = calloc(table->count ? table->count : 1, 1);
    name = malloc((0xffff + 1) * sizeof(WCHAR));
    if (!sorted || !bound || !name) status = APPXPKG_E_NO_MEMORY;
    for (i = 0; i < table->count && !status; i++) sorted[i] = &table->files[i];
    if (!status) qsort(sorted, table->count, sizeof(*sorted), compare_file_names);
    for (i = 0; i < pkg->count && !status; i++)
    {
        const struct entry *e = &pkg->entries[i];
        struct appxpkg_file **found;
        DWORD k;

        if ((int)i == pkg->signature || (int)i == pkg->content_types || (int)i == pkg->block_map ||
            (int)i == pkg->code_integrity)
            continue;
        if ((status = appxpkg_part_to_path(e->name, e->name_len, name, &key.name.len))) break;
        key.name.path = name;
        found = table->count ? bsearch(&pkey, sorted, table->count, sizeof(*sorted), compare_file_names) : NULL;
        if (!found)
        {
            status = APPXPKG_E_TABLE_NO_FILE;
            break;
        }
        k = *found - table->files;
        /* two zip names that decode to one name */
        if (bound[k])
        {
            status = APPXPKG_E_DUPLICATE_NAME;
            break;
        }
        bound[k] = 1;
        (*found)->entry = i;
        if ((*found)->size != e->usize) status = APPXPKG_E_TABLE_SIZE;
        else if ((*found)->lfh_size != e->data - e->offset) status = APPXPKG_E_TABLE_LFH_SIZE;
    }
    for (i = 0; i < table->count && !status; i++)
        if (!bound[i]) status = APPXPKG_E_TABLE_NO_ENTRY;
    free(name);
    free(bound);
    free(sorted);
    return status;
}

void appxpkg_free_table(struct appxpkg_table *table)
{
    free(table->files);
    free(table->hashes);
    free(table->names);
    memset(table, 0, sizeof(*table));
}

DWORD appxpkg_read_table(const struct package *pkg, ULONGLONG max_file_size, struct appxpkg_table *table)
{
    static const struct xml_handler handler = { MAX_XML_DEPTH, MAX_ATTRIBUTES, table_start, table_end, NULL };
    const struct entry *map;
    struct buffer_sink buf = { NULL, 0, 0 };
    struct appxpkg_path *paths = NULL;
    struct table_state t;
    int target;
    DWORD i, status;

    memset(table, 0, sizeof(*table));
    if (pkg->bundle_manifest >= 0) return APPXPKG_E_BUNDLE;
    if (pkg->block_map < 0 || pkg->manifest < 0) return APPXPKG_E_CONTAINER;
    map = &pkg->entries[pkg->block_map];
    target = pkg->manifest;
    if (map->usize > MAX_BLOCK_MAP_SIZE) return APPXPKG_E_BLOCK_MAP;

    memset(&t, 0, sizeof(t));
    t.max_file_size = max_file_size;
    t.m.target = &pkg->entries[target];
    t.m.target_name = manifest_name;
    t.m.blocks_expected = (DWORD)((t.m.target->usize + BLOCK_SIZE - 1) / BLOCK_SIZE);
    buf.cap = (DWORD)map->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1))) return APPXPKG_E_NO_MEMORY;
    if (!appxpkg_read_part(pkg, map, MAX_BLOCK_MAP_SIZE, buffer_sink, &buf) || buf.len != buf.cap ||
        memchr(buf.data, 0, buf.len))
        status = APPXPKG_E_BLOCK_MAP;
    else if (!walk_block_map(&handler, &t, (char *)buf.data, buf.len))
        status = t.status ? t.status : APPXPKG_E_BLOCK_MAP;
    else if (t.m.found != 1 || t.m.blocks != t.m.blocks_expected || t.m.alg != pkg->map_alg)
        status = APPXPKG_E_BLOCK_MAP;   /* the signature check's answer (appxpkg_open_package, the same bytes) */
    else status = APPXPKG_OK;
    free(t.m.hashes);
    free(buf.data);

    table->files = t.files;
    table->count = t.count;
    table->alg = t.m.alg;
    table->hash_len = t.m.hash_len;
    table->hashes = t.hashes;
    table->names = t.names;
    for (i = 0; i < t.count; i++)
    {
        struct appxpkg_file *f = &table->files[i];
        DWORD offset = (DWORD)(ULONG_PTR)f->name.path;

        f->name.path = t.names + offset;
        f->name.len = 0;
        while (f->name.path[f->name.len]) f->name.len++;
    }

    /* every File: its blocks, its name; then the names together, then the zip entries */
    for (i = 0; i < table->count && !status; i++)
    {
        const struct appxpkg_file *f = &table->files[i];

        if (f->blocks != (f->size + BLOCK_SIZE - 1) / BLOCK_SIZE) status = APPXPKG_E_TABLE_BLOCKS;
        else if ((status = appxpkg_check_path(f->name.path, f->name.len))) ;
        else if (is_footprint_name(f->name.path, f->name.len)) status = APPXPKG_E_TABLE_FOOTPRINT;
    }
    if (!status && table->count)
    {
        if (!(paths = malloc(table->count * sizeof(*paths)))) status = APPXPKG_E_NO_MEMORY;
        for (i = 0; i < table->count && !status; i++) paths[i] = table->files[i].name;
        if (!status) status = appxpkg_check_unique(paths, table->count, NULL, NULL);
        free(paths);
    }
    if (!status) status = bind_entries(pkg, table);
    if (status) appxpkg_free_table(table);
    return status;
}

const struct appxpkg_file *appxpkg_find_file(const struct appxpkg_table *table, const WCHAR *path, DWORD len)
{
    DWORD i, j;

    for (i = 0; i < table->count; i++)
    {
        const struct appxpkg_file *f = &table->files[i];

        if (f->name.len != len) continue;
        for (j = 0; j < len && RtlUpcaseUnicodeChar(f->name.path[j]) == RtlUpcaseUnicodeChar(path[j]); j++) ;
        if (j == len) return f;
    }
    return NULL;
}

/* ---- the manifest ----
 *
 * The walk keeps the kind of every open element; only the elements stage 1 of the deployment uses are read, all
 * others (other namespaces, Resources, the package's own Extensions, ...) are passed over with their content.
 * Namespaces: the Windows 10 manifest's own for the package's structure; for the uap, rescap, desktop and later
 * elements, the element's name in any namespace of the manifest family. */

static const char foundation_ns[] = "http://schemas.microsoft.com/appx/manifest/foundation/windows10";
static const char manifest_family_ns[] = "http://schemas.microsoft.com/appx/manifest/";
static const char rescap_ns[] = "http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities";
static const char uap10_ns[] = "http://schemas.microsoft.com/appx/manifest/uap/windows10/10";

enum element_kind
{
    K_OTHER, K_PACKAGE, K_IDENTITY, K_PROPERTIES, K_PROPERTY, K_DEPENDENCIES, K_CAPABILITIES, K_APPLICATIONS,
    K_APPLICATION, K_APP_EXTENSIONS, K_EXTENSION, K_ALIASES, K_FILE_TYPES, K_SUPPORTED_TYPES, K_FILE_TYPE
};

enum property { P_DISPLAY_NAME, P_PUBLISHER_DISPLAY_NAME, P_LOGO, P_FRAMEWORK, P_RESOURCE_PACKAGE, P_COUNT };

struct manifest_state
{
    struct appxpkg_manifest *out;
    const struct appxpkg_table *table;
    const WORD *system_version;
    DWORD status;
    BYTE kind[XML_DEPTH_CAP + 1];       /* per depth 0 .. XML_DEPTH_CAP (the walker's deepest start tag) */
    DWORD sub[XML_DEPTH_CAP + 1];       /* K_PROPERTY: which; K_EXTENSION: the extension kind */
    BOOL seen_identity, seen_properties, seen_dependencies, seen_applications;
    BOOL property_seen[P_COUNT];
    struct appxpkg_string property[P_COUNT];
    BOOL family_ok, family_too_new, full_trust_app;
    DWORD text_len, text_start;         /* the pool, and where the open text element's text starts */
    DWORD applications_cap, extensions_cap;
    DWORD file_types;                   /* the open association's index in extensions */
};

static BOOL manifest_fail(struct manifest_state *s, DWORD status)
{
    if (!s->status) s->status = status;
    return FALSE;
}

static BOOL in_ns(const char *uri, DWORD uri_len, const char *ns)
{
    return uri_len == strlen(ns) && !memcmp(uri, ns, uri_len);
}

static BOOL in_family(const char *uri, DWORD uri_len)
{
    return uri_len >= sizeof(manifest_family_ns) - 1 && !memcmp(uri, manifest_family_ns, sizeof(manifest_family_ns) - 1);
}

static BOOL is(const char *s, DWORD len, const char *t)
{
    return len == strlen(t) && !memcmp(s, t, len);
}

/* an attribute without a namespace, or one of NS */
static const struct xml_attr *attr(const struct xml_attr *attrs, DWORD count, const char *ns, const char *local)
{
    DWORD i;

    for (i = 0; i < count; i++)
    {
        const struct xml_attr *a = &attrs[i];

        if (a->local && !a->uri) continue;  /* a declaration */
        if (ns ? !(a->uri && in_ns(a->uri, a->uri_len, ns)) : a->uri != NULL) continue;
        if (is(a->name + a->local, a->name_len - a->local, local)) return a;
    }
    return NULL;
}

static struct appxpkg_string string_of(const struct xml_attr *a)
{
    struct appxpkg_string s = { a ? a->value : NULL, a ? a->value_len : 0 };
    return s;
}

/* characters (not bytes) of UTF-8 */
static DWORD utf8_chars(const char *s, DWORD len)
{
    DWORD i, n = 0;

    for (i = 0; i < len; i++)
        if (((BYTE)s[i] & 0xc0) != 0x80) n++;
    return n;
}

/* letters, digits, '.' and '-', MIN to MAX of them (Identity Name, ResourceId) */
static BOOL id_chars(struct appxpkg_string s, DWORD min, DWORD max)
{
    DWORD i;

    if (s.len < min || s.len > max) return FALSE;
    for (i = 0; i < s.len; i++)
    {
        char c = s.text[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return FALSE;
    }
    return TRUE;
}

/* four numbers 0-65535 separated by '.', without signs or leading zeros */
static BOOL parse_version(struct appxpkg_string s, WORD out[4])
{
    DWORD i = 0, part;

    for (part = 0; part < 4; part++)
    {
        DWORD v = 0, digits = 0;

        if (part && (i == s.len || s.text[i++] != '.')) return FALSE;
        while (i < s.len && s.text[i] >= '0' && s.text[i] <= '9')
        {
            if (digits && !v) return FALSE;     /* a leading zero */
            v = v * 10 + (s.text[i++] - '0');
            if (++digits > 5 || v > 0xffff) return FALSE;
        }
        if (!digits) return FALSE;
        out[part] = (WORD)v;
    }
    return i == s.len;
}

static int compare_versions(const WORD a[4], const WORD b[4])
{
    int i;

    for (i = 0; i < 4; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

/* A name that registration makes a registry key of (a file type, the name of a file type association): no
 * character below U+0020 and none that separates keys or that a file name cannot hold (\ / : * ? " < > |) */
static BOOL key_name_ok(struct appxpkg_string s)
{
    DWORD i;

    for (i = 0; i < s.len; i++)
        if ((BYTE)s.text[i] < 0x20 || strchr("\\/:*?\"<>|", s.text[i])) return FALSE;
    return TRUE;
}

/* a name of the manifest (UTF-8) through the path rules; LEN at most APPXPKG_MAX_PATH * 3 bytes */
static DWORD manifest_path(struct appxpkg_string s, WCHAR *out, DWORD *out_len)
{
    DWORD i = 0, o = 0;

    if (s.len > APPXPKG_MAX_PATH * 3) return APPXPKG_E_PATH_LENGTH;
    while (i < s.len)
    {
        BYTE b = s.text[i];
        ULONG c;
        DWORD n, k;

        /* the reader checked the UTF-8 */
        if (b < 0x80) { c = b; n = 0; }
        else if ((b & 0xe0) == 0xc0) { c = b & 0x1f; n = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; n = 2; }
        else { c = b & 0x07; n = 3; }
        for (k = 1; k <= n && i + k < s.len; k++) c = (c << 6) | (s.text[i + k] & 0x3f);
        i += n + 1;
        if (c < 0x10000) out[o++] = (WCHAR)c;
        else
        {
            c -= 0x10000;
            out[o++] = (WCHAR)(0xd800 | (c >> 10));
            out[o++] = (WCHAR)(0xdc00 | (c & 0x3ff));
        }
    }
    out[o] = 0;
    *out_len = o;
    return appxpkg_check_path(out, o);
}

static BOOL ends_with_exe(struct appxpkg_string s)
{
    return s.len > 4 && s.text[s.len - 4] == '.' && appxpkg_fold(s.text[s.len - 3]) == 'e' &&
           appxpkg_fold(s.text[s.len - 2]) == 'x' && appxpkg_fold(s.text[s.len - 1]) == 'e';
}

/* The URI schemes of the system: those the tree registers itself (hivesft.inf: ftp, gopher, http, https,
 * ms-settings; ieframe.rgs: mailto), those its URL monikers handle (file, res, about, javascript, vbscript, mk, its,
 * ms-its, mhtml), and the other schemes of the system and of packaged applications themselves. Ours, not a copy of
 * a list of Windows. */
static const char *const reserved_schemes[] =
{
    "about", "file", "ftp", "gopher", "http", "https", "its", "javascript", "ldap", "mailto", "mhtml", "mk",
    "ms-appdata", "ms-appx", "ms-appx-web", "ms-its", "ms-resource", "ms-settings", "ms-windows-store", "news",
    "nntp", "res", "search-ms", "shell", "snews", "telnet", "vbscript"
};

/* A URI scheme (RFC 3986: a letter, then letters, digits, '+', '-', '.'), 2 to 39 characters; made lower case */
static DWORD check_protocol(char *name, DWORD len)
{
    DWORD i;

    if (len < 2 || len > 39) return APPXPKG_E_MANIFEST_PROTOCOL;
    for (i = 0; i < len; i++)
    {
        char c = name[i];

        if (c >= 'A' && c <= 'Z') name[i] = c = c - 'A' + 'a';
        if (!((c >= 'a' && c <= 'z') || (i && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))))
            return APPXPKG_E_MANIFEST_PROTOCOL;
    }
    for (i = 0; i < sizeof(reserved_schemes) / sizeof(reserved_schemes[0]); i++)
        if (is(name, len, reserved_schemes[i])) return APPXPKG_E_MANIFEST_PROTOCOL_RESERVED;
    return APPXPKG_OK;
}

static BOOL add_extension(struct manifest_state *s, DWORD kind, struct appxpkg_string category,
                          struct appxpkg_string name)
{
    struct appxpkg_manifest *m = s->out;
    struct appxpkg_extension *e;

    if (m->extension_count == APPXPKG_MAX_EXTENSIONS) return manifest_fail(s, APPXPKG_E_MANIFEST_LIMIT);
    if (!table_grow((void **)&m->extensions, &s->extensions_cap, m->extension_count + 1, sizeof(*m->extensions)))
        return manifest_fail(s, APPXPKG_E_NO_MEMORY);
    e = &m->extensions[m->extension_count++];
    e->application = m->application_count - 1;
    e->kind = kind;
    e->category = category;
    e->name = name;
    return TRUE;
}

/* Identity: Name, Publisher, Version, ProcessorArchitecture, ResourceId */
static BOOL manifest_identity(struct manifest_state *s, const struct xml_attr *attrs, DWORD count)
{
    static const char *const archs[] = { "neutral", "x86", "x64" };
    struct appxpkg_manifest *m = s->out;
    const struct xml_attr *a;
    DWORD i;

    if (s->seen_identity) return manifest_fail(s, APPXPKG_E_MANIFEST_IDENTITY);
    s->seen_identity = TRUE;
    m->name = string_of(attr(attrs, count, NULL, "Name"));
    m->publisher = string_of(attr(attrs, count, NULL, "Publisher"));
    if (!id_chars(m->name, 3, 50) || !m->publisher.len || utf8_chars(m->publisher.text, m->publisher.len) > 8192 ||
        !parse_version(string_of(attr(attrs, count, NULL, "Version")), m->version))
        return manifest_fail(s, APPXPKG_E_MANIFEST_IDENTITY);
    if ((a = attr(attrs, count, NULL, "ResourceId")))
    {
        m->resource_id = string_of(a);
        if (!id_chars(m->resource_id, 1, 30)) return manifest_fail(s, APPXPKG_E_MANIFEST_IDENTITY);
    }
    m->architecture = APPXPKG_ARCH_NEUTRAL;
    if ((a = attr(attrs, count, NULL, "ProcessorArchitecture")))
    {
        for (i = 0; i < sizeof(archs) / sizeof(archs[0]); i++)
            if (is(a->value, a->value_len, archs[i])) break;
        if (i < sizeof(archs) / sizeof(archs[0])) m->architecture = i;
        else if (is(a->value, a->value_len, "arm") || is(a->value, a->value_len, "arm64") ||
                 is(a->value, a->value_len, "x86a64"))
            return manifest_fail(s, APPXPKG_E_MANIFEST_ARCHITECTURE);
        else return manifest_fail(s, APPXPKG_E_MANIFEST_IDENTITY);
    }
    return TRUE;
}

/* TargetDeviceFamily: one for the desktop whose MinVersion this system meets */
static BOOL manifest_family(struct manifest_state *s, const struct xml_attr *attrs, DWORD count)
{
    const struct xml_attr *name = attr(attrs, count, NULL, "Name");
    WORD min[4], max[4];

    if (!name || !parse_version(string_of(attr(attrs, count, NULL, "MinVersion")), min) ||
        !parse_version(string_of(attr(attrs, count, NULL, "MaxVersionTested")), max))
        return manifest_fail(s, APPXPKG_E_MANIFEST_DEVICE_FAMILY);
    if (!is(name->value, name->value_len, "Windows.Desktop") && !is(name->value, name->value_len, "Windows.Universal"))
        return TRUE;
    if (compare_versions(min, s->system_version) > 0)
    {
        s->family_too_new = TRUE;
        return TRUE;
    }
    if (!s->family_ok || compare_versions(min, s->out->min_version) < 0) memcpy(s->out->min_version, min, sizeof(min));
    s->family_ok = TRUE;
    return TRUE;
}

/* Application: a full-trust desktop application with an Executable of the package */
static BOOL manifest_application(struct manifest_state *s, const struct xml_attr *attrs, DWORD count)
{
    struct appxpkg_manifest *m = s->out;
    struct appxpkg_application *app;
    const struct xml_attr *entry = attr(attrs, count, NULL, "EntryPoint");
    const struct xml_attr *behavior = attr(attrs, count, uap10_ns, "RuntimeBehavior");
    const struct xml_attr *trust = attr(attrs, count, uap10_ns, "TrustLevel");
    WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
    DWORD i, k, path_len, status;
    BOOL full_trust;

    if (m->application_count == APPXPKG_MAX_APPLICATIONS) return manifest_fail(s, APPXPKG_E_MANIFEST_LIMIT);
    if (!table_grow((void **)&m->applications, &s->applications_cap, m->application_count + 1,
                    sizeof(*m->applications)))
        return manifest_fail(s, APPXPKG_E_NO_MEMORY);
    app = &m->applications[m->application_count++];
    memset(app, 0, sizeof(*app));
    app->id = string_of(attr(attrs, count, NULL, "Id"));
    app->executable = string_of(attr(attrs, count, NULL, "Executable"));

    /* Id: dot-separated parts of a letter and letters or digits, at most 64 characters, unique without case */
    if (!app->id.len || app->id.len > 64) return manifest_fail(s, APPXPKG_E_MANIFEST_APPLICATION);
    for (i = 0; i < app->id.len; i++)
    {
        char c = app->id.text[i];
        BOOL start = !i || app->id.text[i - 1] == '.';

        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) continue;
        if (!start && ((c >= '0' && c <= '9') || (c == '.' && i + 1 < app->id.len))) continue;
        return manifest_fail(s, APPXPKG_E_MANIFEST_APPLICATION);
    }
    for (k = 0; k + 1 < m->application_count; k++)
    {
        const struct appxpkg_string *o = &m->applications[k].id;

        for (i = 0; i < o->len && o->len == app->id.len &&
                    appxpkg_fold(o->text[i]) == appxpkg_fold(app->id.text[i]); i++) ;
        if (o->len == app->id.len && i == o->len) return manifest_fail(s, APPXPKG_E_MANIFEST_APPLICATION);
    }

    /* the kind of application: Windows.FullTrustApplication, or a desktop runtime behaviour, at medium integrity */
    if (attr(attrs, count, NULL, "StartPage")) return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
    full_trust = entry ? is(entry->value, entry->value_len, "Windows.FullTrustApplication") : FALSE;
    if (entry && !full_trust) return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
    if (behavior)
    {
        if (!is(behavior->value, behavior->value_len, "packagedClassicApp") &&
            !is(behavior->value, behavior->value_len, "win32App"))
            return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
        full_trust = TRUE;
    }
    if (!full_trust) return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
    if (trust && !is(trust->value, trust->value_len, "mediumIL")) return manifest_fail(s, APPXPKG_E_MANIFEST_APPCONTAINER);
    s->full_trust_app = TRUE;

    /* the Executable: a file of the package, an .exe */
    if (!app->executable.len) return manifest_fail(s, APPXPKG_E_MANIFEST_APPLICATION);
    if ((status = manifest_path(app->executable, path, &path_len)) || !ends_with_exe(app->executable))
        return manifest_fail(s, APPXPKG_E_MANIFEST_EXECUTABLE);
    if (s->table && !(app->file = appxpkg_find_file(s->table, path, path_len)))
        return manifest_fail(s, APPXPKG_E_MANIFEST_EXECUTABLE_MISSING);
    return TRUE;
}

static BOOL manifest_logo(struct manifest_state *s, const struct xml_attr *a)
{
    WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
    DWORD len;

    if (a && manifest_path(string_of(a), path, &len)) return manifest_fail(s, APPXPKG_E_MANIFEST_LOGO);
    return TRUE;
}

static BOOL manifest_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local,
                           DWORD local_len, const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    struct manifest_state *s = context;
    struct appxpkg_manifest *m = s->out;
    BOOL core = in_ns(uri, uri_len, foundation_ns), family = core || in_family(uri, uri_len);
    int parent = depth ? s->kind[depth - 1] : -1;
    BYTE kind = K_OTHER;
    DWORD sub = 0;
    const struct xml_attr *a;

    /* a property and a file type are text: an element inside one would hide its text from the value read here */
    if (parent == K_PROPERTY) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
    if (parent == K_FILE_TYPE) return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
    if (!depth)
    {
        if (!core || !is(local, local_len, "Package")) return manifest_fail(s, APPXPKG_E_MANIFEST_ROOT);
        kind = K_PACKAGE;
    }
    else switch (parent)
    {
    case K_PACKAGE:
        if (!core) break;
        if (is(local, local_len, "Identity"))
        {
            if (!manifest_identity(s, attrs, count)) return FALSE;
            kind = K_IDENTITY;
        }
        else if (is(local, local_len, "Properties"))
        {
            if (s->seen_properties) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
            s->seen_properties = TRUE;
            kind = K_PROPERTIES;
        }
        else if (is(local, local_len, "Dependencies"))
        {
            if (s->seen_dependencies) return manifest_fail(s, APPXPKG_E_MANIFEST_DEPENDENCY);
            s->seen_dependencies = TRUE;
            kind = K_DEPENDENCIES;
        }
        else if (is(local, local_len, "Capabilities")) kind = K_CAPABILITIES;
        else if (is(local, local_len, "Applications"))
        {
            if (s->seen_applications) return manifest_fail(s, APPXPKG_E_MANIFEST_APPLICATION);
            s->seen_applications = TRUE;
            kind = K_APPLICATIONS;
        }
        break;
    case K_PROPERTIES:
    {
        static const char *const names[P_COUNT] = { "DisplayName", "PublisherDisplayName", "Logo", "Framework",
                                                    "ResourcePackage" };
        if (!core) break;
        for (sub = 0; sub < P_COUNT; sub++)
            if (is(local, local_len, names[sub])) break;
        if (sub == P_COUNT) break;
        if (s->property_seen[sub]) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
        s->property_seen[sub] = TRUE;
        s->text_start = s->text_len;
        kind = K_PROPERTY;
        break;
    }
    case K_DEPENDENCIES:
        /* the target device families; any dependency on another package (or a driver, a host runtime, a main
         * package) is one this system cannot meet */
        if (core && is(local, local_len, "TargetDeviceFamily"))
        {
            if (!manifest_family(s, attrs, count)) return FALSE;
            break;
        }
        return manifest_fail(s, APPXPKG_E_MANIFEST_DEPENDENCY);
    case K_CAPABILITIES:
        if (++m->capabilities > APPXPKG_MAX_CAPABILITIES) return manifest_fail(s, APPXPKG_E_MANIFEST_LIMIT);
        if (in_ns(uri, uri_len, rescap_ns) && is(local, local_len, "Capability") &&
            (a = attr(attrs, count, NULL, "Name")) && is(a->value, a->value_len, "runFullTrust"))
            m->full_trust_capability = TRUE;
        break;
    case K_APPLICATIONS:
        if (!core || !is(local, local_len, "Application")) break;
        if (!manifest_application(s, attrs, count)) return FALSE;
        kind = K_APPLICATION;
        break;
    case K_APPLICATION:
        if (family && is(local, local_len, "VisualElements"))
        {
            m->applications[m->application_count - 1].display_name = string_of(attr(attrs, count, NULL, "DisplayName"));
            if (utf8_chars(m->applications[m->application_count - 1].display_name.text,
                           m->applications[m->application_count - 1].display_name.len) > 256)
                return manifest_fail(s, APPXPKG_E_MANIFEST_LIMIT);
            if (!manifest_logo(s, attr(attrs, count, NULL, "Square150x150Logo")) ||
                !manifest_logo(s, attr(attrs, count, NULL, "Square44x44Logo")))
                return FALSE;
        }
        else if (core && is(local, local_len, "Extensions")) kind = K_APP_EXTENSIONS;
        break;
    case K_APP_EXTENSIONS:
    {
        struct appxpkg_string category, none = { NULL, 0 };

        if (!family || !is(local, local_len, "Extension")) break;
        if (!(a = attr(attrs, count, NULL, "Category"))) return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
        category = string_of(a);
        if (is(a->value, a->value_len, "windows.protocol")) sub = APPXPKG_EXTENSION_PROTOCOL;
        else if (is(a->value, a->value_len, "windows.appExecutionAlias")) sub = APPXPKG_EXTENSION_ALIAS;
        else if (is(a->value, a->value_len, "windows.fileTypeAssociation")) sub = APPXPKG_EXTENSION_FILE_TYPES;
        else if (!add_extension(s, APPXPKG_EXTENSION_OTHER, category, none)) return FALSE;
        kind = K_EXTENSION;
        break;
    }
    case K_EXTENSION:
    {
        struct appxpkg_string category = { "", 0 };
        DWORD status;

        if (!family) break;
        if (s->sub[depth - 1] == APPXPKG_EXTENSION_PROTOCOL && is(local, local_len, "Protocol"))
        {
            if (!(a = attr(attrs, count, NULL, "Name"))) return manifest_fail(s, APPXPKG_E_MANIFEST_PROTOCOL);
            if ((status = check_protocol(a->value, a->value_len))) return manifest_fail(s, status);
            if (!add_extension(s, APPXPKG_EXTENSION_PROTOCOL, category, string_of(a))) return FALSE;
        }
        else if (s->sub[depth - 1] == APPXPKG_EXTENSION_ALIAS && is(local, local_len, "AppExecutionAlias"))
            kind = K_ALIASES;
        else if (s->sub[depth - 1] == APPXPKG_EXTENSION_FILE_TYPES && is(local, local_len, "FileTypeAssociation"))
        {
            if (!(a = attr(attrs, count, NULL, "Name")) || !a->value_len || a->value_len > 100 ||
                !key_name_ok(string_of(a)))
                return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
            s->file_types = s->out->extension_count;
            if (!add_extension(s, APPXPKG_EXTENSION_FILE_TYPES, category, string_of(a))) return FALSE;
            kind = K_FILE_TYPES;
        }
        break;
    }
    case K_ALIASES:
        if (family && is(local, local_len, "ExecutionAlias"))
        {
            struct appxpkg_string category = { "", 0 }, alias;
            WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
            DWORD path_len, i;

            alias = string_of(attr(attrs, count, NULL, "Alias"));
            if (!alias.len || manifest_path(alias, path, &path_len) || !ends_with_exe(alias))
                return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
            for (i = 0; i < path_len; i++)
                if (path[i] == '\\') return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
            if (!add_extension(s, APPXPKG_EXTENSION_ALIAS, category, alias)) return FALSE;
        }
        break;
    case K_FILE_TYPES:
        if (family && is(local, local_len, "SupportedFileTypes")) kind = K_SUPPORTED_TYPES;
        break;
    case K_SUPPORTED_TYPES:
        if (family && is(local, local_len, "FileType"))
        {
            s->text_start = s->text_len;
            kind = K_FILE_TYPE;
        }
        break;
    }
    s->kind[depth] = kind;
    s->sub[depth] = sub;
    return TRUE;
}

static BOOL manifest_text(void *context, int depth, const char *text, DWORD len)
{
    struct manifest_state *s = context;

    if (s->kind[depth] != K_PROPERTY && s->kind[depth] != K_FILE_TYPE) return TRUE;
    memcpy(s->out->text + s->text_len, text, len);
    s->text_len += len;
    return TRUE;
}

/* xs:boolean, with the white space collapsed */
static BOOL parse_boolean(struct appxpkg_string s, BOOL *value)
{
    while (s.len && xml_space(*s.text)) s.text++, s.len--;
    while (s.len && xml_space(s.text[s.len - 1])) s.len--;
    if (is(s.text, s.len, "true") || is(s.text, s.len, "1")) *value = TRUE;
    else if (is(s.text, s.len, "false") || is(s.text, s.len, "0")) *value = FALSE;
    else return FALSE;
    return TRUE;
}

static BOOL manifest_end(void *context, int depth)
{
    struct manifest_state *s = context;
    struct appxpkg_manifest *m = s->out;
    struct appxpkg_string text = { m->text + s->text_start, s->text_len - s->text_start };
    BOOL flag;

    switch (s->kind[depth])
    {
    case K_PROPERTY:
        /* the text of a property, without the white space around it */
        while (text.len && xml_space(*text.text)) text.text++, text.len--;
        while (text.len && xml_space(text.text[text.len - 1])) text.len--;
        s->property[s->sub[depth]] = text;
        switch (s->sub[depth])
        {
        case P_FRAMEWORK:
            if (!parse_boolean(text, &flag)) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
            if (flag) return manifest_fail(s, APPXPKG_E_MANIFEST_FRAMEWORK);
            break;
        case P_RESOURCE_PACKAGE:
            if (!parse_boolean(text, &flag)) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
            if (flag) return manifest_fail(s, APPXPKG_E_MANIFEST_RESOURCE_PACKAGE);
            break;
        case P_LOGO:
        {
            WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
            DWORD len;

            if (!text.len || manifest_path(text, path, &len)) return manifest_fail(s, APPXPKG_E_MANIFEST_LOGO);
            break;
        }
        default:
            if (!text.len || utf8_chars(text.text, text.len) > 256) return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
            break;
        }
        break;
    case K_FILE_TYPE:
        while (text.len && xml_space(*text.text)) text.text++, text.len--;
        while (text.len && xml_space(text.text[text.len - 1])) text.len--;
        if (text.len < 2 || text.len > 64 || text.text[0] != '.' || !key_name_ok(text))
            return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
        {
            struct appxpkg_string category = { "", 0 };

            if (!add_extension(s, APPXPKG_EXTENSION_FILE_TYPE, category, text)) return FALSE;
        }
        break;
    case K_PACKAGE:
        /* the whole manifest has been read */
        if (!s->seen_identity) return manifest_fail(s, APPXPKG_E_MANIFEST_IDENTITY);
        if (!s->seen_properties || !s->property_seen[P_DISPLAY_NAME] || !s->property_seen[P_PUBLISHER_DISPLAY_NAME] ||
            !s->property_seen[P_LOGO])
            return manifest_fail(s, APPXPKG_E_MANIFEST_PROPERTIES);
        if (!s->family_ok)
            return manifest_fail(s, s->family_too_new ? APPXPKG_E_MANIFEST_MIN_VERSION : APPXPKG_E_MANIFEST_DEVICE_FAMILY);
        if (s->full_trust_app && !m->full_trust_capability) return manifest_fail(s, APPXPKG_E_MANIFEST_FULL_TRUST);
        m->display_name = s->property[P_DISPLAY_NAME];
        m->publisher_display_name = s->property[P_PUBLISHER_DISPLAY_NAME];
        m->logo = s->property[P_LOGO];
        break;
    }
    return TRUE;
}

void appxpkg_free_manifest(struct appxpkg_manifest *manifest)
{
    free(manifest->applications);
    free(manifest->extensions);
    free(manifest->text);
    free(manifest->data);
    memset(manifest, 0, sizeof(*manifest));
}

DWORD appxpkg_parse_manifest(char *data, DWORD len, const struct appxpkg_table *table, const WORD system_version[4],
                             struct appxpkg_manifest *manifest)
{
    static const struct xml_handler handler = { XML_DEPTH_CAP, XML_ATTRIBUTES_CAP, manifest_start, manifest_end,
                                                manifest_text };
    struct manifest_work
    {
        struct xml_level levels[XML_DEPTH_CAP];
        struct xml_attr attrs[XML_ATTRIBUTES_CAP];
        struct xml_ns ns[MANIFEST_XML_NS];
    } *mw;
    struct xml_work w;
    struct manifest_state s;

    memset(manifest, 0, sizeof(*manifest));
    if (len > APPXPKG_MAX_MANIFEST_SIZE || memchr(data, 0, len)) return APPXPKG_E_MANIFEST_XML;
    memset(&s, 0, sizeof(s));
    s.out = manifest;
    s.table = table;
    s.system_version = system_version;
    if (!(manifest->text = malloc(len + 1))) return APPXPKG_E_NO_MEMORY;
    if (!(mw = malloc(sizeof(*mw))))
    {
        appxpkg_free_manifest(manifest);
        return APPXPKG_E_NO_MEMORY;
    }
    w.levels = mw->levels;
    w.attrs = mw->attrs;
    w.ns = mw->ns;
    w.max_ns = MANIFEST_XML_NS;
    if (!xml_walk(&handler, &w, &s, data, len) && !s.status) s.status = APPXPKG_E_MANIFEST_XML;
    free(mw);
    if (s.status) appxpkg_free_manifest(manifest);
    return s.status;
}

DWORD appxpkg_read_manifest(const struct package *pkg, const struct appxpkg_table *table, const WORD system_version[4],
                            struct appxpkg_manifest *manifest)
{
    const struct entry *e;
    struct buffer_sink buf = { NULL, 0, 0 };
    DWORD status;

    memset(manifest, 0, sizeof(*manifest));
    if (pkg->manifest < 0 || pkg->bundle_manifest >= 0) return APPXPKG_E_CONTAINER;
    e = &pkg->entries[pkg->manifest];
    if (e->usize > APPXPKG_MAX_MANIFEST_SIZE) return APPXPKG_E_MANIFEST_XML;
    buf.cap = (DWORD)e->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1))) return APPXPKG_E_NO_MEMORY;
    if (!appxpkg_read_part(pkg, e, APPXPKG_MAX_MANIFEST_SIZE, buffer_sink, &buf) || buf.len != buf.cap)
    {
        free(buf.data);
        return GetLastError() == ERROR_OUTOFMEMORY ? APPXPKG_E_NO_MEMORY : APPXPKG_E_CONTAINER;
    }
    status = appxpkg_parse_manifest((char *)buf.data, buf.len, table, system_version, manifest);
    if (status) free(buf.data);
    else manifest->data = (char *)buf.data;
    return status;
}
