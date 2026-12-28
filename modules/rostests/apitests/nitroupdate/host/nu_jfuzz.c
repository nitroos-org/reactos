/*
 * PROJECT:     NitroOS update engine (transaction core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host fuzzer for the journal reader and the boot-time peek (build with host/build.sh TREE OUT san).
 *              nu_jfuzz SECONDS SEED
 *              The seeds are the journals that real interrupted updates, rollbacks and repairs leave behind (every cut of a run), each with the machine
 *              that left it. A journal is mutated at the byte level (the hash chain then fails: the damaged-journal path) and at the record level with the
 *              chain made valid again (a journal that parses and is hostile: bodies mutated, records dropped, duplicated, reordered, garbage appended).
 *              For every input: the boot-time peek changes nothing, and the full recovery returns (under AddressSanitizer and UndefinedBehaviorSanitizer
 *              any finding aborts the run). Byte-level mutations that leave the chain broken must also leave every file outside the engine directory alone.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
static unsigned n_checks, n_fail;
static void nut_report(int ok, const char *fmt, ...)
{
    va_list ap;
    n_checks++;
    if (!ok)
    {
        n_fail++;
        printf("FAIL: ");
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
    }
}
#define NUT_CHECK(cond, ...) nut_report(!!(cond), __VA_ARGS__)
#include "../nu_txn_tests.h"

static uint64_t rs;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 11); }

typedef struct seedw { world w; uint8_t *j; size_t jl; } seedw;
static seedw *seeds;
static size_t nseeds, capseeds;

static void keep_seed(const world *w)
{
    uint8_t *j = NULL;
    size_t jl = 0;

    if (w->iface.read((void *)w->iface.ctx, NU_P_JOURNAL, &j, &jl, 1u << 24) || !jl)
        return;
    if (nseeds == capseeds)
    {
        capseeds = capseeds ? capseeds * 2 : 64;
        seeds = realloc(seeds, capseeds * sizeof(*seeds));
    }
    w_clone(&seeds[nseeds].w, w);
    seeds[nseeds].j = j;
    seeds[nseeds].jl = jl;
    nseeds++;
}

static void collect(void)
{
    world s1, s2, a;
    trel r1, r2;
    nu_txn_blobs b;
    nu_txn_result res;
    unsigned n;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&a, &s1); a.fs.ops = 0;
    nu_txn_apply(&a.env, &r2.rel, &b, &res); nu_txn_result_free(&res);
    n = a.fs.ops;
    w_free(&a);
    for (unsigned k = 1; k <= n + 1; k++)
    {
        w_clone(&a, &s1); a.fs.ops = 0; a.fs.crash_at = k;
        nu_txn_apply(&a.env, &r2.rel, &b, &res); nu_txn_result_free(&res);
        nufs_reboot(&a.fs, FF_KEPT);
        keep_seed(&a);
        w_free(&a);
    }
    w_clone(&s2, &s1);
    nu_txn_apply(&s2.env, &r2.rel, &b, &res); nu_txn_result_free(&res);
    nufs_reboot(&s2.fs, FF_KEPT);
    w_clone(&a, &s2); a.fs.ops = 0;
    nu_txn_rollback(&a.env, &res); nu_txn_result_free(&res);
    n = a.fs.ops;
    w_free(&a);
    for (unsigned k = 1; k <= n + 1; k++)
    {
        w_clone(&a, &s2); a.fs.ops = 0; a.fs.crash_at = k;
        nu_txn_rollback(&a.env, &res); nu_txn_result_free(&res);
        nufs_reboot(&a.fs, FF_KEPT);
        keep_seed(&a);
        w_free(&a);
    }
    w_free(&s2);
    w_free(&s1);
    trel_free(&r1);
    trel_free(&r2);
}

/* records of a journal: the body of each line */
typedef struct recs { char **b; size_t n; } recs;

static void recs_parse(const uint8_t *j, size_t jl, recs *r)
{
    size_t pos = 0;

    r->b = NULL; r->n = 0;
    while (pos < jl)
    {
        const uint8_t *nl = memchr(j + pos, '\n', jl - pos);
        size_t ll, bl;
        const uint8_t *tab = NULL;

        if (!nl) break;
        ll = (size_t)(nl - (j + pos));
        while (ll && j[pos + ll - 1] == ' ') ll--;
        for (size_t i = ll; i > 0; i--) if (j[pos + i - 1] == '\t') { tab = j + pos + i - 1; break; }
        if (!tab) break;
        bl = (size_t)(tab - (j + pos));
        r->b = realloc(r->b, (r->n + 1) * sizeof(char *));
        r->b[r->n] = malloc(bl + 1);
        memcpy(r->b[r->n], j + pos, bl);
        r->b[r->n][bl] = 0;
        r->n++;
        pos = (size_t)(nl - j) + 1;
    }
}

static void recs_free(recs *r) { for (size_t i = 0; i < r->n; i++) free(r->b[i]); free(r->b); }

/* the journal file of these bodies with a valid hash chain, every record padded to 4096 bytes as the engine writes it */
static uint8_t *seal(char **bodies, const size_t *blen, size_t n, size_t *out_len)
{
    size_t cap = 1 << 16, len = 0;
    uint8_t *o = malloc(cap);
    char prev[65], hx[65];

    memset(prev, '0', 64); prev[64] = 0;
    for (size_t i = 0; i < n; i++)
    {
        nu_sha256 c;
        uint8_t h[32];
        size_t need = blen[i] + 1 + 64 + 1 + 4096;

        nu_sha256_init(&c); nu_sha256_update(&c, prev, 64); nu_sha256_update(&c, bodies[i], blen[i]); nu_sha256_final(&c, h);
        nu_hex(h, 32, hx);
        if (len + need > cap) { while (len + need > cap) cap *= 2; o = realloc(o, cap); }
        memcpy(o + len, bodies[i], blen[i]); len += blen[i];
        o[len++] = '\t';
        memcpy(o + len, hx, 64); len += 64;
        {
            size_t used = (len + 1) % 4096, pad = used ? 4096 - used : 0;
            memset(o + len, ' ', pad); len += pad;
        }
        o[len++] = '\n';
        memcpy(prev, hx, 65);
    }
    *out_len = len;
    return o;
}

static const char *const interesting[] =
{
    "0", "-1", "9223372036854775807", "\"", "\\", "\\u0000", "[[[[[[[[[[[[[[[[[[", "{\"a\":", "null", "true", "1e999", "../", "..\\", "C:", "/", "//",
    "\"files\":[", "{}", "[]", "\"k\":\"ARMED\"", "\"k\":\"COMMIT\"", "\"k\":\"RBSTART\"", "\"k\":\"FILESDONE\"", "system32/ntoskrnl.exe", "system32/nitro/journal", "%", "\xff", "\xc0\x80",
};

static size_t mutate(uint8_t *b, size_t n, size_t cap)
{
    int rounds = 1 + rnd() % 4;
    while (rounds--)
    {
        size_t pos = n ? rnd() % n : 0;
        switch (rnd() % 7)
        {
            case 0: if (n) b[pos] ^= 1 << (rnd() % 8); break;
            case 1: if (n) b[pos] = (uint8_t)rnd(); break;
            case 2: if (n > 1) { size_t l = 1 + rnd() % (n - pos > 64 ? 64 : n - pos); memmove(b + pos, b + pos + l, n - pos - l); n -= l; } break;
            case 3: { const char *s = interesting[rnd() % (sizeof(interesting) / sizeof(interesting[0]))]; size_t l = strlen(s);
                      if (n + l < cap) { memmove(b + pos + l, b + pos, n - pos); memcpy(b + pos, s, l); n += l; } } break;
            case 4: if (n > 4 && n + 32 < cap) { size_t l = 1 + rnd() % 32; if (pos + l > n) l = n - pos; memmove(b + pos + l, b + pos, n - pos); n += l; } break;
            case 5: if (n) n = pos + 1 > n ? n : pos + (rnd() % (n - pos)); break;
            case 6: if (n) b[pos] = "\"{}[],:\\0 -"[rnd() % 11]; break;
        }
    }
    return n;
}

static unsigned hist[8];

static void one(unsigned long long it)
{
    seedw *sd = &seeds[rnd() % nseeds];
    world w;
    recs r;
    uint8_t *file;
    size_t flen;
    int mode = (int)(rnd() % 6), chain_valid = 1;
    uint64_t before, after, outside_before, outside_after;
    int needed = -1, rc;
    nu_txn_result res;

    (void)it;
    recs_parse(sd->j, sd->jl, &r);
    if (mode == 0 || !r.n)
    {
        /* raw bytes: the chain breaks */
        size_t cap = sd->jl + 4096;
        uint8_t *b = malloc(cap);
        memcpy(b, sd->j, sd->jl);
        flen = mutate(b, sd->jl, cap);
        file = b;
        chain_valid = 0;
        if (flen == sd->jl && !memcmp(b, sd->j, flen)) chain_valid = 1;
    }
    else
    {
        char **bodies = malloc((r.n + 3) * sizeof(char *));
        size_t *bl = malloc((r.n + 3) * sizeof(size_t)), n = r.n;

        for (size_t i = 0; i < n; i++) { bodies[i] = strdup(r.b[i]); bl[i] = strlen(bodies[i]); }
        switch (mode)
        {
            case 1:     /* mutate the body of one record */
            case 2:
            {
                size_t i = rnd() % n, cap = bl[i] + 512;
                bodies[i] = realloc(bodies[i], cap);
                bl[i] = mutate((uint8_t *)bodies[i], bl[i], cap);
                break;
            }
            case 3:     /* drop a record */
            {
                size_t i = rnd() % n;
                free(bodies[i]);
                memmove(bodies + i, bodies + i + 1, (n - i - 1) * sizeof(char *));
                memmove(bl + i, bl + i + 1, (n - i - 1) * sizeof(size_t));
                n--;
                break;
            }
            case 4:     /* duplicate or swap */
            {
                size_t i = rnd() % n, j = rnd() % n;
                if (rnd() & 1) { char *t = bodies[i]; size_t tl = bl[i]; bodies[i] = bodies[j]; bl[i] = bl[j]; bodies[j] = t; bl[j] = tl; }
                else { bodies[n] = strdup(bodies[i]); bl[n] = bl[i]; n++; }
                break;
            }
            case 5:     /* a record of another journal, or garbage, on the end */
            {
                seedw *o = &seeds[rnd() % nseeds];
                recs ro;
                recs_parse(o->j, o->jl, &ro);
                if (ro.n && (rnd() & 1)) { bodies[n] = strdup(ro.b[rnd() % ro.n]); bl[n] = strlen(bodies[n]); }
                else { bodies[n] = strdup("{\"k\":\"ARMED\",\"x\":[1,2"); bl[n] = strlen(bodies[n]); }
                n++;
                recs_free(&ro);
                break;
            }
        }
        file = seal(bodies, bl, n, &flen);
        for (size_t i = 0; i < n; i++) free(bodies[i]);
        free(bodies); free(bl);
    }
    recs_free(&r);
    w_clone(&w, &sd->w);
    w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
    nufs_put(&w.fs, NU_P_JOURNAL, file, flen);
    free(file);

    before = ns_digest(&w.fs);
    w.fs.mutations = 0;
    rc = nu_txn_boot_pending(&w.env, &needed);
    after = ns_digest(&w.fs);
    NUT_CHECK(before == after && !w.fs.mutations, "the peek changed something (mode %d)\n", mode);
    hist[rc == NU_OK ? (needed ? 1 : 0) : 2]++;
    {
        /* every file that is not in the engine directory */
        outside_before = 0;
        for (size_t i = 0; i < w.fs.live.n; i++)
            if (strncmp(w.fs.live.e[i].key, "system32/nitro", 14))
            {
                const ff_ino *in = w.fs.pool[w.fs.live.e[i].ino];
                for (const char *k = w.fs.live.e[i].key; *k; k++) outside_before = (outside_before ^ (uint8_t)*k) * 1099511628211ull;
                for (size_t j = 0; in && j < in->len; j++) outside_before = (outside_before ^ in->data[j]) * 1099511628211ull;
            }
    }
    memset(&res, 0, sizeof(res));
    rc = nu_txn_recover(&w.env, &res);
    nu_txn_result_free(&res);
    if (!chain_valid && (rc == NU_E_JOURNAL))
    {
        outside_after = 0;
        for (size_t i = 0; i < w.fs.live.n; i++)
            if (strncmp(w.fs.live.e[i].key, "system32/nitro", 14))
            {
                const ff_ino *in = w.fs.pool[w.fs.live.e[i].ino];
                for (const char *k = w.fs.live.e[i].key; *k; k++) outside_after = (outside_after ^ (uint8_t)*k) * 1099511628211ull;
                for (size_t j = 0; in && j < in->len; j++) outside_after = (outside_after ^ in->data[j]) * 1099511628211ull;
            }
        NUT_CHECK(outside_before == outside_after, "a refused damaged journal changed a file outside the engine directory\n");
    }
    memset(&res, 0, sizeof(res));
    nu_txn_recover(&w.env, &res);               /* and again: whatever the first run left, the second must cope */
    nu_txn_result_free(&res);
    w_free(&w);
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 10;
    unsigned long long iters = 0;
    time_t end;

    rs = (argc > 2 ? strtoull(argv[2], NULL, 10) : 1) * 2654435761u + 88172645463325252ull;
    collect();
    printf("nu_jfuzz: %zu seed journals\n", nseeds);
    if (!nseeds) return 2;
    end = time(NULL) + secs;
    while (time(NULL) < end)
        for (int k = 0; k < 200; k++, iters++)
            one(iters);
    for (size_t i = 0; i < nseeds; i++) { w_free(&seeds[i].w); free(seeds[i].j); }
    free(seeds);
    printf("nu_jfuzz: %llu journals (peek: no work %u, work %u, refused %u), %u checks, %u failures, no sanitizer finding\n", iters, hist[0], hist[1], hist[2], n_checks, n_fail);
    return n_fail != 0;
}
