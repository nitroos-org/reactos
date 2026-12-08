/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Subject interface package for app packages and bundles (.appx, .msix, .appxbundle, .msixbundle)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An app package is a zip file. Its signature is the part AppxSignature.p7x: the four bytes "PKCX" and a PKCS #7
 * signed message whose content is an SpcIndirectDataContent. The digest in it is not one hash but the four bytes
 * "APPX" followed by four or five tagged hashes:
 *   AXPC  the local file records of every part except the signature (the package as it was before signing),
 *   AXCD  the central directory without the signature's entry, and the end records rewritten to match it,
 *   AXCT  [Content_Types].xml, inflated,
 *   AXBM  AppxBlockMap.xml, inflated,
 *   AXCI  AppxMetadata/CodeIntegrity.cat, inflated, if the package has one.
 * Every hash uses the digest algorithm of the indirect data. The block map holds a hash of every block of every
 * payload file; checking the files against it is the job of the deployment, which extracts them. Here AXPC already
 * covers every byte of every file record.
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
#include "mssip.h"
#include "zlib.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxsip);

#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST _HRESULT_TYPEDEF_(0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE _HRESULT_TYPEDEF_(0x800B0100L)
#endif

#define SPC_SIPINFO_OBJID "1.3.6.1.4.1.311.2.1.30"

/* limits on what is read into memory */
#define MAX_DIRECTORY_SIZE  (64 * 1024 * 1024)
#define MAX_ENTRIES         (1024 * 1024)
#define MAX_SIGNATURE_SIZE  (4 * 1024 * 1024)
#define MAX_PART_SIZE       ((ULONGLONG)256 * 1024 * 1024)
#define MAX_END_EXTRA       65536
#define MAX_HASH            64
#define CHUNK               (64 * 1024)

#define LOCAL_HEADER_SIZE   30
#define DIR_HEADER_SIZE     46
#define END_SIZE            22
#define END64_SIZE          56
#define LOCATOR_SIZE        20

static const GUID package_subject = {0x0ac5df4b, 0xce07, 0x4de2, {0xb7, 0x6e, 0x23, 0xc8, 0x39, 0xa0, 0x9f, 0xd1}};
static const GUID bundle_subject = {0x0f5f58b3, 0xaade, 0x4b9a, {0xa4, 0x34, 0x95, 0x74, 0x2d, 0x92, 0xec, 0xeb}};

static const char signature_name[] = "AppxSignature.p7x";
static const char content_types_name[] = "[Content_Types].xml";
static const char block_map_name[] = "AppxBlockMap.xml";
static const char code_integrity_name[] = "AppxMetadata/CodeIntegrity.cat";
static const char bundle_manifest_name[] = "AppxMetadata/AppxBundleManifest.xml";
static const char manifest_name[] = "AppxManifest.xml";

enum digest_tag { TAG_AXPC, TAG_AXCD, TAG_AXCT, TAG_AXBM, TAG_AXCI, TAG_COUNT };
static const char tag_text[TAG_COUNT][4] = { {'A','X','P','C'}, {'A','X','C','D'}, {'A','X','C','T'}, {'A','X','B','M'},
                                             {'A','X','C','I'} };

struct source
{
    HANDLE file;
    const BYTE *mem;
    ULONGLONG size;
};

struct entry
{
    const char *name;   /* inside the directory copy, not terminated */
    DWORD name_len;
    WORD flags;
    WORD method;
    DWORD crc;
    ULONGLONG csize;
    ULONGLONG usize;
    ULONGLONG offset;   /* of the local header */
    ULONGLONG data;     /* of the data, after the layout check */
    DWORD dir_pos;      /* of the directory entry */
};

struct package
{
    struct source src;
    BYTE *dir;
    DWORD dir_size;
    ULONGLONG dir_offset;
    struct entry *entries;
    DWORD count;
    /* end records */
    BOOL zip64;
    WORD end64_made, end64_needed;
    BYTE *end64_extra;
    DWORD end64_extra_len;
    DWORD locator_disk, locator_disks;
    BOOL count_marker, size_marker, offset_marker;
    BYTE *comment;
    WORD comment_len;
    BOOL trailing;      /* bytes follow the end record */
    /* parts */
    int signature, content_types, block_map, code_integrity, bundle_manifest, manifest;
    /* the block map's hash method: the digest algorithm of the package */
    ALG_ID map_alg;
    DWORD map_hash_len;
};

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

static BYTE *put16(BYTE *p, WORD v)
{
    p[0] = v & 0xff;
    p[1] = v >> 8;
    return p + 2;
}

static BYTE *put32(BYTE *p, DWORD v)
{
    p = put16(p, v & 0xffff);
    return put16(p, v >> 16);
}

static BYTE *put64(BYTE *p, ULONGLONG v)
{
    p = put32(p, (DWORD)v);
    return put32(p, (DWORD)(v >> 32));
}

static BOOL bad_format(void)
{
    SetLastError(ERROR_BAD_FORMAT);
    return FALSE;
}

static BOOL read_at(const struct source *src, ULONGLONG offset, void *buffer, DWORD len)
{
    BYTE *p = buffer;
    LARGE_INTEGER pos;

    if (offset > src->size || len > src->size - offset) return bad_format();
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
        if (!got) return bad_format();
        p += got;
        len -= got;
    }
    return TRUE;
}

static BOOL source_from_info(SIP_SUBJECTINFO *info, struct source *src, HANDLE *opened, BOOL write)
{
    LARGE_INTEGER size;

    memset(src, 0, sizeof(*src));
    *opened = INVALID_HANDLE_VALUE;
    if (info->dwUnionChoice == MSSIP_ADDINFO_BLOB && info->psBlob && info->psBlob->pbMemObject)
    {
        if (write)
        {
            SetLastError(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
        src->mem = info->psBlob->pbMemObject;
        src->size = info->psBlob->cbMemObject;
        return TRUE;
    }
    src->file = info->hFile;
    if (!src->file || src->file == INVALID_HANDLE_VALUE)
    {
        if (!info->pwsFileName)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        src->file = CreateFileW(info->pwsFileName, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                                write ? 0 : FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (src->file == INVALID_HANDLE_VALUE) return FALSE;
        *opened = src->file;
    }
    if (!GetFileSizeEx(src->file, &size) || size.QuadPart < 0)
    {
        if (*opened != INVALID_HANDLE_VALUE) CloseHandle(*opened);
        *opened = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    src->size = size.QuadPart;
    return TRUE;
}

static void free_package(struct package *pkg)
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

static int fold(BYTE c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static int __cdecl compare_names(const void *a, const void *b)
{
    const struct entry *x = *(const struct entry * const *)a, *y = *(const struct entry * const *)b;
    DWORD i, n = min(x->name_len, y->name_len);

    for (i = 0; i < n; i++)
    {
        int d = fold(x->name[i]) - fold(y->name[i]);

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
        if (!compare_names(&sorted[i - 1], &sorted[i])) ret = bad_format();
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

    if (size < END_SIZE) return bad_format();
    n = (DWORD)min(size, (ULONGLONG)0xffff + END_SIZE);
    if (!(tail = malloc(n)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (!read_at(&pkg->src, size - n, tail, n))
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
    return bad_format();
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

    pkg->zip64 = end_offset >= LOCATOR_SIZE && read_at(&pkg->src, end_offset - LOCATOR_SIZE, locator, LOCATOR_SIZE) &&
                 !memcmp(locator, "PK\6\7", 4);
    if (pkg->zip64)
    {
        ULONGLONG end64_offset = get64(locator + 8), record;

        pkg->locator_disk = get32(locator + 4);
        pkg->locator_disks = get32(locator + 16);
        if (pkg->locator_disk || pkg->locator_disks > 1) return bad_format();
        if (end64_offset > end_offset - LOCATOR_SIZE || end_offset - LOCATOR_SIZE - end64_offset < END64_SIZE)
            return bad_format();
        if (!read_at(&pkg->src, end64_offset, end64, END64_SIZE)) return FALSE;
        if (memcmp(end64, "PK\6\6", 4)) return bad_format();
        record = get64(end64 + 4);
        /* the record lies directly in front of the locator */
        if (record < END64_SIZE - 12 || record != end_offset - LOCATOR_SIZE - end64_offset - 12) return bad_format();
        pkg->end64_extra_len = (DWORD)min(record - (END64_SIZE - 12), (ULONGLONG)MAX_END_EXTRA + 1);
        if (pkg->end64_extra_len > MAX_END_EXTRA) return bad_format();
        if (pkg->end64_extra_len)
        {
            if (!(pkg->end64_extra = malloc(pkg->end64_extra_len)))
            {
                SetLastError(ERROR_OUTOFMEMORY);
                return FALSE;
            }
            if (!read_at(&pkg->src, end64_offset + END64_SIZE, pkg->end64_extra, pkg->end64_extra_len)) return FALSE;
        }
        pkg->end64_made = get16(end64 + 12);
        pkg->end64_needed = get16(end64 + 14);
        if (get32(end64 + 16) || get32(end64 + 20)) return bad_format();
        count = get64(end64 + 24);
        if (get64(end64 + 32) != count) return bad_format();
        dir_size = get64(end64 + 40);
        dir_offset = get64(end64 + 48);
        /* the classic record repeats the values or marks them as being in the zip64 record */
        if ((disk && disk != 0xffff) || (dir_disk && dir_disk != 0xffff)) return bad_format();
        pkg->count_marker = total_count == 0xffff;
        if ((!pkg->count_marker && total_count != count) || disk_count != total_count) return bad_format();
        pkg->size_marker = dir_size32 == 0xffffffff;
        if (!pkg->size_marker && dir_size32 != dir_size) return bad_format();
        pkg->offset_marker = dir_offset32 == 0xffffffff;
        if (!pkg->offset_marker && dir_offset32 != dir_offset) return bad_format();
        dir_end = end64_offset;
    }
    else
    {
        if (disk || dir_disk || disk_count != total_count) return bad_format();
        count = total_count;
        dir_size = dir_size32;
        dir_offset = dir_offset32;
        dir_end = end_offset;
    }

    if (dir_offset > dir_end || dir_size != dir_end - dir_offset) return bad_format();
    if (dir_size > MAX_DIRECTORY_SIZE || count > MAX_ENTRIES || count * DIR_HEADER_SIZE > dir_size) return bad_format();
    pkg->dir_offset = dir_offset;
    pkg->dir_size = (DWORD)dir_size;
    pkg->count = (DWORD)count;
    if (!(pkg->dir = malloc(pkg->dir_size ? pkg->dir_size : 1)) ||
        !(pkg->entries = calloc(pkg->count ? pkg->count : 1, sizeof(*pkg->entries))))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    return read_at(&pkg->src, dir_offset, pkg->dir, pkg->dir_size);
}

/* The zip64 extra field gives, in this order, the values marked as too large in the fixed part. */
static BOOL read_zip64_extra(struct entry *e, const BYTE *extra, DWORD len, BOOL want_disk)
{
    BOOL want_usize = e->usize == 0xffffffff, want_csize = e->csize == 0xffffffff, want_offset = e->offset == 0xffffffff;

    while (len)
    {
        WORD id, size;
        const BYTE *p;

        if (len < 4) return bad_format();
        id = get16(extra);
        size = get16(extra + 2);
        if (size > len - 4) return bad_format();
        p = extra + 4;
        if (id == 1)
        {
            DWORD need = (want_usize + want_csize + want_offset) * 8 + (want_disk ? 4 : 0);

            if (size < need) return bad_format();
            if (want_usize) { e->usize = get64(p); p += 8; want_usize = FALSE; }
            if (want_csize) { e->csize = get64(p); p += 8; want_csize = FALSE; }
            if (want_offset) { e->offset = get64(p); p += 8; want_offset = FALSE; }
            if (want_disk) { if (get32(p)) return bad_format(); want_disk = FALSE; }
        }
        extra += 4 + size;
        len -= 4 + size;
    }
    return (want_usize || want_csize || want_offset || want_disk) ? bad_format() : TRUE;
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

        if (pkg->dir_size - pos < DIR_HEADER_SIZE || memcmp(p, "PK\1\2", 4)) return bad_format();
        name_len = get16(p + 28);
        extra_len = get16(p + 30);
        comment_len = get16(p + 32);
        if (name_len + extra_len + comment_len > pkg->dir_size - pos - DIR_HEADER_SIZE) return bad_format();
        if (!name_len) return bad_format();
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
            if (!e->name[j]) return bad_format();
        if (!read_zip64_extra(e, p + DIR_HEADER_SIZE + name_len, extra_len, disk == 0xffff)) return FALSE;
        if (disk && disk != 0xffff) return bad_format();
        pos += DIR_HEADER_SIZE + name_len + extra_len + comment_len;

        if (name_is(e, signature_name)) pkg->signature = i;
        else if (name_is(e, content_types_name)) pkg->content_types = i;
        else if (name_is(e, block_map_name)) pkg->block_map = i;
        else if (name_is(e, code_integrity_name)) pkg->code_integrity = i;
        else if (name_is(e, bundle_manifest_name)) pkg->bundle_manifest = i;
        else if (name_is(e, manifest_name)) pkg->manifest = i;
    }
    if (pos != pkg->dir_size) return bad_format();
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

        if (e->offset != expected || next < expected) return bad_format();
        if (!read_at(&pkg->src, e->offset, header, LOCAL_HEADER_SIZE)) return FALSE;
        if (memcmp(header, "PK\3\4", 4)) return bad_format();
        if (get16(header + 6) != e->flags || get16(header + 8) != e->method) return bad_format();
        name_len = get16(header + 26);
        extra_len = get16(header + 28);
        if (name_len != e->name_len) return bad_format();
        for (done = 0; done < name_len; done += sizeof(name))
        {
            DWORD n = min(name_len - done, (DWORD)sizeof(name));

            if (!read_at(&pkg->src, e->offset + LOCAL_HEADER_SIZE + done, name, n)) return FALSE;
            if (memcmp(name, e->name + done, n)) return bad_format();
        }
        if (!(e->flags & 8))
        {
            /* without a data descriptor the local header carries the CRC and the sizes (or the zip64 marker) */
            csize = get32(header + 18);
            usize = get32(header + 22);
            if (get32(header + 14) != e->crc) return bad_format();
            if (csize != 0xffffffff && csize != e->csize) return bad_format();
            if (usize != 0xffffffff && usize != e->usize) return bad_format();
        }
        e->data = e->offset + LOCAL_HEADER_SIZE + name_len + extra_len;
        if (e->data > next || e->csize > next - e->data) return bad_format();
        data_end = e->data + e->csize;
        if (e->flags & 8)
        {
            /* the data descriptor fills the space up to the next record: with or without its signature, with
             * 32-bit or 64-bit sizes */
            ULONGLONG len = next - data_end;
            BYTE desc[24];
            const BYTE *p = desc;
            BOOL wide;

            if (len != 12 && len != 16 && len != 20 && len != 24) return bad_format();
            if (!read_at(&pkg->src, data_end, desc, (DWORD)len)) return FALSE;
            if (len == 16 || len == 24)
            {
                if (memcmp(desc, "PK\7\x08", 4)) return bad_format();
                p += 4;
            }
            wide = (len == 20 || len == 24);
            if (get32(p) != e->crc) return bad_format();
            if (wide ? (get64(p + 4) != e->csize || get64(p + 12) != e->usize)
                     : (get32(p + 4) != e->csize || get32(p + 8) != e->usize))
                return bad_format();
        }
        else if (data_end != next) return bad_format();
        expected = next;
    }
    if (expected != pkg->dir_offset) return bad_format();
    if (pkg->signature >= 0 && (DWORD)pkg->signature != pkg->count - 1) return bad_format();
    return TRUE;
}

static BOOL check_block_map(struct package *pkg);

static BOOL open_package(struct package *pkg, const struct source *src)
{
    memset(pkg, 0, sizeof(*pkg));
    pkg->src = *src;
    if (!read_directory(pkg) || !parse_entries(pkg))
    {
        free_package(pkg);
        return FALSE;
    }
    if (pkg->content_types < 0 || pkg->block_map < 0)
    {
        free_package(pkg);
        return bad_format();
    }
    if (!check_layout(pkg) || !check_block_map(pkg))
    {
        free_package(pkg);
        return FALSE;
    }
    return TRUE;
}

static const GUID *package_kind(const struct package *pkg)
{
    return pkg->bundle_manifest >= 0 ? &bundle_subject : &package_subject;
}

/* where the package without its signature ends: the start of the signature's record, or of the directory */
static ULONGLONG unsigned_end(const struct package *pkg)
{
    return pkg->signature >= 0 ? pkg->entries[pkg->signature].offset : pkg->dir_offset;
}

static DWORD unsigned_dir_size(const struct package *pkg)
{
    return pkg->signature >= 0 ? pkg->entries[pkg->signature].dir_pos : pkg->dir_size;
}

/* The end records for a directory of COUNT entries, SIZE bytes, at OFFSET, in the form of the package's own (zip64
 * or not, the same fields marked as being in the zip64 record); both disk numbers of the classic record are 0.
 * Returns the length written, or 0 when a value cannot be written in that form. */
static DWORD build_end_records(const struct package *pkg, ULONGLONG count, ULONGLONG size, ULONGLONG offset, BYTE *out,
                               DWORD out_len)
{
    DWORD need = (pkg->zip64 ? END64_SIZE + pkg->end64_extra_len + LOCATOR_SIZE : 0) + END_SIZE + pkg->comment_len;
    BYTE *p = out;

    if (out_len < need) return 0;
    if (pkg->zip64)
    {
        memcpy(p, "PK\6\6", 4);
        p = put64(p + 4, (ULONGLONG)END64_SIZE - 12 + pkg->end64_extra_len);
        p = put16(p, pkg->end64_made);
        p = put16(p, pkg->end64_needed);
        p = put32(p, 0);
        p = put32(p, 0);
        p = put64(p, count);
        p = put64(p, count);
        p = put64(p, size);
        p = put64(p, offset);
        if (pkg->end64_extra_len) memcpy(p, pkg->end64_extra, pkg->end64_extra_len);
        p += pkg->end64_extra_len;
        memcpy(p, "PK\6\7", 4);
        p = put32(p + 4, pkg->locator_disk);
        p = put64(p, offset + size);
        p = put32(p, pkg->locator_disks);
    }
    if ((!pkg->count_marker && count > 0xfffe) || (!pkg->size_marker && size > 0xfffffffe) ||
        (!pkg->offset_marker && offset > 0xfffffffe))
    {
        if (!pkg->zip64) return 0;
    }
    memcpy(p, "PK\5\6", 4);
    p = put16(p + 4, 0);
    p = put16(p, 0);
    p = put16(p, (pkg->count_marker || count > 0xfffe) ? 0xffff : (WORD)count);
    p = put16(p, (pkg->count_marker || count > 0xfffe) ? 0xffff : (WORD)count);
    p = put32(p, (pkg->size_marker || size > 0xfffffffe) ? 0xffffffff : (DWORD)size);
    p = put32(p, (pkg->offset_marker || offset > 0xfffffffe) ? 0xffffffff : (DWORD)offset);
    p = put16(p, pkg->comment_len);
    if (pkg->comment_len) memcpy(p, pkg->comment, pkg->comment_len);
    p += pkg->comment_len;
    return p - out;
}

static DWORD end_records_size(const struct package *pkg)
{
    return (pkg->zip64 ? END64_SIZE + pkg->end64_extra_len + LOCATOR_SIZE : 0) + END_SIZE + pkg->comment_len;
}

/* Digest algorithms of package signatures: SHA-256, SHA-384, SHA-512. */
static ALG_ID digest_alg(const char *oid, DWORD *len)
{
    ALG_ID alg;

    if (!oid || ((ULONG_PTR)oid >> 16) == 0) return 0;
    alg = CertOIDToAlgId(oid);
    switch (alg)
    {
    case CALG_SHA_256: *len = 32; return alg;
    case CALG_SHA_384: *len = 48; return alg;
    case CALG_SHA_512: *len = 64; return alg;
    default: return 0;
    }
}

struct hasher
{
    HCRYPTPROV prov;
    HCRYPTHASH hash;
};

static BOOL hasher_start(struct hasher *h, ALG_ID alg)
{
    h->prov = 0;
    h->hash = 0;
    if (!CryptAcquireContextW(&h->prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return FALSE;
    if (CryptCreateHash(h->prov, alg, 0, 0, &h->hash)) return TRUE;
    CryptReleaseContext(h->prov, 0);
    h->prov = 0;
    return FALSE;
}

static BOOL hasher_add(struct hasher *h, const BYTE *data, DWORD len)
{
    return !len || CryptHashData(h->hash, data, len, 0);
}

static BOOL hasher_finish(struct hasher *h, BYTE *out, DWORD len)
{
    DWORD got = len;
    BOOL ret = CryptGetHashParam(h->hash, HP_HASHVAL, out, &got, 0) && got == len;

    CryptDestroyHash(h->hash);
    CryptReleaseContext(h->prov, 0);
    h->hash = 0;
    h->prov = 0;
    return ret;
}

static void hasher_abort(struct hasher *h)
{
    if (h->hash) CryptDestroyHash(h->hash);
    if (h->prov) CryptReleaseContext(h->prov, 0);
    h->hash = 0;
    h->prov = 0;
}

static BOOL hash_file_range(const struct package *pkg, struct hasher *h, ULONGLONG offset, ULONGLONG len)
{
    BYTE *buffer = malloc(CHUNK);
    BOOL ret = TRUE;

    if (!buffer)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    while (len && ret)
    {
        DWORD n = (DWORD)min(len, (ULONGLONG)CHUNK);

        ret = read_at(&pkg->src, offset, buffer, n) && hasher_add(h, buffer, n);
        offset += n;
        len -= n;
    }
    free(buffer);
    return ret;
}

/* Reads a part, inflating it if it is deflated, and passes the bytes to SINK. The inflated size must be the
 * directory's and at most LIMIT. */
typedef BOOL (*part_sink)(void *context, const BYTE *data, DWORD len);

static BOOL read_part(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context)
{
    BYTE *in, *out;
    ULONGLONG left, produced = 0;
    z_stream z;
    BOOL ret = FALSE, ended = FALSE;
    int zr;

    if (e->usize > limit || (e->flags & 0x41)) return bad_format(); /* too large, or encrypted */
    if (e->method == 0)
    {
        if (e->csize != e->usize) return bad_format();
    }
    else if (e->method != 8) return bad_format();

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

            ret = read_at(&pkg->src, offset, in, n) && sink(context, in, n);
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

                if (!read_at(&pkg->src, offset, in, n)) goto done;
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
                bad_format();
                goto done;
            }
            if (CHUNK - z.avail_out)
            {
                produced += CHUNK - z.avail_out;
                if (produced > e->usize)
                {
                    bad_format();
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
                bad_format();
                goto done;
            }
        }
    }
    /* the stream ends with the part's data and gives exactly the directory's size */
    if (ended && !z.avail_in && !left && produced == e->usize) ret = TRUE;
    else bad_format();
done:
    inflateEnd(&z);
    free(in);
    free(out);
    return ret;
}

static BOOL hash_sink(void *context, const BYTE *data, DWORD len)
{
    return hasher_add(context, data, len);
}

static BOOL hash_part(const struct package *pkg, int index, ALG_ID alg, BYTE *out, DWORD len)
{
    struct hasher h;

    if (!hasher_start(&h, alg)) return FALSE;
    if (!read_part(pkg, &pkg->entries[index], MAX_PART_SIZE, hash_sink, &h))
    {
        hasher_abort(&h);
        return FALSE;
    }
    return hasher_finish(&h, out, len);
}

/* The digests of the package without its signature. HAVE says which tags were computed. */
static BOOL compute_digests(const struct package *pkg, ALG_ID alg, DWORD len, BYTE digests[TAG_COUNT][MAX_HASH],
                            BOOL have[TAG_COUNT])
{
    struct hasher h;
    BYTE *end;
    DWORD end_len, dir_size = unsigned_dir_size(pkg);
    ULONGLONG count = pkg->signature >= 0 ? pkg->count - 1 : pkg->count;
    BOOL ret;

    memset(have, 0, TAG_COUNT * sizeof(BOOL));

    /* the file records */
    if (!hasher_start(&h, alg)) return FALSE;
    if (!hash_file_range(pkg, &h, 0, unsigned_end(pkg)))
    {
        hasher_abort(&h);
        return FALSE;
    }
    if (!hasher_finish(&h, digests[TAG_AXPC], len)) return FALSE;
    have[TAG_AXPC] = TRUE;

    /* the central directory and the end records as they were before the signature was added */
    if (!(end = malloc(end_records_size(pkg))))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    end_len = build_end_records(pkg, count, dir_size, unsigned_end(pkg), end, end_records_size(pkg));
    if (!end_len)
    {
        free(end);
        return bad_format();
    }
    ret = hasher_start(&h, alg);
    if (ret)
    {
        ret = hasher_add(&h, pkg->dir, dir_size) && hasher_add(&h, end, end_len);
        if (ret) ret = hasher_finish(&h, digests[TAG_AXCD], len);
        else hasher_abort(&h);
    }
    free(end);
    if (!ret) return FALSE;
    have[TAG_AXCD] = TRUE;

    if (!hash_part(pkg, pkg->content_types, alg, digests[TAG_AXCT], len)) return FALSE;
    have[TAG_AXCT] = TRUE;
    if (!hash_part(pkg, pkg->block_map, alg, digests[TAG_AXBM], len)) return FALSE;
    have[TAG_AXBM] = TRUE;
    if (pkg->code_integrity >= 0)
    {
        if (!hash_part(pkg, pkg->code_integrity, alg, digests[TAG_AXCI], len)) return FALSE;
        have[TAG_AXCI] = TRUE;
    }
    return TRUE;
}

static BOOL check_info(SIP_SUBJECTINFO *info)
{
    if (!info || info->cbSize < sizeof(*info))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE;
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
 * no text other than white space. What it takes, a conforming reader takes the same way. */

#define MAX_BLOCK_MAP_SIZE  (16 * 1024 * 1024)
#define BLOCK_SIZE          65536
#define MAX_XML_DEPTH       16
#define MAX_ATTRIBUTES      16

struct xml_attr
{
    const char *name;
    DWORD name_len;
    char *value;
    DWORD value_len;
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

/* Replaces the references in an attribute value by the characters they stand for (in place: never longer) */
static BOOL xml_decode(char *v, DWORD len, DWORD *out_len)
{
    DWORD i = 0, o = 0;

    while (i < len)
    {
        DWORD j, n;
        const char *ent;
        ULONG cp = 0;

        if (v[i] == '<') return FALSE;
        /* white space characters are read as spaces, a line end as one */
        if (v[i] == '\r' || v[i] == '\n' || v[i] == '\t')
        {
            if (v[i] == '\r' && i + 1 < len && v[i + 1] == '\n') i++;
            v[o++] = ' ';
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

    if (len > b->cap - b->len) return bad_format();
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
    if (!hasher_finish(&b->h, digest, b->hash_len)) return FALSE;
    if (b->index >= b->count || memcmp(digest, b->hashes + b->index * b->hash_len, b->hash_len)) return bad_format();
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
            if (!hasher_start(&b->h, b->alg)) return FALSE;
            b->started = TRUE;
        }
        if (!hasher_add(&b->h, data, n)) return FALSE;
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
        if (fold(a[i]) != fold(b[i])) return FALSE;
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

/* Namespace declarations in scope */
struct xml_ns
{
    const char *prefix;
    DWORD prefix_len;
    const char *uri;    /* NULL or empty: no namespace */
    DWORD uri_len;
};

#define MAX_XML_NS ((MAX_XML_DEPTH + 1) * MAX_ATTRIBUTES)

static const char block_map_ns[] = "http://schemas.microsoft.com/appx/2010/blockmap";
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
static BOOL xml_namespaces(const struct xml_attr *attrs, DWORD count, struct xml_ns *ns, DWORD *ns_count)
{
    const char *uri[MAX_ATTRIBUTES];
    DWORD uri_len[MAX_ATTRIBUTES], local[MAX_ATTRIBUTES], i, j;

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
        if (*ns_count == MAX_XML_NS) return FALSE;
        ns[*ns_count].prefix = a->name + prefix_len;
        ns[*ns_count].prefix_len = a->name_len - prefix_len;
        ns[*ns_count].uri = a->value;
        ns[*ns_count].uri_len = a->value_len;
        (*ns_count)++;
    }
    for (i = 0; i < count; i++)
    {
        const struct xml_attr *a = &attrs[i];
        DWORD prefix_len = 0;

        uri[i] = NULL;
        uri_len[i] = 0;
        local[i] = 0;
        if (xml_is_xmlns(a)) continue;
        while (prefix_len < a->name_len && a->name[prefix_len] != ':') prefix_len++;
        if (prefix_len == a->name_len) continue; /* no prefix: no namespace */
        if (!xml_resolve(ns, *ns_count, a->name, prefix_len, &uri[i], &uri_len[i]) || !uri_len[i]) return FALSE;
        local[i] = prefix_len + 1;
        for (j = 0; j < i; j++)
            if (uri[j] && uri_len[j] == uri_len[i] && !memcmp(uri[j], uri[i], uri_len[i]) &&
                a->name_len - local[i] == attrs[j].name_len - local[j] &&
                !memcmp(a->name + local[i], attrs[j].name + local[j], a->name_len - local[i]))
                return FALSE;
    }
    return TRUE;
}

/* Reads the block map in DATA (LEN bytes): UTF-8 XML 1.0 with namespaces; no document type, no CDATA, no text
 * other than white space */
static BOOL parse_block_map(struct map_state *m, char *data, DWORD len)
{
    struct { const char *name; DWORD len; DWORD ns_count; } stack[MAX_XML_DEPTH];
    struct xml_attr attrs[MAX_ATTRIBUTES];
    struct xml_ns ns[MAX_XML_NS];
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
        BOOL empty = FALSE, in_map;

        while (p < end && *p != '<')
            if (!xml_space(*p++)) return FALSE;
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
            if (depth <= 1) m->in_target = FALSE;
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
            if (count == MAX_ATTRIBUTES) return FALSE;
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
            if (!xml_decode(value, p - value, &attrs[count].value_len)) return FALSE;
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
        if (!xml_namespaces(attrs, count, ns, &ns_count)) return FALSE;
        if (!xml_resolve(ns, ns_count, name, prefix_len, &uri, &uri_len)) return FALSE;
        in_map = uri_len == sizeof(block_map_ns) - 1 && !memcmp(uri, block_map_ns, uri_len);
        if (prefix_len) name_len -= prefix_len + 1;
        if (!map_element(m, depth, in_map, name + (prefix_len ? prefix_len + 1 : 0), name_len, attrs, count, empty))
            return FALSE;
        if (prefix_len) name_len += prefix_len + 1;
        if (!depth) root_seen = TRUE;
        if (empty)
        {
            ns_count = mark;
            if (!depth) root_done = TRUE;
            continue;
        }
        if (depth == MAX_XML_DEPTH) return FALSE;
        stack[depth].name = name;
        stack[depth].len = name_len;
        stack[depth].ns_count = mark;
        depth++;
    }
    return root_seen && root_done && !depth;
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
        return bad_format();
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
    if (!read_part(pkg, map, MAX_BLOCK_MAP_SIZE, buffer_sink, &buf)) goto done;
    if (buf.len != buf.cap || memchr(buf.data, 0, buf.len) || !parse_block_map(&m, (char *)buf.data, buf.len) ||
        m.found != 1 || m.blocks != m.blocks_expected)
    {
        bad_format();
        goto done;
    }

    /* the manifest's blocks */
    memset(&b, 0, sizeof(b));
    b.alg = m.alg;
    b.hash_len = m.hash_len;
    b.hashes = m.hashes;
    b.count = m.blocks;
    if (!read_part(pkg, m.target, MAX_PART_SIZE, block_sink, &b) || (b.in_block && !block_end(&b)) ||
        b.index != b.count)
    {
        if (b.started) hasher_abort(&b.h);
        if (GetLastError() != ERROR_OUTOFMEMORY) bad_format();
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

/* Opens the subject of INFO as a package. With WHOLE, the package has to end the file (signing, removing the
 * signature, digests to sign). */
static BOOL open_subject(SIP_SUBJECTINFO *info, struct package *pkg, HANDLE *opened, BOOL write, BOOL whole)
{
    struct source src;

    if (!source_from_info(info, &src, opened, write)) return FALSE;
    if (open_package(pkg, &src))
    {
        if (!whole || !pkg->trailing) return TRUE;
        free_package(pkg);
        bad_format();
    }
    if (*opened != INVALID_HANDLE_VALUE)
    {
        DWORD err = GetLastError();

        CloseHandle(*opened);
        *opened = INVALID_HANDLE_VALUE;
        SetLastError(err);
    }
    return FALSE;
}

static void close_subject(struct package *pkg, HANDLE opened)
{
    free_package(pkg);
    if (opened != INVALID_HANDLE_VALUE) CloseHandle(opened);
}

/* Recognition, after the name:
 * A zip file with a content types part and a block map is a package; with a bundle manifest as well, a bundle.
 * The whole container is checked here, as Windows does: a damaged container or a signature part that is not the
 * last part or does not start with PKCX is not a package (TRUST_E_SUBJECT_FORM_UNKNOWN), not an unsigned one.
 */
struct prefix_sink
{
    BYTE head[4];
    DWORD got;
};

static BOOL prefix_sink(void *context, const BYTE *data, DWORD len)
{
    struct prefix_sink *s = context;
    DWORD n = min(len, (DWORD)sizeof(s->head) - s->got);

    memcpy(s->head + s->got, data, n);
    s->got += n;
    return TRUE;
}

static BOOL check_signature_part(const struct package *pkg)
{
    struct prefix_sink s = { { 0 }, 0 };
    const struct entry *e;

    if (pkg->signature < 0) return TRUE;
    e = &pkg->entries[pkg->signature];
    if (e->usize < 4 || e->usize > MAX_SIGNATURE_SIZE) return bad_format();
    if (!read_part(pkg, e, MAX_SIGNATURE_SIZE, prefix_sink, &s)) return FALSE;
    return (s.got == 4 && !memcmp(s.head, "PKCX", 4)) ? TRUE : bad_format();
}

/* the container check of an open file; the subject it is */
static BOOL check_package_file(HANDLE file, const GUID **kind)
{
    struct package pkg;
    struct source src;
    LARGE_INTEGER size;
    BOOL ret;

    if (!GetFileSizeEx(file, &size) || size.QuadPart < END_SIZE) return FALSE;
    memset(&src, 0, sizeof(src));
    src.file = file;
    src.size = size.QuadPart;
    ret = open_package(&pkg, &src);
    if (ret)
    {
        ret = check_signature_part(&pkg);
        if (ret) *kind = package_kind(&pkg);
        free_package(&pkg);
    }
    return ret;
}

static BOOL ends_with_nocase(const WCHAR *s, size_t len, const char *tail)
{
    size_t n = strlen(tail), i;

    if (len < n) return FALSE;
    s += len - n;
    for (i = 0; i < n; i++)
        if (s[i] > 0x7f || fold((BYTE)s[i]) != fold((BYTE)tail[i])) return FALSE;
    return TRUE;
}

/* The file name decides, as on Windows: .appx and .msix are packages, .appxbundle and .msixbundle bundles, in any
 * case; anything else (another extension, none, a trailing dot or space, a stream name) is not */
static const GUID *kind_from_name(const WCHAR *name)
{
    const WCHAR *last = name, *p;

    if (name[0] && name[1] == ':') last = name + 2;
    for (p = last; *p; p++)
        if (*p == '\\' || *p == '/') last = p + 1;
    for (p = last; *p; p++)
        if (*p == ':') return NULL;
    if (ends_with_nocase(last, p - last, ".appx") || ends_with_nocase(last, p - last, ".msix")) return &package_subject;
    if (ends_with_nocase(last, p - last, ".appxbundle") || ends_with_nocase(last, p - last, ".msixbundle"))
        return &bundle_subject;
    return NULL;
}

/***********************************************************************
 *              AppxSipIsFileSupportedName (APPXSIP.@)
 *
 * Recognition by the file name; then the container behind the name has to be a package (or a bundle, for a bundle
 * name) as above. No file is opened for any other name.
 */
BOOL WINAPI AppxSipIsFileSupportedName(WCHAR *name, GUID *subject)
{
    const GUID *by_name, *by_content = NULL;
    DWORD err = GetLastError();
    HANDLE file;
    BOOL ret;

    TRACE("%s, %p\n", debugstr_w(name), subject);

    if (!name || !subject || !(by_name = kind_from_name(name))) return FALSE;
    file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       0, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        SetLastError(err);
        return FALSE;
    }
    ret = GetFileType(file) == FILE_TYPE_DISK && check_package_file(file, &by_content) && by_content == by_name;
    if (ret) *subject = *by_name;
    CloseHandle(file);
    SetLastError(err);
    return ret;
}

/***********************************************************************
 *              AppxSipGetSignedDataMsg (APPXSIP.@)
 */
struct memory_sink
{
    BYTE *data;
    DWORD len, cap;
};

static BOOL memory_sink(void *context, const BYTE *data, DWORD len)
{
    struct memory_sink *m = context;

    if (len > m->cap - m->len) return bad_format();
    memcpy(m->data + m->len, data, len);
    m->len += len;
    return TRUE;
}

BOOL WINAPI AppxSipGetSignedDataMsg(SIP_SUBJECTINFO *info, DWORD *encoding, DWORD index, DWORD *size, BYTE *buf)
{
    struct package pkg;
    struct memory_sink m = { NULL, 0, 0 };
    HANDLE opened;
    const struct entry *e;
    BOOL ret = FALSE;

    TRACE("%p, %p, %lu, %p, %p\n", info, encoding, index, size, buf);

    if (!check_info(info)) return FALSE;
    if (!size)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (index)
    {
        SetLastError(TRUST_E_NOSIGNATURE);
        return FALSE;
    }
    if (!open_subject(info, &pkg, &opened, FALSE, FALSE)) return FALSE;
    if (pkg.signature < 0)
    {
        close_subject(&pkg, opened);
        SetLastError(TRUST_E_NOSIGNATURE);
        return FALSE;
    }
    e = &pkg.entries[pkg.signature];
    if (e->usize < 4 || e->usize > MAX_SIGNATURE_SIZE)
    {
        close_subject(&pkg, opened);
        return bad_format();
    }
    m.cap = (DWORD)e->usize;
    if (!(m.data = malloc(m.cap)))
    {
        close_subject(&pkg, opened);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (read_part(&pkg, e, MAX_SIGNATURE_SIZE, memory_sink, &m))
    {
        if (m.len != m.cap || memcmp(m.data, "PKCX", 4)) bad_format();
        else
        {
            DWORD len = m.len - 4;

            if (encoding) *encoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
            if (!buf) ret = TRUE;
            else if (*size < len) SetLastError(ERROR_INSUFFICIENT_BUFFER);
            else
            {
                memcpy(buf, m.data + 4, len);
                ret = TRUE;
            }
            *size = len;
        }
    }
    free(m.data);
    close_subject(&pkg, opened);
    return ret;
}

/* Writes the package from the end of its unsigned records on: the signature record (if MSG is given), the directory
 * without the old signature entry plus the new one, and the end records. */
static BOOL write_tail(struct package *pkg, const BYTE *msg, DWORD msg_len)
{
    static const DWORD name_len = sizeof(signature_name) - 1;
    ULONGLONG start = unsigned_end(pkg), dir_offset, count = pkg->signature >= 0 ? pkg->count - 1 : pkg->count;
    DWORD dir_size = unsigned_dir_size(pkg), local_len = 0, entry_len = 0, end_len, total, crc = 0, written;
    BOOL wide = start > 0xfffffffe, ret;
    BYTE *buffer, *p;
    LARGE_INTEGER pos;

    if (msg)
    {
        if (msg_len > MAX_SIGNATURE_SIZE - 4)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        if (wide && !pkg->zip64)
        {
            SetLastError(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
        local_len = LOCAL_HEADER_SIZE + name_len + 4 + msg_len;
        entry_len = DIR_HEADER_SIZE + name_len + (wide ? 12 : 0);
        count++;
        crc = crc32(crc32(0, (const Bytef *)"PKCX", 4), msg, msg_len);
    }
    if ((ULONGLONG)dir_size + entry_len > MAX_DIRECTORY_SIZE)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    dir_offset = start + local_len;
    total = local_len + dir_size + entry_len + end_records_size(pkg);
    if (!(buffer = malloc(total)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    p = buffer;
    if (msg)
    {
        /* local header: version 2.0, stored, no date */
        memcpy(p, "PK\3\4", 4);
        p = put16(p + 4, 20);
        p = put16(p, 0);
        p = put16(p, 0);
        p = put32(p, 0);
        p = put32(p, crc);
        p = put32(p, 4 + msg_len);
        p = put32(p, 4 + msg_len);
        p = put16(p, name_len);
        p = put16(p, 0);
        memcpy(p, signature_name, name_len);
        p += name_len;
        memcpy(p, "PKCX", 4);
        memcpy(p + 4, msg, msg_len);
        p += 4 + msg_len;
    }
    memcpy(p, pkg->dir, dir_size);
    p += dir_size;
    if (msg)
    {
        memcpy(p, "PK\1\2", 4);
        p = put16(p + 4, wide ? 45 : 20);
        p = put16(p, wide ? 45 : 20);
        p = put16(p, 0);
        p = put16(p, 0);
        p = put32(p, 0);
        p = put32(p, crc);
        p = put32(p, 4 + msg_len);
        p = put32(p, 4 + msg_len);
        p = put16(p, name_len);
        p = put16(p, wide ? 12 : 0);
        p = put16(p, 0);
        p = put16(p, 0);
        p = put16(p, 0);
        p = put32(p, 0);
        p = put32(p, wide ? 0xffffffff : (DWORD)start);
        memcpy(p, signature_name, name_len);
        p += name_len;
        if (wide)
        {
            p = put16(p, 1);
            p = put16(p, 8);
            p = put64(p, start);
        }
    }
    end_len = build_end_records(pkg, count, dir_size + entry_len, dir_offset, p, total - (DWORD)(p - buffer));
    if (!end_len)
    {
        free(buffer);
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    p += end_len;

    pos.QuadPart = start;
    ret = SetFilePointerEx(pkg->src.file, pos, NULL, FILE_BEGIN) &&
          WriteFile(pkg->src.file, buffer, (DWORD)(p - buffer), &written, NULL) && written == (DWORD)(p - buffer) &&
          SetEndOfFile(pkg->src.file);
    free(buffer);
    return ret;
}

/***********************************************************************
 *              AppxSipPutSignedDataMsg (APPXSIP.@)
 *
 * Stores the message as the package's signature, replacing one it has.
 */
BOOL WINAPI AppxSipPutSignedDataMsg(SIP_SUBJECTINFO *info, DWORD encoding, DWORD *index, DWORD size, BYTE *buf)
{
    struct package pkg;
    HANDLE opened;
    BOOL ret;

    TRACE("%p, %#lx, %p, %lu, %p\n", info, encoding, index, size, buf);

    if (!check_info(info)) return FALSE;
    if (!buf || !size)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!open_subject(info, &pkg, &opened, TRUE, TRUE)) return FALSE;
    ret = write_tail(&pkg, buf, size);
    if (ret && index) *index = 0;
    close_subject(&pkg, opened);
    return ret;
}

/***********************************************************************
 *              AppxSipRemoveSignedDataMsg (APPXSIP.@)
 */
BOOL WINAPI AppxSipRemoveSignedDataMsg(SIP_SUBJECTINFO *info, DWORD index)
{
    struct package pkg;
    HANDLE opened;
    BOOL ret;

    TRACE("%p, %lu\n", info, index);

    if (!check_info(info)) return FALSE;
    if (index)
    {
        SetLastError(TRUST_E_NOSIGNATURE);
        return FALSE;
    }
    if (!open_subject(info, &pkg, &opened, TRUE, TRUE)) return FALSE;
    if (pkg.signature < 0)
    {
        close_subject(&pkg, opened);
        SetLastError(TRUST_E_NOSIGNATURE);
        return FALSE;
    }
    ret = write_tail(&pkg, NULL, 0);
    close_subject(&pkg, opened);
    return ret;
}

/***********************************************************************
 *              AppxSipCreateIndirectData (APPXSIP.@)
 */
BOOL WINAPI AppxSipCreateIndirectData(SIP_SUBJECTINFO *info, DWORD *size, SIP_INDIRECT_DATA *data)
{
    /* SpcSipInfo: version 0x01010000, the subject GUID and five integers 0 */
    static const BYTE sip_info_head[] = {0x30, 0x27, 0x02, 0x04, 0x01, 0x01, 0x00, 0x00, 0x04, 0x10};
    static const BYTE sip_info_tail[] = {0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00,
                                         0x02, 0x01, 0x00};
    static const BYTE null_params[] = {0x05, 0x00};
    static const char data_oid[] = SPC_SIPINFO_OBJID;
    BYTE digests[TAG_COUNT][MAX_HASH];
    BOOL have[TAG_COUNT];
    const char *digest_oid;
    DWORD hash_len = 0, digest_len, needed, oid_len, i;
    struct package pkg;
    const GUID *kind;
    HANDLE opened;
    ALG_ID alg;
    BYTE *p;

    TRACE("%p, %p, %p\n", info, size, data);

    if (!check_info(info)) return FALSE;
    if (!size)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    digest_oid = info->DigestAlgorithm.pszObjId;
    if (digest_oid && !(alg = digest_alg(digest_oid, &hash_len)))
    {
        SetLastError(NTE_BAD_ALGID);
        return FALSE;
    }
    if (!open_subject(info, &pkg, &opened, FALSE, TRUE)) return FALSE;
    /* the signature's digest algorithm is the block map's hash method */
    if (!digest_oid)
    {
        digest_oid = pkg.map_alg == CALG_SHA_512 ? szOID_NIST_sha512 :
                     pkg.map_alg == CALG_SHA_384 ? szOID_NIST_sha384 : szOID_NIST_sha256;
        alg = digest_alg(digest_oid, &hash_len);
    }
    if (alg != pkg.map_alg)
    {
        close_subject(&pkg, opened);
        SetLastError(NTE_BAD_ALGID);
        return FALSE;
    }
    if (!compute_digests(&pkg, alg, hash_len, digests, have))
    {
        DWORD err = GetLastError();

        close_subject(&pkg, opened);
        SetLastError(err);
        return FALSE;
    }
    kind = package_kind(&pkg);
    close_subject(&pkg, opened);

    digest_len = 4;
    for (i = 0; i < TAG_COUNT; i++)
        if (have[i]) digest_len += 4 + hash_len;
    oid_len = strlen(digest_oid) + 1;
    needed = sizeof(*data) + sizeof(data_oid) + sizeof(sip_info_head) + sizeof(GUID) + sizeof(sip_info_tail) +
             oid_len + sizeof(null_params) + digest_len;
    if (!data)
    {
        *size = needed;
        return TRUE;
    }
    if (*size < needed)
    {
        *size = needed;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    memset(data, 0, sizeof(*data));
    p = (BYTE *)(data + 1);
    memcpy(p, data_oid, sizeof(data_oid));
    data->Data.pszObjId = (char *)p;
    p += sizeof(data_oid);
    data->Data.Value.pbData = p;
    memcpy(p, sip_info_head, sizeof(sip_info_head));
    p += sizeof(sip_info_head);
    memcpy(p, kind, sizeof(GUID));
    p += sizeof(GUID);
    memcpy(p, sip_info_tail, sizeof(sip_info_tail));
    p += sizeof(sip_info_tail);
    data->Data.Value.cbData = p - data->Data.Value.pbData;
    memcpy(p, digest_oid, oid_len);
    data->DigestAlgorithm.pszObjId = (char *)p;
    p += oid_len;
    memcpy(p, null_params, sizeof(null_params));
    data->DigestAlgorithm.Parameters.pbData = p;
    data->DigestAlgorithm.Parameters.cbData = sizeof(null_params);
    p += sizeof(null_params);
    data->Digest.pbData = p;
    data->Digest.cbData = digest_len;
    memcpy(p, "APPX", 4);
    p += 4;
    for (i = 0; i < TAG_COUNT; i++)
    {
        if (!have[i]) continue;
        memcpy(p, tag_text[i], 4);
        memcpy(p + 4, digests[i], hash_len);
        p += 4 + hash_len;
    }
    *size = needed;
    return TRUE;
}

/* DER: the tag and the contents of the element at P (definite length only). */
static BOOL der_element(const BYTE **p, const BYTE *end, BYTE *tag, const BYTE **contents, DWORD *len)
{
    const BYTE *q = *p;
    DWORD n;

    if (end - q < 2) return FALSE;
    *tag = q[0];
    n = q[1];
    q += 2;
    if (n & 0x80)
    {
        DWORD bytes = n & 0x7f, i;

        if (!bytes || bytes > 3 || end - q < (ptrdiff_t)bytes) return FALSE;
        for (n = 0, i = 0; i < bytes; i++) n = (n << 8) | *q++;
    }
    if ((DWORD)(end - q) < n) return FALSE;
    *contents = q;
    *len = n;
    *p = q + n;
    return TRUE;
}

/* The indirect data's SpcSipInfo names the subject: SEQUENCE { INTEGER version, OCTET STRING guid, ... } */
static BOOL sip_info_names(const CRYPT_DATA_BLOB *value, const GUID *subject)
{
    const BYTE *p, *end, *contents, *inner_end;
    DWORD len;
    BYTE tag;

    if (!value->pbData) return FALSE;
    p = value->pbData;
    end = p + value->cbData;
    if (!der_element(&p, end, &tag, &contents, &len) || tag != 0x30) return FALSE;
    p = contents;
    inner_end = contents + len;
    if (!der_element(&p, inner_end, &tag, &contents, &len) || tag != 0x02) return FALSE;
    if (!der_element(&p, inner_end, &tag, &contents, &len) || tag != 0x04 || len != sizeof(GUID)) return FALSE;
    return !memcmp(contents, subject, sizeof(GUID));
}

/***********************************************************************
 *              AppxSipVerifyIndirectData (APPXSIP.@)
 *
 * Recomputes every digest the signature covers and compares it with the signed one.
 */
BOOL WINAPI AppxSipVerifyIndirectData(SIP_SUBJECTINFO *info, SIP_INDIRECT_DATA *data)
{
    BYTE digests[TAG_COUNT][MAX_HASH];
    BOOL have[TAG_COUNT], signed_has[TAG_COUNT] = { FALSE };
    const BYTE *signed_hash[TAG_COUNT] = { NULL };
    DWORD hash_len = 0, entries, i, t;
    struct package pkg;
    HANDLE opened;
    const BYTE *p;
    ALG_ID alg;
    BOOL ret;

    TRACE("%p, %p\n", info, data);

    if (!check_info(info)) return FALSE;
    if (!data || !data->Data.pszObjId || ((ULONG_PTR)data->Data.pszObjId >> 16) == 0 || !data->Digest.pbData)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (strcmp(data->Data.pszObjId, SPC_SIPINFO_OBJID))
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    if (!(alg = digest_alg(data->DigestAlgorithm.pszObjId, &hash_len)))
    {
        /* a digest algorithm this SIP does not compute is never skipped */
        SetLastError(NTE_BAD_ALGID);
        return FALSE;
    }

    /* "APPX" and four or five tagged hashes, each tag once */
    if (data->Digest.cbData < 4 || (data->Digest.cbData - 4) % (4 + hash_len) ||
        memcmp(data->Digest.pbData, "APPX", 4))
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    entries = (data->Digest.cbData - 4) / (4 + hash_len);
    if (entries != 4 && entries != 5)
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    p = data->Digest.pbData + 4;
    for (i = 0; i < entries; i++, p += 4 + hash_len)
    {
        for (t = 0; t < TAG_COUNT; t++)
            if (!memcmp(p, tag_text[t], 4)) break;
        if (t == TAG_COUNT || signed_has[t])
        {
            SetLastError(TRUST_E_BAD_DIGEST);
            return FALSE;
        }
        signed_has[t] = TRUE;
        signed_hash[t] = p + 4;
    }

    if (!open_subject(info, &pkg, &opened, FALSE, FALSE)) return FALSE;
    /* bytes after the package are not covered by any digest */
    /* the digest algorithm has to be the block map's hash method */
    if (pkg.trailing || alg != pkg.map_alg || !sip_info_names(&data->Data.Value, package_kind(&pkg)))
    {
        close_subject(&pkg, opened);
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    ret = compute_digests(&pkg, alg, hash_len, digests, have);
    if (!ret)
    {
        DWORD err = GetLastError();

        close_subject(&pkg, opened);
        SetLastError(err);
        return FALSE;
    }
    close_subject(&pkg, opened);

    /* the signed set of digests is exactly the computed set, and every one matches */
    for (t = 0; t < TAG_COUNT; t++)
    {
        if (have[t] != signed_has[t] || (have[t] && memcmp(digests[t], signed_hash[t], hash_len)))
        {
            TRACE("digest %.4s does not match\n", tag_text[t]);
            SetLastError(TRUST_E_BAD_DIGEST);
            return FALSE;
        }
    }
    if (!have[TAG_AXPC] || !have[TAG_AXCD] || !have[TAG_AXCT] || !have[TAG_AXBM])
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    return TRUE;
}

/***********************************************************************
 *              DllRegisterServer (APPXSIP.@)
 */
HRESULT WINAPI DllRegisterServer(void)
{
    static WCHAR dll[] = L"APPXSIP.DLL";
    static WCHAR get[] = L"AppxSipGetSignedDataMsg";
    static WCHAR put[] = L"AppxSipPutSignedDataMsg";
    static WCHAR create[] = L"AppxSipCreateIndirectData";
    static WCHAR verify[] = L"AppxSipVerifyIndirectData";
    static WCHAR remove[] = L"AppxSipRemoveSignedDataMsg";
    static WCHAR is_my_type[] = L"AppxSipIsFileSupportedName";
    SIP_ADD_NEWPROVIDER prov;

    memset(&prov, 0, sizeof(prov));
    prov.cbStruct = sizeof(prov);
    prov.pwszDLLFileName = dll;
    prov.pwszGetFuncName = get;
    prov.pwszPutFuncName = put;
    prov.pwszCreateFuncName = create;
    prov.pwszVerifyFuncName = verify;
    prov.pwszRemoveFuncName = remove;

    /* recognised by the file name (CryptSIPDllIsMyFileType2), as Windows does; never through a bare handle. The one
     * function answers for both kinds, so it is registered once: crypt32 calls every registered one in turn, and a
     * file that is refused would be read once per registration */
    prov.pwszIsFunctionNameFmt2 = is_my_type;
    prov.pgSubject = (GUID *)&package_subject;
    if (!CryptSIPAddProvider(&prov)) return E_FAIL;
    prov.pwszIsFunctionNameFmt2 = NULL;
    prov.pgSubject = (GUID *)&bundle_subject;
    if (!CryptSIPAddProvider(&prov)) return E_FAIL;
    return S_OK;
}

/***********************************************************************
 *              DllUnregisterServer (APPXSIP.@)
 */
HRESULT WINAPI DllUnregisterServer(void)
{
    CryptSIPRemoveProvider((GUID *)&package_subject);
    CryptSIPRemoveProvider((GUID *)&bundle_subject);
    return S_OK;
}
