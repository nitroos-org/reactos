/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HTTP(S) transport with an ordered mirror list (wininet): bounded sizes, bounded time, no redirects,
 *              fail-over between mirrors, blob download into the cache
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <wininet.h>
#include "nu_win.h"

#define NU_MAX_MIRRORS 16

struct nu_net
{
    HINTERNET h;
    size_t    n;
    char     *base[NU_MAX_MIRRORS];     /* NULL: refused by policy; otherwise ends with '/' */
    int       allow_http;
    DWORD     timeout_ms;
    const nu_rootcache *rootcache;      /* the persisted root chain (a cache, see nu_core.h); not owned */
    nu_rootcache chain;                 /* what the last verified walk read below root/ */
    int       chain_used_cache;         /* ... and the walk could not do without the persisted chain */
};

static int open_session(nu_net *n, DWORD type, const char *proxy, DWORD t)
{
    n->h = InternetOpenA("NitroOS-update/1", type, proxy, NULL, 0);
    if (!n->h)
        return 0;
    InternetSetOptionA(n->h, INTERNET_OPTION_CONNECT_TIMEOUT, &t, sizeof(t));
    InternetSetOptionA(n->h, INTERNET_OPTION_RECEIVE_TIMEOUT, &t, sizeof(t));
    InternetSetOptionA(n->h, INTERNET_OPTION_SEND_TIMEOUT, &t, sizeof(t));
    return 1;
}

nu_net *nu_net_new(const char *const *mirrors, size_t nmirrors, int allow_http, DWORD timeout_ms)
{
    nu_net *n = calloc(1, sizeof(*n));
    DWORD t = timeout_ms;

    if (!n)
        return NULL;
    n->allow_http = allow_http;
    n->timeout_ms = timeout_ms;
    for (size_t i = 0; i < nmirrors && i < NU_MAX_MIRRORS; i++)
    {
        size_t l = strlen(mirrors[i]);
        if (nu_url_check(mirrors[i], allow_http) != NU_OK)
        {
            n->base[n->n++] = NULL;
            continue;
        }
        n->base[n->n] = malloc(l + 2);
        if (!n->base[n->n])
        {
            nu_net_free(n);
            return NULL;
        }
        memcpy(n->base[n->n], mirrors[i], l);
        if (mirrors[i][l - 1] != '/')
            n->base[n->n][l++] = '/';
        n->base[n->n][l] = 0;
        n->n++;
    }
    if (!open_session(n, INTERNET_OPEN_TYPE_PRECONFIG, NULL, t))
    {
        nu_net_free(n);
        return NULL;
    }
    return n;
}

#ifdef NU_TEST_HOOKS
/* a test run names its own proxy; the installed program uses the one of the account */
int nu_net_test_proxy(nu_net *n, const char *proxy)
{
    InternetCloseHandle(n->h);
    return open_session(n, INTERNET_OPEN_TYPE_PROXY, proxy, n->timeout_ms);
}
#endif

void nu_net_free(nu_net *n)
{
    if (!n)
        return;
    nu_rootcache_free(&n->chain);
    if (n->h)
        InternetCloseHandle(n->h);
    for (size_t i = 0; i < n->n; i++)
        free(n->base[i]);
    free(n);
}

typedef struct sink
{
    uint8_t  *buf;          /* memory target, or */
    size_t    len, cap;
    nu_fs    *fs;           /* file target: the part file of the cache, appended to through the backend */
    const char *part;
    uint8_t  *wbuf;         /* what is written to the part file in large pieces */
    size_t    wlen;
    int       werr;
    nu_sha256 sha;
    uint64_t  total, limit;
    int       hashing;
} sink;

#define SINK_WBUF (1u << 20)

static int sink_flush(sink *s)
{
    int r = 0;

    if (s->wlen)
        r = s->fs->append(s->fs->ctx, s->part, s->wbuf, s->wlen);
    s->wlen = 0;
    if (r)
        s->werr = 1;
    return r;
}

static int sink_put(sink *s, const uint8_t *d, DWORD n)
{
    s->total += n;
    if (s->total > s->limit)
        return NU_E_TOO_BIG;
    if (s->hashing)
        nu_sha256_update(&s->sha, d, n);
    if (s->fs)
    {
        while (n)
        {
            size_t take = SINK_WBUF - s->wlen < n ? SINK_WBUF - s->wlen : n;

            memcpy(s->wbuf + s->wlen, d, take);
            s->wlen += take;
            d += take;
            n -= (DWORD)take;
            if (s->wlen == SINK_WBUF && sink_flush(s))
                return NU_E_MISSING;
        }
    }
    else
    {
        if (s->len + n > s->cap)
        {
            size_t nc = s->cap ? s->cap * 2 : 65536;
            uint8_t *nb;
            while (nc < s->len + n)
                nc *= 2;
            if (nc > s->limit && s->len + n <= s->limit)
                nc = (size_t)s->limit;
            nb = realloc(s->buf, nc);
            if (!nb)
                return NU_E_NOMEM;
            s->buf = nb;
            s->cap = nc;
        }
        memcpy(s->buf + s->len, d, n);
        s->len += n;
    }
    return NU_OK;
}

/* Whether the status of an https request is the mirror's own. Through a proxy, wininet first asks for a tunnel in plain text and, when the answer is
 * not 200, gives that answer's status as the status of the request: nothing was verified then. Only a connection that has TLS was answered by the mirror. */
static int answered_by_server(HINTERNET r, const char *url)
{
    DWORD flags = 0, l = sizeof(flags);

    if (_strnicmp(url, "https:", 6))
        return 1;                       /* plain http is only used by test roots */
    if (!InternetQueryOptionA(r, INTERNET_OPTION_REQUEST_FLAGS, &flags, &l))
        return 0;
    if (!(flags & INTERNET_REQFLAG_VIA_PROXY))
        return 1;                       /* a direct request: it is not sent before TLS is set up */
    flags = 0;
    l = sizeof(flags);
    return InternetQueryOptionA(r, INTERNET_OPTION_SECURITY_FLAGS, &flags, &l) && (flags & SECURITY_FLAG_SECURE);
}

/* one GET, redirects are not followed; deadline_ms is for the whole transfer */
static int http_get(nu_net *n, const char *url0, DWORD deadline_ms, sink *s, int *transport_failed)
{
    char url[1200];
    DWORD start = GetTickCount();

    *transport_failed = 0;
    if (strlen(url0) >= sizeof(url))
    {
        *transport_failed = 1;
        return NU_E_MISSING;
    }
    strcpy(url, url0);
    for (;;)
    {
        HINTERNET r;
        DWORD status = 0, sl = sizeof(status), flags;
        uint8_t chunk[16384];
        int rc = NU_OK;

        flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_AUTO_REDIRECT |
                INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_AUTH;
        r = InternetOpenUrlA(n->h, url, NULL, 0, flags, 0);
        if (!r)
        {
            *transport_failed = 1;
            return NU_E_MISSING;
        }
        if (!HttpQueryInfoA(r, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &sl, NULL))
            status = 0;
        if (status >= 300 && status < 400)
        {
            /* no redirects are followed: a mirror that redirects has failed, the next one is tried */
            InternetCloseHandle(r);
            *transport_failed = 1;
            return NU_E_MISSING;
        }
        if (status == 404 || status == 410)
        {
            if (!answered_by_server(r, url))
                *transport_failed = 1;
            InternetCloseHandle(r);
            return NU_E_MISSING;
        }
        if (status != 200)
        {
            InternetCloseHandle(r);
            *transport_failed = 1;
            return NU_E_MISSING;
        }
        {
            DWORD cl = 0, cll = sizeof(cl);
            if (HttpQueryInfoA(r, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &cl, &cll, NULL) && cl > s->limit)
            {
                InternetCloseHandle(r);
                return NU_E_TOO_BIG;
            }
        }
        for (;;)
        {
            DWORD got = 0;
            if (GetTickCount() - start > deadline_ms)
            {
                rc = NU_E_MISSING;
                *transport_failed = 1;
                break;
            }
            if (!InternetReadFile(r, chunk, sizeof(chunk), &got))
            {
                rc = NU_E_MISSING;
                *transport_failed = 1;
                break;
            }
            if (!got)
                break;
            rc = sink_put(s, chunk, got);
            if (rc)
                break;
        }
        InternetCloseHandle(r);
        return rc;
    }
}

static int join_url(const nu_net *n, size_t mirror, const char *rel, char *out, size_t cap)
{
    if (mirror >= n->n || !n->base[mirror] || strlen(n->base[mirror]) + strlen(rel) + 1 > cap)
        return 0;
    strcpy(out, n->base[mirror]);
    strcat(out, rel);
    return 1;
}

int nu_net_fetch_from(nu_net *n, size_t mirror, const char *rel, size_t maxlen, uint8_t **data, size_t *len, int *transport_failed)
{
    char url[1200];
    sink s;
    int rc;

    *transport_failed = 0;
    memset(&s, 0, sizeof(s));
    s.limit = maxlen;
    if (!join_url(n, mirror, rel, url, sizeof(url)))
    {
        *transport_failed = 1;
        return NU_E_UNREACHABLE;
    }
    rc = http_get(n, url, 60000 + n->timeout_ms, &s, transport_failed);
    if (rc)
    {
        free(s.buf);
        /* only a plain "not there" answer is NU_E_MISSING: the root chain walk ends on it, so a failed transfer must not look like one */
        return *transport_failed ? NU_E_UNREACHABLE : rc;
    }
    if (!s.buf)
        s.buf = malloc(1);
    *data = s.buf;
    *len = s.len;
    return NU_OK;
}

typedef struct single { nu_net *n; size_t mirror; } single;

static int fetch_single(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len)
{
    single *s = ctx;
    int tf;
    return nu_net_fetch_from(s->n, s->mirror, rel, maxlen, data, len, &tf);
}

static void logf_(char *log, size_t cap, size_t mirror, const char *what)
{
    size_t l;
    if (!log || !cap)
        return;
    l = strlen(log);
    if (l + 40 + strlen(what) >= cap)
        return;
    log += l;
    strcpy(log, "mirror ");
    log[7] = (char)('0' + (mirror % 10));
    strcpy(log + 8, ": ");
    strcat(log, what);
    strcat(log, "\n");
}

void nu_net_set_rootcache(nu_net *n, const nu_rootcache *c) { n->rootcache = c; }
const nu_rootcache *nu_net_rootchain(const nu_net *n, int *used_cache)
{
    if (used_cache) *used_cache = n->chain_used_cache;
    return &n->chain;
}

int nu_net_check(nu_net *n, const uint8_t *pinned_root, size_t pinned_len, const nu_state *st, const char *channel, int64_t now,
                 nu_verified *out, size_t *used_mirror, char *log, size_t logcap)
{
    int first = NU_E_MISSING;
    int64_t need = 0;

    if (log && logcap)
        log[0] = 0;
    nu_rootcache_free(&n->chain);
    n->chain_used_cache = 0;
    for (size_t i = 0; i < n->n; i++)
    {
        single s = { n, i };
        nu_source src = { fetch_single, &s };
        nu_chainsrc cs;
        int rc;

        if (!n->base[i])
        {
            logf_(log, logcap, i, "refused by the transport policy");
            if (first == NU_E_MISSING)
                first = NU_E_UNREACHABLE;       /* nobody was asked: that is not "there is no such file" */
            continue;
        }
        nu_chainsrc_init(&cs, &src, n->rootcache);
        rc = nu_verify_metadata(&cs.pub, pinned_root, pinned_len, st, channel, now, out);
        if (rc && cs.used)
        {
            /* the persisted chain was needed and the walk failed: the file is not trusted, the walk is made again on what the mirror has alone */
            int first_rc = rc;

            nu_verified_free(out);
            nu_chainsrc_free(&cs);
            nu_chainsrc_init(&cs, &src, NULL);
            logf_(log, logcap, i, "the walk that used the persisted root chain failed (the answer follows): it is made again without it");
            logf_(log, logcap, i, nu_code_name(first_rc));
            rc = nu_verify_metadata(&cs.pub, pinned_root, pinned_len, st, channel, now, out);
            cs.used = 0;
        }
        if (rc == NU_OK)
        {
            if (used_mirror)
                *used_mirror = i;
            n->chain = cs.rec;                              /* moved: cs no longer owns it */
            memset(&cs.rec, 0, sizeof(cs.rec));
            n->chain_used_cache = cs.used;
            logf_(log, logcap, i, cs.used ? "metadata verified (the persisted root chain was used)" : "metadata verified");
            nu_chainsrc_free(&cs);
            return NU_OK;
        }
        nu_chainsrc_free(&cs);
        if (out->need_base > need)
            need = out->need_base;
        logf_(log, logcap, i, nu_code_name(rc));
        /* a mirror whose answer did not verify says more than one that did not answer */
        if (rc != NU_E_MISSING && (first == NU_E_MISSING || (first == NU_E_UNREACHABLE && rc != NU_E_UNREACHABLE)))
            first = rc;
    }
    out->need_base = need;
    return first;
}

/* ---- blobs into the cache ---- */
int nu_cache_fetch_blob(nu_net *n, const nu_file *f, nu_fs *fs, const char *cache_rel, char *log, size_t logcap)
{
    char final[360], part[360], blobs[300], hex[65], rel[160];
    int last = NU_E_MISSING, rc0;

    rc0 = nu_cache_prepare(fs, cache_rel);
    if (rc0)
        return rc0;
    if (!nu_cache_path(final, sizeof(final), cache_rel, "blobs", f, NULL) || !nu_cache_path(part, sizeof(part), cache_rel, "blobs", f, ".part") ||
        !nu_cache_path(blobs, sizeof(blobs), cache_rel, "blobs", NULL, NULL))
        return NU_E_MISSING;
    if (nu_cache_verify_blob(f, fs, cache_rel) == NU_OK)
        return NU_OK;
    nu_hex(f->blob_sha256, 32, hex);
    strcpy(rel, "blobs/sha256/");
    memcpy(rel + 13, hex, 2);
    rel[15] = '/';
    strcpy(rel + 16, hex);

    for (size_t i = 0; i < n->n; i++)
    {
        char url[1200];
        sink s;
        int rc, tf, r;
        uint8_t digest[32];
        DWORD deadline;

        if (!join_url(n, i, rel, url, sizeof(url)))
        {
            logf_(log, logcap, i, "refused by the transport policy");
            continue;
        }
        r = fs->remove(fs->ctx, part);                  /* what an earlier try left (the directory is administrators' only) */
        if (r && r != NU_FS_NOENT)
            return NU_E_FS;
        if (fs->write_new(fs->ctx, part, (const uint8_t *)"", 0))   /* an exclusive create: nothing is written into a file that was already there */
            return NU_E_FS;
        memset(&s, 0, sizeof(s));
        s.limit = f->blob_size;
        s.hashing = 1;
        s.fs = fs;
        s.part = part;
        s.wbuf = malloc(SINK_WBUF);
        if (!s.wbuf)
        {
            fs->remove(fs->ctx, part);
            return NU_E_NOMEM;
        }
        nu_sha256_init(&s.sha);
        deadline = 60000 + n->timeout_ms + (DWORD)(f->blob_size / 10240) * 1000;   /* at least 10 KB/s overall */
        rc = http_get(n, url, deadline, &s, &tf);
        if (rc == NU_OK && sink_flush(&s))
            rc = NU_E_MISSING;
        nu_sha256_final(&s.sha, digest);
        free(s.wbuf);
        if (rc == NU_OK && s.total != f->blob_size)
            rc = NU_E_BLOB_SIZE;
        if (rc == NU_OK && memcmp(digest, f->blob_sha256, 32))
            rc = NU_E_BLOB_HASH;
        if (rc == NU_OK && (fs->flush(fs->ctx, part) || fs->rename(fs->ctx, part, final) || fs->flush_dir(fs->ctx, blobs)))
            rc = NU_E_MISSING;
        if (rc == NU_OK)
            rc = nu_cache_verify_blob(f, fs, cache_rel);
        if (rc == NU_OK)
        {
            logf_(log, logcap, i, "blob verified");
            return NU_OK;
        }
        fs->remove(fs->ctx, part);
        if (rc != NU_E_MISSING)
            fs->remove(fs->ctx, final);
        logf_(log, logcap, i, nu_code_name(rc));
        if (rc != NU_E_MISSING || last == NU_E_MISSING)
            last = rc;
    }
    return last;
}
