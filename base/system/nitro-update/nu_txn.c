/*
 * PROJECT:     NitroOS update engine (transaction core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Journal, staging, store, commit, recovery, rollback, verify, repair, hold.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Crash rules (every one is exercised by the fake file system that loses power at each operation):
 *  - nothing on the system changes before the PLAN record is durable;
 *  - a staged file is flushed and read back (hash) before any rename;
 *  - old bytes are in the store (content addressed, flushed, then renamed into place) before the first destination is touched;
 *  - the ARMED record is durable before the first destination rename; from then on recovery rolls forward when every file is finished or
 *    still staged intact, and back (from the store) otherwise;
 *  - a create, rename or remove is durable only after flush_dir: every step that depends on an earlier one being on the medium flushes the
 *    directories first (staged files and the store objects before STAGED/BACKED, every destination rename before FILESDONE, the bookkeeping
 *    renames before COMMIT);
 *  - FILESDONE says that every file is final. From then on recovery only rolls forward: the bookkeeping files are renamed (idempotent) and
 *    COMMIT is written, whatever happened to the files in between. Before it, recovery goes forward or back as the files allow, and the
 *    bookkeeping files are untouched, so the record never says more than the disk;
 *  - each step is idempotent.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "nu_core.h"
#include "nu_txn.h"
#include "nu_watch.h"

/* ---------------------------------------------------------------- small helpers */
typedef struct sb { char *p; size_t n, cap; int oom; } sb;

static void sb_add(sb *b, const char *s, size_t n)
{
    if (b->oom)
        return;
    if (b->n + n + 1 > b->cap)
    {
        size_t nc = b->cap ? b->cap : 256;
        char *np;
        while (nc < b->n + n + 1)
            nc *= 2;
        np = realloc(b->p, nc);
        if (!np) { b->oom = 1; return; }
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void sb_puts(sb *b, const char *s) { sb_add(b, s, strlen(s)); }
static void sb_hex(sb *b, const uint8_t h[32]) { char x[65]; nu_hex(h, 32, x); sb_add(b, x, 64); }
static void sb_num(sb *b, int64_t v) { char x[32]; snprintf(x, sizeof(x), "%lld", (long long)v); sb_puts(b, x); }

static char lc1(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static char *dupstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *dup_lower(const char *s)
{
    char *p = dupstr(s);
    if (p) for (char *q = p; *q; q++) *q = lc1(*q);
    return p;
}

static int fs2nu(int r)
{
    switch (r)
    {
        case NU_FS_OK: return NU_OK;
        case NU_FS_NOENT: return NU_E_MISSING;
        case NU_FS_NOSPACE: return NU_E_NOSPACE;
        default: return NU_E_FS;
    }
}

/* a set of directories whose namespace changes must be made durable together */
typedef struct dset { char **d; size_t n; int oom; } dset;

static void dset_add(dset *s, const char *dir)
{
    char **nd;
    for (size_t i = 0; i < s->n; i++)
        if (!strcmp(s->d[i], dir)) return;
    nd = realloc(s->d, (s->n + 1) * sizeof(char *));
    if (!nd) { s->oom = 1; return; }
    s->d = nd;
    s->d[s->n] = dupstr(dir);
    if (!s->d[s->n]) { s->oom = 1; return; }
    s->n++;
}

static void parent_of(char *out, const char *path);
static void dset_add_parent(dset *s, const char *path)
{
    char dir[NU_MAX_DEST + 96];
    parent_of(dir, path);
    dset_add(s, dir);
}

static void dset_free(dset *s)
{
    for (size_t i = 0; i < s->n; i++) free(s->d[i]);
    free(s->d);
    memset(s, 0, sizeof(*s));
}

static int flush_one(const nu_txn_env *env, const char *dir)
{
    int r;
    if (!env->fs->flush_dir) return NU_E_FS;                     /* cannot make it durable: refuse, do not assume */
    r = env->fs->flush_dir(env->fs->ctx, dir);
    return (r == NU_FS_OK || r == NU_FS_NOENT) ? NU_OK : fs2nu(r);
}

/* makes every namespace change in the set durable (a directory that is gone has nothing to flush); the set is emptied */
static int dset_flush(const nu_txn_env *env, dset *s)
{
    int rc = s->oom ? NU_E_NOMEM : NU_OK;
    for (size_t i = 0; i < s->n && !rc; i++)
        rc = flush_one(env, s->d[i]);
    dset_free(s);
    return rc;
}

static void note(nu_txn_result *res, const char *dest)
{
    if (res && dest && !res->offender[0])
    {
        strncpy(res->offender, dest, sizeof(res->offender) - 1);
        res->offender[sizeof(res->offender) - 1] = 0;
    }
}

void nu_txn_result_free(nu_txn_result *r)
{
    if (!r) return;
    for (size_t i = 0; i < r->nkept; i++) free(r->kept[i]);
    free(r->kept);
    memset(r, 0, sizeof(*r));
}

static int cmp_ptr_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* ---------------------------------------------------------------- manifest */
typedef struct mf
{
    char    *d;
    uint8_t  o[32], n[32];
    int      has_o, has_n;
    char     cls;               /* 'u' or 'c' */
    uint64_t size, osize;
    const nu_file *rf;          /* release entry (apply, repair) */
    char    *so;                /* the rights (hex) of the file that is replaced or removed: what a rollback gives back to a file that is gone */
    char    *sn;                /* the rights (hex) the file gets when it is made again where none is now (the rollback of a removal) */
} mf;

typedef struct mani
{
    const char *type;           /* "apply" | "rollback" | "repair" */
    int64_t     from, to;
    mf         *f;
    size_t      nf;
    int         has_img;        /* the mark of the installation: what the update program was when the transaction was planned */
    int         no_img;         /* ... it was not there */
    uint8_t     img[32];
} mani;

static void mani_free(mani *m)
{
    for (size_t i = 0; i < m->nf; i++) { free(m->f[i].d); free(m->f[i].so); free(m->f[i].sn); }
    free(m->f);
    memset(m, 0, sizeof(*m));
}

static void mani_body(sb *b, const mani *m, const char *kind)
{
    sb_puts(b, "{");
    if (kind) { sb_puts(b, "\"k\":\""); sb_puts(b, kind); sb_puts(b, "\","); }
    sb_puts(b, "\"v\":"); sb_num(b, NU_TXN_FORMAT); sb_puts(b, ",");
    sb_puts(b, "\"t\":\""); sb_puts(b, m->type); sb_puts(b, "\",\"from\":"); sb_num(b, m->from);
    sb_puts(b, ",\"to\":"); sb_num(b, m->to);
    if (m->has_img) { sb_puts(b, ",\"img\":\""); if (!m->no_img) sb_hex(b, m->img); sb_puts(b, "\""); }
    sb_puts(b, ",\"files\":[");
    for (size_t i = 0; i < m->nf; i++)
    {
        const mf *f = &m->f[i];
        if (i) sb_puts(b, ",");
        sb_puts(b, "{\"d\":\""); sb_puts(b, f->d); sb_puts(b, "\",\"o\":\"");
        if (f->has_o) sb_hex(b, f->o);
        sb_puts(b, "\",\"n\":\"");
        if (f->has_n) sb_hex(b, f->n);
        sb_puts(b, "\",\"c\":\""); sb_add(b, &f->cls, 1); sb_puts(b, "\"");
        if (f->so) { sb_puts(b, ",\"so\":\""); sb_puts(b, f->so); sb_puts(b, "\""); }
        if (f->sn) { sb_puts(b, ",\"sn\":\""); sb_puts(b, f->sn); sb_puts(b, "\""); }
        sb_puts(b, "}");
    }
    sb_puts(b, "]}");
}

/* rights text: lower case hex, an even number of digits, not longer than the interface allows */
static int hex_text_ok(const char *s)
{
    size_t n = strlen(s);

    if (!n || (n & 1) || n > NU_SD_HEXMAX)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    return 1;
}

/* reads the rights of the file the manifest entry replaces or removes; a file whose rights cannot be read stops the plan (nothing is guessed) */
static int read_rights(const nu_txn_env *env, mf *e, nu_txn_result *res)
{
    char buf[NU_SD_HEXMAX + 2];
    int r;

    if (!e->has_o)
        return NU_OK;
    if (!env->fs->get_sd || !env->fs->sd_valid)
        return NU_E_FS;
    r = env->fs->get_sd(env->fs->ctx, e->d, buf, sizeof(buf));
    if (r || !hex_text_ok(buf) || !env->fs->sd_valid(env->fs->ctx, buf))
    {
        note(res, e->d);
        return NU_E_FS;
    }
    free(e->so);
    e->so = dupstr(buf);
    return e->so ? NU_OK : NU_E_NOMEM;
}

/* The rules a plan applies to every file are applied again to every entry that is read back, from a journal or from a record: what is read back is
 * not believed. A file in a directory no release may change, a file of the built-in boot-critical list, a config entry that is not one of the
 * files a release may mark config (or is a program), a config file removed by an update or a repair, an entry that has neither an old nor a new
 * state, and rights that belong to a state the entry does not have, make the whole manifest unusable (nothing is done with any of it). */
static int entry_rules_ok(const mf *f, const char *type)
{
    if (!f->has_o && !f->has_n)
        return 0;
    if (nu_dest_dir_check(f->d) || nu_dest_is_boot_critical_builtin(f->d))
        return 0;
    if (f->cls == 'c')
    {
        if (!nu_dest_config_allowed(f->d) || nu_dest_is_executable_ext(f->d))
            return 0;
        if (!f->has_n && strcmp(type, "rollback"))      /* a rollback may remove a config file that the update it undoes had made */
            return 0;
    }
    if ((f->so && !f->has_o) || (f->sn && !f->has_n))
        return 0;
    return 1;
}

static int cmp_name_ci(const void *a, const void *b)
{
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;

    for (;; x++, y++)
    {
        int cx = (unsigned char)*x, cy = (unsigned char)*y;

        if (cx >= 'A' && cx <= 'Z') cx += 32;
        if (cy >= 'A' && cy <= 'Z') cy += 32;
        if (cx != cy) return cx < cy ? -1 : 1;
        if (!cx) return 0;
    }
}

/* no file twice (the file system does not tell the case of a name apart) */
static int names_distinct(const mani *m)
{
    const char **names;
    int ok = 1;

    if (m->nf < 2)
        return 1;
    names = malloc(m->nf * sizeof(char *));
    if (!names)
        return 0;
    for (size_t i = 0; i < m->nf; i++)
        names[i] = m->f[i].d;
    qsort(names, m->nf, sizeof(char *), cmp_name_ci);
    for (size_t i = 1; i < m->nf && ok; i++)
        if (!cmp_name_ci(&names[i - 1], &names[i]))
            ok = 0;
    free(names);
    return ok;
}

/* the rights texts of a manifest are acceptable to the backend, before anything is changed */
static int rights_valid(const nu_txn_env *env, const mani *m)
{
    for (size_t i = 0; i < m->nf; i++)
    {
        if ((m->f[i].so && !env->fs->sd_valid(env->fs->ctx, m->f[i].so)) || (m->f[i].sn && !env->fs->sd_valid(env->fs->ctx, m->f[i].sn)))
            return 0;
    }
    return 1;
}

/* parse a manifest object (journal PLAN record or last.json) */
static int mani_parse(const uint8_t *buf, size_t len, mani *m, int *is_apply_type)
{
    nu_json_doc *doc;
    const nu_jv *j, *fl, *t;
    int rc = NU_E_JOURNAL;

    memset(m, 0, sizeof(*m));
    if (nu_json_parse(buf, len, &doc))
        return NU_E_JOURNAL;
    j = nu_json_root(doc);
    fl = nu_jget(j, "files");
    t = nu_jget(j, "t");
    if (!j || !fl || fl->type != NU_J_ARR || !t || !nu_jstr(t) || !nu_jget(j, "from") || !nu_jget(j, "to"))
        goto out;
    m->type = !strcmp(t->str, "apply") ? "apply" : !strcmp(t->str, "rollback") ? "rollback" : !strcmp(t->str, "repair") ? "repair" : NULL;
    if (!m->type)
        goto out;
    if (is_apply_type) *is_apply_type = !strcmp(m->type, "apply");
    m->from = nu_jget(j, "from")->num;
    m->to = nu_jget(j, "to")->num;
    if (nu_jget(j, "img"))
    {
        const char *h = nu_jstr(nu_jget(j, "img"));
        if (!h || (*h && !nu_unhex(h, m->img, 32)))
            goto out;
        m->no_img = !*h;
        m->has_img = 1;
    }
    m->f = calloc(fl->count ? fl->count : 1, sizeof(mf));
    if (!m->f) { rc = NU_E_NOMEM; goto out; }
    for (size_t i = 0; i < fl->count; i++)
    {
        const nu_jv *e = &fl->items[i];
        const char *d = nu_jstr(nu_jget(e, "d")), *o = nu_jstr(nu_jget(e, "o")), *n = nu_jstr(nu_jget(e, "n")), *c = nu_jstr(nu_jget(e, "c"));
        mf *f = &m->f[i];

        if (!d || !o || !n || !c || (c[0] != 'u' && c[0] != 'c') || c[1] || nu_dest_check(d))
            goto bad;
        if (*o) { if (!nu_unhex(o, f->o, 32)) goto bad; f->has_o = 1; }
        if (*n) { if (!nu_unhex(n, f->n, 32)) goto bad; f->has_n = 1; }
        f->cls = c[0];
        f->d = dupstr(d);
        if (!f->d) { rc = NU_E_NOMEM; goto bad; }
        m->nf = i + 1;
        {
            const char *so = nu_jstr(nu_jget(e, "so")), *sn = nu_jstr(nu_jget(e, "sn"));

            if ((so && !hex_text_ok(so)) || (sn && !hex_text_ok(sn)))
                goto bad;
            if (so && !(f->so = dupstr(so))) { rc = NU_E_NOMEM; goto bad; }
            if (sn && !(f->sn = dupstr(sn))) { rc = NU_E_NOMEM; goto bad; }
        }
        if (!entry_rules_ok(f, m->type))
            goto bad;
    }
    if (!names_distinct(m))
        goto bad;
    nu_json_free(doc);
    return NU_OK;
bad:
    mani_free(m);
out:
    nu_json_free(doc);
    return rc;
}

/* ---------------------------------------------------------------- paths */
#define PATHCAP (NU_MAX_DEST + 96)

static void stage_path(char *out, const char *dest) { snprintf(out, PATHCAP, "%s" NU_STAGE_SUFFIX, dest); }

static void obj_path(char *out, const uint8_t h[32], const char *suffix)
{
    char x[65];
    nu_hex(h, 32, x);
    snprintf(out, PATHCAP, NU_P_OBJECTS "/%.2s/%s%s", x, x, suffix);
}

static void parent_of(char *out, const char *path)
{
    const char *s = strrchr(path, '/');
    size_t n = s ? (size_t)(s - path) : 0;
    memcpy(out, path, n);
    out[n] = 0;
}

/* ---------------------------------------------------------------- journal */
/* Every record is padded (with spaces before its newline) so that it ends on a 4 KiB boundary: an append never starts in a sector or physical
 * block that already holds a record we rely on, so a torn append cannot damage one. A journal holds one transaction: the plan (rounded up) plus
 * at most eight more records, so it is at most the rounded plan + 32 KiB. */
#define JNL_BLOCK 4096u
#define JNL_MAX_AFTER_PLAN 8u

typedef struct jnl
{
    char    last[65];       /* hex of the hash of the last valid record */
    size_t  nrec;
    size_t  size;           /* bytes of the valid records (every record ends on a JNL_BLOCK boundary) */
    char  **body;           /* valid records */
    int     torn;           /* an invalid tail was found (and removed) */
    char    lastkind[16];
} jnl;

static void jnl_free(jnl *j)
{
    for (size_t i = 0; i < j->nrec; i++) free(j->body[i]);
    free(j->body);
    memset(j, 0, sizeof(*j));
}

static void jnl_hash(const char *prev, const char *body, size_t n, char out[65])
{
    nu_sha256 c;
    uint8_t h[32];
    nu_sha256_init(&c);
    nu_sha256_update(&c, prev, 64);
    nu_sha256_update(&c, body, n);
    nu_sha256_final(&c, h);
    nu_hex(h, 32, out);
}

static void kind_of(const char *body, char *out, size_t cap)
{
    const char *p = strstr(body, "\"k\":\"");
    size_t i = 0;
    out[0] = 0;
    if (!p) return;
    p += 5;
    while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
}

/* a journal that says it is of another format. Judged on its first bytes, before the chain of records and before a torn tail is rewritten: how
 * another format frames its records is not known here */
static int jnl_other_format(const uint8_t *buf, size_t len)
{
    /* our own number and the comma after it, and nothing else: whatever follows the name otherwise is another format. A first line that a power
     * cut ended inside these bytes is ours */
    static const char head[] = "{\"k\":\"PLAN\",\"v\":";
    char own[16];
    size_t i = sizeof(head) - 1, n = (size_t)snprintf(own, sizeof(own), "%d,", NU_TXN_FORMAT);

    if (len < i || memcmp(buf, head, i))
        return 0;
    return memcmp(buf + i, own, len - i < n ? len - i : n) != 0;
}

/* a record (JSON) that says it is of another format */
static int record_format(const nu_fs *fs, const char *path)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    nu_json_doc *doc;
    const nu_jv *v;
    int rc = NU_OK;

    if (fs->read(fs->ctx, path, &buf, &len, NU_TXN_MAX_META))
        return NU_OK;
    if (!nu_json_parse(buf, len, &doc))
    {
        v = nu_jget(nu_json_root(doc), "v");
        if (v && (v->type != NU_J_INT || v->num != NU_TXN_FORMAT))
            rc = NU_E_FORMAT;
        nu_json_free(doc);
    }
    free(buf);
    return rc;
}

static const char *const records[] = { NU_P_INSTALLED, NU_P_LAST, NU_P_PREV, NU_P_REPAIRED };

/* every record that is there can be read and is JSON: one that is not says nothing about its format */
static int records_readable(const nu_fs *fs)
{
    int ok = 1;

    for (size_t i = 0; ok && i < sizeof(records) / sizeof(records[0]); i++)
    {
        uint8_t *buf = NULL;
        size_t len = 0;
        nu_json_doc *doc;
        int r = fs->read(fs->ctx, records[i], &buf, &len, NU_TXN_MAX_META);

        if (r == NU_FS_NOENT)
            continue;
        ok = !r && !nu_json_parse(buf, len, &doc);
        if (ok)
            nu_json_free(doc);
        free(buf);
    }
    return ok;
}

int nu_txn_format_check(const nu_fs *fs)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    int other = 0;

    if (!fs->read(fs->ctx, NU_P_JOURNAL, &buf, &len, NU_TXN_MAX_META))
    {
        other = jnl_other_format(buf, len);
        free(buf);
    }
    if (other)
        return NU_E_FORMAT;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); i++)
        if (record_format(fs, records[i]))
            return NU_E_FORMAT;
    return NU_OK;
}

/* Loads the journal. An invalid or incomplete LAST line is a torn write: it is dropped and the file rewritten (atomically) to the valid
 * prefix. An invalid line followed by more data is damage: NU_E_JOURNAL. */
static int jnl_load_ex(const nu_txn_env *env, jnl *j, int repair)
{
    uint8_t *buf = NULL;
    size_t len = 0, pos = 0, good = 0;
    int r, damaged = 0;

    memset(j, 0, sizeof(*j));
    memset(j->last, '0', 64);
    r = env->fs->read(env->fs->ctx, NU_P_JOURNAL, &buf, &len, NU_TXN_MAX_META);
    if (r == NU_FS_NOENT)
        return NU_OK;
    if (r)
        return fs2nu(r);
    if (jnl_other_format(buf, len))
    {
        free(buf);
        return NU_E_FORMAT;
    }
    while (pos < len)
    {
        uint8_t *nl = memchr(buf + pos, '\n', len - pos);
        char *tab, hx[65];
        size_t linelen, bodylen;
        char **nb;

        if (!nl) { damaged = 1; break; }                          /* incomplete last line */
        linelen = (size_t)(nl - (buf + pos));
        while (linelen && buf[pos + linelen - 1] == ' ')            /* the padding */
            linelen--;
        tab = NULL;
        for (size_t i = linelen; i > 0; i--)
            if (buf[pos + i - 1] == '\t') { tab = (char *)buf + pos + i - 1; break; }
        if (!tab || (size_t)((char *)buf + pos + linelen - (tab + 1)) != 64) { damaged = 1; break; }
        bodylen = (size_t)(tab - ((char *)buf + pos));
        jnl_hash(j->last, (char *)buf + pos, bodylen, hx);
        if (memcmp(hx, tab + 1, 64)) { damaged = 1; break; }
        nb = realloc(j->body, (j->nrec + 1) * sizeof(char *));
        if (!nb) { free(buf); jnl_free(j); return NU_E_NOMEM; }
        j->body = nb;
        j->body[j->nrec] = malloc(bodylen + 1);
        if (!j->body[j->nrec]) { free(buf); jnl_free(j); return NU_E_NOMEM; }
        memcpy(j->body[j->nrec], buf + pos, bodylen);
        j->body[j->nrec][bodylen] = 0;
        j->nrec++;
        memcpy(j->last, hx, 65);
        pos = (size_t)(nl - buf) + 1;
        good = pos;
    }
    if (damaged)
    {
        /* is there anything after the bad line that looks like a later valid record? a torn tail has no newline after it, a bad line in the
         * middle has one: only the first is acceptable */
        size_t rest = len - pos;
        uint8_t *nl = memchr(buf + pos, '\n', rest);
        if (nl && (size_t)(nl - (buf + pos)) + 1 < rest)
        {
            free(buf); jnl_free(j);
            return NU_E_JOURNAL;
        }
        j->torn = 1;
        if (repair)
        {
            /* rewrite the valid prefix atomically */
            const char *tmp = NU_P_JOURNAL ".tmp";
            env->fs->remove(env->fs->ctx, tmp);
            if (good && (r = env->fs->write_new(env->fs->ctx, tmp, buf, good)) == 0 && (r = env->fs->flush(env->fs->ctx, tmp)) == 0)
                r = env->fs->rename(env->fs->ctx, tmp, NU_P_JOURNAL);
            else if (!good)
                r = env->fs->remove(env->fs->ctx, NU_P_JOURNAL);
            if (r && r != NU_FS_NOENT) { free(buf); jnl_free(j); return fs2nu(r); }
            if ((r = flush_one(env, NU_P_ENGINE)) != 0) { free(buf); jnl_free(j); return r; }
        }
    }
    free(buf);
    j->size = good;
    if (j->nrec)
        kind_of(j->body[j->nrec - 1], j->lastkind, sizeof(j->lastkind));
    return NU_OK;
}

static int jnl_load(const nu_txn_env *env, jnl *j) { return jnl_load_ex(env, j, 1); }

static int jnl_append(const nu_txn_env *env, jnl *j, const char *body, const char *summary)
{
    sb line = { 0 };
    char hx[65];
    int r;
    size_t bl = strlen(body);

    jnl_hash(j->last, body, bl, hx);
    sb_add(&line, body, bl);
    sb_puts(&line, "\t");
    sb_add(&line, hx, 64);
    {
        size_t used = (j->size + line.n + 1) % JNL_BLOCK;      /* + the newline */
        size_t pad = used ? JNL_BLOCK - used : 0;
        while (pad && !line.oom)
        {
            static const char sp[64] = "                                                                ";
            size_t n = pad < sizeof(sp) ? pad : sizeof(sp);
            sb_add(&line, sp, n);
            pad -= n;
        }
    }
    sb_puts(&line, "\n");
    if (line.oom) { free(line.p); return NU_E_NOMEM; }
    r = env->fs->append(env->fs->ctx, NU_P_JOURNAL, (const uint8_t *)line.p, line.n);
    if (!r) r = env->fs->flush(env->fs->ctx, NU_P_JOURNAL);
    free(line.p);
    if (r)
        return fs2nu(r);
    if (!j->nrec)                                       /* the first record created the file: its directory entry must be durable too */
    {
        int rc = flush_one(env, NU_P_ENGINE);
        if (rc) return rc;
    }
    memcpy(j->last, hx, 65);
    j->size += line.n;
    {
        char **nb = realloc(j->body, (j->nrec + 1) * sizeof(char *));
        if (nb)
        {
            j->body = nb;
            j->body[j->nrec] = dupstr(body);
            if (j->body[j->nrec]) j->nrec++;
        }
    }
    kind_of(body, j->lastkind, sizeof(j->lastkind));
    if (env->on_record)
        env->on_record(env->record_ctx, summary);
    return NU_OK;
}

static int jnl_rec(const nu_txn_env *env, jnl *j, const char *kind, size_t count)
{
    char body[64], sum[64];
    snprintf(body, sizeof(body), "{\"k\":\"%s\"}", kind);
    snprintf(sum, sizeof(sum), "NUJ %s %u", kind, (unsigned)count);
    return jnl_append(env, j, body, sum);
}

/* The room for the record that ends a transaction. A transaction that stops for want of space must still be able to write ABORT (or COMMIT, RBDONE):
 * a journal that cannot be ended stays "unfinished" and blocks every command but an apply. So a file of two journal blocks is made before PLAN and given
 * back right before the ending record is appended; with the file gone the record fits whatever filled the volume in the meantime. */
static int reserve_make(const nu_txn_env *env)
{
    static const uint8_t zero[2 * JNL_BLOCK];
    int r = env->fs->remove(env->fs->ctx, NU_P_JRESERVE);

    if (r != NU_FS_OK && r != NU_FS_NOENT)
        return fs2nu(r);
    r = env->fs->write_new(env->fs->ctx, NU_P_JRESERVE, zero, sizeof(zero));
    if (!r) r = env->fs->flush(env->fs->ctx, NU_P_JRESERVE);
    if (r) { env->fs->remove(env->fs->ctx, NU_P_JRESERVE); return fs2nu(r); }
    return NU_OK;
}

static void reserve_release(const nu_txn_env *env)
{
    env->fs->remove(env->fs->ctx, NU_P_JRESERVE);
}

/* the record that ends a transaction */
static int jnl_end(const nu_txn_env *env, jnl *j, const char *kind, size_t count)
{
    reserve_release(env);
    return jnl_rec(env, j, kind, count);
}

/* ---------------------------------------------------------------- file level helpers */
static int fs_hash(const nu_txn_env *env, const char *path, uint8_t out[32], int *exists, uint64_t *size)
{
    uint64_t sz = 0;
    int r = env->fs->hash(env->fs->ctx, path, out, exists, size ? size : &sz);
    return r ? fs2nu(r) : NU_OK;
}

static int rm_ok(const nu_txn_env *env, const char *path)
{
    int r = env->fs->remove(env->fs->ctx, path);
    return (r == NU_FS_OK || r == NU_FS_NOENT) ? NU_OK : fs2nu(r);
}

/* new file `path` with exactly these bytes, durable and read back: a stale file of that name is replaced first */
static int put_checked(const nu_txn_env *env, const char *path, const uint8_t *data, size_t len, const uint8_t expect[32])
{
    uint8_t h[32];
    int r, ex = 0, rc;

    rc = rm_ok(env, path);
    if (rc) return rc;
    r = env->fs->write_new(env->fs->ctx, path, data, len);
    if (!r) r = env->fs->flush(env->fs->ctx, path);
    if (r) { env->fs->remove(env->fs->ctx, path); return fs2nu(r); }
    rc = fs_hash(env, path, h, &ex, NULL);
    if (rc) return rc;
    if (!ex || memcmp(h, expect, 32)) return NU_E_FILE_HASH;
    return NU_OK;
}

static int put_meta(const nu_txn_env *env, const char *final_path, const uint8_t *data, size_t len)
{
    char sp[PATHCAP];
    uint8_t h[32];
    stage_path(sp, final_path);
    nu_sha256_buf(data, len, h);
    return put_checked(env, sp, data, len, h);
}

int nu_txn_save_file(const nu_txn_env *env, const char *path, const uint8_t *data, size_t len)
{
    char sp[PATHCAP], dir[PATHCAP];
    int rc;

    parent_of(dir, path);
    if (*dir && (rc = fs2nu(env->fs->mkdirs(env->fs->ctx, dir))) != 0)
        return rc;
    rc = put_meta(env, path, data, len);
    if (rc) return rc;
    stage_path(sp, path);
    rc = fs2nu(env->fs->rename(env->fs->ctx, sp, path));
    if (rc) { env->fs->remove(env->fs->ctx, sp); return rc; }
    return flush_one(env, dir);
}

/* store: content addressed old bytes */
static int store_put(const nu_txn_env *env, const uint8_t *data, size_t len, const uint8_t h[32], dset *ds)
{
    char p[PATHCAP], t[PATHCAP], dir[PATHCAP];
    uint8_t eh[32];
    int ex = 0, rc;

    obj_path(p, h, "");
    rc = fs_hash(env, p, eh, &ex, NULL);
    if (rc) return rc;
    if (ex && !memcmp(eh, h, 32))
        return NU_OK;                                   /* already there and intact */
    obj_path(t, h, ".tmp");
    parent_of(dir, p);
    rc = fs2nu(env->fs->mkdirs(env->fs->ctx, dir));
    if (rc) return rc;
    rc = put_checked(env, t, data, len, h);
    if (rc) return rc;
    rc = fs2nu(env->fs->rename(env->fs->ctx, t, p));
    if (rc) env->fs->remove(env->fs->ctx, t);
    else dset_add(ds, dir);
    return rc;
}

/* store object -> bytes, verified */
static int store_get(const nu_txn_env *env, const uint8_t h[32], uint8_t **data, size_t *len)
{
    char p[PATHCAP];
    uint8_t chk[32];
    int r;

    obj_path(p, h, "");
    r = env->fs->read(env->fs->ctx, p, data, len, NU_TXN_MAX_FILE);
    if (r == NU_FS_NOENT) return NU_E_STORE;
    if (r) return fs2nu(r);
    nu_sha256_buf(*data, *len, chk);
    if (memcmp(chk, h, 32)) { free(*data); *data = NULL; return NU_E_STORE; }
    return NU_OK;
}

/* ---------------------------------------------------------------- installed record */
/* cls: 'u' a file of the release, 'c' a config file, 'k' a boot-critical file the engine left as it is because it is not the release's (h is
 * the release's digest of it) */
typedef struct irec { char *lc; uint8_t h[32]; char cls; char gone; /* kept, and in no release since */ } irec;
typedef struct inst
{
    int     present;
    int     stale;          /* there is a record, but of an earlier installation: it counts as none */
    int64_t seq;
    int64_t eng;            /* not 0: the update program alone was installed since, from this release (see nu_txn_apply_engine) */
    char    os[129];
    irec   *f;
    size_t  nf;
} inst;

static void inst_free(inst *i)
{
    for (size_t k = 0; k < i->nf; k++) free(i->f[k].lc);
    free(i->f);
    memset(i, 0, sizeof(*i));
}

static int irec_cmp(const void *a, const void *b) { return strcmp(((const irec *)a)->lc, ((const irec *)b)->lc); }

static const irec *inst_find(const inst *i, const char *dest)
{
    irec key, *r;
    char *lc = dup_lower(dest);
    if (!lc) return NULL;
    key.lc = lc;
    r = bsearch(&key, i->f, i->nf, sizeof(irec), irec_cmp);
    free(lc);
    return r;
}

/* Setup replaces the update program when it installs a system again, and an update replaces it only as a file of its manifest. So the program on the
 * disk, or that there is none, marks the installation that a journal, a record or a roll-back manifest was written for. */
static int is_program(const char *dest)
{
    size_t i;
    for (i = 0; NU_P_PROGRAM[i] && lc1(dest[i]) == NU_P_PROGRAM[i]; i++)
        ;
    return !NU_P_PROGRAM[i] && !dest[i];
}

static size_t program_entry(const mani *m)
{
    size_t i;
    for (i = 0; i < m->nf && !is_program(m->f[i].d); i++)
        ;
    return i;
}

static int mark_is(int none, const uint8_t img[32], int exists, const uint8_t disk[32])
{
    return none ? !exists : exists && !memcmp(img, disk, 32);
}

static int mark_take(const nu_txn_env *env, mani *m)
{
    int ex = 0, rc = fs_hash(env, NU_P_PROGRAM, m->img, &ex, NULL);
    m->has_img = !rc;
    m->no_img = !ex;
    return rc;
}

static int inst_load(const nu_txn_env *env, inst *in)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    nu_json_doc *doc;
    const nu_jv *j, *files, *seq;
    int r, rc = NU_E_STORE;

    memset(in, 0, sizeof(*in));
    r = env->fs->read(env->fs->ctx, NU_P_INSTALLED, &buf, &len, NU_TXN_MAX_META);
    if (r == NU_FS_NOENT) return NU_OK;
    if (r) return fs2nu(r);
    if (nu_json_parse(buf, len, &doc)) { free(buf); return NU_E_STORE; }
    free(buf);
    j = nu_json_root(doc);
    files = nu_jget(j, "files");
    seq = nu_jget(j, "seq");
    {
        const nu_jv *v = nu_jget(j, "v");

        if (v && (v->type != NU_J_INT || v->num != NU_TXN_FORMAT)) { rc = NU_E_FORMAT; goto out; }
    }
    if (!files || files->type != NU_J_OBJ || !seq || seq->type != NU_J_INT)
        goto out;
    in->f = calloc(files->count ? files->count : 1, sizeof(irec));
    if (!in->f) { rc = NU_E_NOMEM; goto out; }
    for (size_t i = 0; i < files->count; i++)
    {
        const nu_jv *e = &files->items[i];
        const char *h = nu_jstr(nu_jget(e, "h")), *c = nu_jstr(nu_jget(e, "c"));
        irec *f = &in->f[i];
        if (!h || !c || !nu_unhex(h, f->h, 32) || (c[0] != 'u' && c[0] != 'c' && c[0] != 'k') || c[1] || nu_dest_check(files->keys[i])) goto bad;
        f->cls = c[0];
        f->gone = c[0] == 'k' && nu_jget(e, "g") != NULL;
        f->lc = dup_lower(files->keys[i]);
        if (!f->lc) { rc = NU_E_NOMEM; goto bad; }
        in->nf = i + 1;
    }
    qsort(in->f, in->nf, sizeof(irec), irec_cmp);
    in->seq = seq->num;
    in->present = 1;
    {
        const nu_jv *eng = nu_jget(j, "eng");
        const char *os = nu_jstr(nu_jget(j, "os"));
        size_t n;

        if (eng && eng->type != NU_J_INT) goto bad;
        in->eng = eng ? eng->num : 0;
        for (n = 0; os && os[n] >= ' ' && os[n] <= '~' && os[n] != '"' && os[n] != '\\' && n < sizeof(in->os) - 1; n++)
            ;
        if (os && !os[n])
            memcpy(in->os, os, n);
    }
    if (nu_jget(j, "img"))
    {
        const char *h = nu_jstr(nu_jget(j, "img"));
        uint8_t img[32], disk[32];
        int ex = 0, hr;

        if (!h || (*h && !nu_unhex(h, img, 32))) goto bad;
        hr = fs_hash(env, NU_P_PROGRAM, disk, &ex, NULL);
        if (hr) { rc = hr; goto bad; }
        if (!mark_is(!*h, img, ex, disk))
        {
            inst_free(in);
            in->stale = 1;
        }
    }
    nu_json_free(doc);
    return NU_OK;
bad:
    inst_free(in);
out:
    nu_json_free(doc);
    return rc;
}

int nu_txn_record_stale(const nu_txn_env *env, int *stale)
{
    inst in;
    int rc = inst_load(env, &in);
    *stale = rc ? 0 : in.stale;
    inst_free(&in);
    return rc;
}

int nu_txn_installed_seq(const nu_txn_env *env, int64_t *seq)
{
    inst in;
    int rc = inst_load(env, &in);
    *seq = rc ? 0 : in.seq;
    inst_free(&in);
    return rc;
}

/* The record's entry of the update program. No allocation: NU_P_PROGRAM is the lower-case key itself. */
static const irec *inst_program(const inst *i)
{
    irec key;

    key.lc = (char *)NU_P_PROGRAM;
    return bsearch(&key, i->f, i->nf, sizeof(irec), irec_cmp);
}

/* The record's entry of the update program when the program was installed alone from a release newer than rel, else NULL: an install or a repair
 * of rel leaves such a program. */
static const irec *engine_newer(const inst *in, const nu_release *rel)
{
    return in->present && in->eng > rel->seq ? inst_program(in) : NULL;
}

/* A file of the installed record that the release no longer has and that is not what a release put there: a kept driver, or a boot file somebody
 * changed. Its mark stays in the record, so that a later release which has the name again does not write over it. */
static void carry_marks(const nu_txn_env *env, const nu_release *rel, const inst *in, sb *b, int *first)
{
    for (size_t i = 0; in->present && i < in->nf; i++)
    {
        const irec *r = &in->f[i];
        uint8_t disk[32];
        uint64_t sz;
        size_t n;
        int ex = 0, rc;

        if (r->cls == 'c')
            continue;
        for (n = 0; n < rel->nfiles; n++)
        {
            const char *d = rel->files[n].dest;

            if (!cmp_name_ci(&d, &r->lc))
                break;
        }
        if (n < rel->nfiles)
            continue;
        /* a mark is carried as it is: the file is not read, so one that cannot be read stops nothing. A boot file of class 'u' is read to tell
         * whether it was changed; one that cannot be read counts as changed */
        if (r->cls != 'k')
        {
            if (!(nu_dest_is_boot_critical_builtin(r->lc) || (env->is_boot_critical && env->is_boot_critical(env->boot_ctx, r->lc) == 1)))
                continue;
            rc = env->fs->hash(env->fs->ctx, r->lc, disk, &ex, &sz);
            if (!rc && (!ex || !memcmp(disk, r->h, 32)))
                continue;
        }
        if (!*first) sb_puts(b, ",");
        *first = 0;
        sb_puts(b, "\""); sb_puts(b, r->lc); sb_puts(b, "\":{\"h\":\""); sb_hex(b, r->h); sb_puts(b, "\",\"c\":\"k\",\"g\":1}");
    }
}

/* json for the installed record of a release; kept = config files that stay as the user has them (listed by name) */
static int installed_json(const nu_txn_env *env, const nu_release *rel, const nu_plan *plan, const inst *in, sb *b)
{
    const irec *newer = engine_newer(in, rel);
    int first = 1;

    sb_puts(b, "{\"v\":"); sb_num(b, NU_TXN_FORMAT); sb_puts(b, ",\"seq\":"); sb_num(b, rel->seq);
    sb_puts(b, ",\"os\":\""); sb_puts(b, rel->os_version ? rel->os_version : ""); sb_puts(b, "\"");
    {
        /* the update program this record goes with: the release's, or the one on the disk when the release has none */
        uint8_t disk[32];
        const uint8_t *img = NULL;
        uint64_t sz;
        int ex = 0;

        if (newer)
            img = newer->h;
        for (size_t i = 0; i < rel->nfiles && !img; i++)
            if (is_program(rel->files[i].dest))
                img = rel->files[i].sha256;
        if (!img)
        {
            int rc = env->fs->hash(env->fs->ctx, NU_P_PROGRAM, disk, &ex, &sz);

            if (rc)
                return fs2nu(rc);
            if (ex)
                img = disk;
        }
        sb_puts(b, ",\"img\":\""); if (img) sb_hex(b, img); sb_puts(b, "\"");
        if (newer)
        {
            sb_puts(b, ",\"eng\":"); sb_num(b, in->eng);
        }
    }
    sb_puts(b, ",\"files\":{");
    size_t nk = 0;
    for (size_t i = 0; i < rel->nfiles; i++)
    {
        const nu_file *f = &rel->files[i];
        const uint8_t *h = f->sha256;
        uint8_t disk[32];
        const char *cls = f->is_config ? "c" : "u";
        int kept = nk < plan->nforeign && plan->foreign[nk] == f;       /* the plan's list is in release order */
        int boot = f->boot_critical || nu_dest_is_boot_critical_builtin(f->dest);

        if (!boot && env->is_boot_critical)
            boot = env->is_boot_critical(env->boot_ctx, f->dest);
        nk += kept;
        if (newer && is_program(f->dest))
            h = newer->h;
        if (boot || kept)                               /* never changed by an apply: the record says what is there, and nothing when it is not */
        {
            uint64_t sz;
            int ex = 0, rc = env->fs->hash(env->fs->ctx, f->dest, disk, &ex, &sz);

            if (rc)
                return fs2nu(rc);
            if (!ex)
                continue;
            if (nu_release_has_variant(rel, f->dest, disk))
                h = disk;                               /* the variant setup installed */
            else if (memcmp(disk, f->sha256, 32))
            {
                const irec *was = in->present ? inst_find(in, f->dest) : NULL;

                cls = "k";                              /* not the release's bytes: left as it is, and said so */
                if (was && nu_release_has_variant(rel, f->dest, was->h))
                    h = was->h;                         /* this machine's file is the variant: that is what it is compared with */
            }
        }
        if (!first) sb_puts(b, ",");
        first = 0;
        sb_puts(b, "\""); sb_puts(b, f->dest); sb_puts(b, "\":{\"h\":\""); sb_hex(b, h);
        sb_puts(b, "\",\"c\":\""); sb_puts(b, cls); sb_puts(b, "\"}");
    }
    carry_marks(env, rel, in, b, &first);
    sb_puts(b, "}}");
    return b->oom ? NU_E_NOMEM : NU_OK;
}

/* ---------------------------------------------------------------- the host view for the plan */
typedef struct hostctx { const nu_txn_env *env; const inst *in; } hostctx;

static int h_hash(void *ctx, const char *dest, uint8_t out[32], int *exists)
{
    const hostctx *h = ctx;
    uint64_t sz;
    int r = h->env->fs->hash(h->env->fs->ctx, dest, out, exists, &sz);
    return r ? 1 : 0;
}
static int h_boot(void *ctx, const char *dest)
{
    const hostctx *h = ctx;
    return h->env->is_boot_critical ? h->env->is_boot_critical(h->env->boot_ctx, dest) : 0;
}
static int h_rec(void *ctx, const char *dest, uint8_t out[32])
{
    const hostctx *h = ctx;
    const irec *r = h->in->present ? inst_find(h->in, dest) : NULL;
    if (!r) return 0;
    memcpy(out, r->h, 32);
    return r->cls == 'k' ? 2 : 1;
}

/* 1 when an absent file at dest stays absent: its component is not installed, and it is not a file the machine needs to start (the plan
 * asks in the same order; the release's own boot-critical mark is for the caller that has the release) */
static int stays_out(const nu_txn_env *env, const char *dest)
{
    if (!env->is_left_out || nu_dest_is_boot_critical_builtin(dest) || (env->is_boot_critical && env->is_boot_critical(env->boot_ctx, dest)))
        return 0;
    return env->is_left_out(env->left_ctx, dest) != 0;
}

static int h_left(void *ctx, const char *dest)
{
    hostctx *h = ctx;
    return h->env->is_left_out(h->env->left_ctx, dest);
}

/* The plan of a release against the installed system: the files on the disk, the engine's boot list and the installed record. Used by the apply
 * itself and, through nu_txn_plan, by every command that tells what an apply would do, so that what is shown is what is done. */
static int plan_with(const nu_txn_env *env, const inst *in, const nu_release *rel, nu_plan *plan, const char **offender)
{
    hostctx hc;
    nu_host host;

    hc.env = env;
    hc.in = in;
    memset(&host, 0, sizeof(host));
    host.file_hash = h_hash;
    host.is_boot_critical = h_boot;
    host.is_left_out = env->is_left_out ? h_left : NULL;
    host.recorded_hash = h_rec;
    host.ctx = &hc;
    {
        int rc = nu_plan_delta(rel, &host, plan, offender);

        for (size_t i = 0; !rc && engine_newer(in, rel) && i < plan->nchange; i++)
            if (is_program(plan->change[i]->dest))
            {
                memmove(&plan->change[i], &plan->change[i + 1], (plan->nchange - i - 1) * sizeof(*plan->change));
                plan->nchange--;
                plan->nsame++;
                break;
            }
        return rc;
    }
}

static int cmp_rel_lc(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

typedef struct rem { char *d; uint8_t h[32]; uint64_t sz; } rem;

static void rem_free(rem *r, size_t n)
{
    for (size_t i = 0; r && i < n; i++)
        free(r[i].d);
    free(r);
}

/* a boot file the release no longer has and that stays because it is not what a release put there: counted, so that the user hears of it */
static void left_behind(const nu_txn_env *env, nu_txn_outlook *ol, const char *dest)
{
    uint8_t h[32];
    uint64_t sz;
    int ex = 0;

    if (ol && !fs_hash(env, dest, h, &ex, &sz) && ex && !ol->nleft_boot++)
        strncpy(ol->left_boot, dest, sizeof(ol->left_boot) - 1);
}

/* The files the installed record has and the release no longer has, that an apply removes: of class 'u', still what the record says (one that
 * was changed locally, or is gone already, is not ours to remove), and not something a release may remove. The removal of a boot-critical file refuses the
 * whole release (NU_E_BOOT_CRITICAL, NU_E_BOOT_LIST when the boot list cannot be read) and offender names it. Used by the apply and by nu_txn_plan. */
static int removals(const nu_txn_env *env, const inst *in, const nu_release *rel, rem **out, size_t *nout, char *offender, size_t offcap,
                    nu_txn_outlook *ol)
{
    char **rlc;
    rem *r;
    size_t n = 0;
    int rc = NU_OK;

    *out = NULL;
    *nout = 0;
    rlc = calloc(rel->nfiles + 1, sizeof(char *));
    r = calloc(in->nf + 1, sizeof(rem));
    if (!rlc || !r) { rc = NU_E_NOMEM; goto done; }
    for (size_t i = 0; i < rel->nfiles; i++)
    {
        rlc[i] = dup_lower(rel->files[i].dest);
        if (!rlc[i]) { rc = NU_E_NOMEM; goto done; }
    }
    qsort(rlc, rel->nfiles, sizeof(char *), cmp_rel_lc);
    for (size_t i = 0; i < in->nf; i++)
    {
        const irec *ir = &in->f[i];
        const char *key = ir->lc;
        uint8_t h[32];
        uint64_t sz = 0;
        int ex = 0;
        char *dest;

        if (bsearch(&key, rlc, rel->nfiles, sizeof(char *), cmp_rel_lc) || ir->cls == 'c')
            continue;
        if (ir->cls == 'k')
        {
            if (!ir->gone)                              /* told when the release dropped it */
                left_behind(env, ol, ir->lc);
            continue;
        }
        dest = dupstr(ir->lc);
        if (!dest) { rc = NU_E_NOMEM; goto done; }
        if (nu_dest_check(dest) || nu_dest_dir_check(dest) || nu_dest_is_boot_critical_builtin(dest) ||
            !strcmp(dest, "system32/nitro-update.exe"))     /* the engine never removes its own program */
        {
            if (nu_dest_is_boot_critical_builtin(dest) && !fs_hash(env, dest, h, &ex, &sz) && ex && memcmp(h, ir->h, 32))
                left_behind(env, ol, dest);
            free(dest);                                 /* not something a release may remove: leave it */
            continue;
        }
        rc = fs_hash(env, dest, h, &ex, &sz);
        if (rc)
        {
            if (offender && offcap) { strncpy(offender, dest, offcap - 1); offender[offcap - 1] = 0; }
            free(dest);
            goto done;
        }
        if (!ex || memcmp(h, ir->h, 32))                /* gone, or not what a release put there: not ours to remove */
        {
            if (ex && env->is_boot_critical && env->is_boot_critical(env->boot_ctx, dest) == 1)
                left_behind(env, ol, dest);
            free(dest);
            continue;
        }
        if (env->is_boot_critical)
        {
            int hb = env->is_boot_critical(env->boot_ctx, dest);
            if (hb)
            {
                if (offender && offcap) { strncpy(offender, dest, offcap - 1); offender[offcap - 1] = 0; }
                free(dest);
                rc = hb == 2 ? NU_E_BOOT_LIST : NU_E_BOOT_CRITICAL;
                goto done;
            }
        }
        r[n].d = dest;
        memcpy(r[n].h, h, 32);
        r[n].sz = sz;
        n++;
    }
done:
    for (size_t i = 0; rlc && i < rel->nfiles; i++) free(rlc[i]);
    free(rlc);
    if (rc) { rem_free(r, n); return rc; }
    *out = r;
    *nout = n;
    return NU_OK;
}

/* nothing to do, nothing to record: no file changes or goes and the record already is this release */
static int apply_is_noop(const inst *in, const nu_release *rel, size_t nfiles_to_change)
{
    return !nfiles_to_change && in->present && in->seq == rel->seq;
}

void nu_txn_outlook_free(nu_txn_outlook *o)
{
    for (size_t i = 0; o && i < o->nremove; i++)
        free(o->remove[i]);
    if (o)
    {
        free(o->remove);
        memset(o, 0, sizeof(*o));
    }
}

int nu_txn_plan(const nu_txn_env *env, const nu_release *rel, nu_plan *plan, const char **offender, nu_txn_outlook *out)
{
    inst in;
    rem *rm = NULL;
    size_t nrm = 0;
    int rc;

    memset(plan, 0, sizeof(*plan));
    memset(out, 0, sizeof(*out));
    rc = inst_load(env, &in);
    if (rc)
        return rc;
    rc = rel->requires_reinstall ? NU_E_BELOW_MIN : plan_with(env, &in, rel, plan, offender);
    if (!rc)
    {
        rc = removals(env, &in, rel, &rm, &nrm, out->offender, sizeof(out->offender), out);
        if (rc)
        {
            nu_plan_free(plan);
            if (offender && out->offender[0])
                *offender = out->offender;
        }
    }
    if (!rc && nrm)
    {
        out->remove = calloc(nrm, sizeof(char *));
        if (!out->remove)
        {
            rc = NU_E_NOMEM;
            nu_plan_free(plan);
        }
        for (size_t i = 0; !rc && i < nrm; i++)
        {
            out->remove[i] = rm[i].d;
            rm[i].d = NULL;
            out->nremove = i + 1;
        }
    }
    if (!rc)
        out->noop = apply_is_noop(&in, rel, plan->nchange + out->nremove);
    rem_free(rm, nrm);
    inst_free(&in);
    return rc;
}

/* ---------------------------------------------------------------- sources of new bytes */
typedef struct src
{
    int (*get)(void *ctx, const mf *f, uint8_t **data, size_t *len);
    void *ctx;
} src;

typedef struct collect { uint8_t *p; size_t n, cap; } collect;
static int collect_sink(void *ctx, const uint8_t *d, size_t n)
{
    collect *c = ctx;
    if (c->n + n > c->cap) return 1;
    memcpy(c->p + c->n, d, n);
    c->n += n;
    return 0;
}

typedef struct blobsrc { const nu_txn_env *env; const nu_txn_blobs *blobs; } blobsrc;

/* new bytes from the verified blob; when the store has the bytes already (a repair after an update), the store is used */
static int src_blob(void *ctx, const mf *f, uint8_t **data, size_t *len)
{
    blobsrc *s = ctx;
    uint8_t *blob = NULL;
    size_t bl = 0;
    collect c = { 0 };
    int rc;

    if (!f->rf || f->rf->size > NU_TXN_MAX_FILE) return NU_E_FILE_SIZE;
    if (s->env && f->rf->size && store_get(s->env, f->n, data, len) == NU_OK)
        return NU_OK;
    if (!s->blobs || !s->blobs->get) return NU_E_MISSING;
    rc = s->blobs->get(s->blobs->ctx, f->rf, &blob, &bl);
    if (rc) return rc;
    c.cap = (size_t)f->rf->size;
    c.p = malloc(c.cap ? c.cap : 1);
    if (!c.p) { free(blob); return NU_E_NOMEM; }
    rc = nu_verify_blob(f->rf, blob, bl, collect_sink, &c);
    free(blob);
    if (!rc && c.n != c.cap) rc = NU_E_FILE_SIZE;
    if (rc) { free(c.p); return rc; }
    *data = c.p;
    *len = c.n;
    return NU_OK;
}

static int src_store(void *ctx, const mf *f, uint8_t **data, size_t *len)
{
    return store_get((const nu_txn_env *)ctx, f->n, data, len);
}

/* ---------------------------------------------------------------- finishing: forward, rollback, abort */
typedef struct tx
{
    const nu_txn_env *env;
    jnl     *j;
    mani    *m;
    nu_txn_result *res;
} tx;

static const char *const meta_final[] = { NU_P_LAST, NU_P_PREV, NU_P_REPAIRED, NU_P_INSTALLED };
#define NMETA 4

static void unstage_all(tx *t, dset *ds)
{
    char sp[PATHCAP];
    for (size_t i = 0; i < t->m->nf; i++)
    {
        stage_path(sp, t->m->f[i].d);
        t->env->fs->remove(t->env->fs->ctx, sp);
        dset_add_parent(ds, sp);
    }
    for (int k = 0; k < NMETA; k++)
    {
        stage_path(sp, meta_final[k]);
        t->env->fs->remove(t->env->fs->ctx, sp);
        dset_add_parent(ds, sp);
    }
}

static int do_abort(tx *t)
{
    dset ds = { 0 };
    int rc;

    unstage_all(t, &ds);
    rc = dset_flush(t->env, &ds);                       /* the staged files are gone for good before ABORT says so */
    if (rc) return rc;
    t->res->state = NU_TX_ABORTED;
    return jnl_end(t->env, t->j, "ABORT", t->m->nf);
}

/* Bring every file to its new state (do_files), then the bookkeeping files and the commit record (do_meta).
 * do_files returns with *outcome FWD_OK after it wrote FILESDONE: from that record on only do_meta is ever run. FWD_PENDING: files in use;
 * FWD_NEEDRB: a file cannot be finished (nothing is final yet as far as the record is concerned: the bookkeeping files are untouched). */
enum { FWD_OK = 0, FWD_PENDING = 1, FWD_NEEDRB = 2 };

static int do_files(tx *t, int *outcome)
{
    const nu_txn_env *env = t->env;
    char sp[PATHCAP];
    size_t pending = 0;
    int *done, *absent;
    int rc = NU_OK;
    dset ds = { 0 };

    *outcome = FWD_OK;
    done = calloc(t->m->nf ? t->m->nf : 1, sizeof(int));
    absent = calloc(t->m->nf ? t->m->nf : 1, sizeof(int));
    if (!done || !absent) { free(done); free(absent); return NU_E_NOMEM; }
    /* pass 1: can every unfinished file be finished? done[i]: 1 final, 2 changed by someone else after the update touched it (left alone) */
    for (size_t i = 0; i < t->m->nf; i++)
    {
        const mf *f = &t->m->f[i];
        uint8_t h[32], hs[32];
        int ex = 0, exs = 0;

        rc = fs_hash(env, f->d, h, &ex, NULL);
        if (rc) goto out;
        absent[i] = !ex;
        if (f->has_n ? (ex && !memcmp(h, f->n, 32)) : !ex)
        {
            done[i] = 1;
            dset_add_parent(&ds, f->d);                 /* final, but maybe not durable: an earlier attempt that returned "in use" flushed nothing */
            continue;
        }
        if (!f->has_n)
        {
            /* a removal: only of the file the plan saw. A file that is something else now was changed by someone else: not ours to delete */
            if (f->has_o && memcmp(h, f->o, 32))
            {
                done[i] = 2;
                dset_add_parent(&ds, f->d);
                t->res->nleft++;
                note(t->res, f->d);
            }
            continue;
        }
        stage_path(sp, f->d);
        rc = fs_hash(env, sp, hs, &exs, NULL);
        if (rc) goto out;
        if (exs && !memcmp(hs, f->n, 32))
            continue;                                   /* the staged copy is intact: it will be renamed */
        if (!exs && ex && !(f->has_o && !memcmp(h, f->o, 32)))
        {
            /* the staged copy is gone because it was renamed, and the file was changed after that (a program wrote to it before recovery ran):
             * the update is done for this file and the newer bytes are the user's */
            done[i] = 2;
            dset_add_parent(&ds, f->d);
            t->res->nleft++;
            note(t->res, f->d);
            continue;
        }
        *outcome = FWD_NEEDRB;
        note(t->res, f->d);
        rc = NU_OK;
        goto out;
    }
    /* pass 2: finish them */
    for (size_t i = 0; i < t->m->nf; i++)
    {
        const mf *f = &t->m->f[i];
        int r;

        if (done[i]) continue;
        if (f->has_n)
        {
            stage_path(sp, f->d);
            if (absent[i] && f->sn)                     /* a file made again where none is: the rights it had, put on it before it appears */
                r = env->fs->rename_sd(env->fs->ctx, sp, f->d, f->sn);
            else
                r = env->fs->rename(env->fs->ctx, sp, f->d);
        }
        else
            r = env->fs->remove(env->fs->ctx, f->d);
        if (r == NU_FS_BUSY) { pending++; continue; }
        if (r == NU_FS_NOENT && !f->has_n) continue;
        if (r)
        {
            if (r == NU_FS_CRASH) { rc = NU_E_FS; goto out; }
            note(t->res, f->d);
            *outcome = FWD_NEEDRB;
            rc = NU_OK;
            goto out;
        }
        dset_add_parent(&ds, f->d);
    }
    if (pending)
    {
        rc = dset_flush(env, &ds);                      /* what was done so far is durable before we wait */
        if (rc) goto out;
        t->res->npending = pending;
        t->res->state = NU_TX_PENDING;
        *outcome = FWD_PENDING;
        goto out;
    }
    /* every file is final (those that were final when this run started included): make that durable, then say so */
    rc = dset_flush(env, &ds);
    if (!rc) rc = jnl_rec(env, t->j, "FILESDONE", t->m->nf);
out:
    dset_free(&ds);
    free(done);
    free(absent);
    return rc;
}

/* the bookkeeping files a transaction of this type writes: apply and rollback the rollback manifest, the previous and the installed record;
 * repair the repair record */
static int meta_written(const char *type, int k)
{
    return !strcmp(type, "repair") ? k == 2 : k != 2;
}

/* the bookkeeping files, in this order, then COMMIT. A staged file that is not there was renamed already. */
static int do_meta(tx *t)
{
    const nu_txn_env *env = t->env;
    char sp[PATHCAP];
    dset ds = { 0 };
    int rc = NU_OK;

    for (int k = 0; k < NMETA && !rc; k++)
    {
        int r;
        if (!meta_written(t->m->type, k))
            continue;                                   /* never a staged record file this transaction did not write */
        stage_path(sp, meta_final[k]);
        r = env->fs->rename(env->fs->ctx, sp, meta_final[k]);
        if (r && r != NU_FS_NOENT) rc = fs2nu(r);
        else dset_add_parent(&ds, meta_final[k]);
    }
    if (!rc) rc = dset_flush(env, &ds);
    else dset_free(&ds);
    if (rc) return rc;
    rc = jnl_end(env, t->j, "COMMIT", t->m->nf);
    if (!rc)
        t->res->state = NU_TX_COMMITTED;
    return rc;
}

static int do_forward(tx *t, int *outcome)
{
    int rc = do_files(t, outcome);
    if (!rc && *outcome == FWD_OK)
        rc = do_meta(t);
    return rc;
}

static int restore_file(tx *t, const mf *f, size_t *pending, dset *ds)
{
    const nu_txn_env *env = t->env;
    char sp[PATHCAP];
    uint8_t h[32];
    int ex = 0, rc, r;

    stage_path(sp, f->d);
    dset_add_parent(ds, f->d);
    if (!f->has_o)                                      /* the file was new */
    {
        r = env->fs->remove(env->fs->ctx, f->d);
        if (r == NU_FS_BUSY) { (*pending)++; return NU_OK; }
        if (r && r != NU_FS_NOENT) return fs2nu(r);
        return rm_ok(env, sp);
    }
    rc = fs_hash(env, f->d, h, &ex, NULL);
    if (rc) return rc;
    if (ex && !memcmp(h, f->o, 32))
        return rm_ok(env, sp);                          /* untouched or already restored */
    {
        uint8_t *data = NULL;
        size_t len = 0;
        char dir[PATHCAP];

        rc = store_get(env, f->o, &data, &len);
        if (rc) { note(t->res, f->d); return rc; }
        parent_of(dir, f->d);
        if (*dir) env->fs->mkdirs(env->fs->ctx, dir);
        rc = put_checked(env, sp, data, len, f->o);
        free(data);
        if (rc) return rc;
        if (!ex && f->so)                               /* the file is back where none was: with the rights it had, put on it before it appears */
            r = env->fs->rename_sd(env->fs->ctx, sp, f->d, f->so);
        else
            r = env->fs->rename(env->fs->ctx, sp, f->d);
        if (r == NU_FS_BUSY) { (*pending)++; return NU_OK; }
        if (r) note(t->res, f->d);
        return fs2nu(r);
    }
}

static int do_rollback(tx *t, int started)
{
    size_t pending = 0;
    int rc;
    char sp[PATHCAP];
    dset ds = { 0 };

    if (!started && (rc = jnl_rec(t->env, t->j, "RBSTART", t->m->nf)) != 0)
        return rc;
    for (size_t i = 0; i < t->m->nf; i++)
    {
        rc = restore_file(t, &t->m->f[i], &pending, &ds);
        if (rc) { dset_free(&ds); return rc; }
    }
    if (pending)
    {
        dset_free(&ds);
        t->res->npending = pending;
        t->res->state = NU_TX_PENDING;
        return NU_OK;
    }
    for (int k = 0; k < NMETA; k++)
    {
        stage_path(sp, meta_final[k]);
        t->env->fs->remove(t->env->fs->ctx, sp);
        dset_add_parent(&ds, sp);
    }
    rc = dset_flush(t->env, &ds);                       /* every file is back, durably, before RBDONE says so */
    if (rc) return rc;
    rc = jnl_end(t->env, t->j, "RBDONE", t->m->nf);
    if (!rc) t->res->state = NU_TX_ROLLED_BACK;
    return rc;
}

/* ---------------------------------------------------------------- store retention */
typedef struct gcctx { const nu_txn_env *env; char **keep; size_t nkeep; const char *dir; size_t removed; int rc; } gcctx;

static int gc_leaf(void *ctx, const char *name)
{
    gcctx *g = ctx;
    char p[PATHCAP];
    int keep = 0;

    if (strlen(name) == 64)
        keep = g->nkeep && bsearch(&name, g->keep, g->nkeep, sizeof(char *), cmp_ptr_str) != NULL;
    if (keep) return 0;
    snprintf(p, sizeof(p), "%s/%s", g->dir, name);
    if (g->env->fs->remove(g->env->fs->ctx, p) == NU_FS_OK)
        g->removed++;
    return 0;
}

typedef struct subs { char names[256][4]; size_t n; } subs;
static int gc_collect_dirs(void *ctx, const char *name)
{
    subs *s = ctx;
    if (s->n < 256 && strlen(name) == 2) { strcpy(s->names[s->n], name); s->n++; }
    return 0;
}

static int keep_add(char ***keep, size_t *n, const uint8_t h[32])
{
    char x[65], **nk;
    nu_hex(h, 32, x);
    nk = realloc(*keep, (*n + 1) * sizeof(char *));
    if (!nk) return NU_E_NOMEM;
    *keep = nk;
    (*keep)[*n] = dupstr(x);
    if (!(*keep)[*n]) return NU_E_NOMEM;
    (*n)++;
    return NU_OK;
}

static int keep_from_manifest(const nu_txn_env *env, const char *path, char ***keep, size_t *n)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    mani m;
    int r = env->fs->read(env->fs->ctx, path, &buf, &len, NU_TXN_MAX_META), rc;

    if (r == NU_FS_NOENT) return NU_OK;
    if (r) return fs2nu(r);
    rc = mani_parse(buf, len, &m, NULL);
    free(buf);
    if (rc) return rc;
    for (size_t i = 0; i < m.nf && !rc; i++)
        if (m.f[i].has_o)
            rc = keep_add(keep, n, m.f[i].o);
    mani_free(&m);
    return rc;
}

/* Deletes only garbage, so anything that goes wrong means "delete nothing more": a manifest that cannot be read or the store that cannot be
 * listed is reported in *skipped and is not an error (it must never stop recovery, apply, rollback or repair). */
static int store_gc(const nu_txn_env *env, size_t *removed, int *skipped)
{
    gcctx g;
    subs s;
    int rc, r;
    char **keep = NULL;
    size_t nkeep = 0;

    if (removed) *removed = 0;
    if (skipped) *skipped = 0;
    rc = keep_from_manifest(env, NU_P_LAST, &keep, &nkeep);
    if (!rc) rc = keep_from_manifest(env, NU_P_REPAIRED, &keep, &nkeep);
    if (rc) goto skip;                                  /* a manifest we cannot read: keep everything */
    if (nkeep) qsort(keep, nkeep, sizeof(char *), cmp_ptr_str);
    memset(&g, 0, sizeof(g));
    g.env = env; g.keep = keep; g.nkeep = nkeep;
    memset(&s, 0, sizeof(s));
    r = env->fs->list(env->fs->ctx, NU_P_OBJECTS, gc_collect_dirs, &s);
    if (r && r != NU_FS_NOENT) goto skip;
    for (size_t i = 0; i < s.n; i++)
    {
        char d[PATHCAP];
        snprintf(d, sizeof(d), NU_P_OBJECTS "/%s", s.names[i]);
        g.dir = d;
        r = env->fs->list(env->fs->ctx, d, gc_leaf, &g);
        if (r && r != NU_FS_NOENT) goto skip;
    }
    if (removed) *removed = g.removed;
    rc = NU_OK;
    goto out;
skip:
    if (skipped) *skipped = 1;
    rc = NU_OK;
out:
    for (size_t i = 0; i < nkeep; i++) free(keep[i]);
    free(keep);
    return rc;
}

int nu_store_gc(const nu_txn_env *env, size_t *removed) { return store_gc(env, removed, NULL); }

/* ---------------------------------------------------------------- recovery */
static int check_dirs(const nu_txn_env *env, const mani *m, nu_txn_result *res);

/* A program that is neither the one the transaction started with nor one the transaction puts there belongs to a later installation: what the
 * transaction still has to write is older than that system. */
static int other_installation(const nu_txn_env *env, const mani *m, int *other)
{
    uint8_t h[32];
    int ex = 0, rc;
    size_t i;

    *other = 0;
    if (!m->has_img)
        return NU_OK;
    rc = fs_hash(env, NU_P_PROGRAM, h, &ex, NULL);
    if (rc)
        return rc;
    i = program_entry(m);
    if (i == m->nf)
        *other = !mark_is(m->no_img, m->img, ex, h);
    else if (ex)                                        /* absent: between the two renames of the file */
        *other = !mark_is(m->no_img, m->img, ex, h) && !(m->f[i].has_o && !memcmp(h, m->f[i].o, 32)) && !(m->f[i].has_n && !memcmp(h, m->f[i].n, 32));
    return NU_OK;
}

/* The roll-back manifest undoes a transaction of this installation only while the update program is the one that transaction left. */
static int left_here(const nu_txn_env *env, const mani *m, int *yes)
{
    uint8_t h[32];
    int ex = 0, rc;
    size_t i;

    *yes = 0;
    if (!m->has_img)
        return NU_OK;
    rc = fs_hash(env, NU_P_PROGRAM, h, &ex, NULL);
    if (rc)
        return rc;
    i = program_entry(m);
    if (i == m->nf)
        *yes = mark_is(m->no_img, m->img, ex, h);
    else
        *yes = mark_is(!m->f[i].has_n, m->f[i].n, ex, h);
    return NU_OK;
}

static int recover_inner(const nu_txn_env *env, jnl *j, nu_txn_result *res)
{
    mani m;
    tx t;
    int rc, outcome, is_apply, other = 0;

    if (!j->nrec || !strcmp(j->lastkind, "COMMIT") || !strcmp(j->lastkind, "RBDONE") || !strcmp(j->lastkind, "ABORT"))
    {
        reserve_release(env);                            /* nothing is in progress: no room is kept for an ending */
        if (j->nrec)
            res->state = !strcmp(j->lastkind, "COMMIT") ? NU_TX_COMMITTED : !strcmp(j->lastkind, "ABORT") ? NU_TX_ABORTED : NU_TX_ROLLED_BACK;
        return store_gc(env, NULL, &res->gc_skipped);
    }
    rc = mani_parse((const uint8_t *)j->body[0], strlen(j->body[0]), &m, &is_apply);
    if (rc) return rc;
    if (!env->fs->sd_valid || !rights_valid(env, &m)) { mani_free(&m); return NU_E_JOURNAL; }
    /* what recovery writes goes into the same directories as the transaction did: they must still be ones only administrators can write in */
    rc = check_dirs(env, &m, res);
    if (rc) { mani_free(&m); return rc; }
    t.env = env; t.j = j; t.m = &m; t.res = res;
    rc = other_installation(env, &m, &other);
    if (rc) { mani_free(&m); return rc; }
    if (other)                                          /* installed again since: nothing of the transaction is written */
    {
        res->set_aside = 1;
        rc = do_abort(&t);
        mani_free(&m);
        return rc ? rc : store_gc(env, NULL, &res->gc_skipped);
    }
    if (!strcmp(j->lastkind, "PLAN") || !strcmp(j->lastkind, "STAGED") || !strcmp(j->lastkind, "BACKED"))
        rc = do_abort(&t);
    else if (!strcmp(j->lastkind, "ARMED"))
    {
        rc = do_forward(&t, &outcome);
        if (!rc && outcome == FWD_NEEDRB)
            rc = do_rollback(&t, 0);
    }
    else if (!strcmp(j->lastkind, "FILESDONE"))
        rc = do_meta(&t);                                /* every file is final: only the bookkeeping is left, forward only */
    else if (!strcmp(j->lastkind, "RBSTART"))
        rc = do_rollback(&t, 1);
    else
        rc = NU_E_JOURNAL;
    mani_free(&m);
    if (!rc && res->state == NU_TX_PENDING)
        return NU_E_PENDING;
    if (!rc)
        rc = store_gc(env, NULL, &res->gc_skipped);
    return rc;
}

int nu_txn_recover(const nu_txn_env *env, nu_txn_result *res)
{
    jnl j;
    nu_txn_result local;
    int rc;

    if (!res) res = &local;
    memset(res, 0, sizeof(*res));                       /* every path answers a whole result, also the ones that find nothing to do */
    /* the engine directory is judged before anything in it is read for repair: a torn tail is rewritten by the load below */
    if (!env->fs->dir_trusted)
        return NU_E_FS;
    rc = env->fs->dir_trusted(env->fs->ctx, NU_P_ENGINE);
    if (rc != NU_FS_OK && rc != NU_FS_NOENT)
    {
        note(res, NU_P_ENGINE);
        return NU_E_DIR_REFUSED;
    }
    rc = nu_txn_format_check(env->fs);                  /* before anything is written */
    if (rc) return rc;
    rc = jnl_load(env, &j);
    if (rc) return rc;
    rc = recover_inner(env, &j, res);
    jnl_free(&j);
    return rc;
}

/* Reads the journal and changes nothing (a torn last record is ignored, not repaired). *unfinished is 1 when the last record is not COMMIT, RBDONE or ABORT:
 * an update was started and neither finished nor undone. NU_E_JOURNAL when the journal is damaged. */
int nu_txn_unfinished(const nu_txn_env *env, int *unfinished)
{
    jnl j;
    int rc;

    *unfinished = 0;
    rc = jnl_load_ex(env, &j, 0);
    if (rc)
        return rc;
    *unfinished = j.nrec && strcmp(j.lastkind, "COMMIT") && strcmp(j.lastkind, "RBDONE") && strcmp(j.lastkind, "ABORT");
    jnl_free(&j);
    return NU_OK;
}

/* The record of attempts that the step before the logon leaves (nu_watch.h) names a transaction by its plan, which an equal later one shares:
 * it goes before anything new is started, and when the user asks for recovery. The file is removed by its name; a link is not followed. */
int nu_txn_forget_boot_attempts(const nu_txn_env *env)
{
    int r = env->fs->remove(env->fs->ctx, NU_BOOT_RECORD);

    if (r == NU_FS_NOENT)
        return NU_OK;
    if (r == NU_FS_OK)
        r = env->fs->flush_dir(env->fs->ctx, NU_P_ENGINE);       /* gone for good before the new work is written down */
    return r == NU_FS_OK ? NU_OK : NU_E_FS;
}

/* Reads the journal and changes nothing (a torn last record is ignored, not repaired). *needed is 1 when the last record belongs to a transaction whose
 * files are armed, done or being rolled back: the part of recovery that only completes renames and removals that were already decided. A missing journal, a
 * finished transaction and one that was only planned, staged or backed up (recovery would abort it) are 0. NU_E_JOURNAL when the journal is damaged. */
int nu_txn_boot_pending(const nu_txn_env *env, int *needed)
{
    jnl j;
    int rc;

    *needed = 0;
    rc = jnl_load_ex(env, &j, 0);
    if (rc)
        return rc;
    if (j.nrec && (!strcmp(j.lastkind, "ARMED") || !strcmp(j.lastkind, "FILESDONE") || !strcmp(j.lastkind, "RBSTART")))
        *needed = 1;
    jnl_free(&j);
    if (*needed && !records_readable(env->fs))
    {
        *needed = 0;
        return NU_E_STORE;
    }
    return NU_OK;
}

/* ---------------------------------------------------------------- running a transaction */
typedef struct metaset { char *data[NMETA]; size_t len[NMETA]; } metaset;

static void metaset_free(metaset *s) { for (int k = 0; k < NMETA; k++) free(s->data[k]); memset(s, 0, sizeof(*s)); }

static int meta_set(metaset *s, int k, const void *d, size_t n)
{
    if (n > NU_TXN_MAX_META)
        return NU_E_TOO_BIG;                            /* what is written must be readable again */
    s->data[k] = malloc(n ? n : 1);
    if (!s->data[k]) return NU_E_NOMEM;
    memcpy(s->data[k], d, n);
    s->len[k] = n;
    return NU_OK;
}

/* every directory the transaction writes in (and the engine directory) must be one that only administrators can write; a missing directory is judged by
 * its nearest existing ancestor. The whole transaction is refused otherwise, before anything is written. */
static int cmp_str_ptr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int check_dirs(const nu_txn_env *env, const mani *m, nu_txn_result *res)
{
    char **dirs;
    size_t n = 0;
    int rc = NU_OK;

    if (!env->fs->dir_trusted)
        return NU_E_FS;                                  /* no answer about who can write is a refusal, not a pass */
    dirs = calloc(m->nf + 2, sizeof(char *));
    if (!dirs)
        return NU_E_NOMEM;
    for (size_t i = 0; i < m->nf; i++)
    {
        char d[PATHCAP];
        parent_of(d, m->f[i].d);
        dirs[n] = dup_lower(d);
        if (!dirs[n]) { rc = NU_E_NOMEM; goto out; }
        n++;
    }
    dirs[n] = dupstr(NU_P_ENGINE);
    if (!dirs[n]) { rc = NU_E_NOMEM; goto out; }
    n++;
    qsort(dirs, n, sizeof(char *), cmp_str_ptr);
    for (size_t i = 0; i < n && !rc; i++)
    {
        char d[PATHCAP];
        int r;

        if (i && !strcmp(dirs[i], dirs[i - 1]))
            continue;
        strcpy(d, dirs[i]);
        for (;;)
        {
            char *sl;
            r = env->fs->dir_trusted(env->fs->ctx, d);
            if (r != NU_FS_NOENT || !d[0])               /* the system directory is the last one asked: not found there is a refusal */
                break;
            sl = strrchr(d, '/');                       /* not there yet: the parent decides */
            if (sl) *sl = 0; else d[0] = 0;
        }
        if (r != NU_FS_OK)
        {
            note(res, d[0] ? d : "(system directory)");
            rc = NU_E_DIR_REFUSED;                       /* writable by others, or the ACL could not be read: refuse */
        }
    }
out:
    for (size_t i = 0; i < n; i++) free(dirs[i]);
    free(dirs);
    return rc;
}

static uint64_t sat_add(uint64_t a, uint64_t b) { return a > ~(uint64_t)0 - b ? ~(uint64_t)0 : a + b; }

static int run_txn(const nu_txn_env *env, mani *m, const src *source, int backup, metaset *meta, nu_txn_result *res)
{
    jnl j;
    tx t;
    sb body = { 0 };
    char sp[PATHCAP], sum[64];
    uint64_t need = 0, avail = 0;
    int rc, outcome;
    dset ds = { 0 };

    if (!env->fs->flush_dir || !env->fs->dir_trusted || !env->fs->block_size || !env->fs->get_sd || !env->fs->set_sd || !env->fs->rename_sd || !env->fs->sd_valid)   /* methods the engine cannot do without: refuse before the journal is touched */
        return NU_E_FS;
    for (size_t i = 0; i < m->nf; i++)                  /* nothing is planned that recovery would refuse to read back */
        if (!entry_rules_ok(&m->f[i], m->type))
        {
            note(res, m->f[i].d);
            return NU_E_BAD_DEST;
        }
    if (!names_distinct(m))
        return NU_E_BAD_DEST;
    {
        uint32_t bs = 0;
        if (env->fs->block_size(env->fs->ctx, &bs) != NU_FS_OK || !bs || (JNL_BLOCK % bs))
        {
            char t[48];
            snprintf(t, sizeof(t), "(block size %lu)", (unsigned long)bs);
            note(res, t);
            return NU_E_FS;                              /* a unit larger than the padding: a torn write could reach an earlier record */
        }
    }
    rc = check_dirs(env, m, res);
    if (rc) return rc;
    /* sizes: nothing above the cap, and a sum that cannot wrap */
    for (size_t i = 0; i < m->nf; i++)
    {
        if (m->f[i].size > NU_TXN_MAX_FILE || (backup && m->f[i].has_o && m->f[i].osize > NU_TXN_MAX_FILE))
        {
            note(res, m->f[i].d);
            return NU_E_FILE_SIZE;
        }
        need = sat_add(need, m->f[i].size);
        if (backup && m->f[i].has_o) need = sat_add(need, m->f[i].osize);
    }
    for (int k = 0; k < NMETA; k++)
        need = sat_add(need, 2 * (uint64_t)meta->len[k]);
    need = sat_add(sat_add(need, env->reserve), 1u << 20);
    need = sat_add(need, 2u * JNL_BLOCK);               /* the room kept for the ending record */
    /* the plan goes into the journal as one record, and the whole journal is read back with a cap: refuse what could not be read again */
    mani_body(&body, m, "PLAN");
    if (body.oom) { free(body.p); return NU_E_NOMEM; }
    if (body.n > NU_TXN_MAX_META - (JNL_MAX_AFTER_PLAN + 2) * JNL_BLOCK) { free(body.p); return NU_E_TOO_BIG; }
    /* the free space must be known: a space check that cannot run is a refusal, not a pass */
    if (!env->fs->free_space || env->fs->free_space(env->fs->ctx, &avail) != NU_FS_OK)
    {
        free(body.p);
        note(res, "(free space unknown)");
        return NU_E_NOSPACE;
    }
    if (avail < need)
    {
        char msg[64];
        snprintf(msg, sizeof(msg), "(needs %llu KB, %llu KB free)", (unsigned long long)(need / 1024), (unsigned long long)(avail / 1024));
        note(res, msg);
        free(body.p);
        return NU_E_NOSPACE;
    }
    rc = jnl_load(env, &j);
    if (rc) { free(body.p); return rc; }
    res->bytes_staged = 0;
    for (size_t i = 0; i < m->nf; i++)
        res->bytes_staged += m->f[i].size;
    rc = fs2nu(env->fs->mkdirs(env->fs->ctx, NU_P_STORE));        /* the store and the engine directory above it */
    if (rc) { jnl_free(&j); free(body.p); return rc; }
    rc = reserve_make(env);                             /* before anything is changed: a volume with no room for it is refused here */
    if (rc) { jnl_free(&j); free(body.p); return rc; }
    rc = nu_txn_forget_boot_attempts(env);
    if (rc) { note(res, NU_BOOT_RECORD); reserve_release(env); jnl_free(&j); free(body.p); return rc; }
    /* a fresh journal for this transaction */
    if (j.nrec)
    {
        rc = fs2nu(env->fs->rename(env->fs->ctx, NU_P_JOURNAL, NU_P_JOURNALOLD));
        jnl_free(&j);
        if (rc) { reserve_release(env); free(body.p); return rc; }   /* made durable with the creation of the new journal: one directory flush applies both, in order */
    }
    memset(&j, 0, sizeof(j));
    memset(j.last, '0', 64);
    snprintf(sum, sizeof(sum), "NUJ PLAN %u", (unsigned)m->nf);
    rc = jnl_append(env, &j, body.p, sum);
    free(body.p);
    if (rc) { reserve_release(env); jnl_free(&j); return rc; }
    t.env = env; t.j = &j; t.m = m; t.res = res;

    /* stage every file (flushed, read back) */
    for (size_t i = 0; i < m->nf && !rc; i++)
    {
        const mf *f = &m->f[i];
        uint8_t *data = NULL;
        size_t len = 0;
        char dir[PATHCAP];

        if (!f->has_n)
            continue;
        rc = source->get(source->ctx, f, &data, &len);
        if (rc) { note(res, f->d); break; }
        parent_of(dir, f->d);
        if (!f->has_o && *dir)
            rc = fs2nu(env->fs->mkdirs(env->fs->ctx, dir));
        if (!rc)
        {
            stage_path(sp, f->d);
            rc = put_checked(env, sp, data, len, f->n);
            if (rc) note(res, f->d);
            else dset_add(&ds, dir);
        }
        free(data);
    }
    for (int k = 0; k < NMETA && !rc; k++)
        if (meta->data[k])
        {
            rc = put_meta(env, meta_final[k], (const uint8_t *)meta->data[k], meta->len[k]);
            if (!rc) dset_add_parent(&ds, meta_final[k]);
        }
    if (!rc) rc = dset_flush(env, &ds);                 /* the staged files are on the medium before STAGED says so */
    if (!rc) rc = jnl_rec(env, &j, "STAGED", m->nf);
    /* old bytes into the store */
    for (size_t i = 0; i < m->nf && !rc; i++)
    {
        const mf *f = &m->f[i];
        uint8_t *data = NULL, h[32];
        size_t len = 0;
        int r;

        if (!backup || !f->has_o)
            continue;
        r = env->fs->read(env->fs->ctx, f->d, &data, &len, NU_TXN_MAX_FILE);
        if (r) { rc = fs2nu(r == NU_FS_NOENT ? NU_FS_ERR : r); note(res, f->d); break; }
        nu_sha256_buf(data, len, h);
        if (memcmp(h, f->o, 32)) { rc = NU_E_RACE; note(res, f->d); free(data); break; }       /* changed since the plan */
        rc = store_put(env, data, len, f->o, &ds);
        free(data);
    }
    if (!rc) rc = dset_flush(env, &ds);                 /* the objects are in the store, durably, before BACKED says so */
    if (!rc) rc = jnl_rec(env, &j, "BACKED", m->nf);
    if (rc)
    {
        dset_free(&ds);
        do_abort(&t);
        jnl_free(&j);
        return rc;
    }
    rc = jnl_rec(env, &j, "ARMED", m->nf);
    if (rc) { do_abort(&t); jnl_free(&j); return rc; }
    rc = do_forward(&t, &outcome);
    if (!rc && outcome == FWD_NEEDRB)
    {
        rc = do_rollback(&t, 0);
        if (!rc) rc = NU_E_FS;                           /* the update failed and was undone */
    }
    else if (!rc && outcome == FWD_PENDING)
        rc = NU_OK;                                      /* committed by recovery after the files are free */
    jnl_free(&j);
    if (!rc && res->state == NU_TX_COMMITTED)
        store_gc(env, NULL, &res->gc_skipped);
    return rc;
}

/* ---------------------------------------------------------------- apply */
static int hold_state(const nu_txn_env *env, int *held)
{
    uint8_t h[32];
    int ex = 0, rc = fs_hash(env, NU_P_HOLD, h, &ex, NULL);
    *held = ex;
    return rc;
}

int nu_hold_get(const nu_txn_env *env, int *held) { return hold_state(env, held); }

int nu_hold_set(const nu_txn_env *env)
{
    static const char t[] = "{\"v\":1,\"hold\":1}\n";
    int rc = fs2nu(env->fs->mkdirs(env->fs->ctx, NU_P_ENGINE));
    return rc ? rc : nu_txn_save_file(env, NU_P_HOLD, (const uint8_t *)t, sizeof(t) - 1);
}

int nu_hold_clear(const nu_txn_env *env)
{
    int rc = rm_ok(env, NU_P_HOLD);
    return rc ? rc : flush_one(env, NU_P_ENGINE);
}

int nu_txn_apply(const nu_txn_env *env, const nu_release *rel, const nu_txn_blobs *blobs, nu_txn_result *res)
{
    inst in;
    nu_plan plan;
    mani m;
    metaset meta;
    blobsrc bs;
    src sr;
    sb ij = { 0 };
    rem *rm = NULL;
    size_t nrm = 0;
    char offb[200] = "";
    const char *off = NULL;
    size_t ndel = 0;
    int rc, held = 0;

    memset(res, 0, sizeof(*res));
    memset(&m, 0, sizeof(m));
    memset(&meta, 0, sizeof(meta));
    memset(&plan, 0, sizeof(plan));
    memset(&in, 0, sizeof(in));
    rc = nu_txn_recover(env, res);
    if (rc) return rc;
    memset(res, 0, sizeof(*res));
    rc = hold_state(env, &held);
    if (rc) return rc;
    if (held) return NU_E_HELD;
    rc = inst_load(env, &in);
    if (rc) return rc;
    if (rel->requires_reinstall) { rc = NU_E_BELOW_MIN; goto out; }

    rc = plan_with(env, &in, rel, &plan, &off);
    if (rc) { note(res, off); goto out; }

    rc = removals(env, &in, rel, &rm, &nrm, offb, sizeof(offb), NULL);
    if (rc) { note(res, offb); goto out; }

    m.type = "apply";
    m.from = in.seq;
    m.to = rel->seq;
    m.f = calloc(plan.nchange + in.nf + 1, sizeof(mf));
    if (!m.f) { rc = NU_E_NOMEM; goto out; }
    for (size_t i = 0; i < plan.nchange; i++)
    {
        const nu_file *f = plan.change[i];
        mf *e = &m.f[m.nf];
        int ex = 0;

        e->d = dupstr(f->dest);
        if (!e->d) { rc = NU_E_NOMEM; goto out; }
        m.nf++;
        memcpy(e->n, f->sha256, 32);
        e->has_n = 1;
        e->cls = f->is_config ? 'c' : 'u';
        e->size = f->size;
        e->rf = f;
        rc = fs_hash(env, f->dest, e->o, &ex, &e->osize);
        if (rc) goto out;
        e->has_o = ex;
        if (!ex) res->nnew++;
        rc = read_rights(env, e, res);
        if (rc) goto out;
    }
    for (size_t i = 0; i < nrm; i++)
    {
        mf *e = &m.f[m.nf];

        e->d = rm[i].d;                                     /* the record is lower case; the file is addressed by that name (case-insensitive file system) */
        rm[i].d = NULL;
        m.nf++;
        memcpy(e->o, rm[i].h, 32);
        e->has_o = 1;
        e->has_n = 0;
        e->cls = 'u';
        e->osize = rm[i].sz;
        rc = read_rights(env, e, res);
        if (rc) goto out;
        ndel++;
    }
    res->nremoved = ndel;
    res->nchanged = m.nf;
    if (plan.nkept)
    {
        res->kept = calloc(plan.nkept, sizeof(char *));
        if (!res->kept) { rc = NU_E_NOMEM; goto out; }
        for (size_t i = 0; i < plan.nkept; i++)
        {
            res->kept[i] = dupstr(plan.kept[i]->dest);
            if (!res->kept[i]) { rc = NU_E_NOMEM; goto out; }
            res->nkept = i + 1;
        }
    }
    if (apply_is_noop(&in, rel, m.nf))
    {
        res->noop = 1;
        goto out;
    }
    rc = installed_json(env, rel, &plan, &in, &ij);
    if (rc) goto out;
    {
        uint8_t *cur = NULL;
        size_t cl = 0;
        int r = env->fs->read(env->fs->ctx, NU_P_INSTALLED, &cur, &cl, NU_TXN_MAX_META);
        sb mj = { 0 };
        static const char none[] = "{\"v\":1,\"seq\":0,\"os\":\"\",\"files\":{}}";

        if (r && r != NU_FS_NOENT) { rc = fs2nu(r); goto out; }
        rc = meta_set(&meta, 3, ij.p, ij.n);                                                        /* installed.json */
        if (!rc) rc = r || in.stale ? meta_set(&meta, 1, none, sizeof(none) - 1) : meta_set(&meta, 1, cur, cl);   /* installed.prev.json */
        free(cur);
        if (!rc) rc = mark_take(env, &m);                                                           /* the journal and last.json carry it */
        if (rc) goto out;
        mani_body(&mj, &m, NULL);
        if (mj.oom) rc = NU_E_NOMEM;
        else rc = meta_set(&meta, 0, mj.p, mj.n);                                                   /* last.json */
        free(mj.p);
        if (rc) goto out;
    }
    bs.env = env; bs.blobs = blobs;
    sr.get = src_blob; sr.ctx = &bs;
    rc = run_txn(env, &m, &sr, 1, &meta, res);
out:
    if (rc)
    {
        for (size_t k = 0; k < res->nkept; k++) free(res->kept[k]);
        free(res->kept);
        res->kept = NULL;
        res->nkept = 0;
    }
    rem_free(rm, nrm);
    free(ij.p);
    metaset_free(&meta);
    mani_free(&m);
    nu_plan_free(&plan);
    inst_free(&in);
    return rc;
}

/* ---------------------------------------------------------------- the update program alone */
/* 1 when the refusal says that this engine cannot do what the release asks, which a newer update program may be able to */
int nu_txn_engine_cannot(int rc)
{
    return rc == NU_E_BOOT_CRITICAL || rc == NU_E_DIR_REFUSED || rc == NU_E_REGISTRY_OPS;
}

/* *file is the release's update program when a plan answered such a refusal for this release (so no rule of another kind refuses it), the program on
 * the disk is another one, and the release is newer than the one that program came from. NULL otherwise. The release must be a verified one. */
static int engine_offer(const nu_txn_env *env, const inst *in, const nu_release *rel, int64_t image_seq, const nu_file **file)
{
    nu_plan plan;
    const char *off = NULL;
    rem *rm = NULL;
    size_t nrm = 0;
    char offb[200] = "";
    uint8_t h[32];
    int64_t floor = image_seq;
    int ex = 0, rc, boot, hb;
    size_t i;

    *file = NULL;
    if (rel->requires_reinstall)
        return NU_OK;
    rc = plan_with(env, in, rel, &plan, &off);
    nu_plan_free(&plan);
    boot = nu_txn_engine_cannot(rc);
    if (rc && !boot)
        return rc;
    rc = removals(env, in, rel, &rm, &nrm, offb, sizeof(offb), NULL);
    rem_free(rm, nrm);
    if (rc == NU_E_BOOT_CRITICAL)
        boot = 1;
    else if (rc)
        return rc;
    for (i = 0; i < rel->nfiles && !is_program(rel->files[i].dest); i++)
        ;
    if (!boot || i == rel->nfiles || rel->files[i].is_config || rel->files[i].boot_critical)
        return NU_OK;
    hb = env->is_boot_critical ? env->is_boot_critical(env->boot_ctx, rel->files[i].dest) : 0;
    if (in->present && in->seq > floor)
        floor = in->seq;
    if (in->present && in->eng > floor)
        floor = in->eng;
    if (hb || rel->seq <= floor)
        return NU_OK;
    rc = fs_hash(env, rel->files[i].dest, h, &ex, NULL);
    if (rc)
        return rc;
    if (ex && memcmp(h, rel->files[i].sha256, 32))
        *file = &rel->files[i];
    return NU_OK;
}

int nu_txn_engine_offer(const nu_txn_env *env, const nu_release *rel, int64_t image_seq, const nu_file **file)
{
    inst in;
    int rc = inst_load(env, &in);

    *file = NULL;
    if (!rc)
        rc = engine_offer(env, &in, rel, image_seq, file);
    inst_free(&in);
    return rc;
}

/* the installed record with another update program: the same release number, the same entries, the mark and the program's own entry renewed */
static void engine_record(const inst *in, int64_t seq, int64_t eng, const nu_file *f, sb *b)
{
    sb_puts(b, "{\"v\":"); sb_num(b, NU_TXN_FORMAT); sb_puts(b, ",\"seq\":"); sb_num(b, seq);
    sb_puts(b, ",\"os\":\""); sb_puts(b, in->os); sb_puts(b, "\",\"img\":\""); sb_hex(b, f->sha256);
    sb_puts(b, "\",\"eng\":"); sb_num(b, eng); sb_puts(b, ",\"files\":{");
    for (size_t i = 0; in->present && i < in->nf; i++)
    {
        const irec *r = &in->f[i];
        char c[2] = { r->cls, 0 };

        if (is_program(r->lc))
            continue;
        sb_puts(b, "\""); sb_puts(b, r->lc); sb_puts(b, "\":{\"h\":\""); sb_hex(b, r->h); sb_puts(b, "\",\"c\":\""); sb_puts(b, c);
        sb_puts(b, r->gone ? "\",\"g\":1}," : "\"},");
    }
    sb_puts(b, "\""); sb_puts(b, f->dest); sb_puts(b, "\":{\"h\":\""); sb_hex(b, f->sha256); sb_puts(b, "\",\"c\":\"u\"}}}");
}

int nu_txn_apply_engine(const nu_txn_env *env, const nu_release *rel, int64_t image_seq, const nu_txn_blobs *blobs, nu_txn_result *res)
{
    inst in;
    mani m;
    metaset meta;
    blobsrc bs;
    src sr;
    sb ij = { 0 }, mj = { 0 };
    const nu_file *f = NULL;
    uint8_t *cur = NULL;
    size_t cl = 0;
    mf *e;
    int64_t seq;
    int rc, r, held = 0, ex = 0;
    static const char none[] = "{\"v\":1,\"seq\":0,\"os\":\"\",\"files\":{}}";

    memset(res, 0, sizeof(*res));
    memset(&m, 0, sizeof(m));
    memset(&meta, 0, sizeof(meta));
    rc = nu_txn_recover(env, res);
    if (rc) return rc;
    memset(res, 0, sizeof(*res));
    rc = hold_state(env, &held);
    if (rc) return rc;
    if (held) return NU_E_HELD;
    rc = inst_load(env, &in);
    if (rc) return rc;
    rc = engine_offer(env, &in, rel, image_seq, &f);
    if (!rc && !f) rc = NU_E_NOTHING;
    if (rc) goto out;

    seq = in.present ? in.seq : image_seq;
    m.type = "apply";
    m.from = m.to = seq;
    m.f = calloc(1, sizeof(mf));
    if (!m.f) { rc = NU_E_NOMEM; goto out; }
    e = &m.f[0];
    e->d = dupstr(f->dest);
    if (!e->d) { rc = NU_E_NOMEM; goto out; }
    m.nf = 1;
    memcpy(e->n, f->sha256, 32);
    e->has_n = 1;
    e->cls = 'u';
    e->size = f->size;
    e->rf = f;
    rc = fs_hash(env, f->dest, e->o, &ex, &e->osize);
    if (rc) goto out;
    e->has_o = ex;
    rc = read_rights(env, e, res);
    if (rc) goto out;
    res->nchanged = 1;

    engine_record(&in, seq, rel->seq, f, &ij);
    if (ij.oom) { rc = NU_E_NOMEM; goto out; }
    r = env->fs->read(env->fs->ctx, NU_P_INSTALLED, &cur, &cl, NU_TXN_MAX_META);
    if (r && r != NU_FS_NOENT) { rc = fs2nu(r); goto out; }
    rc = meta_set(&meta, 3, ij.p, ij.n);
    if (!rc) rc = r || in.stale ? meta_set(&meta, 1, none, sizeof(none) - 1) : meta_set(&meta, 1, cur, cl);
    if (!rc) rc = mark_take(env, &m);
    if (rc) goto out;
    mani_body(&mj, &m, NULL);
    if (mj.oom) { rc = NU_E_NOMEM; goto out; }
    rc = meta_set(&meta, 0, mj.p, mj.n);
    if (rc) goto out;
    bs.env = env; bs.blobs = blobs;
    sr.get = src_blob; sr.ctx = &bs;
    rc = run_txn(env, &m, &sr, 1, &meta, res);
out:
    free(cur);
    free(ij.p);
    free(mj.p);
    metaset_free(&meta);
    mani_free(&m);
    inst_free(&in);
    return rc;
}

/* ---------------------------------------------------------------- rollback */
int nu_txn_rollback(const nu_txn_env *env, nu_txn_result *res)
{
    uint8_t *lb = NULL, *pv = NULL, *cur = NULL;
    size_t ll = 0, pl = 0, cl = 0;
    mani last, rev;
    metaset meta;
    src sr;
    sb mj = { 0 };
    static const char none[] = "{\"v\":1,\"seq\":0,\"os\":\"\",\"files\":{}}";
    int rc, r;

    memset(res, 0, sizeof(*res));
    memset(&meta, 0, sizeof(meta));
    memset(&rev, 0, sizeof(rev));
    memset(&last, 0, sizeof(last));
    rc = nu_txn_recover(env, res);
    if (rc) return rc;
    memset(res, 0, sizeof(*res));
    {
        int stale = 0;

        rc = nu_txn_record_stale(env, &stale);
        if (rc) return rc;
        if (stale) return NU_E_STALE_RECORD;            /* the kept files are those of an earlier installation */
    }
    r = env->fs->read(env->fs->ctx, NU_P_LAST, &lb, &ll, NU_TXN_MAX_META);
    if (r == NU_FS_NOENT) return NU_E_NOTHING;
    if (r) return fs2nu(r);
    rc = mani_parse(lb, ll, &last, NULL);
    free(lb);
    if (rc) return NU_E_STORE;
    if (!env->fs->sd_valid || !rights_valid(env, &last)) { mani_free(&last); return NU_E_STORE; }
    /* the update program installed alone is not taken back: that would be the older program again */
    if (!strcmp(last.type, "apply") && last.nf == 1 && is_program(last.f[0].d))
    {
        inst in;

        rc = inst_load(env, &in);
        if (!rc && in.eng)
            rc = NU_E_NOTHING;
        inst_free(&in);
        if (rc) { mani_free(&last); return rc; }
    }
    {
        int here = 0;

        rc = left_here(env, &last, &here);
        if (!rc && !here) rc = NU_E_STALE_RECORD;       /* what it would put back are the files of an earlier installation */
        if (rc) { mani_free(&last); return rc; }
    }
    r = env->fs->read(env->fs->ctx, NU_P_PREV, &pv, &pl, NU_TXN_MAX_META);
    if (r) { mani_free(&last); return r == NU_FS_NOENT ? NU_E_STORE : fs2nu(r); }

    rev.type = "rollback";
    rev.from = last.to;
    rev.to = last.from;
    rev.f = calloc(last.nf ? last.nf : 1, sizeof(mf));
    if (!rev.f) { rc = NU_E_NOMEM; goto out; }
    for (size_t i = 0; i < last.nf; i++)
    {
        const mf *e = &last.f[i];
        mf *f = &rev.f[rev.nf];
        int ex = 0;
        uint64_t sz = 0;
        uint8_t dummy[32];

        f->d = dupstr(e->d);
        if (!f->d) { rc = NU_E_NOMEM; goto out; }
        rev.nf++;
        f->cls = e->cls;
        rc = fs_hash(env, e->d, f->o, &ex, &f->osize);
        if (rc) goto out;
        if (!ex && e->has_o && stays_out(env, e->d))     /* the component was removed after the update: a roll-back does not bring it back */
        {
            free(f->d);
            memset(f, 0, sizeof(*f));
            rev.nf--;
            continue;
        }
        f->has_o = ex;
        f->has_n = e->has_o;
        memcpy(f->n, e->o, 32);
        rc = read_rights(env, f, res);
        if (rc) goto out;
        if (e->so && f->has_n)
        {
            f->sn = dupstr(e->so);                       /* a file the update removed comes back with the rights it had */
            if (!f->sn) { rc = NU_E_NOMEM; goto out; }
        }
        if (f->has_n)
        {
            char p[PATHCAP];
            obj_path(p, f->n, "");
            rc = fs_hash(env, p, dummy, &ex, &sz);
            if (rc) goto out;
            if (!ex) { note(res, e->d); rc = NU_E_STORE; goto out; }
            f->size = sz;
        }
        if (f->has_o == f->has_n && (!f->has_n || !memcmp(f->o, f->n, 32)))
        {
            free(f->d);                                  /* already as it was before the update */
            memset(f, 0, sizeof(*f));
            rev.nf--;
        }
    }
    res->nchanged = rev.nf;
    cur = NULL;
    r = env->fs->read(env->fs->ctx, NU_P_INSTALLED, &cur, &cl, NU_TXN_MAX_META);
    if (r && r != NU_FS_NOENT) { rc = fs2nu(r); goto out; }
    rc = meta_set(&meta, 3, pv, pl);                            /* installed.json := the previous record */
    if (!rc) rc = r ? meta_set(&meta, 1, none, sizeof(none) - 1) : meta_set(&meta, 1, cur, cl);   /* the record being replaced becomes the new previous */
    if (!rc) rc = mark_take(env, &rev);
    if (rc) goto out;
    mani_body(&mj, &rev, NULL);
    if (mj.oom) { rc = NU_E_NOMEM; goto out; }
    rc = meta_set(&meta, 0, mj.p, mj.n);                        /* last.json := what undoes this */
    if (rc) goto out;
    sr.get = src_store; sr.ctx = (void *)env;
    rc = run_txn(env, &rev, &sr, 1, &meta, res);
out:
    free(mj.p);
    free(cur);
    free(pv);
    metaset_free(&meta);
    mani_free(&last);
    mani_free(&rev);
    return rc;
}

/* ---------------------------------------------------------------- verify and repair */
static int list_add(char ***l, size_t *n, const char *s)
{
    char **nl = realloc(*l, (*n + 1) * sizeof(char *));
    if (!nl) return NU_E_NOMEM;
    *l = nl;
    (*l)[*n] = dupstr(s);
    if (!(*l)[*n]) return NU_E_NOMEM;
    (*n)++;
    return NU_OK;
}

void nu_txn_report_free(nu_txn_report *rep)
{
    for (size_t i = 0; i < rep->nbad; i++) free(rep->bad[i]);
    for (size_t i = 0; i < rep->ncc; i++) free(rep->config_changed[i]);
    for (size_t i = 0; i < rep->nk; i++) free(rep->kept[i]);
    free(rep->kept);
    free(rep->bad);
    free(rep->config_changed);
    memset(rep, 0, sizeof(*rep));
}

int nu_txn_verify(const nu_txn_env *env, nu_txn_report *rep)
{
    inst in;
    int rc;

    memset(rep, 0, sizeof(*rep));
    rc = inst_load(env, &in);
    if (rc) return rc;
    if (in.stale) { inst_free(&in); return NU_E_STALE_RECORD; }
    if (!in.present) { inst_free(&in); return NU_E_NOTHING; }
    rep->seq = in.seq;
    rep->only_program = in.eng && in.nf == 1 && is_program(in.f[0].lc);
    for (size_t i = 0; i < in.nf; i++)
    {
        const irec *r = &in.f[i];
        uint8_t h[32];
        int ex = 0;

        if (r->gone)                /* in no release: nothing to compare it with */
            continue;
        rc = fs_hash(env, r->lc, h, &ex, NULL);
        if (rc) break;
        if (!ex && stays_out(env, r->lc))
            continue;                                   /* not missing: its component is not installed */
        rep->nfiles++;
        /* a driver of this system that is not a release's: named, not "damaged" while it is there. No vendor replaces a file of the built-in list:
         * one that is not the release's stays a failure. */
        if (r->cls == 'k' && !nu_dest_is_boot_critical_builtin(r->lc))
        {
            if (ex) { rep->nkept++; rc = list_add(&rep->kept, &rep->nk, r->lc); }
            else { rep->nmissing++; rc = list_add(&rep->bad, &rep->nbad, r->lc); }
            if (rc) break;
            continue;
        }
        if (ex && !memcmp(h, r->h, 32)) { rep->nok++; continue; }
        if (r->cls == 'c')
        {
            if (ex) { rep->nconfig_changed++; rc = list_add(&rep->config_changed, &rep->ncc, r->lc); }
            else { rep->nmissing++; rc = list_add(&rep->bad, &rep->nbad, r->lc); }
            if (rc) break;
            continue;
        }
        if (ex) rep->nchanged++; else rep->nmissing++;
        rc = list_add(&rep->bad, &rep->nbad, r->lc);
        if (rc) break;
    }
    inst_free(&in);
    if (rc) nu_txn_report_free(rep);
    return rc;
}

int nu_txn_repair(const nu_txn_env *env, const nu_release *rel, const nu_txn_blobs *blobs, nu_txn_result *res)
{
    inst in;
    mani m;
    metaset meta;
    blobsrc bs;
    src sr;
    sb mj = { 0 };
    int rc;

    memset(res, 0, sizeof(*res));
    memset(&m, 0, sizeof(m));
    memset(&meta, 0, sizeof(meta));
    rc = nu_txn_recover(env, res);
    if (rc) return rc;
    memset(res, 0, sizeof(*res));
    rc = inst_load(env, &in);
    if (rc) return rc;
    if (in.stale) { inst_free(&in); return NU_E_STALE_RECORD; }
    if (!in.present) { inst_free(&in); return NU_E_NOTHING; }
    if (in.seq != rel->seq) { inst_free(&in); return NU_E_SEQ_MISMATCH; }
    if (rel->nregops) { inst_free(&in); return NU_E_REGISTRY_OPS; }
    m.type = "repair";
    m.from = m.to = rel->seq;
    m.f = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(mf));
    if (!m.f) { rc = NU_E_NOMEM; goto out; }
    for (size_t i = 0; i < rel->nfiles; i++)
    {
        const nu_file *f = &rel->files[i];
        const irec *r = inst_find(&in, f->dest);
        const irec *newer = engine_newer(&in, rel);
        mf *e = &m.f[m.nf];
        uint8_t h[32];
        int ex = 0;
        uint64_t sz = 0;

        if (newer && is_program(f->dest))
        {
            rc = fs_hash(env, f->dest, h, &ex, NULL);
            if (rc) goto out;
            if (ex && !memcmp(h, newer->h, 32)) continue;   /* newer than the release's: not put back */
        }
        if (f->is_config)
        {
            rc = fs_hash(env, f->dest, h, &ex, NULL);
            if (rc) goto out;
            if (ex) continue;                           /* a config file that exists is the user's, edited or not */
        }
        else
        {
            rc = fs_hash(env, f->dest, h, &ex, &sz);
            if (rc) goto out;
            if (ex && !memcmp(h, f->sha256, 32)) continue;
            /* a driver that was left as it is is never written, whatever the lists say today */
            if (ex && r && r->cls == 'k' && !nu_dest_is_boot_critical_builtin(f->dest)) continue;
        }
        if (!ex && !f->boot_critical && stays_out(env, f->dest))
            continue;                                   /* its component is not installed: repair does not add it */
        {
            int boot = nu_dest_is_boot_critical_builtin(f->dest) || f->boot_critical;
            if (!boot && env->is_boot_critical) boot = env->is_boot_critical(env->boot_ctx, f->dest);
            if (boot == 1 && (!r || (ex && !memcmp(h, r->h, 32))))
                continue;                               /* left out of the installation, or what the record says: the variant setup installed */
            if (boot == 1)                              /* a damaged boot file is not repaired here; the others are */
            {
                if (!res->nunrepairable++) note(res, f->dest);
                continue;
            }
        }
        if (!r || memcmp(r->h, f->sha256, 32))
        {
            note(res, f->dest);
            rc = NU_E_HASH_MISMATCH;                    /* the record and the release do not agree: not the release that is installed */
            goto out;
        }
        {
            int boot = nu_dest_is_boot_critical_builtin(f->dest) || f->boot_critical;
            if (!boot && env->is_boot_critical) boot = env->is_boot_critical(env->boot_ctx, f->dest);
            if (boot == 2) { note(res, f->dest); rc = NU_E_BOOT_LIST; goto out; }
        }
        e->d = dupstr(f->dest);
        if (!e->d) { rc = NU_E_NOMEM; goto out; }
        m.nf++;
        memcpy(e->n, f->sha256, 32);
        e->has_n = 1;
        memcpy(e->o, h, 32);
        e->has_o = ex;
        e->osize = sz;
        e->size = f->size;
        e->cls = f->is_config ? 'c' : 'u';
        e->rf = f;
        rc = read_rights(env, e, res);
        if (rc) goto out;
    }
    res->nrepaired = m.nf;
    res->nchanged = m.nf;
    if (!m.nf) { res->noop = 1; goto out; }
    rc = mark_take(env, &m);
    if (rc) goto out;
    mani_body(&mj, &m, NULL);
    if (mj.oom) { rc = NU_E_NOMEM; goto out; }
    rc = meta_set(&meta, 2, mj.p, mj.n);                        /* repaired.json: where the damaged bytes went */
    if (rc) goto out;
    bs.env = env; bs.blobs = blobs;
    sr.get = src_blob; sr.ctx = &bs;
    rc = run_txn(env, &m, &sr, 1, &meta, res);
out:
    free(mj.p);
    metaset_free(&meta);
    mani_free(&m);
    inst_free(&in);
    return rc;
}
