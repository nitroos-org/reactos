/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Releases made in memory for the update engine tests (real gzip blobs, no signatures): shared by the transaction tests against the
 *              fake file system and the tests on a real volume.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <zlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"
#include "nu_txn.h"

#define PAD "................................................................"

/* ---- a release made in memory, with real gzip blobs ---- */
typedef struct trel
{
    nu_file    files[12];
    char       dest[12][64];
    char      *plain[12];
    uint8_t   *gz[12];
    size_t     gzlen[12];
    size_t     n;
    nu_release rel;
    unsigned   blob_gets;
} trel;

static uint8_t *t_gzip(const void *in, size_t n, size_t *outlen)
{
    z_stream z;
    uint8_t *out;
    memset(&z, 0, sizeof(z));
    deflateInit2(&z, 6, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY);
    out = malloc(deflateBound(&z, (uLong)n) + 64);
    z.next_in = (Bytef *)in; z.avail_in = (uInt)n;
    z.next_out = out; z.avail_out = (uInt)(deflateBound(&z, (uLong)n) + 64);
    deflate(&z, Z_FINISH);
    *outlen = z.total_out;
    deflateEnd(&z);
    return out;
}

static void trel_init(trel *r, int64_t seq)
{
    memset(r, 0, sizeof(*r));
    r->rel.seq = seq;
    r->rel.os_version = "test";
    r->rel.files = r->files;
}

static void trel_add(trel *r, const char *dest, const char *content, int cfg)
{
    nu_file *f = &r->files[r->n];
    strcpy(r->dest[r->n], dest);
    r->plain[r->n] = strdup(content);
    r->gz[r->n] = t_gzip(content, strlen(content), &r->gzlen[r->n]);
    f->dest = r->dest[r->n];
    nu_sha256_buf(content, strlen(content), f->sha256);
    f->size = strlen(content);
    nu_sha256_buf(r->gz[r->n], r->gzlen[r->n], f->blob_sha256);
    f->blob_size = r->gzlen[r->n];
    f->is_config = cfg;
    strcpy(f->attrs, "A");
    r->n++;
    r->rel.nfiles = r->n;
}

static void trel_free(trel *r)
{
    for (size_t i = 0; i < r->n; i++) { free(r->plain[i]); free(r->gz[i]); }
}

static int blob_get(void *ctx, const nu_file *f, uint8_t **blob, size_t *len)
{
    trel *r = ctx;
    for (size_t i = 0; i < r->n; i++)
        if (&r->files[i] == f)
        {
            r->blob_gets++;
            *blob = malloc(r->gzlen[i]);
            memcpy(*blob, r->gz[i], r->gzlen[i]);
            *len = r->gzlen[i];
            return NU_OK;
        }
    return NU_E_MISSING;
}

typedef struct expect { const char *dest; const char *content; } expect;     /* content NULL: the file is absent */

#define HOSTS_USER "127.0.0.1 localhost\n10.0.0.1 mybox " PAD "\n"
static const expect X_OLD[] =
{
    { "system32/a.dll", "A1" PAD }, { "system32/b.dll", "B1" PAD }, { "system32/drivers/etc/hosts", HOSTS_USER },
    { "win.ini", "W1" PAD }, { "system32/old.dll", "O1" PAD }, { "system32/same.dll", "S1" PAD }, { "bin/new.dll", NULL }
};
static const expect X_NEW[] =
{
    { "system32/a.dll", "A2" PAD }, { "system32/b.dll", "B2" PAD }, { "system32/drivers/etc/hosts", HOSTS_USER },
    { "win.ini", "W2" PAD }, { "system32/old.dll", NULL }, { "system32/same.dll", "S1" PAD }, { "bin/new.dll", "N2" PAD }
};
#define NX (sizeof(X_OLD) / sizeof(X_OLD[0]))

static void build_r1(trel *r)
{
    trel_init(r, 1);
    trel_add(r, "system32/a.dll", "A1" PAD, 0);
    trel_add(r, "system32/b.dll", "B1" PAD, 0);
    trel_add(r, "system32/drivers/etc/hosts", "127.0.0.1 localhost\n", 1);
    trel_add(r, "win.ini", "W1" PAD, 1);
    trel_add(r, "system32/old.dll", "O1" PAD, 0);
    trel_add(r, "system32/same.dll", "S1" PAD, 0);
}

static void build_r2(trel *r)
{
    trel_init(r, 2);
    trel_add(r, "system32/a.dll", "A2" PAD, 0);
    trel_add(r, "system32/b.dll", "B2" PAD, 0);
    trel_add(r, "system32/drivers/etc/hosts", "127.0.0.1 localhost\n# release 2\n", 1);
    trel_add(r, "win.ini", "W2" PAD, 1);
    trel_add(r, "bin/new.dll", "N2" PAD, 0);
    trel_add(r, "system32/same.dll", "S1" PAD, 0);
}

