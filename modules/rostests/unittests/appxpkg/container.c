/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The package reader (sdk/lib/appxpkg) on hostile containers, and the caller's limits
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Every package is built here at run time (stored or deflated parts, classic or zip64 end records, a block map with
 * real SHA-256 block hashes) and then damaged at a known place. A row passes when the reader refuses what it must,
 * takes what it must, and never reads, writes or holds more than its bounds allow (the read sink counts every byte).
 */

#include <apitest.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wincrypt.h>
#include <zlib.h>
#include "appxpkg.h"
#include "container.h"

#define ARRAY(a) (sizeof(a) / sizeof((a)[0]))

static const WORD system_version[4] = { 10, 0, 19045, 0 };

/* ---- building ---- */

void cbuf_add(struct cbuf *b, const void *p, DWORD n)
{
    if (b->n + n > b->cap)
    {
        DWORD cap = (b->n + n) * 2 + 256;
        BYTE *d = realloc(b->d, cap);

        if (!d) { b->failed = TRUE; return; }
        b->d = d;
        b->cap = cap;
    }
    if (n) memcpy(b->d + b->n, p, n);
    b->n += n;
}

void cbuf_addf(struct cbuf *b, const char *fmt, ...)
{
    char tmp[4096];
    va_list args;
    int n;

    va_start(args, fmt);
    n = _vsnprintf(tmp, sizeof(tmp) - 1, fmt, args);
    va_end(args);
    if (n < 0) n = sizeof(tmp) - 1;
    cbuf_add(b, tmp, n);
}

static void a16(struct cbuf *b, DWORD v) { BYTE x[2] = { (BYTE)v, (BYTE)(v >> 8) }; cbuf_add(b, x, 2); }
static void a32(struct cbuf *b, DWORD v) { a16(b, v & 0xffff); a16(b, v >> 16); }
static void a64(struct cbuf *b, ULONGLONG v) { a32(b, (DWORD)v); a32(b, (DWORD)(v >> 32)); }

static void base64(const BYTE *p, DWORD n, char *out)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    DWORD i, o = 0;

    for (i = 0; i < n; i += 3)
    {
        DWORD v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);

        out[o++] = tab[(v >> 18) & 63];
        out[o++] = tab[(v >> 12) & 63];
        out[o++] = i + 1 < n ? tab[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? tab[v & 63] : '=';
    }
    out[o] = 0;
}

const char container_manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
    " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
    " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
    " IgnorableNamespaces=\"uap rescap\">"
    "<Identity Name=\"Test.App\" Publisher=\"CN=Test\" Version=\"1.2.3.4\" ProcessorArchitecture=\"x64\"/>"
    "<Properties><DisplayName>Test</DisplayName><PublisherDisplayName>Test</PublisherDisplayName>"
    "<Logo>Assets\\Logo.png</Logo></Properties>"
    "<Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.17763.0\" "
    "MaxVersionTested=\"10.0.19041.0\"/></Dependencies>"
    "<Resources><Resource Language=\"en-us\"/></Resources>"
    "<Capabilities><rescap:Capability Name=\"runFullTrust\"/></Capabilities>"
    "<Applications><Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"Tool\" Description=\"d\" BackgroundColor=\"transparent\" "
    "Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/>"
    "</Application></Applications></Package>";

static BOOL sha256(const BYTE *p, DWORD n, BYTE out[32])
{
    struct hasher h;

    return appxpkg_hasher_start(&h, CALG_SHA_256) && appxpkg_hasher_add(&h, p, n) && appxpkg_hasher_finish(&h, out, 32);
}

/* the raw deflate stream of DATA (no zlib header), FINISH: with its final block */
static BYTE *deflate_raw(const BYTE *data, DWORD len, BOOL finish, DWORD *out_len)
{
    z_stream z;
    DWORD cap = len + len / 100 + 1024;
    BYTE *out = malloc(cap);

    if (!out) return NULL;
    memset(&z, 0, sizeof(z));
    if (deflateInit2(&z, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
    {
        free(out);
        return NULL;
    }
    z.next_in = (BYTE *)data;
    z.avail_in = len;
    z.next_out = out;
    z.avail_out = cap;
    deflate(&z, finish ? Z_FINISH : Z_SYNC_FLUSH);
    *out_len = cap - z.avail_out;
    deflateEnd(&z);
    return out;
}

/* Builds a package of PARTS (plus the manifest, its block map and [Content_Types].xml unless the part list has them).
 * Records where each structure is in CP. */
BOOL container_build(const struct cpart *parts, DWORD count, DWORD flags, struct container *cp)
{
    struct cpart all[CONTAINER_MAX_PARTS];
    struct cbuf map = { 0 }, dir = { 0 };
    DWORD i, n = 0;
    static const char types[] = "<?xml version=\"1.0\"?><Types/>";

    memset(cp, 0, sizeof(*cp));
    if (count + 3 > CONTAINER_MAX_PARTS) return FALSE;
    for (i = 0; i < count; i++) all[n++] = parts[i];
    if (!(flags & CB_NO_MANIFEST))
    {
        memset(&all[n], 0, sizeof(all[n]));
        all[n].zip_name = "AppxManifest.xml";
        all[n].map_name = "AppxManifest.xml";
        all[n].data = (const BYTE *)container_manifest;
        all[n].len = sizeof(container_manifest) - 1;
        all[n++].deflate = (flags & CB_DEFLATE) != 0;
    }

    cbuf_addf(&map, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<BlockMap "
              "xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" "
              "HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">");
    for (i = 0; i < n; i++)
    {
        DWORD blocks = (all[i].len + 65535) / 65536, b;
        DWORD lfh = 30 + (DWORD)strlen(all[i].zip_name ? all[i].zip_name : all[i].map_name);

        if (!all[i].map_name) continue;
        cbuf_addf(&map, "<File Name=\"%s\" Size=\"%lu\" LfhSize=\"%lu\">", all[i].map_name, all[i].len,
                  lfh + (all[i].zip64 ? 20 : 0));
        for (b = 0; b < blocks; b++)
        {
            BYTE hash[32];
            char b64[64];
            DWORD off = b * 65536, len = min(65536, all[i].len - off);

            if (!sha256(all[i].data + off, len, hash)) goto fail;
            base64(hash, 32, b64);
            if (all[i].deflate) cbuf_addf(&map, "<Block Hash=\"%s\"/>", b64);
            else cbuf_addf(&map, "<Block Hash=\"%s\" Size=\"%lu\"/>", b64, len);
        }
        cbuf_addf(&map, "</File>");
        for (b = 0; b < all[i].map_twice; b++)
            cbuf_addf(&map, "<File Name=\"%s\" Size=\"0\" LfhSize=\"%lu\"/>", all[i].map_name, lfh);
    }
    cbuf_addf(&map, "</BlockMap>");
    if (!(flags & CB_NO_BLOCK_MAP))
    {
        memset(&all[n], 0, sizeof(all[n]));
        all[n].zip_name = "AppxBlockMap.xml";
        all[n].data = map.d;
        all[n].len = map.n;
        all[n++].deflate = (flags & CB_DEFLATE) != 0;
    }
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "[Content_Types].xml";
    all[n].data = (const BYTE *)types;
    all[n++].len = sizeof(types) - 1;

    for (i = 0; i < n; i++)
    {
        DWORD crc = crc32(0, all[i].data, all[i].len), name_len = (DWORD)strlen(all[i].zip_name), clen = all[i].len;
        BYTE *cdata = NULL;
        BOOL z64 = all[i].zip64;

        if (all[i].deflate && all[i].cdata)
        {
            /* given compressed bytes (a damaged stream) */
            if (!(cdata = malloc(all[i].clen ? all[i].clen : 1))) goto fail;
            memcpy(cdata, all[i].cdata, all[i].clen);
            clen = all[i].clen;
        }
        else if (all[i].deflate && !(cdata = deflate_raw(all[i].data, all[i].len, TRUE, &clen))) goto fail;
        cp->local[i] = cp->data.n;
        cbuf_add(&cp->data, "PK\3\4", 4); a16(&cp->data, z64 ? 45 : 20); a16(&cp->data, 0);
        a16(&cp->data, all[i].deflate ? 8 : 0); a32(&cp->data, 0); a32(&cp->data, crc);
        a32(&cp->data, z64 ? 0xffffffff : clen); a32(&cp->data, z64 ? 0xffffffff : all[i].len);
        a16(&cp->data, name_len); a16(&cp->data, z64 ? 20 : 0);
        cbuf_add(&cp->data, all[i].zip_name, name_len);
        if (z64) { a16(&cp->data, 1); a16(&cp->data, 16); a64(&cp->data, all[i].len); a64(&cp->data, clen); }
        cp->payload[i] = cp->data.n;
        cbuf_add(&cp->data, cdata ? cdata : all[i].data, clen);
        free(cdata);
        cp->dirent[i] = dir.n;
        cbuf_add(&dir, "PK\1\2", 4); a16(&dir, 45); a16(&dir, z64 ? 45 : 20); a16(&dir, 0);
        a16(&dir, all[i].deflate ? 8 : 0); a32(&dir, 0); a32(&dir, crc);
        a32(&dir, z64 ? 0xffffffff : clen); a32(&dir, z64 ? 0xffffffff : all[i].len);
        a16(&dir, name_len); a16(&dir, z64 ? 28 : 0); a16(&dir, 0); a16(&dir, 0); a16(&dir, 0); a32(&dir, 0);
        a32(&dir, z64 ? 0xffffffff : cp->local[i]);
        cbuf_add(&dir, all[i].zip_name, name_len);
        if (z64)
        {
            a16(&dir, 1); a16(&dir, 24); a64(&dir, all[i].len); a64(&dir, clen); a64(&dir, cp->local[i]);
        }
    }
    cp->count = n;
    cp->dir_offset = cp->data.n;
    for (i = 0; i < n; i++) cp->dirent[i] += cp->dir_offset;
    cbuf_add(&cp->data, dir.d, dir.n);
    if (flags & CB_ZIP64_END)
    {
        cp->end64 = cp->data.n;
        cbuf_add(&cp->data, "PK\6\6", 4); a64(&cp->data, 44); a16(&cp->data, 45); a16(&cp->data, 45);
        a32(&cp->data, 0); a32(&cp->data, 0); a64(&cp->data, n); a64(&cp->data, n); a64(&cp->data, dir.n);
        a64(&cp->data, cp->dir_offset);
        cp->locator = cp->data.n;
        cbuf_add(&cp->data, "PK\6\7", 4); a32(&cp->data, 0); a64(&cp->data, cp->end64); a32(&cp->data, 1);
    }
    cp->end = cp->data.n;
    cbuf_add(&cp->data, "PK\5\6", 4); a16(&cp->data, 0); a16(&cp->data, 0);
    a16(&cp->data, (flags & CB_ZIP64_END) ? 0xffff : n); a16(&cp->data, (flags & CB_ZIP64_END) ? 0xffff : n);
    a32(&cp->data, (flags & CB_ZIP64_END) ? 0xffffffff : dir.n);
    a32(&cp->data, (flags & CB_ZIP64_END) ? 0xffffffff : cp->dir_offset);
    a16(&cp->data, 0);
    free(map.d);
    free(dir.d);
    return !cp->data.failed;
fail:
    free(map.d);
    free(dir.d);
    free(cp->data.d);
    memset(cp, 0, sizeof(*cp));
    return FALSE;
}

void container_free(struct container *cp)
{
    free(cp->data.d);
    memset(cp, 0, sizeof(*cp));
}

void put16(BYTE *p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
void put32(BYTE *p, DWORD v) { put16(p, v & 0xffff); put16(p + 2, v >> 16); }
void put64(BYTE *p, ULONGLONG v) { put32(p, (DWORD)v); put32(p + 4, (DWORD)(v >> 32)); }

/* ---- reading ---- */

struct count_sink
{
    ULONGLONG got, limit;
    BOOL over;
};

static BOOL count_bytes(void *context, const BYTE *data, DWORD len)
{
    struct count_sink *s = context;

    (void)data;
    s->got += len;
    if (s->got > s->limit) s->over = TRUE;
    return TRUE;
}

/* Everything a deployment would read from the bytes: open, every part, table, manifest. The answer: 0 opened and
 * every step taken, else the first refusal (1 open, 100 + part, 200 + table status, 300 + manifest status).
 * *OVER: a part gave more bytes than the limit it was read with plus one chunk (never expected). */
DWORD container_read_all(const BYTE *data, ULONGLONG size, const struct appxpkg_limits *limits, ULONGLONG part_limit,
                         ULONGLONG max_file_size, BOOL *over)
{
    struct source src;
    struct package pkg;
    struct appxpkg_table table;
    struct appxpkg_manifest manifest;
    DWORD i, status = 0;

    *over = FALSE;
    memset(&src, 0, sizeof(src));
    src.mem = data;
    src.size = size;
    if (!appxpkg_open_package_ex(&pkg, &src, limits)) return 1;
    for (i = 0; i < pkg.count; i++)
    {
        struct count_sink s = { 0, part_limit, FALSE };

        if (!appxpkg_read_part(&pkg, &pkg.entries[i], part_limit, count_bytes, &s))
        {
            if (!status) status = 100 + min(i, 99);
        }
        if (s.over || s.got > pkg.entries[i].usize + 65536) *over = TRUE;
    }
    if (!status)
    {
        DWORD t = appxpkg_read_table(&pkg, max_file_size, &table);

        if (t) status = 200 + t;
        else
        {
            DWORD m = appxpkg_read_manifest(&pkg, &table, system_version, &manifest);

            if (m) status = 300 + m;
            else appxpkg_free_manifest(&manifest);
            appxpkg_free_table(&table);
        }
    }
    appxpkg_free_package(&pkg);
    return status;
}

static const BYTE tool_exe[] = "MZ this is not a program";

static const struct cpart base_parts[] =
{
    { "app/Tool.exe", "app\\Tool.exe", tool_exe, sizeof(tool_exe) },
    { "Assets/Logo.png", "Assets\\Logo.png", (const BYTE *)"png", 3 },
};

static DWORD read_built(const struct cpart *parts, DWORD count, DWORD flags, const struct appxpkg_limits *limits)
{
    struct container cp;
    DWORD status;
    BOOL over;

    if (!container_build(parts, count, flags, &cp)) return 999;
    status = container_read_all(cp.data.d, cp.data.n, limits, 1024 * 1024, 1024 * 1024, &over);
    ok(!over, "a part gave more than its limit\n");
    container_free(&cp);
    return status;
}

/* ---- rows ---- */

static void test_taken(void)
{
    DWORD status;

    status = read_built(base_parts, ARRAY(base_parts), 0, NULL);
    ok(status == 0, "stored package: %lu\n", status);
    status = read_built(base_parts, ARRAY(base_parts), CB_DEFLATE, NULL);
    ok(status == 0, "deflated package: %lu\n", status);
    status = read_built(base_parts, ARRAY(base_parts), CB_ZIP64_END, NULL);
    ok(status == 0, "zip64 end records: %lu\n", status);
    {
        struct cpart p[ARRAY(base_parts)];

        memcpy(p, base_parts, sizeof(p));
        p[0].zip64 = TRUE;
        status = read_built(p, ARRAY(p), CB_ZIP64_END, NULL);
        ok(status == 0, "zip64 entry: %lu\n", status);
    }
}

/* every prefix of a package is refused, and none is read past its end */
static void test_truncated(void)
{
    static const DWORD flag_sets[] = { 0, CB_DEFLATE, CB_ZIP64_END };
    DWORD f, n, refused, total;

    for (f = 0; f < ARRAY(flag_sets); f++)
    {
        struct container cp;

        if (!container_build(base_parts, ARRAY(base_parts), flag_sets[f], &cp))
        {
            ok(0, "build failed\n");
            continue;
        }
        refused = total = 0;
        for (n = 0; n < cp.data.n; n++)
        {
            /* a copy of exactly N bytes: a read past it would touch the heap guard of the copy, not the original */
            BYTE *copy = malloc(n ? n : 1);
            BOOL over;

            memcpy(copy, cp.data.d, n);
            refused += container_read_all(copy, n, NULL, 1024 * 1024, 1024 * 1024, &over) != 0;
            ok(!over, "flags %lu: prefix %lu: a part gave more than its limit\n", flag_sets[f], n);
            free(copy);
            total++;
        }
        ok(refused == total, "flags %lu: %lu of %lu prefixes refused\n", flag_sets[f], refused, total);
        container_free(&cp);
    }
}

/* the end records: the directory placed past the end, sizes that overflow, zip64 fields with absurd values */
static void test_end_records(void)
{
    struct container cp;
    struct
    {
        const char *what;
        DWORD flags;
        DWORD at;       /* 0: classic end record, 1: zip64 end record, 2: zip64 locator */
        DWORD field;    /* byte offset in that record */
        DWORD width;    /* 2, 4 or 8 */
        ULONGLONG value;
        BOOL add_size;  /* value += size of the file */
    } rows[] =
    {
        { "directory offset past the end", 0, 0, 16, 4, 100, TRUE },
        { "directory offset 0xffffffff", 0, 0, 16, 4, 0xffffffff },
        { "directory size 0xffffffff", 0, 0, 12, 4, 0xffffffff },
        { "directory size one more", 0, 0, 12, 4, 0, FALSE },
        { "entry count 0xffff", 0, 0, 10, 2, 0xffff },
        { "entry count 0", 0, 0, 10, 2, 0 },
        { "disk number 1", 0, 0, 4, 2, 1 },
        { "comment longer than the file", 0, 0, 20, 2, 0xffff },
        { "zip64: count 2^63", CB_ZIP64_END, 1, 24, 8, (ULONGLONG)1 << 63 },
        { "zip64: count 1,000,000 in a small directory", CB_ZIP64_END, 1, 24, 8, 1000000 },
        { "zip64: directory size 2^62", CB_ZIP64_END, 1, 40, 8, (ULONGLONG)1 << 62 },
        { "zip64: directory offset 2^64-1", CB_ZIP64_END, 1, 48, 8, ~(ULONGLONG)0 },
        { "zip64: directory offset past the end", CB_ZIP64_END, 1, 48, 8, 4096, TRUE },
        { "zip64: record size 2^64-1", CB_ZIP64_END, 1, 4, 8, ~(ULONGLONG)0 },
        { "zip64: record size 4 GB", CB_ZIP64_END, 1, 4, 8, (ULONGLONG)4 << 30 },
        { "zip64: locator offset past the end", CB_ZIP64_END, 2, 8, 8, 1, TRUE },
        { "zip64: locator offset 2^64-1", CB_ZIP64_END, 2, 8, 8, ~(ULONGLONG)0 },
        { "zip64: locator disk count 7", CB_ZIP64_END, 2, 16, 4, 7 },
    };
    DWORD i;

    for (i = 0; i < ARRAY(rows); i++)
    {
        BYTE *rec;
        DWORD status;
        BOOL over;
        ULONGLONG v;

        if (!container_build(base_parts, ARRAY(base_parts), rows[i].flags, &cp)) { ok(0, "build\n"); continue; }
        rec = cp.data.d + (rows[i].at == 0 ? cp.end : rows[i].at == 1 ? cp.end64 : cp.locator);
        v = rows[i].value + (rows[i].add_size ? cp.data.n : 0);
        if (!strcmp(rows[i].what, "directory size one more")) v = cp.end - cp.dir_offset + 1;
        if (rows[i].width == 2) put16(rec + rows[i].field, (DWORD)v);
        else if (rows[i].width == 4) put32(rec + rows[i].field, (DWORD)v);
        else put64(rec + rows[i].field, v);
        status = container_read_all(cp.data.d, cp.data.n, NULL, 1024 * 1024, 1024 * 1024, &over);
        ok(status == 1, "%s: status %lu, expected the container refused\n", rows[i].what, status);
        ok(!over, "%s: a part gave more than its limit\n", rows[i].what);
        container_free(&cp);
    }
}

/* the entries: sizes and offsets that claim more than the file has, or overflow */
static void test_entries(void)
{
    struct
    {
        const char *what;
        BOOL zip64;
        DWORD field;        /* in the directory entry (or its zip64 extra, 46 + name + 4 + n, when >= 1000) */
        DWORD width;
        ULONGLONG value;
        BOOL local_too;     /* the same value in the local header */
    } rows[] =
    {
        { "compressed size 4 GB in a 1 KB file", FALSE, 20, 4, 0xfffffffe, TRUE },
        { "size 4 GB, compressed 4 GB (stored)", FALSE, 24, 4, 0xfffffffe, TRUE },
        { "local header offset past the end", FALSE, 42, 4, 0x7fffffff },
        { "name length 0xffff", FALSE, 28, 2, 0xffff },
        { "extra length 0xffff", FALSE, 30, 2, 0xffff },
        { "comment length 0xffff", FALSE, 32, 2, 0xffff },
        { "zip64 extra: size 2^64-1", TRUE, 1000, 8, ~(ULONGLONG)0 },
        { "zip64 extra: compressed size 2^63", TRUE, 1008, 8, (ULONGLONG)1 << 63 },
        { "zip64 extra: offset 2^64-1", TRUE, 1016, 8, ~(ULONGLONG)0 },
        { "zip64 extra: size 2^40 + 1", TRUE, 1000, 8, ((ULONGLONG)1 << 40) + 1 },
        { "zip64 marker without the extra", FALSE, 24, 4, 0xffffffff },
    };
    DWORD i;

    for (i = 0; i < ARRAY(rows); i++)
    {
        struct cpart p[ARRAY(base_parts)];
        struct container cp;
        BYTE *e;
        DWORD status, name_len, field;
        BOOL over;

        memcpy(p, base_parts, sizeof(p));
        p[0].zip64 = rows[i].zip64;
        if (!container_build(p, ARRAY(p), rows[i].zip64 ? CB_ZIP64_END : 0, &cp)) { ok(0, "build\n"); continue; }
        e = cp.data.d + cp.dirent[0];
        name_len = e[28] | (e[29] << 8);
        field = rows[i].field >= 1000 ? 46 + name_len + 4 + (rows[i].field - 1000) : rows[i].field;
        if (rows[i].width == 2) put16(e + field, (DWORD)rows[i].value);
        else if (rows[i].width == 4) put32(e + field, (DWORD)rows[i].value);
        else put64(e + field, rows[i].value);
        if (rows[i].local_too && field >= 20 && field < 28)
            put32(cp.data.d + cp.local[0] + field - 2, (DWORD)rows[i].value);
        status = container_read_all(cp.data.d, cp.data.n, NULL, 1024 * 1024, 1024 * 1024, &over);
        ok(status != 0, "%s: taken\n", rows[i].what);
        ok(!over, "%s: a part gave more than its limit\n", rows[i].what);
        container_free(&cp);
    }
}

/* a deflate stream that expands without end, or past what the directory says */
static void test_deflate(void)
{
    const DWORD zeros_len = 64 * 1024 * 1024;
    BYTE *zeros = calloc(1, zeros_len), *stream;
    DWORD stream_len, i;
    struct container cp;
    struct source src;
    struct package pkg;

    if (!zeros) { skip("no memory for the stream\n"); return; }
    /* 64 MB of zeros deflate to about 64 KB: the part says 1,000 bytes */
    stream = NULL;
    {
        struct cpart p[ARRAY(base_parts)];

        memcpy(p, base_parts, sizeof(p));
        p[1].deflate = TRUE;
        p[1].data = zeros;
        p[1].len = 1000;    /* what the block map and the directory say */
        if (!container_build(p, ARRAY(p), 0, &cp)) { ok(0, "build\n"); free(zeros); return; }
    }
    /* replace the part's data by the 64 MB stream: rebuild the file around it */
    stream = deflate_raw(zeros, zeros_len, TRUE, &stream_len);
    ok(stream != NULL, "deflate\n");
    if (stream)
    {
        struct cbuf b = { 0 };
        BYTE *e = cp.data.d + cp.dirent[1];
        DWORD old_clen = e[20] | (e[21] << 8) | (e[22] << 16) | ((DWORD)e[23] << 24), delta;

        delta = stream_len - old_clen;
        cbuf_add(&b, cp.data.d, cp.payload[1]);
        cbuf_add(&b, stream, stream_len);
        cbuf_add(&b, cp.data.d + cp.payload[1] + old_clen, cp.data.n - cp.payload[1] - old_clen);
        /* the sizes and offsets after the part move by DELTA */
        put32(b.d + cp.local[1] + 18, stream_len);
        put32(b.d + cp.dirent[1] + delta + 20, stream_len);
        for (i = 2; i < cp.count; i++) put32(b.d + cp.dirent[i] + delta + 42, cp.local[i] + delta);
        put32(b.d + cp.end + delta + 16, cp.dir_offset + delta);
        memset(&src, 0, sizeof(src));
        src.mem = b.d;
        src.size = b.n;
        ok(appxpkg_open_package(&pkg, &src), "open: %lu\n", GetLastError());
        if (pkg.entries)
        {
            for (i = 0; i < 3; i++)
            {
                /* the part's own size (1,000), a limit of 64 KB, and a limit as large as the stream's output */
                ULONGLONG limit = i == 0 ? 1000 : i == 1 ? 65536 : zeros_len;
                struct count_sink s = { 0, limit, FALSE };
                DWORD t0 = GetTickCount();

                ok(!appxpkg_read_part(&pkg, &pkg.entries[1], limit, count_bytes, &s), "limit %I64u: taken\n", limit);
                ok(s.got <= 1000 + 65536, "limit %I64u: %I64u bytes given before the refusal\n", limit, s.got);
                ok(GetTickCount() - t0 < 2000, "limit %I64u: %lu ms\n", limit, GetTickCount() - t0);
            }
            appxpkg_free_package(&pkg);
        }
        free(b.d);
    }
    free(stream);
    container_free(&cp);

    /* a stream that never ends (no final block): refused when its data ends, after at most the part's size */
    stream = deflate_raw(zeros, 1000, FALSE, &stream_len);
    if (stream)
    {
        struct cpart p[ARRAY(base_parts)];
        DWORD status;
        BOOL over;

        memcpy(p, base_parts, sizeof(p));
        p[1].data = zeros;
        p[1].len = 1000;
        p[1].deflate = TRUE;
        p[1].cdata = stream;
        p[1].clen = stream_len;
        if (container_build(p, ARRAY(p), 0, &cp))
        {
            status = container_read_all(cp.data.d, cp.data.n, NULL, 1024 * 1024, 1024 * 1024, &over);
            ok(status == 101, "stream without its end: status %lu\n", status);
            ok(!over, "stream without its end: a part gave more than its limit\n");
            container_free(&cp);
        }
        free(stream);
    }
    free(zeros);
}

/* the block map against the names: a file named twice, names the path rules refuse */
static void test_names(void)
{
    struct
    {
        const char *what;
        const char *zip_name, *map_name;
        DWORD map_twice;
        DWORD status;
    } rows[] =
    {
        { "block map names a file twice", "a.txt", "a.txt", 1, 200 + APPXPKG_E_DUPLICATE_NAME },
        { "..", "app/../x.txt", "app\\..\\x.txt", 0, 200 + APPXPKG_E_PATH_DOT_SEGMENT },
        { "drive", "C:/x.txt", "C:\\x.txt", 0, 200 + APPXPKG_E_PATH_DRIVE },
        { "device name", "app/CON.txt", "app\\CON.txt", 0, 200 + APPXPKG_E_PATH_DEVICE },
        { "device name, trailing space", "app/aux .txt", "app\\aux .txt", 0, 200 + APPXPKG_E_PATH_DEVICE },
        { "alternate stream", "app/x.txt:s", "app\\x.txt:s", 0, 200 + APPXPKG_E_PATH_STREAM },
        /* not part names (Windows table): nothing is listed under them, so the File has no entry */
        { "escaped separator", "app%2Fx.txt", "app\\x.txt", 0, 200 + APPXPKG_E_TABLE_NO_ENTRY },
        { "literal backslash", "app\\x.txt", "app\\x.txt", 0, 200 + APPXPKG_E_TABLE_NO_ENTRY },
    };
    DWORD i;

    for (i = 0; i < ARRAY(rows); i++)
    {
        struct cpart p[ARRAY(base_parts) + 1];
        DWORD status;

        memcpy(p, base_parts, sizeof(base_parts));
        memset(&p[ARRAY(base_parts)], 0, sizeof(p[0]));
        p[ARRAY(base_parts)].zip_name = rows[i].zip_name;
        p[ARRAY(base_parts)].map_name = rows[i].map_name;
        p[ARRAY(base_parts)].data = (const BYTE *)"x";
        p[ARRAY(base_parts)].len = 1;
        p[ARRAY(base_parts)].map_twice = rows[i].map_twice;
        status = read_built(p, ARRAY(p), 0, NULL);
        /* the signature check's own name rules may refuse the container first: also a refusal */
        ok(status == rows[i].status || status == 1, "%s: status %lu, expected %lu\n", rows[i].what, status,
           rows[i].status);
    }
}

/* 1,000,000 real entries: taken by the default limits, refused by a caller's smaller one, in bounded time */
static void test_many_entries(void)
{
    const DWORD count = 1000000;
    struct cbuf b = { 0 }, dir = { 0 };
    DWORD i, t0, status;
    struct appxpkg_limits limits;
    struct source src;
    struct package pkg;
    char name[16];
    BOOL opened;

    /* empty stored parts e0000000..: local headers, then the directory; no block map, so the container is refused at
     * the block map step, after the directory and the layout were read */
    for (i = 0; i < count && !b.failed && !dir.failed; i++)
    {
        DWORD off = b.n;

        sprintf(name, "e%07lu", i);
        cbuf_add(&b, "PK\3\4", 4); a16(&b, 20); a16(&b, 0); a16(&b, 0); a32(&b, 0); a32(&b, 0); a32(&b, 0); a32(&b, 0);
        a16(&b, 8); a16(&b, 0); cbuf_add(&b, name, 8);
        cbuf_add(&dir, "PK\1\2", 4); a16(&dir, 20); a16(&dir, 20); a16(&dir, 0); a16(&dir, 0); a32(&dir, 0);
        a32(&dir, 0); a32(&dir, 0); a32(&dir, 0); a16(&dir, 8); a16(&dir, 0); a16(&dir, 0); a16(&dir, 0); a16(&dir, 0);
        a32(&dir, 0); a32(&dir, off); cbuf_add(&dir, name, 8);
    }
    if (b.failed || dir.failed) { skip("no memory for 1,000,000 entries\n"); free(b.d); free(dir.d); return; }
    {
        DWORD dir_offset = b.n;

        cbuf_add(&b, dir.d, dir.n);
        free(dir.d);
        /* zip64 end records: the count does not fit 16 bits */
        {
            DWORD end64 = b.n;

            cbuf_add(&b, "PK\6\6", 4); a64(&b, 44); a16(&b, 45); a16(&b, 45); a32(&b, 0); a32(&b, 0); a64(&b, count);
            a64(&b, count); a64(&b, end64 - dir_offset); a64(&b, dir_offset);
            cbuf_add(&b, "PK\6\7", 4); a32(&b, 0); a64(&b, end64); a32(&b, 1);
        }
        cbuf_add(&b, "PK\5\6", 4); a16(&b, 0); a16(&b, 0); a16(&b, 0xffff); a16(&b, 0xffff); a32(&b, 0xffffffff);
        a32(&b, 0xffffffff); a16(&b, 0);
    }
    if (b.failed) { skip("no memory\n"); free(b.d); return; }
    memset(&src, 0, sizeof(src));
    src.mem = b.d;
    src.size = b.n;

    t0 = GetTickCount();
    opened = appxpkg_open_package(&pkg, &src);
    status = GetLastError();
    ok(!opened && status == ERROR_BAD_FORMAT, "1,000,000 entries, default limits: opened %d, error %lu\n", opened, status);
    ok(GetTickCount() - t0 < 20000, "1,000,000 entries: %lu ms\n", GetTickCount() - t0);
    trace("1,000,000 entries (%lu bytes): %lu ms\n", b.n, GetTickCount() - t0);
    if (opened) appxpkg_free_package(&pkg);

    memset(&limits, 0, sizeof(limits));
    limits.max_entries = 1000;
    t0 = GetTickCount();
    opened = appxpkg_open_package_ex(&pkg, &src, &limits);
    ok(!opened && GetLastError() == ERROR_BAD_FORMAT, "1,000,000 entries, limit 1,000: opened %d\n", opened);
    ok(GetTickCount() - t0 < 2000, "limit 1,000: %lu ms\n", GetTickCount() - t0);
    if (opened) appxpkg_free_package(&pkg);

    memset(&limits, 0, sizeof(limits));
    limits.max_directory_size = 1024 * 1024;
    opened = appxpkg_open_package_ex(&pkg, &src, &limits);
    ok(!opened && GetLastError() == ERROR_BAD_FORMAT, "1,000,000 entries, directory limit 1 MB: opened %d\n", opened);
    if (opened) appxpkg_free_package(&pkg);
    free(b.d);
}

/* the status of the table of PKG read with a table limit of LIMIT */
static DWORD table_with(const BYTE *data, DWORD size, ULONGLONG limit)
{
    struct appxpkg_limits limits;
    struct source src;
    struct package pkg;
    struct appxpkg_table table;
    DWORD status;

    memset(&limits, 0, sizeof(limits));
    limits.max_table_size = limit;
    memset(&src, 0, sizeof(src));
    src.mem = data;
    src.size = size;
    if (!appxpkg_open_package_ex(&pkg, &src, &limits)) return 999;
    status = appxpkg_read_table(&pkg, 1 << 20, &table);
    if (!status) appxpkg_free_table(&table);
    appxpkg_free_package(&pkg);
    return status;
}

/* The table limit holds at the moment of a growth too: with 21 files the file array grows from 16 to 32 entries, and
 * during that copy both blocks are held. The smallest limit that takes the table must cover them together; one byte
 * less is refused, and so is every smaller limit tried. */
static void test_table_peak(void)
{
    static char names[20][16], map_names[20][16];
    struct cpart p[20];
    struct container cp;
    ULONGLONG lo = 1, hi = APPXPKG_MAX_TABLE_SIZE, mid;
    DWORD i, status, t0 = GetTickCount();

    for (i = 0; i < 20; i++)
    {
        sprintf(names[i], "p%02lu.txt", i);
        sprintf(map_names[i], "p%02lu.txt", i);
        memset(&p[i], 0, sizeof(p[i]));
        p[i].zip_name = names[i];
        p[i].map_name = map_names[i];
        p[i].data = (const BYTE *)"x";
        p[i].len = 1;
    }
    if (!container_build(p, 20, 0, &cp)) { ok(0, "build\n"); return; }
    status = table_with(cp.data.d, cp.data.n, hi);
    ok(status == 0, "21 files, default limit: status %lu\n", status);
    /* the smallest limit that takes the table (the status only falls from the limit to taken as the limit grows) */
    while (lo < hi)
    {
        mid = lo + (hi - lo) / 2;
        if (table_with(cp.data.d, cp.data.n, mid) == 0) hi = mid;
        else lo = mid + 1;
    }
    ok(table_with(cp.data.d, cp.data.n, lo) == 0, "limit %I64u: not taken\n", lo);
    ok(table_with(cp.data.d, cp.data.n, lo - 1) == APPXPKG_E_TABLE_LIMIT, "limit %I64u: not refused\n", lo - 1);
    for (mid = 1; mid < lo; mid = mid * 3 + 1)
        ok(table_with(cp.data.d, cp.data.n, mid) == APPXPKG_E_TABLE_LIMIT, "limit %I64u: not refused\n", mid);
    /* at least the old (16) and the new (32) block of the file array at once */
    ok(lo >= (16 + 32) * sizeof(struct appxpkg_file), "the smallest limit %I64u is below the file array's growth (%Iu)\n",
       lo, (16 + 32) * sizeof(struct appxpkg_file));
    ok(GetTickCount() - t0 < 60000, "%lu ms\n", GetTickCount() - t0);
    trace("table of 21 files: smallest table limit %I64u bytes, %lu ms\n", lo, GetTickCount() - t0);
    container_free(&cp);
}

/* the caller's limits: each one refuses what is above it, the defaults take what appxpkg_open_package takes */
static void test_limits(void)
{
    struct container cp;
    struct appxpkg_limits limits;
    struct source src;
    struct package pkg;
    struct appxpkg_table table;
    struct appxpkg_manifest manifest;
    DWORD status, dir_size;
    BOOL over;

    if (!container_build(base_parts, ARRAY(base_parts), 0, &cp)) { ok(0, "build\n"); return; }
    dir_size = cp.end - cp.dir_offset;
    memset(&src, 0, sizeof(src));
    src.mem = cp.data.d;
    src.size = cp.data.n;

    /* NULL, zeros and values above the ceilings: the defaults */
    ok(container_read_all(cp.data.d, cp.data.n, NULL, 1 << 20, 1 << 20, &over) == 0, "NULL limits\n");
    memset(&limits, 0, sizeof(limits));
    ok(container_read_all(cp.data.d, cp.data.n, &limits, 1 << 20, 1 << 20, &over) == 0, "zero limits\n");
    memset(&limits, 0xff, sizeof(limits));
    ok(container_read_all(cp.data.d, cp.data.n, &limits, 1 << 20, 1 << 20, &over) == 0, "limits above the ceilings\n");
    ok(appxpkg_open_package_ex(&pkg, &src, &limits), "open\n");
    if (pkg.entries)
    {
        ok(pkg.limits.max_directory_size == MAX_DIRECTORY_SIZE && pkg.limits.max_entries == MAX_ENTRIES &&
           pkg.limits.max_manifest_size == APPXPKG_MAX_MANIFEST_SIZE && pkg.limits.max_table_size == APPXPKG_MAX_TABLE_SIZE,
           "the ceilings are not kept\n");
        appxpkg_free_package(&pkg);
    }

    /* each limit at the package's own value: taken; one below: refused */
    memset(&limits, 0, sizeof(limits));
    limits.max_directory_size = dir_size;
    ok(appxpkg_open_package_ex(&pkg, &src, &limits), "directory limit = size: refused\n");
    if (pkg.entries) appxpkg_free_package(&pkg);
    limits.max_directory_size = dir_size - 1;
    ok(!appxpkg_open_package_ex(&pkg, &src, &limits) && GetLastError() == ERROR_BAD_FORMAT, "directory limit - 1: taken\n");

    memset(&limits, 0, sizeof(limits));
    limits.max_entries = cp.count;
    ok(appxpkg_open_package_ex(&pkg, &src, &limits), "entry limit = count: refused\n");
    if (pkg.entries) appxpkg_free_package(&pkg);
    limits.max_entries = cp.count - 1;
    ok(!appxpkg_open_package_ex(&pkg, &src, &limits), "entry limit - 1: taken\n");

    memset(&limits, 0, sizeof(limits));
    limits.max_block_map_size = 100;
    ok(!appxpkg_open_package_ex(&pkg, &src, &limits), "block map limit 100: taken\n");

    memset(&limits, 0, sizeof(limits));
    limits.max_manifest_size = 100;
    ok(appxpkg_open_package_ex(&pkg, &src, &limits), "manifest limit: the container is refused\n");
    if (pkg.entries)
    {
        status = appxpkg_read_table(&pkg, 1 << 20, &table);
        ok(status == 0, "table: %lu\n", status);
        if (!status)
        {
            status = appxpkg_read_manifest(&pkg, &table, system_version, &manifest);
            ok(status == APPXPKG_E_MANIFEST_XML, "manifest limit 100: %lu\n", status);
            if (!status) appxpkg_free_manifest(&manifest);
            appxpkg_free_table(&table);
        }
        appxpkg_free_package(&pkg);
    }

    memset(&limits, 0, sizeof(limits));
    limits.max_table_size = 64;
    ok(appxpkg_open_package_ex(&pkg, &src, &limits), "table limit: the container is refused\n");
    if (pkg.entries)
    {
        status = appxpkg_read_table(&pkg, 1 << 20, &table);
        ok(status == APPXPKG_E_TABLE_LIMIT, "table limit 64: %lu\n", status);
        if (!status) appxpkg_free_table(&table);
        appxpkg_free_package(&pkg);
    }
    container_free(&cp);
}

START_TEST(container)
{
    test_taken();
    test_truncated();
    test_end_records();
    test_entries();
    test_deflate();
    test_names();
    test_limits();
    test_table_peak();
    test_many_entries();
}
