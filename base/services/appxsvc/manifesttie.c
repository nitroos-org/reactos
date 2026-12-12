/*
 * PROJECT:     ReactOS Appx deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ties the manifest the writer gets to the signature (review 3c M2, manifest_verified)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>

#include "appxpkg.h"
#include "appxproto.h"
#include "manifesttie.h"

#define MANIFEST_LIMIT (1024 * 1024)

struct manifest_tie
{
    BYTE *data;
    DWORD length, pos;
    LONG index;                 /* the table's file that is AppxManifest.xml, -1 before the table */
};

struct collect { BYTE *data; DWORD length; };

static BOOL collect_manifest(void *context, const BYTE *data, DWORD length)
{
    struct collect *c = context;

    if (length > MANIFEST_LIMIT - c->length) return FALSE;
    memcpy(c->data + c->length, data, length);
    c->length += length;
    return TRUE;
}

BOOL appx_tie_load(HANDLE copy, struct manifest_tie **tie)
{
    struct source src;
    struct package pkg;
    struct collect c;
    struct manifest_tie *t;
    LARGE_INTEGER size;
    BOOL ok = FALSE;

    *tie = NULL;
    memset(&pkg, 0, sizeof(pkg));
    if (!GetFileSizeEx(copy, &size) || size.QuadPart < 0) return FALSE;
    src.file = copy;
    src.mem = NULL;
    src.size = size.QuadPart;
    if (!appxpkg_open_package(&pkg, &src)) return FALSE;
    t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*t));
    c.data = HeapAlloc(GetProcessHeap(), 0, MANIFEST_LIMIT);
    c.length = 0;
    if (t && c.data && pkg.manifest >= 0 && appxpkg_read_part(&pkg, &pkg.entries[pkg.manifest], MANIFEST_LIMIT, collect_manifest, &c))
    {
        t->data = c.data;
        t->length = c.length;
        t->index = -1;
        *tie = t;
        ok = TRUE;
    }
    else
    {
        if (c.data) HeapFree(GetProcessHeap(), 0, c.data);
        if (t) HeapFree(GetProcessHeap(), 0, t);
    }
    appxpkg_free_package(&pkg);
    return ok;
}

BOOL appx_tie_table(struct manifest_tie *tie, const struct appxrec_table *table)
{
    DWORD i;

    tie->index = -1;
    tie->pos = 0;
    for (i = 0; i < table->count; i++)
    {
        if (table->files[i].kind == APPXW_KIND_FOOTPRINT || _wcsicmp(table->files[i].path, L"AppxManifest.xml")) continue;
        if (tie->index != -1 || table->files[i].size != tie->length) { tie->index = -2; break; }
        tie->index = i;
    }
    return tie->index >= 0;
}

BOOL appx_tie_data(struct manifest_tie *tie, DWORD index, const BYTE *data, DWORD length)
{
    if ((LONG)index != tie->index) return TRUE;
    if (length > tie->length - tie->pos || memcmp(data, tie->data + tie->pos, length)) return FALSE;
    tie->pos += length;
    return TRUE;
}

BOOL appx_tie_end(struct manifest_tie *tie, DWORD index)
{
    return (LONG)index != tie->index || tie->pos == tie->length;
}

DWORD appx_tie_parse(struct manifest_tie *tie, const struct appxrec_table *table, struct tie_manifest *out)
{
    static const WORD system_version[4] = { APPXW_SYSTEM_VERSION_0, APPXW_SYSTEM_VERSION_1, APPXW_SYSTEM_VERSION_2, APPXW_SYSTEM_VERSION_3 };
    struct appxpkg_table t;
    char *copy;
    DWORD i, n = 0, status;

    memset(out, 0, sizeof(*out));
    if (!tie->length || tie->length > MANIFEST_LIMIT) return APPXPKG_E_MANIFEST_XML;
    /* the parser changes its buffer and keeps strings in it: it gets a copy (malloc, as the library frees it) */
    copy = malloc(tie->length);
    out->files = malloc(((size_t)table->count + 1) * sizeof(*out->files));
    if (!copy || !out->files)
    {
        free(copy);
        free(out->files);
        out->files = NULL;
        return APPXPKG_E_NO_MEMORY;
    }
    memcpy(copy, tie->data, tie->length);
    for (i = 0; i < table->count; i++)
    {
        struct appxpkg_file *f;

        if (table->files[i].kind != APPXW_KIND_PAYLOAD) continue;
        f = &out->files[n++];
        memset(f, 0, sizeof(*f));
        f->name.path = table->files[i].path;
        f->name.len = table->files[i].path_len;
        f->size = table->files[i].size;
        f->entry = i;
    }
    memset(&t, 0, sizeof(t));
    t.files = out->files;
    t.count = n;
    status = appxpkg_parse_manifest(copy, tie->length, &t, system_version, &out->manifest);
    if (status)
    {
        free(copy);
        free(out->files);
        memset(out, 0, sizeof(*out));
        return status;
    }
    out->manifest.data = copy;
    return ERROR_SUCCESS;
}

void appx_tie_manifest_free(struct tie_manifest *parsed)
{
    appxpkg_free_manifest(&parsed->manifest);
    free(parsed->files);
    memset(parsed, 0, sizeof(*parsed));
}

void appx_tie_free(struct manifest_tie *tie)
{
    if (!tie) return;
    HeapFree(GetProcessHeap(), 0, tie->data);
    HeapFree(GetProcessHeap(), 0, tie);
}
