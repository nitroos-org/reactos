/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test vector runner
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include "nu_vecrun.h"

static char *dupn(const char *s, size_t n)
{
    char *r = malloc(n + 1);
    if (r)
    {
        memcpy(r, s, n);
        r[n] = 0;
    }
    return r;
}

nu_vfile *nu_vec_add(nu_vec *v, const char *path, const uint8_t *data, size_t len)
{
    nu_vfile *nf = realloc(v->files, (v->nfiles + 1) * sizeof(*nf));
    nu_vfile *f;
    if (!nf)
        return NULL;
    v->files = nf;
    f = &nf[v->nfiles];
    f->path = dupn(path, strlen(path));
    f->data = malloc(len ? len : 1);
    if (!f->path || !f->data)
        return NULL;
    memcpy(f->data, data, len);
    f->len = len;
    v->nfiles++;
    return f;
}

const nu_vfile *nu_vec_find(const nu_vec *v, const char *path)
{
    for (size_t i = 0; i < v->nfiles; i++)
        if (!strcmp(v->files[i].path, path))
            return &v->files[i];
    return NULL;
}

static void vec_free(nu_vec *v)
{
    for (size_t i = 0; i < v->nfiles; i++)
    {
        free(v->files[i].path);
        free(v->files[i].data);
    }
    free(v->files);
    free(v->name);
    free(v->expect);
}

void nu_vecset_free(nu_vecset *set)
{
    for (size_t i = 0; i < set->n; i++)
        vec_free(&set->v[i]);
    free(set->v);
    memset(set, 0, sizeof(*set));
}

static const uint8_t *line_end(const uint8_t *p, const uint8_t *end)
{
    while (p < end && *p != '\n')
        p++;
    return p;
}

int nu_vec_unpack(const uint8_t *buf, size_t len, nu_vecset *set)
{
    const uint8_t *p = buf, *end = buf + len, *e;
    nu_vec *cur = NULL;

    memset(set, 0, sizeof(*set));
    e = line_end(p, end);
    if (e == end || (size_t)(e - p) != 11 || memcmp(p, "NUVECTORS 1", 11))
        return 0;
    p = e + 1;
    while (p < end)
    {
        e = line_end(p, end);
        if (e == end)
            goto bad;
        if (!cur && (size_t)(e - p) > 7 && !memcmp(p, "VECTOR ", 7))
        {
            const uint8_t *sp = p + 7;
            nu_vec *nv = realloc(set->v, (set->n + 1) * sizeof(*nv));
            while (sp < e && *sp != ' ')
                sp++;
            if (!nv || sp == e)
                goto bad;
            set->v = nv;
            cur = &nv[set->n++];
            memset(cur, 0, sizeof(*cur));
            cur->name = dupn((const char *)p + 7, (size_t)(sp - p - 7));
            cur->expect = dupn((const char *)sp + 1, (size_t)(e - sp - 1));
        }
        else if (cur && (size_t)(e - p) > 5 && !memcmp(p, "FILE ", 5))
        {
            const uint8_t *q = p + 5;
            size_t n = 0;
            char *path;
            while (q < e && *q >= '0' && *q <= '9')
                n = n * 10 + (*q++ - '0');
            if (q == e || *q != ' ' || (size_t)(end - (e + 1)) < n + 1)
                goto bad;
            path = dupn((const char *)q + 1, (size_t)(e - q - 1));
            if (!path || !nu_vec_add(cur, path, e + 1, n))
            {
                free(path);
                goto bad;
            }
            free(path);
            if (e[1 + n] != '\n')
                goto bad;
            p = e + 1 + n + 1;
            continue;
        }
        else if (cur && (size_t)(e - p) == 3 && !memcmp(p, "END", 3))
            cur = NULL;
        else
            goto bad;
        p = e + 1;
    }
    return cur == NULL;
bad:
    nu_vecset_free(set);
    return 0;
}

/* ---- running ---- */
static int vfetch(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len)
{
    const nu_vec *v = ctx;
    char path[600];
    const nu_vfile *f;

    if (strlen(rel) + 8 > sizeof(path))
        return NU_E_MISSING;
    strcpy(path, "origin/");
    strcat(path, rel);
    f = nu_vec_find(v, path);
    if (!f)
        return NU_E_MISSING;
    if (f->len > maxlen)
        return NU_E_TOO_BIG;
    *data = malloc(f->len ? f->len : 1);
    if (!*data)
        return NU_E_NOMEM;
    memcpy(*data, f->data, f->len);
    *len = f->len;
    return NU_OK;
}

/* the sink must never be handed more bytes than the signed size: proves the inflate bound, not only the final size check */
typedef struct bound { uint64_t seen, limit; } bound;

static int bound_sink(void *ctx, const uint8_t *data, size_t n)
{
    bound *b = ctx;
    (void)data;
    b->seen += n;
    return b->seen > b->limit;
}

typedef struct inst { nu_json_doc *doc; } inst;

static int inst_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    const nu_jv *o = nu_json_root(((inst *)ctx)->doc), *v = nu_jget(o, dest);
    *exists = 0;
    if (v && nu_jstr(v) && strlen(v->str) == 64 && nu_unhex(v->str, out, 32))
        *exists = 1;
    return 0;
}

int nu_vec_run(const nu_vec *v)
{
    const nu_vfile *pr = nu_vec_find(v, "pinned-root.json"), *sf = nu_vec_find(v, "state.json"), *rq = nu_vec_find(v, "request.json");
    const nu_vfile *ib = nu_vec_find(v, "installed.json");
    nu_json_doc *rd = NULL;
    nu_state st;
    nu_source src = { vfetch, (void *)v };
    nu_verified ver;
    const nu_jv *rj;
    const char *channel, *now;
    int64_t nowe;
    int rc;

    if (!pr || !sf || !rq)
        return NU_E_MISSING;
    if (pr->len > NU_MAX_META_SMALL || sf->len > NU_MAX_META_SMALL || rq->len > NU_MAX_META_SMALL)
        return NU_E_TOO_BIG;
    if ((rc = nu_state_parse(sf->data, sf->len, &st)) != 0)
        return rc;
    if ((rc = nu_json_parse(rq->data, rq->len, &rd)) != 0)
        return rc;
    rj = nu_json_root(rd);
    channel = nu_jstr(nu_jget(rj, "channel"));
    now = nu_jstr(nu_jget(rj, "now"));
    if (!channel || !now || !nu_parse_ts(now, &nowe))
    {
        nu_json_free(rd);
        return NU_E_BAD_JSON;
    }
    rc = nu_verify_metadata(&src, pr->data, pr->len, &st, channel, nowe, &ver);
    nu_json_free(rd);
    if (rc)
        return rc;

    /* blobs, when the vector carries them */
    {
        int has_blobs = 0;
        for (size_t i = 0; i < v->nfiles; i++)
            if (!strncmp(v->files[i].path, "origin/blobs/", 13))
                has_blobs = 1;
        for (size_t i = 0; has_blobs && !rc && i < ver.release->nfiles; i++)
        {
            const nu_file *f = &ver.release->files[i];
            char hex[65], path[160];
            const nu_vfile *b;
            nu_hex(f->blob_sha256, 32, hex);
            strcpy(path, "origin/blobs/sha256/");
            memcpy(path + 20, hex, 2);
            path[22] = '/';
            strcpy(path + 23, hex);
            b = nu_vec_find(v, path);
            if (!b)
                rc = NU_E_MISSING;
            else
            {
                bound bd;
                bd.seen = 0;
                bd.limit = f->size;
                rc = nu_verify_blob(f, b->data, b->len, bound_sink, &bd);
            }
        }
    }
    if (!rc && ib)
    {
        inst in;
        nu_host host;
        nu_plan plan;
        if (nu_json_parse(ib->data, ib->len, &in.doc))
            rc = NU_E_BAD_JSON;
        else
        {
            memset(&host, 0, sizeof(host));
            host.file_hash = inst_hash;
            host.is_boot_critical = NULL;
            host.ctx = &in;
            rc = nu_plan_delta(ver.release, &host, &plan, NULL);
            if (!rc)
                nu_plan_free(&plan);
            nu_json_free(in.doc);
        }
    }
    nu_verified_free(&ver);
    return rc;
}
