/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reader of app packages: what the deployment reads (file names, path rules, the file table, the
 *              manifest)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A separate object from the container and XML reader (appxpkg.c), whose parts it uses through reader.h: the
 * signature handler calls only the reader and so links none of this.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wincrypt.h"
#include "appxpkg.h"
#include "reader.h"

/* ---- names ----
 *
 * The parts of a package are named by OPC part names: '/'-separated, with bytes outside the URI characters
 * percent-encoded; the block map names the same files with '\'. What Windows makes of a zip entry name was measured
 * (rows of the zip-name table, Windows 10, one package per name, hand-signed):
 *   - a name is a part name when every byte is an unreserved character (A-Z a-z 0-9 - . _ ~), a '/', or a %XX
 *     escape (either case of the hex digits) of a byte that is not unreserved, not '/' or '\' and not NUL. Everything
 *     else is NOT a part name (a literal space, control character, " # % < > ? [ \ ] ^ ` { | } or byte above 0x7E,
 *     a % without two hex digits, the escape of an unreserved character, of '/', of '\', of NUL): such an entry is
 *     ignored when the block map does not list a file under its name, and nothing can list it (a File of the block
 *     map decodes to a name that no zip entry has: refused 0x80080205). Only the one spelling of a name exists: an
 *     unreserved character is only literal, any other only escaped, so two zip names never stand for one file name.
 *   - a literal ! $ & ' ( ) * + , ; = : or @ is refused (0x80080205) whether or not the entry is listed;
 *   - an escape that decodes to bytes that are not UTF-8 (a lone lead byte, an overlong form, a surrogate, a value
 *     above U+10FFFF) is refused the same way (0x80080205); an escape is decoded once (%2541 names "%41").
 *   - a zip name whose bytes are not UTF-8 (a lone 0x80, 0xFF, a lead byte with a literal continuation) makes the package
 *     corrupt (0x80073CF0), listed or not; a literal valid UTF-8 character is only not a part name (ignored).
 * Not measured is refused: a name that is of both kinds (ignored and refused) is refused. */

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static BOOL is_unreserved(BYTE b)
{
    return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-' || b == '.' || b == '_' || b == '~';
}

static BOOL is_sub_delim(BYTE b)
{
    return b && strchr("!$&'()*+,;=:@", b) != NULL;
}

/* the next byte of the name: a literal byte of a part name, or an escaped one. The status is APPXPKG_OK, or the class of
 * the name (the caller keeps the refused kinds over the ignored ones) */
static DWORD name_byte(const char *name, DWORD len, DWORD *i, BYTE *b, BOOL *escaped)
{
    int hi, lo;
    BYTE v;

    *escaped = name[*i] == '%';
    if (!*escaped)
    {
        v = (BYTE)name[(*i)++];
        *b = v;
        if (v == '/' || is_unreserved(v)) return APPXPKG_OK;
        if (is_sub_delim(v)) return APPXPKG_E_NAME_RESERVED;
        return v == '\\' ? APPXPKG_E_NAME_SEPARATOR : APPXPKG_E_NAME_CHARACTER;
    }
    if (len - *i < 3 || (hi = hex_digit(name[*i + 1])) < 0 || (lo = hex_digit(name[*i + 2])) < 0)
    {
        (*i)++;
        *b = 0;
        return APPXPKG_E_NAME_ESCAPE;
    }
    v = (BYTE)(hi << 4 | lo);
    *b = v;
    *i += 3;
    if (v == '/' || v == '\\') return APPXPKG_E_NAME_SEPARATOR;
    if (!v || is_unreserved(v)) return APPXPKG_E_NAME_CHARACTER;
    return APPXPKG_OK;
}

/* TRUE: the bytes are UTF-8 (shortest forms, no surrogates, nothing above U+10FFFF) */
static BOOL valid_utf8(const char *s, DWORD len)
{
    DWORD i = 0, n, k;
    ULONG c;

    while (i < len)
    {
        BYTE b = (BYTE)s[i++];

        if (b < 0x80) continue;
        if ((b & 0xe0) == 0xc0) { c = b & 0x1f; n = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; n = 2; }
        else if ((b & 0xf8) == 0xf0) { c = b & 0x07; n = 3; }
        else return FALSE;
        for (k = 0; k < n; k++)
        {
            if (i == len || ((BYTE)s[i] & 0xc0) != 0x80) return FALSE;
            c = (c << 6) | ((BYTE)s[i++] & 0x3f);
        }
        if ((n == 1 && c < 0x80) || (n == 2 && c < 0x800) || (n == 3 && c < 0x10000) || c > 0x10ffff ||
            (c >= 0xd800 && c <= 0xdfff))
            return FALSE;
    }
    return TRUE;
}

/* a refused kind beats an ignored one */
static DWORD worse_class(DWORD old, DWORD status)
{
    if (!old) return status;
    if (old == APPXPKG_E_NAME_RESERVED || old == APPXPKG_E_NAME_ENCODING) return old;
    return status == APPXPKG_E_NAME_RESERVED || status == APPXPKG_E_NAME_ENCODING ? status : old;
}

DWORD appxpkg_part_to_path(const char *name, DWORD len, WCHAR *out, DWORD *out_len)
{
    DWORD i = 0, o = 0, status, verdict = APPXPKG_OK;

    if (!valid_utf8(name, len)) return APPXPKG_E_NAME_RAW_ENCODING;
    while (i < len)
    {
        BYTE b;
        BOOL escaped;
        ULONG c;
        DWORD n, k;

        status = name_byte(name, len, &i, &b, &escaped);
        if (status) { verdict = worse_class(verdict, status); continue; }
        if (b < 0x80)
        {
            if (!verdict) out[o++] = b == '/' ? '\\' : b;
            continue;
        }
        if (!escaped) { verdict = worse_class(verdict, APPXPKG_E_NAME_CHARACTER); continue; }
        /* UTF-8: the shortest form, no surrogates, at most U+10FFFF; every byte of it escaped */
        if ((b & 0xe0) == 0xc0) { c = b & 0x1f; n = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0f; n = 2; }
        else if ((b & 0xf8) == 0xf0) { c = b & 0x07; n = 3; }
        else { verdict = worse_class(verdict, APPXPKG_E_NAME_ENCODING); continue; }
        for (k = 0; k < n; k++)
        {
            if (i == len || name[i] != '%') { verdict = worse_class(verdict, APPXPKG_E_NAME_ENCODING); break; }
            status = name_byte(name, len, &i, &b, &escaped);
            if (status) { verdict = worse_class(verdict, status); break; }
            if ((b & 0xc0) != 0x80) { verdict = worse_class(verdict, APPXPKG_E_NAME_ENCODING); break; }
            c = (c << 6) | (b & 0x3f);
        }
        if (k < n) continue;
        if ((n == 1 && c < 0x80) || (n == 2 && c < 0x800) || (n == 3 && c < 0x10000) || c > 0x10ffff ||
            (c >= 0xd800 && c <= 0xdfff))
        {
            verdict = worse_class(verdict, APPXPKG_E_NAME_ENCODING);
            continue;
        }
        if (verdict) continue;
        if (c < 0x10000) out[o++] = (WCHAR)c;
        else
        {
            /* two units for at least four bytes */
            c -= 0x10000;
            out[o++] = (WCHAR)(0xd800 | (c >> 10));
            out[o++] = (WCHAR)(0xdc00 | (c & 0x3ff));
        }
    }
    if (verdict) return verdict;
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
    ULONGLONG max_table_size;   /* the caller's (package.limits): files, names and hashes together */
};

static BOOL table_fail(struct table_state *t, DWORD status)
{
    if (!t->status) t->status = status;
    return FALSE;
}

/* Before a growth of the array whose capacity is *CAP (elements of SIZE bytes) to hold NEED: the three arrays together,
 * with that one ALSO at the capacity table_grow would give it (the moment of the copy), stay within the caller's limit */
static BOOL table_room(struct table_state *t, const DWORD *cap, DWORD need, DWORD size)
{
    ULONGLONG n = *cap ? *cap : 16, used;

    while (n < need) n *= 2;
    /* during the growth the grown array is held twice, at its old and at its new size, until the copy is made: the peak
     * is all three arrays plus the new block */
    used = (ULONGLONG)t->cap * sizeof(*t->files) + (ULONGLONG)t->names_cap * sizeof(WCHAR) +
           (ULONGLONG)t->blocks_cap * t->m.hash_len + n * size;
    return used <= t->max_table_size || table_fail(t, APPXPKG_E_TABLE_LIMIT);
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
    if (!table_room(t, &t->names_cap, t->names_len + len + 1, sizeof(WCHAR))) return FALSE;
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

    if (!appxpkg_map_start(&t->m, depth, uri, uri_len, local, local_len, attrs, count, empty))
        return table_fail(t, APPXPKG_E_BLOCK_MAP);
    if (depth == 1 && in_map && appxpkg_xml_local_name_is(local, local_len, "File"))
    {
        struct appxpkg_file *f;
        ULONGLONG lfh;
        DWORD offset;

        if (!table_room(t, &t->cap, t->count + 1, sizeof(*t->files))) return FALSE;
        if (!table_grow((void **)&t->files, &t->cap, t->count + 1, sizeof(*t->files)))
            return table_fail(t, APPXPKG_E_NO_MEMORY);
        f = &t->files[t->count];
        memset(f, 0, sizeof(*f));
        if (!(a = appxpkg_xml_find(attrs, count, "Name")) ||
            !appxpkg_parse_number(appxpkg_xml_find(attrs, count, "Size"), &f->size) ||
            !appxpkg_parse_number(appxpkg_xml_find(attrs, count, "LfhSize"), &lfh) || lfh > 0xffffffff)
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
    if (depth == 2 && t->in_file && in_map && appxpkg_xml_local_name_is(local, local_len, "Block"))
    {
        struct appxpkg_file *f = &t->files[t->count - 1];

        /* never more blocks than the size needs */
        if ((ULONGLONG)f->blocks >= (f->size + BLOCK_SIZE - 1) / BLOCK_SIZE) return table_fail(t, APPXPKG_E_TABLE_BLOCKS);
        if (!table_room(t, &t->blocks_cap, t->blocks + 1, t->m.hash_len)) return FALSE;
        if (!table_grow((void **)&t->hashes, &t->blocks_cap, t->blocks + 1, t->m.hash_len))
            return table_fail(t, APPXPKG_E_NO_MEMORY);
        if (!appxpkg_base64_decode(appxpkg_xml_find(attrs, count, "Hash"),
                                   t->hashes + (size_t)t->blocks * t->m.hash_len, t->m.hash_len))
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
    return appxpkg_map_end(&t->m, depth);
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

/* ---- zip entries that the block map does not list ----
 *
 * Measured (rows A1, hand-signed packages): such an entry is neither extracted nor an error when its name starts with
 * "[Content_Types]" or lies under "AppxMetadata/" (ASCII case-insensitive), or when [Content_Types].xml gives its type neither by a
 * Default for its extension nor by an Override for its part name (the "*" default does not count). Every other unlisted entry
 * is refused: it is a part with a content type that the block map does not know. */

static const char content_types_ns[] = "http://schemas.openxmlformats.org/package/2006/content-types";

struct ctype_item
{
    DWORD offset, len;
    BOOL override;                      /* a PartName (with its leading "/" removed); else a Default's Extension */
};

struct ctype_state
{
    char *pool;
    DWORD pool_len, pool_cap;
    struct ctype_item *items;
    DWORD count, cap;
    BOOL failed;
};

static BOOL ctype_add(struct ctype_state *c, const char *text, DWORD len, BOOL override)
{
    if (c->count == c->cap)
    {
        struct ctype_item *n = realloc(c->items, (c->cap ? c->cap * 2 : 64) * sizeof(*n));

        if (!n) return FALSE;
        c->items = n;
        c->cap = c->cap ? c->cap * 2 : 64;
    }
    if (c->pool_len + len > c->pool_cap)
    {
        char *n = realloc(c->pool, c->pool_cap ? c->pool_cap * 2 + len : 4096 + len);

        if (!n) return FALSE;
        c->pool = n;
        c->pool_cap = c->pool_cap ? c->pool_cap * 2 + len : 4096 + len;
    }
    memcpy(c->pool + c->pool_len, text, len);
    c->items[c->count].offset = c->pool_len;
    c->items[c->count].len = len;
    c->items[c->count].override = override;
    c->count++;
    c->pool_len += len;
    return TRUE;
}

static BOOL ctype_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                        const struct xml_attr *attrs, DWORD count, BOOL empty)
{
    struct ctype_state *c = context;
    const struct xml_attr *a;
    BOOL in_ns = uri_len == sizeof(content_types_ns) - 1 && !memcmp(uri, content_types_ns, uri_len);

    if (depth == 0)
    {
        /* the root has to be Types in the content types namespace: nothing is ignored by type from any other document */
        if (!in_ns || !appxpkg_xml_local_name_is(local, local_len, "Types")) c->failed = TRUE;
        return !c->failed;
    }
    if (depth != 1 || !in_ns) return TRUE;
    if (appxpkg_xml_local_name_is(local, local_len, "Default"))
    {
        if ((a = appxpkg_xml_find(attrs, count, "Extension")) && a->value_len && !ctype_add(c, a->value, a->value_len, FALSE))
            c->failed = TRUE;
    }
    else if (appxpkg_xml_local_name_is(local, local_len, "Override"))
    {
        if ((a = appxpkg_xml_find(attrs, count, "PartName")) && a->value_len > 1 && a->value[0] == '/' &&
            !ctype_add(c, a->value + 1, a->value_len - 1, TRUE))
            c->failed = TRUE;
    }
    return !c->failed;
}

static BOOL ctype_end(void *context, int depth)
{
    return TRUE;
}

static BOOL name_prefix_ci(const char *name, DWORD len, const char *prefix)
{
    DWORD i, n = (DWORD)strlen(prefix);

    if (len < n) return FALSE;
    for (i = 0; i < n; i++)
        if (appxpkg_fold((BYTE)name[i]) != appxpkg_fold((BYTE)prefix[i])) return FALSE;
    return TRUE;
}

static BOOL text_equal_ci(const char *a, DWORD an, const char *b, DWORD bn)
{
    DWORD i;

    if (an != bn) return FALSE;
    for (i = 0; i < an; i++)
        if (appxpkg_fold((BYTE)a[i]) != appxpkg_fold((BYTE)b[i])) return FALSE;
    return TRUE;
}

/* reads and walks [Content_Types].xml once; FALSE: it cannot be read (then no unlisted entry is ignored) */
static BOOL ctype_load(const struct package *pkg, struct ctype_state *c)
{
    static const struct xml_handler handler = { MAX_XML_DEPTH, MAX_ATTRIBUTES, ctype_start, ctype_end, NULL };
    const struct entry *e;
    struct buffer_sink buf = { NULL, 0, 0 };
    BOOL ok = FALSE;

    if (pkg->content_types < 0) return FALSE;
    e = &pkg->entries[pkg->content_types];
    if (e->usize > pkg->limits.max_block_map_size) return FALSE;
    buf.cap = (DWORD)e->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1))) return FALSE;
    if (appxpkg_read_part(pkg, e, pkg->limits.max_block_map_size, appxpkg_buffer_sink, &buf) && buf.len == buf.cap &&
        !memchr(buf.data, 0, buf.len))
        ok = appxpkg_walk_block_map(&handler, c, (char *)buf.data, buf.len) && !c->failed;
    free(buf.data);
    return ok;
}

/* TRUE: the unlisted entry E is ignored */
static BOOL unlisted_entry_ignored(const struct package *pkg, struct ctype_state *c, BOOL *loaded, BOOL *loaded_ok, const struct entry *e)
{
    const char *seg = e->name, *dot = NULL;
    DWORD i, seg_len = e->name_len;

    if (name_prefix_ci(e->name, e->name_len, "[Content_Types]") || name_prefix_ci(e->name, e->name_len, "AppxMetadata/")) return TRUE;
    if (!*loaded)
    {
        *loaded = TRUE;
        *loaded_ok = ctype_load(pkg, c);
    }
    if (!*loaded_ok) return FALSE;
    for (i = 0; i < e->name_len; i++)
        if (e->name[i] == '/') { seg = e->name + i + 1; dot = NULL; }
        else if (e->name[i] == '.') dot = e->name + i + 1;
    seg_len = (DWORD)(e->name + e->name_len - seg);
    for (i = 0; i < c->count; i++)
    {
        const struct ctype_item *it = &c->items[i];

        if (it->override)
        {
            if (text_equal_ci(c->pool + it->offset, it->len, e->name, e->name_len)) return FALSE;
        }
        else if (dot && dot >= seg && dot <= seg + seg_len &&
                 text_equal_ci(c->pool + it->offset, it->len, dot, (DWORD)(e->name + e->name_len - dot)))
            return FALSE;
    }
    return TRUE;
}

/* TRUE: a content-type Override names the zip entry E (its name as written, without case) */
static BOOL entry_named_by_override(const struct package *pkg, struct ctype_state *c, BOOL *loaded, BOOL *loaded_ok, const struct entry *e)
{
    DWORD i;

    if (!*loaded)
    {
        *loaded = TRUE;
        *loaded_ok = ctype_load(pkg, c);
    }
    if (!*loaded_ok) return FALSE;
    for (i = 0; i < c->count; i++)
        if (c->items[i].override && text_equal_ci(c->pool + c->items[i].offset, c->items[i].len, e->name, e->name_len)) return TRUE;
    return FALSE;
}

/* every zip entry but the footprint parts is one File (except the unlisted ones that Windows ignores), and every File one entry */
static DWORD bind_entries(const struct package *pkg, struct appxpkg_table *table)
{
    struct appxpkg_file **sorted, key, *pkey = &key;
    BYTE *bound;
    WCHAR *name;
    struct ctype_state ctypes = { 0 };
    BOOL ctypes_loaded = FALSE, ctypes_ok = FALSE;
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
        status = appxpkg_part_to_path(e->name, e->name_len, name, &key.name.len);
        if (status == APPXPKG_E_NAME_ESCAPE || status == APPXPKG_E_NAME_SEPARATOR || status == APPXPKG_E_NAME_CHARACTER)
        {
            /* not a part name: ignored (no File can name it), unless a content-type Override names it (measured 0x80073CF0
             * for an escaped dot; the other kinds were not measured and are refused the same way) */
            if (entry_named_by_override(pkg, &ctypes, &ctypes_loaded, &ctypes_ok, e)) status = APPXPKG_E_NAME_OVERRIDE;
            else { status = APPXPKG_OK; continue; }
        }
        else if (status == APPXPKG_E_NAME_RESERVED || status == APPXPKG_E_NAME_ENCODING)
            status = APPXPKG_E_TABLE_NO_FILE;       /* measured: refused 0x80080205, listed or not */
        /* (APPXPKG_E_NAME_RAW_ENCODING stays: the package is corrupt) */
        if (status) break;
        key.name.path = name;
        found = table->count ? bsearch(&pkey, sorted, table->count, sizeof(*sorted), compare_file_names) : NULL;
        if (!found)
        {
            /* an entry that Windows ignores (rows A1) is neither extracted nor an error */
            if (unlisted_entry_ignored(pkg, &ctypes, &ctypes_loaded, &ctypes_ok, e)) continue;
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
    free(ctypes.pool);
    free(ctypes.items);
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
    if (map->usize > pkg->limits.max_block_map_size) return APPXPKG_E_BLOCK_MAP;

    memset(&t, 0, sizeof(t));
    t.max_file_size = min(max_file_size, APPXPKG_MAX_FILE_SIZE);
    t.max_table_size = pkg->limits.max_table_size;
    t.m.target = &pkg->entries[target];
    t.m.target_name = manifest_name;
    t.m.blocks_expected = (DWORD)((t.m.target->usize + BLOCK_SIZE - 1) / BLOCK_SIZE);
    buf.cap = (DWORD)map->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1))) return APPXPKG_E_NO_MEMORY;
    if (!appxpkg_read_part(pkg, map, pkg->limits.max_block_map_size, appxpkg_buffer_sink, &buf) || buf.len != buf.cap ||
        memchr(buf.data, 0, buf.len))
        status = APPXPKG_E_BLOCK_MAP;
    else if (!appxpkg_walk_block_map(&handler, &t, (char *)buf.data, buf.len))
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
    K_APPLICATION, K_APP_EXTENSIONS, K_EXTENSION, K_ALIASES, K_FILE_TYPES, K_SUPPORTED_TYPES, K_FILE_TYPE,
    K_PKG_EXTENSIONS, K_PKG_EXTENSION, K_FIREWALL_RULES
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
    struct appxpkg_string ext_executable; /* the open windows.service extension's Executable */
    BOOL ext_service_seen;              /* ... and whether its Service element came */
    struct appxpkg_string fw_executable; /* the open FirewallRules element's Executable */
    DWORD fw_rules;                     /* ... and its Rule elements */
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
        DWORD start;

        if (ns ? !(a->uri && in_ns(a->uri, a->uri_len, ns)) : a->uri != NULL) continue;
        start = xml_attr_local(a);
        if (is(a->name + start, a->name_len - start, local)) return a;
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

/* four numbers 0-65535 separated by '.', without signs or leading zeros. With OVER (not NULL) a part of up to five
 * digits above 65535 is accepted too, is stored as 65535, and *OVER is set: Windows 10 19045 takes a TargetDeviceFamily
 * MinVersion="10.0.99999.0" with MaxVersionTested="10.0.99999.0" as a version above this system's and answers
 * 0x80080204 (row P08i). That one shape is what was measured; every other out-of-range shape stays a refusal. */
static BOOL parse_version_ex(struct appxpkg_string s, WORD out[4], BOOL *over)
{
    DWORD i = 0, part;

    if (over) *over = FALSE;
    for (part = 0; part < 4; part++)
    {
        DWORD v = 0, digits = 0;

        if (part && (i == s.len || s.text[i++] != '.')) return FALSE;
        while (i < s.len && s.text[i] >= '0' && s.text[i] <= '9')
        {
            if (digits && !v) return FALSE;     /* a leading zero */
            v = v * 10 + (s.text[i++] - '0');
            if (++digits > 5) return FALSE;
            if (v > 0xffff)
            {
                if (!over) return FALSE;
                *over = TRUE;
            }
        }
        if (!digits) return FALSE;
        out[part] = v > 0xffff ? 0xffff : (WORD)v;
    }
    return i == s.len;
}

static BOOL parse_version(struct appxpkg_string s, WORD out[4])
{
    return parse_version_ex(s, out, NULL);
}

static int compare_versions(const WORD a[4], const WORD b[4])
{
    int i;

    for (i = 0; i < 4; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

/* A name that registration makes a registry key of (a file type, the name of a file type association, a startup
 * task's TaskId): no character below U+0020 and none that separates keys or that a file name cannot hold
 * (\ / : * ? " < > |) */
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

/* the reserved-scheme list again, for the service (UTF-16, any case) */
BOOL appxpkg_scheme_reserved(const WCHAR *scheme)
{
    char name[48];
    DWORD i, len = 0;

    while (scheme[len]) len++;
    if (len < 2 || len > 39) return TRUE;
    for (i = 0; i < len; i++)
    {
        if (scheme[i] > 0x7f) return TRUE;
        name[i] = (char)scheme[i];
        if (name[i] >= 'A' && name[i] <= 'Z') name[i] = name[i] - 'A' + 'a';
    }
    for (i = 0; i < sizeof(reserved_schemes) / sizeof(reserved_schemes[0]); i++)
        if (is(name, len, reserved_schemes[i])) return TRUE;
    return FALSE;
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
    memset(e, 0, sizeof(*e));
    e->application = m->application_count - 1;
    e->kind = kind;
    e->category = category;
    e->name = name;
    return TRUE;
}

/* Whether an extension of KIND already has NAME, without ASCII case: the names registration makes keys, tasks or
 * services of are unique in their package */
static BOOL extension_name_taken(struct manifest_state *s, DWORD kind, struct appxpkg_string name)
{
    const struct appxpkg_manifest *m = s->out;
    DWORD i, k;

    for (i = 0; i < m->extension_count; i++)
    {
        const struct appxpkg_string *o = &m->extensions[i].name;

        if (m->extensions[i].kind != kind || o->len != name.len) continue;
        for (k = 0; k < name.len && appxpkg_fold(o->text[k]) == appxpkg_fold(name.text[k]); k++) ;
        if (k == name.len) return TRUE;
    }
    return FALSE;
}

/* the extension add_extension made last */
static struct appxpkg_extension *last_extension(struct manifest_state *s)
{
    return &s->out->extensions[s->out->extension_count - 1];
}

/* extension_executable without a refusal: whether EXE could be used (an alias target) */
static BOOL executable_usable(struct manifest_state *s, struct appxpkg_string exe)
{
    WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
    DWORD path_len;

    if (!exe.len || manifest_path(exe, path, &path_len) || !ends_with_exe(exe)) return FALSE;
    return !s->table || appxpkg_find_file(s->table, path, path_len);
}

/* An Executable an extension names (a service's, firewall rules'): the path rules, a file of the package, an .exe */
static BOOL extension_executable(struct manifest_state *s, struct appxpkg_string exe, DWORD refusal)
{
    WCHAR path[APPXPKG_MAX_PATH * 3 + 1];
    DWORD path_len;

    if (!exe.len || manifest_path(exe, path, &path_len) || !ends_with_exe(exe)) return manifest_fail(s, refusal);
    if (s->table && !appxpkg_find_file(s->table, path, path_len)) return manifest_fail(s, refusal);
    return TRUE;
}

/* A service name: the rule of appxpkg_service_name_valid (OURS: 1-80 characters of [A-Za-z0-9._-], no leading or trailing dot).
 * OWNER DECISION PENDING (W37-05): Windows 10 (measured 2026-12-12) accepted, from an elevated administrator, a name with a space,
 * a leading dot, a non-ASCII letter, 81 characters, `$`, `#` and a trailing dot; the service was created Manual/LocalSystem.
 * Ours stays stricter until the owner answers. */
static BOOL service_name_ok(struct appxpkg_string n)
{
    return appxpkg_service_name_valid(n.text, NULL, n.len);
}

/* a port number attribute, absent: DEF */
static BOOL port_of(const struct xml_attr *a, WORD def, WORD *out)
{
    ULONGLONG v;

    if (!a) { *out = def; return TRUE; }
    if (!appxpkg_parse_number(a, &v) || v > 65535) return FALSE;
    *out = (WORD)v;
    return TRUE;
}

/* the capabilities this system handles: namespace (foundation or rescap), name, flag */
static const struct { BOOL rescap; const char *name; DWORD flag; } known_capabilities[] =
{
    { TRUE, "runFullTrust", APPXPKG_CAP_RUN_FULL_TRUST },
    { FALSE, "internetClient", APPXPKG_CAP_INTERNET_CLIENT },
    { FALSE, "internetClientServer", APPXPKG_CAP_INTERNET_CLIENT_SERVER },
    { FALSE, "privateNetworkClientServer", APPXPKG_CAP_PRIVATE_NETWORK },
    { TRUE, "unvirtualizedResources", APPXPKG_CAP_UNVIRTUALIZED_RESOURCES },
    { TRUE, "localSystemServices", APPXPKG_CAP_LOCAL_SYSTEM_SERVICES },
    { TRUE, "packagedServices", APPXPKG_CAP_PACKAGED_SERVICES },
};

/* The key names of an X.500 Publisher string are the canonical names crypt32 prints (CN, L, O, OU, E, C, S, STREET, T, G, I, SN, DC,
 * Description, PostalCode, POBox, Phone, X21Address, dnQualifier, SERIALNUMBER) or OID. and a dotted number, compared with their exact
 * spelling (measured on Windows: PostalCode= and Description= install; POSTALCODE=, DESCRIPTION=, Street= and cn= are an invalid manifest,
 * before the signer is looked at). The aliases of crypt32's table (Email, ST, Title, GN, GivenName, Initials) are not measured, so they
 * are not taken (VERIFY ON ORACLE). An unquoted value that contains an '=' is an invalid manifest too (measured: CN=a=b), and so is a
 * component that has no key at all. A key is what stands before the '=' that begins a component; a value may be quoted, with "" for a
 * quote inside it. */
static BOOL publisher_key_valid(const char *key, DWORD len)
{
    static const char *const names[] =
    {
        "CN", "L", "O", "OU", "E", "C", "S", "STREET", "T", "G", "I", "SN", "DC",
        "Description", "PostalCode", "POBox", "Phone", "X21Address", "dnQualifier", "SERIALNUMBER"
    };
    DWORD i;

    while (len && (key[len - 1] == ' ' || key[len - 1] == '\t')) len--;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strlen(names[i]) == len && !memcmp(key, names[i], len)) return TRUE;
    if (len > 4 && !memcmp(key, "OID.", 4))
    {
        BOOL digit = FALSE;

        for (i = 4; i < len; i++)
        {
            if (key[i] >= '0' && key[i] <= '9') digit = TRUE;
            else if (key[i] == '.' && digit) digit = FALSE;
            else return FALSE;
        }
        return digit;
    }
    return FALSE;
}

static BOOL publisher_keys_valid(const char *t, DWORD len)
{
    DWORD i = 0, start;

    while (i < len)
    {
        while (i < len && (t[i] == ' ' || t[i] == '\t')) i++;
        start = i;
        for (; i < len && t[i] != '=' && t[i] != ',' && t[i] != ';' && t[i] != '+'; i++) ;
        if (i >= len || t[i] != '=')
        {
            if (i > start) return FALSE;       /* a component without a key (an empty one, as after a last separator, is nothing) */
            if (i < len) i++;
            continue;
        }
        if (!publisher_key_valid(t + start, i - start)) return FALSE;
        i++;
        while (i < len && (t[i] == ' ' || t[i] == '\t')) i++;
        if (i < len && t[i] == '"')
        {
            for (i++; i < len; i++)
            {
                if (t[i] != '"') continue;
                if (i + 1 < len && t[i + 1] == '"') { i++; continue; }
                break;
            }
            if (i < len) i++;
        }
        for (; i < len && t[i] != ',' && t[i] != ';' && t[i] != '+'; i++)
            if (t[i] == '=') return FALSE;
        if (i < len) i++;
    }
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
    if (!publisher_keys_valid(m->publisher.text, m->publisher.len)) return manifest_fail(s, APPXPKG_E_MANIFEST_PUBLISHER_KEY);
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
    BOOL min_over, max_over;

    if (!name || !parse_version_ex(string_of(attr(attrs, count, NULL, "MinVersion")), min, &min_over) ||
        !parse_version_ex(string_of(attr(attrs, count, NULL, "MaxVersionTested")), max, &max_over))
        return manifest_fail(s, APPXPKG_E_MANIFEST_DEVICE_FAMILY);
    if (!is(name->value, name->value_len, "Windows.Desktop") && !is(name->value, name->value_len, "Windows.Universal"))
        return TRUE;
    /* a part above 65535 is above any version this system reports (VERIFY ON ORACLE for MaxVersionTested alone, and for
     * MinVersion with a valid MaxVersionTested: only both out of range were measured) */
    if (min_over || compare_versions(min, s->system_version) > 0)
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
    app->kind = APPXPKG_APP_FULL_TRUST;
    app->app_list_entry = TRUE;
    if (entry && !full_trust)
    {
        /* a UWP entry point: Windows completes the deployment (row P08v). Nothing of it can run here, so it gets no
         * Start link and no protocol and is not launchable; its Executable is still a file of the package */
        app->kind = APPXPKG_APP_UWP;
        app->app_list_entry = FALSE;
    }
    if (behavior)
    {
        /* packagedClassicApp needs a newer Windows than the one this system reports: Windows 10 19045 refuses it with
         * its "needs a newer version" answer for every caller (measured, appx_apitest row P08v) */
        if (is(behavior->value, behavior->value_len, "packagedClassicApp"))
            return manifest_fail(s, APPXPKG_E_MANIFEST_MIN_VERSION);
        if (!is(behavior->value, behavior->value_len, "win32App")) return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
        if (!entry) app->kind = APPXPKG_APP_WIN32;
        full_trust = TRUE;
    }
    if (app->kind != APPXPKG_APP_UWP)
    {
        if (!full_trust) return manifest_fail(s, APPXPKG_E_MANIFEST_UWP);
        if (trust && !is(trust->value, trust->value_len, "mediumIL")) return manifest_fail(s, APPXPKG_E_MANIFEST_APPCONTAINER);
        s->full_trust_app = TRUE;
    }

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

static BOOL parse_boolean(struct appxpkg_string s, BOOL *value);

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
        else if (is(local, local_len, "Extensions")) kind = K_PKG_EXTENSIONS;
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
    {
        /* only the capabilities this system handles; any other (and any DeviceCapability) refuses the package */
        BOOL rescap = in_ns(uri, uri_len, rescap_ns);
        DWORD i;

        if (++m->capabilities > APPXPKG_MAX_CAPABILITIES) return manifest_fail(s, APPXPKG_E_MANIFEST_LIMIT);
        if (!(rescap || core) || !is(local, local_len, "Capability") || !(a = attr(attrs, count, NULL, "Name")))
            return manifest_fail(s, APPXPKG_E_MANIFEST_CAPABILITY);
        for (i = 0; i < sizeof(known_capabilities) / sizeof(known_capabilities[0]); i++)
            if (known_capabilities[i].rescap == rescap && is(a->value, a->value_len, known_capabilities[i].name)) break;
        if (i == sizeof(known_capabilities) / sizeof(known_capabilities[0]))
            return manifest_fail(s, APPXPKG_E_MANIFEST_CAPABILITY);
        m->capability_set |= known_capabilities[i].flag;
        if (known_capabilities[i].flag == APPXPKG_CAP_RUN_FULL_TRUST) m->full_trust_capability = TRUE;
        if (known_capabilities[i].flag & (APPXPKG_CAP_LOCAL_SYSTEM_SERVICES | APPXPKG_CAP_PACKAGED_SERVICES))
            m->needs_elevation = TRUE;
        break;
    }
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
            if ((a = attr(attrs, count, NULL, "AppListEntry")) && is(a->value, a->value_len, "none"))
                m->applications[m->application_count - 1].app_list_entry = FALSE;
        }
        else if (core && is(local, local_len, "Extensions")) kind = K_APP_EXTENSIONS;
        break;
    case K_APP_EXTENSIONS:
    {
        if (!family || !is(local, local_len, "Extension")) break;
        if (!(a = attr(attrs, count, NULL, "Category"))) return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
        if (is(a->value, a->value_len, "windows.protocol")) sub = APPXPKG_EXTENSION_PROTOCOL;
        else if (is(a->value, a->value_len, "windows.appExecutionAlias"))
        {
            /* the alias runs the extension's own Executable (measured, R69 H16), not the application's: kept only when it passes
             * the rules of a service's Executable and is a file of the package, else the alias gets no target and no file */
            s->ext_executable = string_of(attr(attrs, count, NULL, "Executable"));
            if (!executable_usable(s, s->ext_executable)) s->ext_executable.len = 0;
            sub = APPXPKG_EXTENSION_ALIAS;
        }
        else if (is(a->value, a->value_len, "windows.fileTypeAssociation")) sub = APPXPKG_EXTENSION_FILE_TYPES;
        else if (is(a->value, a->value_len, "windows.startupTask")) sub = APPXPKG_EXTENSION_STARTUP_TASK;
        else if (is(a->value, a->value_len, "windows.service"))
        {
            /* a LocalSystem-capable service whose binary is in the package: only for an elevated installer */
            s->ext_executable = string_of(attr(attrs, count, NULL, "Executable"));
            s->ext_service_seen = FALSE;
            if (!extension_executable(s, s->ext_executable, APPXPKG_E_MANIFEST_SERVICE)) return FALSE;
            m->needs_elevation = TRUE;
            sub = APPXPKG_EXTENSION_SERVICE;
        }
        else return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN);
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
            status = check_protocol(a->value, a->value_len);
            /* a scheme of the system (http, ms-settings, shell ...): the package is taken, as Windows takes it (row P08w), and the scheme is
             * not recorded: nothing is ever registered for it, so it cannot be hijacked */
            if (status == APPXPKG_E_MANIFEST_PROTOCOL_RESERVED) break;
            if (status) return manifest_fail(s, status);
            if (!add_extension(s, APPXPKG_EXTENSION_PROTOCOL, category, string_of(a))) return FALSE;
        }
        else if (s->sub[depth - 1] == APPXPKG_EXTENSION_ALIAS && is(local, local_len, "AppExecutionAlias"))
            kind = K_ALIASES;
        else if (s->sub[depth - 1] == APPXPKG_EXTENSION_STARTUP_TASK && is(local, local_len, "StartupTask"))
        {
            struct appxpkg_string id = string_of(attr(attrs, count, NULL, "TaskId"));
            BOOL enabled = FALSE;

            /* the TaskId names the task's state key: a key name, once per package */
            if (!id.len || id.len > 255 || !key_name_ok(id) ||
                extension_name_taken(s, APPXPKG_EXTENSION_STARTUP_TASK, id))
                return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
            if ((a = attr(attrs, count, NULL, "Enabled")) && !parse_boolean(string_of(a), &enabled))
                return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
            if (!add_extension(s, APPXPKG_EXTENSION_STARTUP_TASK, category, id)) return FALSE;
            if (enabled) last_extension(s)->flags |= APPXPKG_EXT_ENABLED;
        }
        else if (s->sub[depth - 1] == APPXPKG_EXTENSION_SERVICE && is(local, local_len, "Service"))
        {
            struct appxpkg_string name = string_of(attr(attrs, count, NULL, "Name"));
            const struct xml_attr *start = attr(attrs, count, NULL, "StartupType");
            const struct xml_attr *account = attr(attrs, count, NULL, "StartAccount");
            DWORD flags;

            /* a service name once per package (the service manager compares names without case) */
            if (s->ext_service_seen || !service_name_ok(name) || !start || !account ||
                extension_name_taken(s, APPXPKG_EXTENSION_SERVICE, name))
                return manifest_fail(s, APPXPKG_E_MANIFEST_SERVICE);
            if (is(start->value, start->value_len, "auto")) flags = APPXPKG_SVC_START_AUTO;
            else if (is(start->value, start->value_len, "manual")) flags = APPXPKG_SVC_START_MANUAL;
            else if (is(start->value, start->value_len, "disabled")) flags = APPXPKG_SVC_START_DISABLED;
            else return manifest_fail(s, APPXPKG_E_MANIFEST_SERVICE);
            if (is(account->value, account->value_len, "localSystem")) flags |= APPXPKG_SVC_LOCAL_SYSTEM;
            else if (is(account->value, account->value_len, "localService")) flags |= APPXPKG_SVC_LOCAL_SERVICE;
            else if (is(account->value, account->value_len, "networkService")) flags |= APPXPKG_SVC_NETWORK_SERVICE;
            else return manifest_fail(s, APPXPKG_E_MANIFEST_SERVICE);
            if (!add_extension(s, APPXPKG_EXTENSION_SERVICE, category, name)) return FALSE;
            last_extension(s)->value = s->ext_executable;
            last_extension(s)->flags = flags;
            s->ext_service_seen = TRUE;
        }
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
            last_extension(s)->value = s->ext_executable;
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
    case K_PKG_EXTENSIONS:
        /* package-level extensions: only firewall rules (for an elevated installer) */
        if (!family || !is(local, local_len, "Extension")) break;
        if (!(a = attr(attrs, count, NULL, "Category"))) return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION);
        if (!is(a->value, a->value_len, "windows.firewallRules"))
            return manifest_fail(s, APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN);
        m->needs_elevation = TRUE;
        kind = K_PKG_EXTENSION;
        break;
    case K_PKG_EXTENSION:
        if (!family || !is(local, local_len, "FirewallRules")) break;
        s->fw_executable = string_of(attr(attrs, count, NULL, "Executable"));
        s->fw_rules = 0;
        if (!extension_executable(s, s->fw_executable, APPXPKG_E_MANIFEST_FIREWALL)) return FALSE;
        kind = K_FIREWALL_RULES;
        break;
    case K_FIREWALL_RULES:
    {
        struct appxpkg_string category = { "windows.firewallRules", sizeof("windows.firewallRules") - 1 }, p;
        const struct xml_attr *dir = attr(attrs, count, NULL, "Direction");
        const struct xml_attr *proto = attr(attrs, count, NULL, "IPProtocol");
        WORD port_min, port_max, remote_min, remote_max;
        DWORD flags = 0, i;

        if (!family || !is(local, local_len, "Rule")) break;
        if (!dir || !proto) return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        if (is(dir->value, dir->value_len, "in")) flags |= APPXPKG_FW_IN;
        else if (is(dir->value, dir->value_len, "out")) flags |= APPXPKG_FW_OUT;
        else return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        if (is(proto->value, proto->value_len, "TCP")) flags |= APPXPKG_FW_TCP;
        else if (is(proto->value, proto->value_len, "UDP")) flags |= APPXPKG_FW_UDP;
        else return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        /* Profile: "all", or space-separated domain / private / public */
        p = string_of(attr(attrs, count, NULL, "Profile"));
        if (!p.len) return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        for (i = 0; i < p.len;)
        {
            DWORD j = i;

            while (j < p.len && p.text[j] != ' ') j++;
            if (is(p.text + i, j - i, "all")) flags |= APPXPKG_FW_DOMAIN | APPXPKG_FW_PRIVATE | APPXPKG_FW_PUBLIC;
            else if (is(p.text + i, j - i, "domain")) flags |= APPXPKG_FW_DOMAIN;
            else if (is(p.text + i, j - i, "private")) flags |= APPXPKG_FW_PRIVATE;
            else if (is(p.text + i, j - i, "public")) flags |= APPXPKG_FW_PUBLIC;
            else return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
            i = j + 1;
        }
        if (!port_of(attr(attrs, count, NULL, "LocalPortMin"), 0, &port_min) ||
            !port_of(attr(attrs, count, NULL, "LocalPortMax"), 65535, &port_max) || port_min > port_max ||
            !port_of(attr(attrs, count, NULL, "RemotePortMin"), 0, &remote_min) ||
            !port_of(attr(attrs, count, NULL, "RemotePortMax"), 65535, &remote_max) || remote_min > remote_max)
            return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        if (!add_extension(s, APPXPKG_EXTENSION_FIREWALL_RULE, category, s->fw_executable)) return FALSE;
        last_extension(s)->application = APPXPKG_PACKAGE_LEVEL;
        last_extension(s)->flags = flags;
        last_extension(s)->port_min = port_min;
        last_extension(s)->port_max = port_max;
        last_extension(s)->remote_min = remote_min;
        last_extension(s)->remote_max = remote_max;
        s->fw_rules++;
        break;
    }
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
    while (s.len && appxpkg_xml_space(*s.text)) s.text++, s.len--;
    while (s.len && appxpkg_xml_space(s.text[s.len - 1])) s.len--;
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
    case K_EXTENSION:
        if (s->sub[depth] == APPXPKG_EXTENSION_SERVICE && !s->ext_service_seen)
            return manifest_fail(s, APPXPKG_E_MANIFEST_SERVICE);
        break;
    case K_FIREWALL_RULES:
        if (!s->fw_rules) return manifest_fail(s, APPXPKG_E_MANIFEST_FIREWALL);
        break;
    case K_PROPERTY:
        /* the text of a property, without the white space around it */
        while (text.len && appxpkg_xml_space(*text.text)) text.text++, text.len--;
        while (text.len && appxpkg_xml_space(text.text[text.len - 1])) text.len--;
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
        while (text.len && appxpkg_xml_space(*text.text)) text.text++, text.len--;
        while (text.len && appxpkg_xml_space(text.text[text.len - 1])) text.len--;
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
        /* a service needs the packagedServices capability (measured: a localSystem service without the service
         * capabilities is an invalid manifest for every caller, row M36-42 S2; packagedServices alone takes a
         * localService one, S3). Whether localSystem also needs localSystemServices: VERIFY ON ORACLE. */
        if (!(m->capability_set & APPXPKG_CAP_PACKAGED_SERVICES))
        {
            DWORD i;

            for (i = 0; i < m->extension_count; i++)
                if (m->extensions[i].kind == APPXPKG_EXTENSION_SERVICE)
                    return manifest_fail(s, APPXPKG_E_MANIFEST_SERVICE_CAPABILITY);
        }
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
    if (!appxpkg_xml_walk(&handler, &w, &s, data, len) && !s.status) s.status = APPXPKG_E_MANIFEST_XML;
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
    if (e->usize > pkg->limits.max_manifest_size) return APPXPKG_E_MANIFEST_XML;
    buf.cap = (DWORD)e->usize;
    if (!(buf.data = malloc(buf.cap ? buf.cap : 1))) return APPXPKG_E_NO_MEMORY;
    if (!appxpkg_read_part(pkg, e, pkg->limits.max_manifest_size, appxpkg_buffer_sink, &buf) || buf.len != buf.cap)
    {
        free(buf.data);
        return GetLastError() == ERROR_OUTOFMEMORY ? APPXPKG_E_NO_MEMORY : APPXPKG_E_CONTAINER;
    }
    status = appxpkg_parse_manifest((char *)buf.data, buf.len, table, system_version, manifest);
    if (status) free(buf.data);
    else manifest->data = (char *)buf.data;
    return status;
}

/* Windows' measured answers (Windows 10 19045; appx_apitest rows), per caller class; S_OK: not measured */
HRESULT appxpkg_refusal_hresult(DWORD status, BOOL elevated)
{
    switch (status)
    {
    case APPXPKG_E_MANIFEST_MIN_VERSION:    /* P08i (MinVersion above the system), P08v (packagedClassicApp) */
        return (HRESULT)0x80080204;
    case APPXPKG_E_MANIFEST_ARCHITECTURE:   /* P08e (arm64) */
        return (HRESULT)(elevated ? 0x80073D10 : 0x80073D19);
    case APPXPKG_E_MANIFEST_DEPENDENCY:     /* P08j (a missing framework) */
        return (HRESULT)(elevated ? 0x80073CF3 : 0x80073D19);
    case APPXPKG_E_MANIFEST_SERVICE_CAPABILITY: /* M36-42 S2, standard user and elevated */
        return (HRESULT)0x80080204;
    }
    return S_OK;
}
