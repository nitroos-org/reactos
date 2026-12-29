/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     In-memory file system with power loss (see nu_fakefs.h)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include "nu_fakefs.h"

static char *dups(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    memcpy(p, s, n);
    return p;
}

static char *lowers(const char *s)
{
    char *p = dups(s);
    for (char *q = p; *q; q++)
        if (*q >= 'A' && *q <= 'Z') *q += 32;
    return p;
}

/* lower case parent directory of a lower case key ("" for the top level) */
static char *dir_of(const char *key)
{
    const char *sl = strrchr(key, '/');
    size_t n = sl ? (size_t)(sl - key) : 0;
    char *d = malloc(n + 1);
    memcpy(d, key, n);
    d[n] = 0;
    return d;
}

/* ---------------------------------------------------------------- name spaces */
static void ns_free(ff_ns *ns)
{
    for (size_t i = 0; i < ns->n; i++) { free(ns->e[i].key); free(ns->e[i].name); }
    free(ns->e);
    memset(ns, 0, sizeof(*ns));
}

static void ns_clone(ff_ns *d, const ff_ns *s)
{
    d->n = s->n;
    d->cap = s->cap ? s->cap : 1;
    d->e = calloc(d->cap, sizeof(ff_ent));
    for (size_t i = 0; i < s->n; i++)
    {
        d->e[i] = s->e[i];
        d->e[i].key = dups(s->e[i].key);
        d->e[i].name = dups(s->e[i].name);
    }
}

static ff_ent *ns_find_key(const ff_ns *ns, const char *key)
{
    for (size_t i = 0; i < ns->n; i++)
        if (!strcmp(ns->e[i].key, key)) return &ns->e[i];
    return NULL;
}

static ff_ent *ns_add(ff_ns *ns, const char *path, size_t ino)
{
    ff_ent *e;
    if (ns->n == ns->cap)
    {
        ns->cap = ns->cap ? ns->cap * 2 : 64;
        ns->e = realloc(ns->e, ns->cap * sizeof(ff_ent));
    }
    e = &ns->e[ns->n++];
    memset(e, 0, sizeof(*e));
    e->key = lowers(path);
    e->name = dups(path);
    e->ino = ino;
    return e;
}

static void ns_del(ff_ns *ns, ff_ent *e)
{
    free(e->key); free(e->name);
    *e = ns->e[--ns->n];
}

/* ---------------------------------------------------------------- inodes */
static size_t ino_new(nufs *s, int is_dir)
{
    ff_ino *i = calloc(1, sizeof(ff_ino));
    if (s->npool == s->cappool)
    {
        s->cappool = s->cappool ? s->cappool * 2 : 64;
        s->pool = realloc(s->pool, s->cappool * sizeof(ff_ino *));
    }
    i->is_dir = is_dir;
    s->pool[s->npool] = i;
    return s->npool++;
}

void nufs_init(nufs *s)
{
    memset(s, 0, sizeof(*s));
    s->free_bytes = ~(uint64_t)0;
}

static void op_free(ff_op *o) { free(o->key); free(o->name); free(o->key2); free(o->dir); free(o->dir2); }

void nufs_free(nufs *s)
{
    for (size_t i = 0; i < s->npool; i++) { free(s->pool[i]->data); free(s->pool[i]); }
    free(s->pool);
    ns_free(&s->live);
    ns_free(&s->dur);
    for (size_t i = 0; i < s->npend; i++) op_free(&s->pend[i]);
    free(s->pend);
    memset(s, 0, sizeof(*s));
}

void nufs_clone(nufs *d, const nufs *s)
{
    *d = *s;
    d->pool = calloc(s->cappool ? s->cappool : 1, sizeof(ff_ino *));
    for (size_t i = 0; i < s->npool; i++)
    {
        d->pool[i] = malloc(sizeof(ff_ino));
        *d->pool[i] = *s->pool[i];
        d->pool[i]->data = malloc(s->pool[i]->len ? s->pool[i]->len : 1);
        if (s->pool[i]->len) memcpy(d->pool[i]->data, s->pool[i]->data, s->pool[i]->len);
    }
    ns_clone(&d->live, &s->live);
    ns_clone(&d->dur, &s->dur);
    d->cappend = s->cappend ? s->cappend : 1;
    d->pend = calloc(d->cappend, sizeof(ff_op));
    for (size_t i = 0; i < s->npend; i++)
    {
        d->pend[i] = s->pend[i];
        d->pend[i].key = dups(s->pend[i].key);
        d->pend[i].name = dups(s->pend[i].name);
        d->pend[i].key2 = s->pend[i].key2 ? dups(s->pend[i].key2) : NULL;
        d->pend[i].dir = dups(s->pend[i].dir);
        d->pend[i].dir2 = s->pend[i].dir2 ? dups(s->pend[i].dir2) : NULL;
    }
}

static ff_ent *find(const nufs *s, const char *path)
{
    char *k = lowers(path);
    ff_ent *r = ns_find_key(&s->live, k);
    free(k);
    return r;
}

const ff_ino *nufs_find(const nufs *s, const char *path)
{
    ff_ent *e = find(s, path);
    return e ? s->pool[e->ino] : NULL;
}

size_t nufs_npending(const nufs *s) { return s->npend; }

static int parent_ok(const nufs *s, const char *path)
{
    const char *sl = strrchr(path, '/');
    char buf[512];
    size_t n;
    ff_ent *d;

    if (!sl) return 1;
    n = (size_t)(sl - path);
    if (n >= sizeof(buf)) return 0;
    memcpy(buf, path, n);
    buf[n] = 0;
    d = find(s, buf);
    return d && s->pool[d->ino]->is_dir;
}

/* ---------------------------------------------------------------- pending operations */
static void pend_add(nufs *s, int kind, const char *path, const char *from, size_t ino)
{
    ff_op *o;
    if (s->npend == s->cappend)
    {
        s->cappend = s->cappend ? s->cappend * 2 : 64;
        s->pend = realloc(s->pend, s->cappend * sizeof(ff_op));
    }
    o = &s->pend[s->npend++];
    memset(o, 0, sizeof(*o));
    o->kind = kind;
    o->key = lowers(path);
    o->name = dups(path);
    o->dir = dir_of(o->key);
    o->ino = ino;
    if (from)
    {
        o->key2 = lowers(from);
        o->dir2 = dir_of(o->key2);
    }
}

/* the operation applied to a name space; 0 when it does not apply (its precondition is not there) */
static int op_apply(const nufs *s, ff_ns *ns, const ff_op *o)
{
    ff_ent *e, *v;
    char *d;
    int ok = 0;

    switch (o->kind)
    {
        case FFO_CREATE:
            d = dir_of(o->key);
            if ((!*d || ((e = ns_find_key(ns, d)) != NULL && s->pool[e->ino]->is_dir)) && !ns_find_key(ns, o->key))
            {
                ns_add(ns, o->name, o->ino);
                ok = 1;
            }
            free(d);
            break;
        case FFO_REMOVE:
            e = ns_find_key(ns, o->key);
            if (e && e->ino == o->ino) { ns_del(ns, e); ok = 1; }
            break;
        case FFO_RENAME:
            e = ns_find_key(ns, o->key2);
            d = dir_of(o->key);
            if (e && e->ino == o->ino && (!*d || ((v = ns_find_key(ns, d)) != NULL && s->pool[v->ino]->is_dir)))
            {
                v = ns_find_key(ns, o->key);
                if (!v || !s->pool[v->ino]->is_dir)
                {
                    if (v) { ns_del(ns, v); e = ns_find_key(ns, o->key2); }
                    free(e->key); free(e->name);
                    e->key = dups(o->key);
                    e->name = dups(o->name);
                    ok = 1;
                }
            }
            free(d);
            break;
    }
    return ok;
}

/* ---------------------------------------------------------------- the interface */
/* a mutating operation: counts, and loses power when it is the chosen one */
static int tick(nufs *s)
{
    if (s->crashed) return 0;
    s->ops++;
    if (s->crash_at && s->ops == s->crash_at) { s->crashed = 1; return 0; }
    if (s->mut_at && s->ops == s->mut_at)
    {
        ff_ent *m = find(s, s->mut_path);
        if (m)
        {
            ff_ino *i = s->pool[m->ino];
            size_t n = strlen(s->mut_data);
            i->data = realloc(i->data, n + 1);
            memcpy(i->data, s->mut_data, n);
            i->len = i->flushed = n;
        }
    }
    s->mutations++;
    return 1;
}

/* directories are durable when they are made */
static int mkdirs_i(nufs *s, const char *path, int durable_only_setup)
{
    char buf[512];
    size_t n = strlen(path);
    (void)durable_only_setup;
    if (n >= sizeof(buf)) return NU_FS_ERR;
    for (size_t i = 0; i <= n; i++)
    {
        if (path[i] == '/' || path[i] == 0)
        {
            ff_ent *f;
            memcpy(buf, path, i);
            buf[i] = 0;
            if (!i) continue;
            f = find(s, buf);
            if (f && !s->pool[f->ino]->is_dir) return NU_FS_ERR;
            if (!f)
            {
                size_t ino = ino_new(s, 1);
                ns_add(&s->live, buf, ino);
                ns_add(&s->dur, buf, ino);
            }
        }
    }
    return NU_FS_OK;
}

static int f_mkdirs(void *c, const char *path)
{
    nufs *s = c;
    ff_ent *e;
    if (s->crashed) return NU_FS_CRASH;
    e = find(s, path);
    if (e && s->pool[e->ino]->is_dir) return NU_FS_OK;
    if (!tick(s)) return NU_FS_CRASH;
    return mkdirs_i(s, path, 0);
}

static int f_read(void *c, const char *path, uint8_t **data, size_t *len, size_t maxlen)
{
    nufs *s = c;
    ff_ent *e;
    ff_ino *f;
    if (s->crashed) return NU_FS_CRASH;
    e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) return NU_FS_NOENT;
    f = s->pool[e->ino];
    if (f->len > maxlen) return NU_FS_ERR;
    *data = malloc(f->len ? f->len : 1);
    if (f->len) memcpy(*data, f->data, f->len);
    *len = f->len;
    return NU_FS_OK;
}

static int f_write_new(void *c, const char *path, const uint8_t *data, size_t len)
{
    nufs *s = c;
    ff_ino *f;
    size_t ino;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    if (find(s, path)) return NU_FS_EXISTS;
    if (!parent_ok(s, path)) return NU_FS_NOENT;
    if (s->free_bytes < len) return NU_FS_NOSPACE;
    if (s->free_bytes != ~(uint64_t)0) s->free_bytes -= len;
    ino = ino_new(s, 0);
    f = s->pool[ino];
    ns_add(&s->live, path, ino);
    pend_add(s, FFO_CREATE, path, NULL, ino);
    f->data = malloc(len ? len : 1);
    if (len) memcpy(f->data, data, len);
    f->len = len;
    if (len && s->corrupt_write && ++s->nwrites == s->corrupt_write)
        f->data[0] ^= 0xFF;
    return NU_FS_OK;
}

static int f_append(void *c, const char *path, const uint8_t *data, size_t len)
{
    nufs *s = c;
    ff_ent *e;
    ff_ino *f;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    e = find(s, path);
    if (e && s->pool[e->ino]->is_dir) return NU_FS_ERR;
    if (!e)
    {
        size_t ino;
        if (!parent_ok(s, path)) return NU_FS_NOENT;
        ino = ino_new(s, 0);
        e = ns_add(&s->live, path, ino);
        pend_add(s, FFO_CREATE, path, NULL, ino);
    }
    f = s->pool[e->ino];
    if (s->free_bytes < len) return NU_FS_NOSPACE;
    if (s->free_bytes != ~(uint64_t)0) s->free_bytes -= len;
    f->data = realloc(f->data, f->len + len + 1);
    if (len) memcpy(f->data + f->len, data, len);
    f->len += len;
    return NU_FS_OK;
}

static int f_flush(void *c, const char *path)
{
    nufs *s = c;
    ff_ent *e;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) return NU_FS_NOENT;
    s->pool[e->ino]->flushed = s->pool[e->ino]->len;
    return NU_FS_OK;
}

static int f_flush_dir(void *c, const char *dir)
{
    nufs *s = c;
    char *k;
    size_t keep = 0;
    ff_ent *e;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    if (dir[0] && (!(e = find(s, dir)) || !s->pool[e->ino]->is_dir)) return NU_FS_NOENT;
    s->ndirflush++;
    if (s->flushdir_fail_at && s->ndirflush == s->flushdir_fail_at)
        return NU_FS_ERR;
    k = lowers(dir);
    for (size_t i = 0; i < s->npend; i++)
    {
        ff_op *o = &s->pend[i];
        if (!strcmp(o->dir, k) || (o->dir2 && !strcmp(o->dir2, k)))
        {
            op_apply(s, &s->dur, o);
            op_free(o);
        }
        else
            s->pend[keep++] = *o;
    }
    s->npend = keep;
    free(k);
    return NU_FS_OK;
}

static int f_rename(void *c, const char *from, const char *to)
{
    nufs *s = c;
    ff_ent *a, *b;
    size_t ino;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    a = find(s, from);
    if (!a || s->pool[a->ino]->is_dir) return NU_FS_NOENT;
    if (!parent_ok(s, to)) return NU_FS_NOENT;
    b = find(s, to);
    if (b)
    {
        if (s->pool[b->ino]->is_dir) return NU_FS_ERR;
        if (b->busy) return NU_FS_BUSY;
        if (b == a) return NU_FS_OK;
        strcpy(s->pool[a->ino]->sd, s->pool[b->ino]->sd);      /* the file that replaces another one has the rights of the replaced one */
        ns_del(&s->live, b);
        a = find(s, from);
    }
    ino = a->ino;
    free(a->key); free(a->name);
    a->key = lowers(to);
    a->name = dups(to);
    pend_add(s, FFO_RENAME, to, from, ino);
    return NU_FS_OK;
}

#define FF_DEFAULT_SD "d0"

static int sd_failing(nufs *s, ff_ent *e)
{
    char *l;
    int r;
    if (!s->sd_fail_path) return 0;
    l = lowers(s->sd_fail_path);
    r = !strcmp(l, e->key);
    free(l);
    return r;
}

static int f_get_sd(void *c, const char *path, char *hex, size_t cap)
{
    nufs *s = c;
    ff_ent *e;
    const char *t;
    if (s->crashed) return NU_FS_CRASH;
    e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) return NU_FS_NOENT;
    if (sd_failing(s, e)) return NU_FS_ERR;
    t = s->pool[e->ino]->sd[0] ? s->pool[e->ino]->sd : FF_DEFAULT_SD;
    if (strlen(t) + 1 > cap) return NU_FS_ERR;
    strcpy(hex, t);
    return NU_FS_OK;
}

static int f_set_sd(void *c, const char *path, const char *hex)
{
    nufs *s = c;
    ff_ent *e;
    if (s->crashed) return NU_FS_CRASH;
    if (!tick(s)) return NU_FS_CRASH;
    e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) return NU_FS_NOENT;
    if (sd_failing(s, e)) return NU_FS_ERR;
    if (strlen(hex) > NU_SD_HEXMAX) return NU_FS_ERR;
    strcpy(s->pool[e->ino]->sd, hex);
    return NU_FS_OK;
}

/* the rights are put on the file under its old name (one operation), then the rename follows (another one): a stop between them leaves the file where
 * it was, with the rights it is to have */
static int f_rename_sd(void *c, const char *from, const char *to, const char *hex)
{
    nufs *s = c;
    int r = f_set_sd(c, from, hex);
    if (r) return r;
    if (find(s, to)) return NU_FS_EXISTS;
    return f_rename(c, from, to);
}

static int f_sd_valid(void *c, const char *hex)
{
    nufs *s = c;
    return hex[0] && !(s->bad_sd && !strcmp(hex, s->bad_sd));
}

int nufs_put_sd(nufs *s, const char *path, const char *hex)
{
    ff_ent *e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) return 0;
    strcpy(s->pool[e->ino]->sd, hex);
    return 1;
}

const char *nufs_get_sd(const nufs *s, const char *path)
{
    ff_ent *e = find((nufs *)s, path);
    if (!e || s->pool[e->ino]->is_dir) return NULL;
    return s->pool[e->ino]->sd[0] ? s->pool[e->ino]->sd : FF_DEFAULT_SD;
}

static int f_remove(void *c, const char *path)
{
    nufs *s = c;
    ff_ent *e;
    size_t ino;
    if (s->crashed) return NU_FS_CRASH;
    e = find(s, path);
    if (!e) return NU_FS_NOENT;               /* nothing to do: not counted as an operation */
    if (!tick(s)) return NU_FS_CRASH;
    e = find(s, path);
    if (s->pool[e->ino]->is_dir) return NU_FS_ERR;
    if (e->busy) return NU_FS_BUSY;
    ino = e->ino;
    if (s->free_bytes != ~(uint64_t)0) s->free_bytes += s->pool[ino]->len;   /* a file that is deleted gives its room back */
    ns_del(&s->live, e);
    pend_add(s, FFO_REMOVE, path, NULL, ino);
    return NU_FS_OK;
}

static int f_hash(void *c, const char *path, uint8_t out[32], int *exists, uint64_t *size)
{
    nufs *s = c;
    ff_ent *e;
    ff_ino *f;
    if (s->crashed) return NU_FS_CRASH;
    if (s->hash_fail_path && !strcmp(path, s->hash_fail_path)) return NU_FS_ERR;
    e = find(s, path);
    if (!e || s->pool[e->ino]->is_dir) { *exists = 0; *size = 0; return NU_FS_OK; }
    f = s->pool[e->ino];
    *exists = 1;
    *size = f->len;
    nu_sha256_buf(f->data, f->len, out);
    return NU_FS_OK;
}

static int f_list(void *c, const char *dir, int (*cb)(void *, const char *), void *cbctx)
{
    nufs *s = c;
    ff_ent *d;
    char *k;
    size_t kl;
    char **names = NULL;
    size_t nn = 0;
    if (s->crashed) return NU_FS_CRASH;
    d = find(s, dir);
    if (!d || !s->pool[d->ino]->is_dir) return NU_FS_NOENT;
    k = lowers(dir);
    kl = strlen(k);
    names = calloc(s->live.n + 1, sizeof(char *));
    for (size_t i = 0; i < s->live.n; i++)
        if (!strncmp(s->live.e[i].key, k, kl) && s->live.e[i].key[kl] == '/' && !strchr(s->live.e[i].key + kl + 1, '/'))
            names[nn++] = dups(s->live.e[i].name + kl + 1);
    free(k);
    for (size_t i = 0; i < nn; i++)
    {
        cb(cbctx, names[i]);
        free(names[i]);
    }
    free(names);
    return NU_FS_OK;
}

static int f_free(void *c, uint64_t *bytes)
{
    nufs *s = c;
    if (s->free_space_error) return NU_FS_ERR;
    *bytes = s->space_lie ? ~(uint64_t)0 : s->free_bytes;
    return NU_FS_OK;
}

static int f_block_size(void *c, uint32_t *bytes)
{
    nufs *s = c;
    if (s->block_size_error) return NU_FS_ERR;
    *bytes = s->block_bytes ? s->block_bytes : 512;
    return NU_FS_OK;
}

static int f_dir_trusted(void *c, const char *dir)
{
    nufs *s = c;
    ff_ent *d;
    if (s->crashed) return NU_FS_CRASH;
    if (s->root_missing && !dir[0]) return NU_FS_NOENT;
    if (dir[0] && (!(d = find(s, dir)) || !s->pool[d->ino]->is_dir)) return NU_FS_NOENT;
    if (s->untrusted_all) return NU_FS_UNTRUSTED;
    if (s->untrusted_dir)
    {
        char *a = lowers(dir), *b = lowers(s->untrusted_dir);
        int eq = !strcmp(a, b);
        free(a); free(b);
        if (eq) return NU_FS_UNTRUSTED;
    }
    return NU_FS_OK;
}

nu_fs nufs_iface(nufs *s)
{
    nu_fs f;
    f.ctx = s;
    f.read = f_read; f.write_new = f_write_new; f.append = f_append; f.flush = f_flush; f.flush_dir = f_flush_dir; f.rename = f_rename;
    f.remove = f_remove; f.hash = f_hash; f.mkdirs = f_mkdirs; f.list = f_list; f.free_space = s->no_free_space ? NULL : f_free;
    f.dir_trusted = f_dir_trusted;
    f.get_sd = f_get_sd; f.set_sd = f_set_sd; f.rename_sd = f_rename_sd; f.sd_valid = f_sd_valid;
    f.block_size = s->no_block_size ? NULL : f_block_size;
    return f;
}

void nufs_reboot(nufs *s, int variant)
{
    static const char dv[FF_NVARIANT] = { 0, 1, 2, 3, 0, 3, 0, 3 };      /* 0 lost, 1 torn, 2 zero, 3 kept */
    static const char mv[FF_NVARIANT] = { 0, 1, 2, 3, 3, 0, 1, 2 };      /* 0 none, 1 odd ones, 2 even ones, 3 all */
    ff_ns tmp;

    if (variant < 0 || variant >= FF_NVARIANT) variant = FF_LOST;
    ns_clone(&tmp, &s->dur);
    for (size_t i = 0; i < s->npend; i++)
    {
        int keep = mv[variant] == 3 || (mv[variant] == 1 && (i & 1) == 0) || (mv[variant] == 2 && (i & 1) == 1);
        if (keep) op_apply(s, &tmp, &s->pend[i]);
        op_free(&s->pend[i]);
    }
    s->npend = 0;
    ns_free(&s->live);
    ns_free(&s->dur);
    s->live = tmp;
    ns_clone(&s->dur, &s->live);
    for (size_t i = 0; i < s->npool; i++)
    {
        ff_ino *f = s->pool[i];
        if (f->is_dir) continue;
        if (f->len > f->flushed)
        {
            if (s->damage_block && dv[variant] != 3 && (f->flushed % 4096))
                memset(f->data + (f->flushed - f->flushed % 4096), 0, f->flushed % 4096);     /* the block the append started in */
            switch (dv[variant])
            {
                case 0: f->len = f->flushed; break;
                case 1: f->len = f->flushed + (f->len - f->flushed) / 2; break;
                case 2: memset(f->data + f->flushed, 0, f->len - f->flushed); break;
                default: break;
            }
        }
        f->flushed = f->len;
    }
    for (size_t i = 0; i < s->live.n; i++) s->live.e[i].busy = 0;
    s->crashed = 0;
    s->crash_at = 0;
    s->ops = 0;
}

void nufs_set_busy(nufs *s, const char *path, int busy)
{
    ff_ent *f = find(s, path);
    if (f) f->busy = busy;
}

static void put_in(nufs *s, ff_ns *ns, const char *path, size_t ino)
{
    char *k = lowers(path);
    ff_ent *e = ns_find_key(ns, k);
    free(k);
    if (e) ns_del(ns, e);
    ns_add(ns, path, ino);
}

int nufs_put(nufs *s, const char *path, const void *data, size_t len)
{
    char dir[512];
    const char *sl = strrchr(path, '/');
    size_t ino;
    ff_ino *f;
    if (sl)
    {
        memcpy(dir, path, (size_t)(sl - path));
        dir[sl - path] = 0;
        mkdirs_i(s, dir, 1);
    }
    ino = ino_new(s, 0);
    f = s->pool[ino];
    f->data = malloc(len ? len : 1);
    if (len) memcpy(f->data, data, len);
    f->len = f->flushed = len;
    put_in(s, &s->live, path, ino);
    put_in(s, &s->dur, path, ino);
    return 0;
}

void nufs_drop_prefix(nufs *s, const char *prefix)
{
    char *k = lowers(prefix);
    size_t kl = strlen(k);
    ff_ns *nss[2] = { &s->live, &s->dur };
    for (int w = 0; w < 2; w++)
        for (size_t i = 0; i < nss[w]->n;)
        {
            ff_ent *e = &nss[w]->e[i];
            if (!s->pool[e->ino]->is_dir && !strncmp(e->key, k, kl)) ns_del(nss[w], e);
            else i++;
        }
    free(k);
}

int nufs_any_suffix(const nufs *s, const char *suffix, char *found, size_t cap)
{
    size_t sl = strlen(suffix);
    for (size_t i = 0; i < s->live.n; i++)
    {
        size_t n = strlen(s->live.e[i].name);
        if (!s->pool[s->live.e[i].ino]->is_dir && n >= sl && !strcmp(s->live.e[i].name + n - sl, suffix))
        {
            if (found) { strncpy(found, s->live.e[i].name, cap - 1); found[cap - 1] = 0; }
            return 1;
        }
    }
    return 0;
}
