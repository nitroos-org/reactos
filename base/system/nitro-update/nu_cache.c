/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The download cache: a directory of the file system backend that only administrators can write in, and the
 *              verification of a blob that sits in it (on the bytes that are held, never on a file that can change)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include "nu_win.h"

/* "<cache>/<what>" with the blob name when f is given ("" cache: the root of the backend) */
int nu_cache_path(char *out, size_t cap, const char *cache_rel, const char *what, const nu_file *f, const char *suffix)
{
    char hex[65] = "";
    int n;

    if (f)
        nu_hex(f->blob_sha256, 32, hex);
    n = snprintf(out, cap, "%s%s%s%s%s%s", cache_rel, cache_rel[0] ? "/" : "", what, f ? "/" : "", hex, suffix ? suffix : "");
    return n > 0 && (size_t)n < cap;
}

/* the cache and its blobs directory exist, and only administrators can write in them; NU_OK, NU_E_DIR_REFUSED or NU_E_FS */
int nu_cache_prepare(nu_fs *fs, const char *cache_rel)
{
    char d[300];
    int r;

    if (!fs->mkdirs || !fs->dir_trusted)
        return NU_E_FS;
    if (!nu_cache_path(d, sizeof(d), cache_rel, "blobs", NULL, NULL))
        return NU_E_FS;
    if (cache_rel[0])
    {
        r = fs->dir_trusted(fs->ctx, cache_rel);        /* a directory that is there is judged before anything is made in it */
        if (r != NU_FS_OK && r != NU_FS_NOENT)
            return NU_E_DIR_REFUSED;
    }
    r = fs->dir_trusted(fs->ctx, d);
    if (r != NU_FS_OK && r != NU_FS_NOENT)
        return NU_E_DIR_REFUSED;
    if (fs->mkdirs(fs->ctx, d))
        return NU_E_FS;
    if ((cache_rel[0] && fs->dir_trusted(fs->ctx, cache_rel) != NU_FS_OK) || fs->dir_trusted(fs->ctx, d) != NU_FS_OK)
        return NU_E_DIR_REFUSED;
    return NU_OK;
}

int nu_cache_read_blob(const nu_file *f, nu_fs *fs, const char *cache_rel, uint8_t **data, size_t *len)
{
    char p[360];
    uint8_t *b = NULL;
    size_t n = 0;
    int r, rc;

    *data = NULL;
    *len = 0;
    if (!nu_cache_path(p, sizeof(p), cache_rel, "blobs", f, NULL))
        return NU_E_MISSING;
    rc = nu_cache_prepare(fs, cache_rel);
    if (rc)
        return rc;
    if (f->blob_size > (uint64_t)NU_TXN_MAX_FILE + (uint64_t)(NU_TXN_MAX_FILE / 8))
        return NU_E_BLOB_SIZE;
    r = fs->read(fs->ctx, p, &b, &n, (size_t)f->blob_size + 1);
    if (r == NU_FS_NOENT)
        return NU_E_MISSING;
    if (r == NU_FS_ERR)
        return NU_E_BLOB_SIZE;                          /* larger than the signed size, or unreadable */
    if (r)
        return NU_E_FS;
    if (n != f->blob_size)
    {
        free(b);
        return NU_E_BLOB_SIZE;
    }
    rc = nu_verify_blob(f, b, n, NULL, NULL);
    if (rc)
    {
        free(b);
        return rc;
    }
    *data = b;
    *len = n;
    return NU_OK;
}

int nu_cache_verify_blob(const nu_file *f, nu_fs *fs, const char *cache_rel)
{
    uint8_t *b;
    size_t n;
    int rc = nu_cache_read_blob(f, fs, cache_rel, &b, &n);

    if (!rc)
        free(b);
    return rc;
}
