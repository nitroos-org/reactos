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
#include "appxpkg.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxsip);

#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST _HRESULT_TYPEDEF_(0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE _HRESULT_TYPEDEF_(0x800B0100L)
#endif

#define SPC_SIPINFO_OBJID "1.3.6.1.4.1.311.2.1.30"

static const GUID package_subject = {0x0ac5df4b, 0xce07, 0x4de2, {0xb7, 0x6e, 0x23, 0xc8, 0x39, 0xa0, 0x9f, 0xd1}};
static const GUID bundle_subject = {0x0f5f58b3, 0xaade, 0x4b9a, {0xa4, 0x34, 0x95, 0x74, 0x2d, 0x92, 0xec, 0xeb}};

enum digest_tag { TAG_AXPC, TAG_AXCD, TAG_AXCT, TAG_AXBM, TAG_AXCI, TAG_COUNT };
static const char tag_text[TAG_COUNT][4] = { {'A','X','P','C'}, {'A','X','C','D'}, {'A','X','C','T'}, {'A','X','B','M'},
                                             {'A','X','C','I'} };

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

        ret = appxpkg_read_at(&pkg->src, offset, buffer, n) && appxpkg_hasher_add(h, buffer, n);
        offset += n;
        len -= n;
    }
    free(buffer);
    return ret;
}

static BOOL hash_sink(void *context, const BYTE *data, DWORD len)
{
    return appxpkg_hasher_add(context, data, len);
}

static BOOL hash_part(const struct package *pkg, int index, ALG_ID alg, BYTE *out, DWORD len)
{
    struct hasher h;

    if (!appxpkg_hasher_start(&h, alg)) return FALSE;
    if (!appxpkg_read_part(pkg, &pkg->entries[index], MAX_PART_SIZE, hash_sink, &h))
    {
        appxpkg_hasher_abort(&h);
        return FALSE;
    }
    return appxpkg_hasher_finish(&h, out, len);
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
    if (!appxpkg_hasher_start(&h, alg)) return FALSE;
    if (!hash_file_range(pkg, &h, 0, unsigned_end(pkg)))
    {
        appxpkg_hasher_abort(&h);
        return FALSE;
    }
    if (!appxpkg_hasher_finish(&h, digests[TAG_AXPC], len)) return FALSE;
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
        return appxpkg_bad_format();
    }
    ret = appxpkg_hasher_start(&h, alg);
    if (ret)
    {
        ret = appxpkg_hasher_add(&h, pkg->dir, dir_size) && appxpkg_hasher_add(&h, end, end_len);
        if (ret) ret = appxpkg_hasher_finish(&h, digests[TAG_AXCD], len);
        else appxpkg_hasher_abort(&h);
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

/* Opens the subject of INFO as a package. With WHOLE, the package has to end the file (signing, removing the
 * signature, digests to sign). */
static BOOL open_subject(SIP_SUBJECTINFO *info, struct package *pkg, HANDLE *opened, BOOL write, BOOL whole)
{
    struct source src;

    if (!source_from_info(info, &src, opened, write)) return FALSE;
    if (appxpkg_open_package(pkg, &src))
    {
        if (!whole || !pkg->trailing) return TRUE;
        appxpkg_free_package(pkg);
        appxpkg_bad_format();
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
    appxpkg_free_package(pkg);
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
    if (e->usize < 4 || e->usize > MAX_SIGNATURE_SIZE) return appxpkg_bad_format();
    if (!appxpkg_read_part(pkg, e, MAX_SIGNATURE_SIZE, prefix_sink, &s)) return FALSE;
    return (s.got == 4 && !memcmp(s.head, "PKCX", 4)) ? TRUE : appxpkg_bad_format();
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
    ret = appxpkg_open_package(&pkg, &src);
    if (ret)
    {
        ret = check_signature_part(&pkg);
        if (ret) *kind = package_kind(&pkg);
        appxpkg_free_package(&pkg);
    }
    return ret;
}

static BOOL ends_with_nocase(const WCHAR *s, size_t len, const char *tail)
{
    size_t n = strlen(tail), i;

    if (len < n) return FALSE;
    s += len - n;
    for (i = 0; i < n; i++)
        if (s[i] > 0x7f || appxpkg_fold((BYTE)s[i]) != appxpkg_fold((BYTE)tail[i])) return FALSE;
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

    if (len > m->cap - m->len) return appxpkg_bad_format();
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
        return appxpkg_bad_format();
    }
    m.cap = (DWORD)e->usize;
    if (!(m.data = malloc(m.cap)))
    {
        close_subject(&pkg, opened);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (appxpkg_read_part(&pkg, e, MAX_SIGNATURE_SIZE, memory_sink, &m))
    {
        if (m.len != m.cap || memcmp(m.data, "PKCX", 4)) appxpkg_bad_format();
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
