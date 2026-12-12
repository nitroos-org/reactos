/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The sandboxed package worker: reads a package and sends what it finds to the service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This is the only program that interprets the bytes of a package for the deployment service. It runs on a
 * restricted, low-integrity token in a job; it has a read handle of the package and the write end of a pipe and
 * nothing else. It checks the package (container, block map, manifest, names) and every 64 KB block of every payload
 * file against the block map before the block is sent.
 */

#include <windows.h>
#include <wincrypt.h>
#include <winerror.h>
#include <stdlib.h>
#include <string.h>
#include "appxpkg.h"
#include "../appxproto.h"
#include "worker.h"

/* a record being built */
struct record
{
    BYTE *data;
    DWORD length, capacity;
    BOOL failed;
};

static void put(struct record *r, const void *p, DWORD n)
{
    if (r->failed) return;
    if (n > APPXW_MAX_RECORD - r->length) { r->failed = TRUE; return; }
    if (r->length + n > r->capacity)
    {
        DWORD cap = max(r->capacity * 2, r->length + n + 256);
        BYTE *d = r->data ? realloc(r->data, cap) : malloc(cap);

        if (!d) { r->failed = TRUE; return; }
        r->data = d;
        r->capacity = cap;
    }
    memcpy(r->data + r->length, p, n);
    r->length += n;
}

static void put16(struct record *r, WORD v) { BYTE b[2] = { (BYTE)v, (BYTE)(v >> 8) }; put(r, b, 2); }
static void put32(struct record *r, DWORD v) { put16(r, (WORD)v); put16(r, (WORD)(v >> 16)); }
static void put64(struct record *r, ULONGLONG v) { put32(r, (DWORD)v); put32(r, (DWORD)(v >> 32)); }

static void put_units(struct record *r, const WCHAR *s, DWORD len)
{
    DWORD i;

    put32(r, len);
    for (i = 0; i < len; i++) put16(r, s[i]);
}

/* a manifest string (UTF-8) as a counted UTF-16 string; FALSE: not valid UTF-8 or too long */
static BOOL put_utf8(struct record *r, const struct appxpkg_string *s)
{
    WCHAR *w;
    int n;

    if (s->len == 0) { put32(r, 0); return TRUE; }
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s->text, s->len, NULL, 0);
    if (n <= 0 || n > APPXW_MAX_STRING) return FALSE;
    w = malloc(n * sizeof(WCHAR));
    if (!w) return FALSE;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s->text, s->len, w, n) != n) { free(w); return FALSE; }
    put_units(r, w, n);
    free(w);
    return TRUE;
}

static BOOL send_record(HANDLE pipe, BYTE type, const void *data, DWORD length)
{
    BYTE *buf;
    DWORD written;
    BOOL ok;

    if (length > APPXW_MAX_RECORD) return FALSE;
    buf = malloc(APPXW_HEADER_SIZE + length);
    if (!buf) return FALSE;
    buf[0] = type;
    buf[1] = (BYTE)length; buf[2] = (BYTE)(length >> 8); buf[3] = (BYTE)(length >> 16); buf[4] = (BYTE)(length >> 24);
    if (length) memcpy(buf + APPXW_HEADER_SIZE, data, length);
    ok = WriteFile(pipe, buf, APPXW_HEADER_SIZE + length, &written, NULL) && written == APPXW_HEADER_SIZE + length;
    free(buf);
    return ok;
}

static BOOL send_index(HANDLE pipe, BYTE type, DWORD index)
{
    BYTE b[4] = { (BYTE)index, (BYTE)(index >> 8), (BYTE)(index >> 16), (BYTE)(index >> 24) };

    return send_record(pipe, type, b, 4);
}

static void send_done(HANDLE pipe, DWORD status, DWORD extended)
{
    BYTE b[8];

    b[0] = (BYTE)status; b[1] = (BYTE)(status >> 8); b[2] = (BYTE)(status >> 16); b[3] = (BYTE)(status >> 24);
    b[4] = (BYTE)extended; b[5] = (BYTE)(extended >> 8); b[6] = (BYTE)(extended >> 16); b[7] = (BYTE)(extended >> 24);
    send_record(pipe, APPXW_DONE, b, 8);
}

/* ---- the file being sent: its blocks are checked, then sent ---- */

struct transfer
{
    HANDLE pipe;
    const struct appxpkg_table *table;
    const struct appxpkg_file *file;    /* NULL: a footprint part, sent as it is */
    DWORD in_block, block_number;
    ULONGLONG sent;
    DWORD failure;                      /* the code of what failed (APPXW_E_*) */
    BOOL block_bad;                     /* a block differed: the rest is read (the CRC of the part is checked first), not sent */
    BYTE block[CHUNK];                  /* last: the fields above are cleared for every file */
};

static BOOL flush_block(struct transfer *t)
{
    struct hasher h;
    BYTE hash[MAX_HASH];

    if (!t->in_block) return TRUE;
    if (t->block_bad) { t->in_block = 0; return TRUE; }
    if (t->file)
    {
        const BYTE *expected;
        BOOL ok;

        if (t->block_number >= t->file->blocks || t->table->hash_len > sizeof(hash)) { t->failure = APPXW_E_BLOCK_HASH; return FALSE; }
        expected = t->table->hashes + ((ULONGLONG)t->file->first_block + t->block_number) * t->table->hash_len;
        ok = appxpkg_hasher_start(&h, t->table->alg);
        if (ok)
        {
            ok = appxpkg_hasher_add(&h, t->block, t->in_block);
            ok = appxpkg_hasher_finish(&h, hash, t->table->hash_len) && ok;
            if (!ok) appxpkg_hasher_abort(&h);
        }
        if (!ok) { t->failure = APPXW_E_HASHER; return FALSE; }
        if (memcmp(hash, expected, t->table->hash_len)) { t->block_bad = TRUE; t->in_block = 0; return TRUE; }
    }
    if (!send_record(t->pipe, APPXW_DATA, t->block, t->in_block)) { t->failure = APPXW_E_PIPE; return FALSE; }
    t->sent += t->in_block;
    t->in_block = 0;
    t->block_number++;
    return TRUE;
}

static BOOL transfer_sink(void *context, const BYTE *data, DWORD len)
{
    struct transfer *t = context;

    while (len)
    {
        DWORD n = min(len, CHUNK - t->in_block);

        memcpy(t->block + t->in_block, data, n);
        t->in_block += n;
        data += n;
        len -= n;
        if (t->in_block == CHUNK && !flush_block(t)) return FALSE;
    }
    return TRUE;
}

/* ---- PACKAGE ---- */

static BOOL build_package(struct record *r, const struct appxpkg_manifest *m, const struct appxpkg_table *table)
{
    DWORD i;

    put32(r, m->architecture);
    for (i = 0; i < 4; i++) put16(r, m->version[i]);
    for (i = 0; i < 4; i++) put16(r, m->min_version[i]);
    put32(r, m->full_trust_capability ? 1 : 0);
    put32(r, m->capabilities);
    put32(r, m->capability_set);
    put32(r, m->application_count);
    put32(r, m->extension_count);
    if (!put_utf8(r, &m->name) || !put_utf8(r, &m->publisher) || !put_utf8(r, &m->resource_id) ||
        !put_utf8(r, &m->display_name) || !put_utf8(r, &m->publisher_display_name) || !put_utf8(r, &m->logo))
        return FALSE;
    for (i = 0; i < m->application_count; i++)
    {
        const struct appxpkg_application *a = &m->applications[i];

        if (!put_utf8(r, &a->id) || !put_utf8(r, &a->executable) || !put_utf8(r, &a->display_name)) return FALSE;
        if (!a->file) return FALSE;
        put32(r, (DWORD)(a->file - table->files));
        put32(r, a->kind);
    }
    for (i = 0; i < m->extension_count; i++)
    {
        const struct appxpkg_extension *e = &m->extensions[i];

        put32(r, e->application);
        put32(r, e->kind);
        if (!put_utf8(r, &e->category) || !put_utf8(r, &e->name) || !put_utf8(r, &e->value)) return FALSE;
        put32(r, e->flags);
        put32(r, e->port_min);
        put32(r, e->port_max);
        put32(r, e->remote_min);
        put32(r, e->remote_max);
    }
    return !r->failed;
}

/* ---- the run ---- */

/* what is sent: the payload files of the table, then the footprint parts */
struct item
{
    const WCHAR *path;
    DWORD path_len, kind, entry;
    ULONGLONG size;
    const struct appxpkg_file *file;
};

static DWORD fail(HANDLE pipe, DWORD status, DWORD extended)
{
    send_done(pipe, status, extended);
    return status;
}

DWORD appxwork_run(HANDLE package, HANDLE pipe)
{
    static const WORD system_version[4] = { APPXW_SYSTEM_VERSION_0, APPXW_SYSTEM_VERSION_1, APPXW_SYSTEM_VERSION_2, APPXW_SYSTEM_VERSION_3 };
    struct source src = { package, NULL, 0 };
    struct package pkg;
    struct appxpkg_table table;
    struct appxpkg_manifest manifest;
    struct record rec = { 0 };
    struct transfer *t = NULL;
    struct item *items = NULL;
    WCHAR *footprint_paths[4] = { NULL };
    int footprint[4];
    DWORD status, i, count, result = ERROR_SUCCESS, footprints = 0, index;
    LARGE_INTEGER size;
    BYTE hello[4] = { APPXW_VERSION, 0, 0, 0 };
    BOOL opened = FALSE, have_table = FALSE, have_manifest = FALSE;

    memset(&pkg, 0, sizeof(pkg));
    memset(&table, 0, sizeof(table));
    memset(&manifest, 0, sizeof(manifest));
    if (!send_record(pipe, APPXW_HELLO, hello, 4)) return ERROR_BROKEN_PIPE;

    if (!GetFileSizeEx(package, &size) || size.QuadPart < 0) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, GetLastError()); goto done; }
    src.size = size.QuadPart;
    if (!appxpkg_open_package(&pkg, &src))
    {
        /* a damaged container, or the system failing the worker (a read, memory, the hash provider) */
        status = GetLastError();
        result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, status == ERROR_BAD_FORMAT ? APPXPKG_E_CONTAINER : APPXW_E_SYSTEM | status);
        goto done;
    }
    opened = TRUE;
    status = appxpkg_read_table(&pkg, APPXPKG_MAX_FILE_SIZE, &table);
    if (status) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, status); goto done; }
    have_table = TRUE;
    status = appxpkg_read_manifest(&pkg, &table, system_version, &manifest);
    if (status) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, status); goto done; }
    have_manifest = TRUE;

    /* the footprint parts that are stored with the package, after its files */
    footprint[0] = pkg.content_types;
    footprint[1] = pkg.block_map;
    footprint[2] = pkg.signature;
    footprint[3] = pkg.code_integrity;
    for (i = 0; i < 4; i++) if (footprint[i] >= 0) footprints++;
    count = table.count + footprints;
    if (count > APPXW_MAX_FILES) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, APPXPKG_E_CONTAINER); goto done; }
    items = calloc(count, sizeof(*items));
    t = malloc(sizeof(*t));
    if (!items || !t) { result = fail(pipe, ERROR_INSTALL_FAILED, ERROR_OUTOFMEMORY); goto done; }

    for (index = 0; index < table.count; index++)
    {
        const struct appxpkg_file *f = &table.files[index];

        items[index].path = f->name.path;
        items[index].path_len = f->name.len;
        items[index].kind = APPXW_KIND_PAYLOAD;
        items[index].entry = f->entry;
        items[index].size = f->size;
        items[index].file = f;
    }
    for (i = 0; i < 4; i++)
    {
        const struct entry *e;
        DWORD path_len;

        if (footprint[i] < 0) continue;
        e = &pkg.entries[footprint[i]];
        footprint_paths[i] = malloc(((SIZE_T)e->name_len + 1) * sizeof(WCHAR));
        if (!footprint_paths[i]) { result = fail(pipe, ERROR_INSTALL_FAILED, ERROR_OUTOFMEMORY); goto done; }
        if (e->name_len == 19 && !memcmp(e->name, "[Content_Types].xml", 19))
        {
            /* the one footprint name with brackets, which a part name has not: it is the package's own name for the content types */
            for (path_len = 0; path_len < e->name_len; path_len++) footprint_paths[i][path_len] = (BYTE)e->name[path_len];
            footprint_paths[i][path_len] = 0;
            status = APPXPKG_OK;
        }
        else status = appxpkg_part_to_path(e->name, e->name_len, footprint_paths[i], &path_len);
        if (status) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, status); goto done; }
        status = appxpkg_check_path(footprint_paths[i], path_len);
        if (status) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, status); goto done; }
        items[index].path = footprint_paths[i];
        items[index].path_len = path_len;
        items[index].kind = APPXW_KIND_FOOTPRINT;
        items[index].entry = footprint[i];
        items[index].size = e->usize;
        items[index].file = NULL;
        index++;
    }

    if (!build_package(&rec, &manifest, &table))
    { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, APPXPKG_E_MANIFEST_LIMIT); goto done; }
    if (!send_record(pipe, APPXW_PACKAGE, rec.data, rec.length)) { result = ERROR_BROKEN_PIPE; goto done; }
    rec.length = 0;
    put32(&rec, count);
    put32(&rec, 0);
    if (rec.failed || !send_record(pipe, APPXW_TABLE_BEGIN, rec.data, rec.length)) { result = ERROR_BROKEN_PIPE; goto done; }
    for (index = 0; index < count; index++)
    {
        rec.length = 0;
        put32(&rec, index);
        put32(&rec, items[index].kind);
        put64(&rec, items[index].size);
        put_units(&rec, items[index].path, items[index].path_len);
        if (rec.failed || !send_record(pipe, APPXW_TABLE_FILE, rec.data, rec.length)) { result = ERROR_BROKEN_PIPE; goto done; }
    }

    for (index = 0; index < count; index++)
    {
        struct item *it = &items[index];
        BOOL ok;

        if (!send_index(pipe, APPXW_FILE, index)) { result = ERROR_BROKEN_PIPE; goto done; }
        memset(t, 0, FIELD_OFFSET(struct transfer, block));
        t->pipe = pipe;
        t->table = &table;
        t->file = it->file;
        ok = appxpkg_read_part(&pkg, &pkg.entries[it->entry], it->size, transfer_sink, t) && flush_block(t);
        if (!ok)
        {
            if (t->failure == APPXW_E_PIPE) { result = ERROR_BROKEN_PIPE; goto done; }
            result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, t->failure ? t->failure : GetLastError() == ERROR_CRC ? APPXW_E_CRC : APPXW_E_PART_READ);
            goto done;
        }
        if (t->block_bad) { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, APPXW_E_BLOCK_HASH); goto done; }
        /* all the bytes of the file, and (payload) exactly the blocks of the block map */
        if (t->sent != it->size || (it->file && t->block_number != it->file->blocks))
        { result = fail(pipe, ERROR_INSTALL_INVALID_PACKAGE, APPXW_E_BLOCK_HASH); goto done; }
        if (!send_index(pipe, APPXW_END, index)) { result = ERROR_BROKEN_PIPE; goto done; }
    }
    send_done(pipe, 0, 0);

done:
    free(rec.data);
    free(items);
    free(t);
    for (i = 0; i < 4; i++) free(footprint_paths[i]);
    if (have_manifest) appxpkg_free_manifest(&manifest);
    if (have_table) appxpkg_free_table(&table);
    if (opened) appxpkg_free_package(&pkg);
    return result;
}
