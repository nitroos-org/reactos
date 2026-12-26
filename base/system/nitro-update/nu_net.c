/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HTTP(S) transport with an ordered mirror list (wininet): bounded sizes, bounded time, no redirects out of policy,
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
#define NU_MAX_REDIRECTS 3

struct nu_net
{
    HINTERNET h;
    size_t    n;
    char     *base[NU_MAX_MIRRORS];     /* NULL: refused by policy; otherwise ends with '/' */
    int       allow_http;
    DWORD     timeout_ms;
};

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
    n->h = InternetOpenA("NitroOS-update/1", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!n->h)
    {
        nu_net_free(n);
        return NULL;
    }
    InternetSetOptionA(n->h, INTERNET_OPTION_CONNECT_TIMEOUT, &t, sizeof(t));
    InternetSetOptionA(n->h, INTERNET_OPTION_RECEIVE_TIMEOUT, &t, sizeof(t));
    InternetSetOptionA(n->h, INTERNET_OPTION_SEND_TIMEOUT, &t, sizeof(t));
    return n;
}

void nu_net_free(nu_net *n)
{
    if (!n)
        return;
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
    HANDLE    file;         /* file target */
    nu_sha256 sha;
    uint64_t  total, limit;
    int       hashing;
} sink;

static int sink_put(sink *s, const uint8_t *d, DWORD n)
{
    s->total += n;
    if (s->total > s->limit)
        return NU_E_TOO_BIG;
    if (s->hashing)
        nu_sha256_update(&s->sha, d, n);
    if (s->file)
    {
        DWORD w;
        if (!WriteFile(s->file, d, n, &w, NULL) || w != n)
            return NU_E_MISSING;
    }
    else
    {
        if (s->len + n > s->cap)
        {
            size_t nc = s->cap ? s->cap * 2 : 65536;
            uint8_t *nb;
            while (nc < s->len + n)
                nc *= 2;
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

/* one GET with manual redirects; deadline_ms is for the whole transfer */
static int http_get(nu_net *n, const char *url0, DWORD deadline_ms, sink *s, int *transport_failed)
{
    char url[1200];
    DWORD start = GetTickCount();
    int redirects = 0;

    *transport_failed = 0;
    if (strlen(url0) >= sizeof(url))
        return NU_E_MISSING;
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
        if (status == 301 || status == 302 || status == 307 || status == 308)
        {
            char loc[1200];
            DWORD ll = sizeof(loc);
            int ok = HttpQueryInfoA(r, HTTP_QUERY_LOCATION, loc, &ll, NULL) && ll < sizeof(loc);
            InternetCloseHandle(r);
            if (!ok || ++redirects > NU_MAX_REDIRECTS || nu_url_check(loc, n->allow_http) != NU_OK)
            {
                *transport_failed = 1;
                return NU_E_MISSING;
            }
            strcpy(url, loc);
            continue;
        }
        if (status == 404 || status == 410)
        {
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
        return NU_E_MISSING;
    }
    rc = http_get(n, url, 60000 + n->timeout_ms, &s, transport_failed);
    if (rc)
    {
        free(s.buf);
        return rc;
    }
    if (!s.buf)
        s.buf = malloc(1);
    *data = s.buf;
    *len = s.len;
    return NU_OK;
}

int nu_net_fetch(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len)
{
    nu_net *n = ctx;
    int last = NU_E_MISSING;

    for (size_t i = 0; i < n->n; i++)
    {
        int tf, rc = nu_net_fetch_from(n, i, rel, maxlen, data, len, &tf);
        if (rc == NU_OK)
            return rc;
        if (rc == NU_E_TOO_BIG)
            last = rc;
    }
    return last;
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

int nu_net_check(nu_net *n, const uint8_t *pinned_root, size_t pinned_len, const nu_state *st, const char *channel, int64_t now,
                 nu_verified *out, size_t *used_mirror, char *log, size_t logcap)
{
    int first = NU_E_MISSING, have_first = 0;

    if (log && logcap)
        log[0] = 0;
    for (size_t i = 0; i < n->n; i++)
    {
        single s = { n, i };
        nu_source src = { fetch_single, &s };
        int rc;

        if (!n->base[i])
        {
            logf_(log, logcap, i, "refused by the transport policy");
            continue;
        }
        rc = nu_verify_metadata(&src, pinned_root, pinned_len, st, channel, now, out);
        if (rc == NU_OK)
        {
            if (used_mirror)
                *used_mirror = i;
            logf_(log, logcap, i, "metadata verified");
            return NU_OK;
        }
        logf_(log, logcap, i, nu_code_name(rc));
        if (!have_first && rc != NU_E_MISSING)
        {
            first = rc;
            have_first = 1;
        }
    }
    return first;
}

/* ---- blobs into the cache ---- */
static int cache_blob_path(const nu_file *f, const WCHAR *cache_dir, WCHAR *out, size_t cap, int part)
{
    char hex[65];
    size_t dl = wcslen(cache_dir);
    if (dl + 12 + 64 + 6 >= cap)
        return 0;
    nu_hex(f->blob_sha256, 32, hex);
    wcscpy(out, cache_dir);
    if (dl && out[dl - 1] != L'\\')
        out[dl++] = L'\\';
    wcscpy(out + dl, L"blobs\\");
    dl += 6;
    for (int i = 0; i < 64; i++)
        out[dl + i] = (WCHAR)hex[i];
    out[dl + 64] = 0;
    if (part)
        wcscat(out, L".part");
    return 1;
}

int nu_cache_fetch_blob(nu_net *n, const nu_file *f, const WCHAR *cache_dir, char *log, size_t logcap)
{
    WCHAR final[MAX_PATH], part[MAX_PATH], dir[MAX_PATH];
    char hex[65], rel[160];
    int last = NU_E_MISSING;

    if (!cache_blob_path(f, cache_dir, final, MAX_PATH, 0) || !cache_blob_path(f, cache_dir, part, MAX_PATH, 1))
        return NU_E_MISSING;
    if (GetFileAttributesW(final) != INVALID_FILE_ATTRIBUTES && nu_cache_verify_blob(f, cache_dir) == NU_OK)
        return NU_OK;
    wcscpy(dir, final);
    *wcsrchr(dir, L'\\') = 0;
    CreateDirectoryW(cache_dir, NULL);
    CreateDirectoryW(dir, NULL);
    nu_hex(f->blob_sha256, 32, hex);
    strcpy(rel, "blobs/sha256/");
    memcpy(rel + 13, hex, 2);
    rel[15] = '/';
    strcpy(rel + 16, hex);

    for (size_t i = 0; i < n->n; i++)
    {
        char url[1200];
        sink s;
        int rc, tf;
        uint8_t digest[32];
        DWORD deadline;

        if (!join_url(n, i, rel, url, sizeof(url)))
        {
            logf_(log, logcap, i, "refused by the transport policy");
            continue;
        }
        memset(&s, 0, sizeof(s));
        s.limit = f->blob_size;
        s.hashing = 1;
        nu_sha256_init(&s.sha);
        s.file = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (s.file == INVALID_HANDLE_VALUE)
        {
            nu_sha256_final(&s.sha, digest);
            return NU_E_MISSING;
        }
        deadline = 60000 + n->timeout_ms + (DWORD)(f->blob_size / 10240) * 1000;   /* at least 10 KB/s overall */
        rc = http_get(n, url, deadline, &s, &tf);
        nu_sha256_final(&s.sha, digest);
        if (rc == NU_OK && s.total != f->blob_size)
            rc = NU_E_BLOB_SIZE;
        if (rc == NU_OK && memcmp(digest, f->blob_sha256, 32))
            rc = NU_E_BLOB_HASH;
        if (rc == NU_OK)
            FlushFileBuffers(s.file);
        CloseHandle(s.file);
        if (rc == NU_OK && !MoveFileExW(part, final, MOVEFILE_REPLACE_EXISTING))
            rc = NU_E_MISSING;
        if (rc == NU_OK)
            rc = nu_cache_verify_blob(f, cache_dir);
        if (rc == NU_OK)
        {
            logf_(log, logcap, i, "blob verified");
            return NU_OK;
        }
        DeleteFileW(part);
        if (GetFileAttributesW(final) != INVALID_FILE_ATTRIBUTES && rc != NU_E_MISSING)
            DeleteFileW(final);
        logf_(log, logcap, i, nu_code_name(rc));
        if (rc != NU_E_MISSING || last == NU_E_MISSING)
            last = rc;
    }
    return last;
}
