/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Metadata verification: root chain, channel, release, blobs, path and URL rules
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "nu_core.h"

#define NU_ALG "rsa3072-pkcs1-sha256"
#define NU_MAX_ROOT_STEPS 128
#define NU_MAX_ROLE_KEYS 16
#define NU_MAX_KEYS 32

static const char *const code_names[NU_E_COUNT] =
{
    "OK", "MISSING", "TOO_BIG", "BAD_JSON", "ROOT_VERSION", "ROOT_KEYID", "ROOT_KEYSIZE", "ROOT_CHAIN_SIG", "ROOT_SELF_SIG",
    "ROOT_ROLLBACK", "ROOT_EXPIRED", "BAD_SIG", "CHANNEL_MISMATCH", "CHANNEL_EXPIRED", "CLOCK_FUTURE", "CLOCK_BACK",
    "STALE_CHANNEL", "HASH_MISMATCH", "SEQ_MISMATCH", "REVOKED", "BELOW_MIN", "RELEASE_OLDER", "BASE_TOO_OLD", "BLOB_SIZE",
    "BLOB_HASH", "FILE_SIZE", "FILE_HASH", "BAD_DEST", "BOOT_CRITICAL", "INSECURE_URL", "ROOT_CHAIN_LONG", "BOOT_LIST", "DIR_REFUSED", "CONFIG_CLASS", "HELD", "PENDING", "FS", "NOSPACE", "JOURNAL", "STORE", "RACE", "NOTHING", "NOMEM", "UNREACHABLE",
    "STALE_RECORD", "FORMAT", "REGISTRY_OPS", "ROOT_SPEC", "CHANNEL_SPEC", "RELEASE_SPEC"
};

const char *nu_code_name(int code)
{
    return (code >= 0 && code < NU_E_COUNT) ? code_names[code] : "UNKNOWN";
}

/* ---- time ---- */
int nu_parse_ts(const char *s, int64_t *epoch)
{
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int f[6], pos[6] = { 0, 5, 8, 11, 14, 17 }, len[6] = { 4, 2, 2, 2, 2, 2 };
    int64_t y, days, doy;
    static const char sep[] = "0-- :: ";          /* positions 4,7 '-' ; 10 'T'; 13,16 ':'; 19 'Z' */

    (void)sep;
    if (strlen(s) != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z')
        return 0;
    for (int i = 0; i < 6; i++)
    {
        f[i] = 0;
        for (int k = 0; k < len[i]; k++)
        {
            char c = s[pos[i] + k];
            if (c < '0' || c > '9')
                return 0;
            f[i] = f[i] * 10 + (c - '0');
        }
    }
    if (f[0] < 1970 || f[1] < 1 || f[1] > 12 || f[3] > 23 || f[4] > 59 || f[5] > 59)
        return 0;
    {
        int leap = (f[0] % 4 == 0 && f[0] % 100 != 0) || f[0] % 400 == 0;
        int md = mdays[f[1] - 1] + (f[1] == 2 && leap);
        if (f[2] < 1 || f[2] > md)
            return 0;
    }
    /* days from civil (Howard Hinnant) */
    y = f[0] - (f[1] <= 2);
    {
        int64_t era = y / 400, yoe = y - era * 400;
        doy = (153 * (f[1] + (f[1] > 2 ? -3 : 9)) + 2) / 5 + f[2] - 1;
        days = era * 146097 + (yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
    }
    *epoch = days * 86400 + f[3] * 3600 + f[4] * 60 + f[5];
    return 1;
}

static int get_ts(const nu_jv *o, const char *key, int64_t *out)
{
    const char *s = nu_jstr(nu_jget(o, key));
    return s && nu_parse_ts(s, out);
}

static int get_int(const nu_jv *o, const char *key, int64_t *out)
{
    const nu_jv *v = nu_jget(o, key);
    if (!v || v->type != NU_J_INT)
        return 0;
    *out = v->num;
    return 1;
}

/* The format of a root, channel or release document: this program reads format 1 only. A later format may give a field another meaning or add a
 * restriction, so any other value, or none, is refused. Asked only of bytes whose signature holds (and of the root built into the image). */
static int spec_ok(const nu_jv *o)
{
    int64_t v;

    return get_int(o, "spec", &v) && v == 1;
}

/* ---- root ---- */
typedef struct rkey { char id[17]; const char *pem; size_t pemlen; int alg_ok; nu_rsa_key *key; } rkey;
typedef struct role { int64_t threshold; size_t n; const char *ids[NU_MAX_ROLE_KEYS]; } role;

struct nu_root
{
    nu_json_doc *doc;
    int64_t      version;
    int64_t      expires;
    int          allow_http;
    size_t       nkeys;
    rkey         keys[NU_MAX_KEYS];
    role         root, release;
    size_t       nmirrors;
    const char **mirrors;
    const char  *min_engine;
};

static void root_free(nu_root *r)
{
    if (!r)
        return;
    for (size_t i = 0; i < r->nkeys; i++)
        nu_rsa_key_free(r->keys[i].key);
    free(r->mirrors);
    nu_json_free(r->doc);
    free(r);
}

static int parse_role(const nu_jv *roles, const char *name, role *out)
{
    const nu_jv *r = nu_jget(roles, name), *ids;
    if (!r || r->type != NU_J_OBJ || !get_int(r, "threshold", &out->threshold) || out->threshold < 1)
        return 0;
    ids = nu_jget(r, "keyids");
    if (!ids || ids->type != NU_J_ARR || ids->count < 1 || ids->count > NU_MAX_ROLE_KEYS || (int64_t)ids->count < out->threshold)
        return 0;
    for (size_t i = 0; i < ids->count; i++)
    {
        const char *s = nu_jstr(&ids->items[i]);
        if (!s || strlen(s) != 16)
            return 0;
        out->ids[i] = s;
    }
    out->n = ids->count;
    return 1;
}

/* Format and structure only (no key checks): NU_OK or NU_E_BAD_JSON/NU_E_ROOT_SPEC/NU_E_NOMEM. */
static int root_parse(const uint8_t *buf, size_t len, nu_root **out)
{
    nu_root *r = calloc(1, sizeof(*r));
    const nu_jv *j, *keys, *mirrors, *v;
    int rc;

    *out = NULL;
    if (!r)
        return NU_E_NOMEM;
    rc = nu_json_parse(buf, len, &r->doc);
    if (rc)
        goto bad;
    j = nu_json_root(r->doc);
    rc = NU_E_BAD_JSON;
    if (j->type != NU_J_OBJ || strcmp(nu_jstr(nu_jget(j, "type")) ? nu_jstr(nu_jget(j, "type")) : "", "root"))
        goto bad;
    if (!spec_ok(j))
    {
        rc = NU_E_ROOT_SPEC;
        goto bad;
    }
    if (!get_int(j, "version", &r->version) || r->version < 1 || !get_ts(j, "expires", &r->expires))
        goto bad;
    keys = nu_jget(j, "keys");
    if (!keys || keys->type != NU_J_OBJ || keys->count < 1 || keys->count > NU_MAX_KEYS)
        goto bad;
    for (size_t i = 0; i < keys->count; i++)
    {
        const nu_jv *k = &keys->items[i];
        const char *alg = nu_jstr(nu_jget(k, "alg")), *pem = nu_jstr(nu_jget(k, "public"));
        if (k->type != NU_J_OBJ || !alg || !pem || strlen(keys->keys[i]) != 16)
            goto bad;
        memcpy(r->keys[i].id, keys->keys[i], 17);
        r->keys[i].pem = pem;
        r->keys[i].pemlen = strlen(pem);
        r->keys[i].alg_ok = !strcmp(alg, NU_ALG);
    }
    r->nkeys = keys->count;
    v = nu_jget(j, "roles");
    if (!v || v->type != NU_J_OBJ || !parse_role(v, "root", &r->root) || !parse_role(v, "release", &r->release))
        goto bad;
    mirrors = nu_jget(j, "mirrors");
    if (!mirrors || mirrors->type != NU_J_ARR || mirrors->count > 16)
        goto bad;
    r->mirrors = calloc(mirrors->count ? mirrors->count : 1, sizeof(char *));
    if (!r->mirrors)
    {
        rc = NU_E_NOMEM;
        goto bad;
    }
    for (size_t i = 0; i < mirrors->count; i++)
    {
        r->mirrors[i] = nu_jstr(&mirrors->items[i]);
        if (!r->mirrors[i])
            goto bad;
    }
    r->nmirrors = mirrors->count;
    r->min_engine = nu_jstr(nu_jget(j, "min_engine"));
    v = nu_jget(j, "allow_insecure_transport");
    if (v)
    {
        if (v->type != NU_J_BOOL)
            goto bad;
        r->allow_http = (int)v->num;
    }
    *out = r;
    return NU_OK;
bad:
    root_free(r);
    return rc;
}

/* key id check and key size check, in that order for the whole key set */
static int root_keys(nu_root *r)
{
    for (size_t i = 0; i < r->nkeys; i++)
    {
        rkey *k = &r->keys[i];
        uint8_t *der = NULL, h[32];
        size_t dl = 0;
        char hex[65];

        if (!nu_pem_to_der(k->pem, k->pemlen, &der, &dl))
            return NU_E_ROOT_KEYID;
        nu_sha256_buf(der, dl, h);
        nu_hex(h, 32, hex);
        if (memcmp(hex, k->id, 16))
        {
            free(der);
            return NU_E_ROOT_KEYID;
        }
        free(der);
    }
    for (size_t i = 0; i < r->nkeys; i++)
    {
        rkey *k = &r->keys[i];
        uint8_t *der = NULL;
        size_t dl = 0;
        int rc;

        if (!k->alg_ok)
            continue;                                       /* never used for a signature */
        if (!nu_pem_to_der(k->pem, k->pemlen, &der, &dl))
            return NU_E_ROOT_KEYID;
        rc = nu_rsa_key_load(der, dl, &k->key);
        free(der);
        if (rc == NU_E_NOMEM)
            return rc;
        if (rc)
            return NU_E_ROOT_KEYSIZE;
    }
    return NU_OK;
}

/* number of distinct valid signatures over data by keys of the role */
static int count_sigs(const uint8_t *data, size_t len, const uint8_t *sigf, size_t siglen, const nu_root *r, const role *ro)
{
    nu_json_doc *d = NULL;
    const nu_jv *a;
    const char *seen[NU_MAX_ROLE_KEYS * 2];
    size_t nseen = 0;
    int n = 0;
    uint8_t digest[32];

    if (!sigf || nu_json_parse(sigf, siglen, &d))
        return 0;
    a = nu_json_root(d);
    if (a->type != NU_J_ARR || a->count > 64)
    {
        nu_json_free(d);
        return 0;
    }
    nu_sha256_buf(data, len, digest);
    for (size_t i = 0; i < a->count; i++)
    {
        const nu_jv *rec = &a->items[i];
        const char *id = nu_jstr(nu_jget(rec, "keyid")), *alg = nu_jstr(nu_jget(rec, "alg")), *sig = nu_jstr(nu_jget(rec, "sig"));
        uint8_t raw[512];
        size_t rl = 0, k;
        int inrole = 0, dup = 0;

        if (rec->type != NU_J_OBJ || !id || !alg || !sig || strcmp(alg, NU_ALG))
            continue;
        for (size_t s = 0; s < nseen; s++)
            if (!strcmp(seen[s], id))
                dup = 1;
        if (dup)
            continue;
        for (size_t s = 0; s < ro->n; s++)
            if (!strcmp(ro->ids[s], id))
                inrole = 1;
        if (!inrole)
            continue;
        for (k = 0; k < r->nkeys; k++)
            if (!strcmp(r->keys[k].id, id))
                break;
        if (k == r->nkeys || !r->keys[k].key)
            continue;
        if (!nu_b64_decode(sig, strlen(sig), raw, sizeof(raw), &rl))
            continue;
        if (nu_rsa_verify_sha256(r->keys[k].key, digest, raw, rl) && nseen < sizeof(seen) / sizeof(seen[0]))
        {
            seen[nseen++] = id;
            n++;
        }
    }
    nu_json_free(d);
    return n;
}

/* does the file fetched at rel carry enough signatures of the role of root r? */
static int need_sigs(const nu_source *src, const char *rel, const uint8_t *data, size_t len, const nu_root *r, const role *ro)
{
    char sigrel[512];
    uint8_t *sb = NULL;
    size_t sl = 0;
    int n = 0;

    if (strlen(rel) + 5 > sizeof(sigrel))
        return 0;
    strcpy(sigrel, rel);
    strcat(sigrel, ".sig");
    if (src->fetch(src->ctx, sigrel, NU_MAX_META_SMALL, &sb, &sl) == NU_OK)
        n = count_sigs(data, len, sb, sl, r, ro);
    free(sb);
    return n >= ro->threshold;
}

/* ---- state ---- */
static int channel_name_ok(const char *c)
{
    size_t n = c ? strlen(c) : 0;

    if (n < 1 || n > 32)
        return 0;
    for (; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
            return 0;
    return 1;
}

void nu_state_floor(const nu_state *st, const char *channel, int64_t *seq, int *has_signed_at, int64_t *signed_at)
{
    /* the old single floor, when the file still has one next to the entries, counts for every channel: the larger of the two is the floor */
    *seq = st->last_channel_seq;
    *has_signed_at = st->has_last_signed_at;
    *signed_at = st->last_signed_at;
    for (unsigned i = 0; i < st->nch; i++)
        if (!strcmp(st->ch[i].name, channel))
        {
            if (st->ch[i].seq > *seq)
                *seq = st->ch[i].seq;
            if (st->ch[i].has_signed_at && (!*has_signed_at || st->ch[i].signed_at > *signed_at))
            {
                *has_signed_at = 1;
                *signed_at = st->ch[i].signed_at;
            }
            return;
        }
}

int nu_state_raise(nu_state *st, const char *channel, int64_t seq, int64_t signed_at)
{
    nu_chan_floor *c = NULL;

    if (!channel_name_ok(channel))
        return NU_E_BAD_JSON;
    for (unsigned i = 0; i < st->nch; i++)
        if (!strcmp(st->ch[i].name, channel))
            c = &st->ch[i];
    if (!c)
    {
        if (st->nch >= NU_STATE_MAX_CHANNELS)
            return NU_E_TOO_BIG;
        c = &st->ch[st->nch++];
        memset(c, 0, sizeof(*c));
        strcpy(c->name, channel);
        c->seq = st->last_channel_seq;
        c->has_signed_at = st->has_last_signed_at;
        c->signed_at = st->last_signed_at;
        st->last_channel_seq = 0;
        st->has_last_signed_at = 0;
        st->last_signed_at = 0;
    }
    if (seq > c->seq)
        c->seq = seq;
    if (!c->has_signed_at || signed_at > c->signed_at)
    {
        c->has_signed_at = 1;
        c->signed_at = signed_at;
    }
    return NU_OK;
}

int nu_state_parse(const uint8_t *buf, size_t len, nu_state *st)
{
    nu_json_doc *d;
    const nu_jv *j, *v;
    int rc;

    memset(st, 0, sizeof(*st));
    rc = nu_json_parse(buf, len, &d);
    if (rc)
        return rc == NU_E_NOMEM ? NU_E_NOMEM : NU_E_BAD_JSON;   /* running out of memory says nothing about the file */
    j = nu_json_root(d);
    if (j->type != NU_J_OBJ)
        goto bad;
    if ((v = nu_jget(j, "last_root_version")) != NULL) { if (v->type != NU_J_INT) goto bad; st->last_root_version = v->num; }
    if ((v = nu_jget(j, "last_channel_seq")) != NULL) { if (v->type != NU_J_INT) goto bad; st->last_channel_seq = v->num; }
    if ((v = nu_jget(j, "installed_seq")) != NULL) { if (v->type != NU_J_INT) goto bad; st->installed_seq = v->num; }
    if ((v = nu_jget(j, "last_signed_at")) != NULL)
    {
        if (!nu_jstr(v) || !nu_parse_ts(v->str, &st->last_signed_at))
            goto bad;
        st->has_last_signed_at = 1;
    }
    if ((v = nu_jget(j, "channels")) != NULL)
    {
        if (v->type != NU_J_OBJ || v->count > NU_STATE_MAX_CHANNELS)
            goto bad;
        for (size_t i = 0; i < v->count; i++)
        {
            const nu_jv *e = &v->items[i], *x;
            nu_chan_floor *c = &st->ch[st->nch];

            if (e->type != NU_J_OBJ || !channel_name_ok(v->keys[i]))
                goto bad;
            memset(c, 0, sizeof(*c));
            strcpy(c->name, v->keys[i]);
            if ((x = nu_jget(e, "seq")) == NULL || x->type != NU_J_INT || x->num < 0)
                goto bad;
            c->seq = x->num;
            if ((x = nu_jget(e, "signed_at")) != NULL)
            {
                if (!nu_jstr(x) || !nu_parse_ts(x->str, &c->signed_at))
                    goto bad;
                c->has_signed_at = 1;
            }
            st->nch++;
        }
    }
    nu_json_free(d);
    return NU_OK;
bad:
    nu_json_free(d);
    return NU_E_BAD_JSON;
}

static int ci_cmp(const char *a, const char *b);

/* case-insensitive compare of the first n bytes of a (not NUL terminated) with the literal b; 0 = equal and b has exactly n characters */
static int ci_eq_n(const char *a, size_t n, const char *b)
{
    if (strlen(b) != n)
        return 1;
    for (size_t i = 0; i < n; i++)
    {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y)
            return 1;
    }
    return 0;
}

/* ---- paths and urls ---- */
static int reserved_name(const char *c, size_t n)
{
    static const char *const names[] = { "con", "prn", "aux", "nul", "conin$", "conout$", NULL };
    size_t base = 0;
    char lc[16];

    while (base < n && c[base] != '.')
        base++;
    while (base > 0 && c[base - 1] == ' ')
        base--;                                             /* "con .txt" opens the device: the base is compared without trailing spaces */
    if (base > 6 || base == 0)
        return 0;
    for (size_t i = 0; i < base; i++)
        lc[i] = (c[i] >= 'A' && c[i] <= 'Z') ? c[i] + 32 : c[i];
    lc[base] = 0;
    for (int i = 0; names[i]; i++)
        if (!strcmp(lc, names[i]))
            return 1;
    if (base == 4 && (!memcmp(lc, "com", 3) || !memcmp(lc, "lpt", 3)) && lc[3] >= '0' && lc[3] <= '9')
        return 1;
    return 0;
}

int nu_dest_check(const char *dest)
{
    size_t total = strlen(dest), i = 0, ncomp = 0;
    int first_sys = 0;

    if (total == 0 || total > NU_MAX_DEST)
        return NU_E_BAD_DEST;
    while (i <= total)
    {
        size_t s = i;
        while (i < total && dest[i] != '/')
            i++;
        size_t n = i - s;
        const char *c = dest + s;
        if (n == 0 || n > 255)
            return NU_E_BAD_DEST;                           /* empty component: leading, trailing or doubled slash */
        if ((n == 1 && c[0] == '.') || (n == 2 && c[0] == '.' && c[1] == '.'))
            return NU_E_BAD_DEST;
        if (c[n - 1] == '.' || c[n - 1] == ' ')
            return NU_E_BAD_DEST;                           /* Win32 would strip it: the name aliases another file */
        if (c[0] == ' ')
            return NU_E_BAD_DEST;
        for (size_t k = 0; k < n; k++)
        {
            unsigned char ch = (unsigned char)c[k];
            int ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' ||
                     ch == ' ' || ch == '+' || ch == '(' || ch == ')' || ch == '@' || ch == '=' || ch == ',' || ch == '~' || ch == '-';
            if (!ok)
                return NU_E_BAD_DEST;                       /* includes backslash, colon (streams, drive letters), wildcards */
            if (ch == '~' && k + 1 < n && c[k + 1] >= '0' && c[k + 1] <= '9')
                return NU_E_BAD_DEST;                       /* 8.3 short name alias */
        }
        if (reserved_name(c, n))
            return NU_E_BAD_DEST;
        if (n >= 10 && !ci_eq_n(c + n - 10, 10, ".nitro-new"))
            return NU_E_BAD_DEST;                           /* the engine's own staging suffix */
        if (ncomp == 0)
        {
            first_sys = !ci_eq_n(c, n, "system32") || !ci_eq_n(c, n, "syswow64");
            if (!ci_eq_n(c, n, "sysnative"))
                return NU_E_BAD_DEST;                       /* a WoW64-only alias of system32: the engine addresses real directories only */
        }
        else if (ncomp == 1 && first_sys && !ci_eq_n(c, n, "nitro"))
            return NU_E_BAD_DEST;                           /* the engine's own directory: root, state, journal, store, cache */
        ncomp++;
        if (i == total)
            break;
        i++;
    }
    return NU_OK;
}

int nu_url_check(const char *url, int allow_http)
{
    size_t n = strlen(url), host;
    int https = !strncmp(url, "https://", 8), http = !strncmp(url, "http://", 7);

    if (!https && !(http && allow_http))
        return NU_E_INSECURE_URL;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)url[i] <= ' ' || (unsigned char)url[i] >= 0x7F || url[i] == '"' || url[i] == '<' || url[i] == '>' || url[i] == '\\')
            return NU_E_INSECURE_URL;
    host = https ? 8 : 7;
    if (host >= n || url[host] == '/' || url[host] == ':')
        return NU_E_INSECURE_URL;
    for (size_t i = host; i < n && url[i] != '/'; i++)
        if (url[i] == '@')
            return NU_E_INSECURE_URL;                       /* no credentials in a mirror url */
    return NU_OK;
}

/* ---- release ---- */
void nu_release_free(nu_release *rel)
{
    if (!rel)
        return;
    free(rel->files);
    nu_json_free(rel->doc);
    free(rel);
}

static int ci_cmp(const char *a, const char *b)
{
    for (;; a++, b++)
    {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return (unsigned char)x - (unsigned char)y;
        if (!x) return 0;
    }
}

static int dest_sort_cmp(const void *a, const void *b)
{
    return ci_cmp(*(const char *const *)a, *(const char *const *)b);
}

/* os_version and build_id are written again into files of the system: printable ASCII without quote and backslash only */
static int plain_name(const char *s)
{
    size_t n = 0;

    for (; s[n]; n++)
        if (s[n] < 0x20 || s[n] > 0x7e || s[n] == '"' || s[n] == '\\' || n >= 128)
            return 0;
    return n > 0;
}

int nu_release_parse(const uint8_t *buf, size_t len, nu_release **out)
{
    nu_release *r = calloc(1, sizeof(*r));
    const nu_jv *j, *files, *v;
    const char **names = NULL;
    int rc;

    *out = NULL;
    if (!r)
        return NU_E_NOMEM;
    rc = nu_json_parse(buf, len, &r->doc);
    if (rc)
        goto bad;
    rc = NU_E_BAD_JSON;
    j = nu_json_root(r->doc);
    if (j->type != NU_J_OBJ || !nu_jstr(nu_jget(j, "type")) || strcmp(nu_jstr(nu_jget(j, "type")), "release"))
        goto bad;
    if (!spec_ok(j))
    {
        rc = NU_E_RELEASE_SPEC;
        goto bad;
    }
    if (!get_int(j, "seq", &r->seq) || r->seq < 1)
        goto bad;
    r->min_base_seq = 0;
    if (nu_jget(j, "min_base_seq") && !get_int(j, "min_base_seq", &r->min_base_seq))
        goto bad;
    if (!nu_jstr(nu_jget(j, "os_version")) || !nu_jstr(nu_jget(j, "build_id")))
        goto bad;
    r->os_version = (char *)nu_jstr(nu_jget(j, "os_version"));
    r->build_id = (char *)nu_jstr(nu_jget(j, "build_id"));
    if (!plain_name(r->os_version) || !plain_name(r->build_id))
        goto bad;
    v = nu_jget(j, "requires_reinstall");
    if (v)
    {
        if (v->type != NU_J_BOOL)
            goto bad;
        r->requires_reinstall = (int)v->num;
    }
    v = nu_jget(j, "registry_ops");
    if (!v || v->type != NU_J_ARR)
        goto bad;
    r->nregops = v->count;
    /* this engine applies no registry operations: a release that lists one is read, so that it passes the same checks as any release, and every
     * plan refuses it (NU_E_REGISTRY_OPS): it is never installed in part. Nothing of the list itself is read. */
    v = nu_jget(nu_jget(j, "engine"), "version");
    if (!nu_jstr(v))
        goto bad;
    r->engine_version = (char *)v->str;
    files = nu_jget(j, "files");
    if (!files || files->type != NU_J_ARR)
        goto bad;
    r->files = calloc(files->count ? files->count : 1, sizeof(nu_file));
    names = calloc(files->count ? files->count : 1, sizeof(char *));
    if (!r->files || !names)
    {
        rc = NU_E_NOMEM;
        goto bad;
    }
    for (size_t i = 0; i < files->count; i++)
    {
        const nu_jv *f = &files->items[i];
        nu_file *o = &r->files[i];
        const char *dest = nu_jstr(nu_jget(f, "dest")), *sh = nu_jstr(nu_jget(f, "sha256")), *bh = nu_jstr(nu_jget(f, "blob_sha256"));
        const char *cl = nu_jstr(nu_jget(f, "class")), *at = nu_jstr(nu_jget(f, "attrs")), *bp = nu_jstr(nu_jget(f, "blob"));
        int64_t size, bsize;
        char want[80];

        if (f->type != NU_J_OBJ || !dest || !sh || !bh || !cl || !at || !bp || !get_int(f, "size", &size) || !get_int(f, "blob_size", &bsize))
            goto bad;
        if (size < 0 || size > NU_MAX_FILE || bsize < 0 || bsize > NU_MAX_BLOB || strlen(sh) != 64 || strlen(bh) != 64 || !nu_unhex(sh, o->sha256, 32) || !nu_unhex(bh, o->blob_sha256, 32))
            goto bad;
        if (!strcmp(cl, "boot-critical")) o->boot_critical = 1;
        else if (!strcmp(cl, "config")) o->is_config = 1;
        else if (strcmp(cl, "user")) goto bad;
        if (strlen(at) > 4)
            goto bad;
        for (size_t k = 0; at[k]; k++)
            if (!strchr("ARSH", at[k]))
                goto bad;
        strcpy(o->attrs, at);
        strcpy(want, "sha256/");
        memcpy(want + 7, bh, 2);
        want[9] = '/';
        memcpy(want + 10, bh, 65);
        if (strcmp(bp, want))
            goto bad;
        rc = nu_dest_check(dest);
        if (rc)
            goto bad;
        if (o->is_config && (!nu_dest_config_allowed(dest) || nu_dest_is_executable_ext(dest) || nu_dest_is_boot_critical_builtin(dest)))
        {
            rc = NU_E_CONFIG_CLASS;
            goto bad;
        }
        rc = NU_E_BAD_JSON;
        o->dest = dest;
        o->size = (uint64_t)size;
        o->blob_size = (uint64_t)bsize;
        names[i] = dest;
    }
    r->nfiles = files->count;
    qsort(names, r->nfiles, sizeof(char *), dest_sort_cmp);
    for (size_t i = 1; i < r->nfiles; i++)
        if (!ci_cmp(names[i - 1], names[i]))
        {
            rc = NU_E_BAD_DEST;                             /* the same file twice (names are case insensitive) */
            goto bad;
        }
    free(names);
    *out = r;
    return NU_OK;
bad:
    free(names);
    nu_release_free(r);
    return rc;
}

/* ---- the chain ---- */
static int ts_bad(void) { return NU_E_BAD_JSON; }

void nu_verified_free(nu_verified *v)
{
    if (!v)
        return;
    nu_release_free(v->release);
    free(v->release_bytes);
    root_free(v->root);
    for (size_t i = 0; i < v->nroots; i++)
        free(v->root_bytes[i]);
    free(v->root_bytes);
    free(v->root_len);
    memset(v, 0, sizeof(*v));
}

int nu_verify_metadata(const nu_source *src, const uint8_t *pinned, size_t pinned_len, const nu_state *st, const char *channel,
                       int64_t now, nu_verified *out)
{
    nu_root *cur = NULL, *nr = NULL;
    uint8_t *cb = NULL, *rb = NULL, *b = NULL;
    size_t cbl = 0, rbl = 0, bl = 0;
    nu_json_doc *cd = NULL;
    nu_release *rel = NULL;
    const nu_jv *c, *latest, *rev;
    int rc, steps = 0;
    char path[256];
    int64_t cseq, sa, exp, rseq, minrel, lsize, mbase;
    const char *url, *lsha;
    uint8_t digest[32];
    char hex[65];

    memset(out, 0, sizeof(*out));

    /* 1. root chain */
    rc = root_parse(pinned, pinned_len, &cur);
    if (rc)
        return rc;
    rc = root_keys(cur);
    if (rc)
        goto done;
    for (;;)
    {
        uint8_t **nb;
        size_t *nl;

        {
            char num[24];
            int nd = 0;
            uint64_t vv = (uint64_t)(cur->version + 1);
            do { num[nd++] = (char)('0' + vv % 10); vv /= 10; } while (vv);
            strcpy(path, "root/");
            for (int q = 0; q < nd; q++)
                path[5 + q] = num[nd - 1 - q];
            strcpy(path + 5 + nd, ".root.json");
        }
        rc = src->fetch(src->ctx, path, NU_MAX_META_SMALL, &b, &bl);
        if (rc == NU_E_MISSING)
        {
            rc = NU_OK;
            break;
        }
        if (rc)
            goto done;
        if (steps++ >= NU_MAX_ROOT_STEPS)
        {
            rc = NU_E_ROOT_CHAIN_LONG;                      /* more roots than the chain limit: an error, never a silent stop */
            goto done;
        }
        if (!need_sigs(src, path, b, bl, cur, &cur->root))
        {
            rc = NU_E_ROOT_CHAIN_SIG;                       /* signature first: bytes the current root did not sign are never parsed */
            goto done;
        }
        rc = root_parse(b, bl, &nr);
        if (rc)
            goto done;
        if (nr->version != cur->version + 1)
        {
            rc = NU_E_ROOT_VERSION;
            goto done;
        }
        if ((rc = root_keys(nr)) != 0)
            goto done;
        if (!need_sigs(src, path, b, bl, nr, &nr->root))
        {
            rc = NU_E_ROOT_SELF_SIG;
            goto done;
        }
        nb = realloc(out->root_bytes, (out->nroots + 1) * sizeof(*nb));
        nl = realloc(out->root_len, (out->nroots + 1) * sizeof(*nl));
        if (nb) out->root_bytes = nb;
        if (nl) out->root_len = nl;
        if (!nb || !nl)
        {
            rc = NU_E_NOMEM;
            goto done;
        }
        out->root_bytes[out->nroots] = b;
        out->root_len[out->nroots] = bl;
        out->nroots++;
        b = NULL;
        root_free(cur);
        cur = nr;
        nr = NULL;
    }
    if (cur->version < st->last_root_version)
    {
        rc = NU_E_ROOT_ROLLBACK;
        goto done;
    }
    if (cur->expires <= now)
    {
        rc = NU_E_ROOT_EXPIRED;
        goto done;
    }

    /* 2. channel */
    if (strlen(channel) < 1 || strlen(channel) > 32)
    {
        rc = NU_E_BAD_JSON;
        goto done;
    }
    for (const char *p = channel; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-'))
        {
            rc = NU_E_BAD_JSON;
            goto done;
        }
    strcpy(path, "channels/");
    strcat(path, channel);
    strcat(path, ".json");
    rc = src->fetch(src->ctx, path, NU_MAX_META_SMALL, &cb, &cbl);
    if (rc)
        goto done;
    if (!need_sigs(src, path, cb, cbl, cur, &cur->release))
    {
        rc = NU_E_BAD_SIG;                                  /* signature first: unsigned bytes are never parsed */
        goto done;
    }
    rc = nu_json_parse(cb, cbl, &cd);
    if (rc)
        goto done;
    c = nu_json_root(cd);
    if (c->type != NU_J_OBJ || !nu_jstr(nu_jget(c, "type")) || strcmp(nu_jstr(nu_jget(c, "type")), "channel") ||
        !nu_jstr(nu_jget(c, "channel")) || strcmp(nu_jstr(nu_jget(c, "channel")), channel))
    {
        rc = NU_E_CHANNEL_MISMATCH;
        goto done;
    }
    if (!spec_ok(c))
    {
        rc = NU_E_CHANNEL_SPEC;
        goto done;
    }
    if (!get_ts(c, "expires", &exp) || !get_ts(c, "signed_at", &sa) || !get_int(c, "seq", &cseq) ||
        !get_int(c, "min_release_seq", &minrel) || !(latest = nu_jget(c, "latest")) || latest->type != NU_J_OBJ ||
        !get_int(latest, "release_seq", &rseq) || !get_int(latest, "size", &lsize) || !(url = nu_jstr(nu_jget(latest, "url"))) ||
        !(lsha = nu_jstr(nu_jget(latest, "sha256"))) || !(rev = nu_jget(c, "revoked_releases")) || rev->type != NU_J_ARR)
    {
        rc = ts_bad();
        goto done;
    }
    if (exp <= now)
    {
        rc = NU_E_CHANNEL_EXPIRED;
        goto done;
    }
    if (sa > now + 86400)
    {
        rc = NU_E_CLOCK_FUTURE;
        goto done;
    }
    {
        int64_t fseq, fat;
        int fhas;

        nu_state_floor(st, channel, &fseq, &fhas, &fat);
        if (fhas && sa < fat)
        {
            rc = NU_E_CLOCK_BACK;
            goto done;
        }
        if (cseq < fseq)
        {
            rc = NU_E_STALE_CHANNEL;
            goto done;
        }
    }

    /* 3. release */
    {
        size_t ul = strlen(url);
        if (!ul || ul > 200 || strstr(url, ".."))
        {
            rc = NU_E_BAD_JSON;
            goto done;
        }
        for (size_t i = 0; i < ul; i++)
        {
            char ch = url[i];
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '/' || ch == '-'))
            {
                rc = NU_E_BAD_JSON;
                goto done;
            }
        }
        if (url[0] == '/')
        {
            rc = NU_E_BAD_JSON;
            goto done;
        }
    }
    if (lsize < 1 || lsize > (int64_t)NU_MAX_META_RELEASE)
    {
        rc = NU_E_TOO_BIG;
        goto done;
    }
    rc = src->fetch(src->ctx, url, (size_t)lsize, &rb, &rbl);        /* bounded by the signed size */
    if (rc)
        goto done;
    nu_sha256_buf(rb, rbl, digest);
    nu_hex(digest, 32, hex);
    if ((int64_t)rbl != lsize || strcmp(hex, lsha))
    {
        rc = NU_E_HASH_MISMATCH;
        goto done;
    }
    if (!need_sigs(src, url, rb, rbl, cur, &cur->release))
    {
        rc = NU_E_BAD_SIG;
        goto done;
    }
    rc = nu_release_parse(rb, rbl, &rel);
    if (rc)
        goto done;
    if (rel->seq != rseq)
    {
        rc = NU_E_SEQ_MISMATCH;
        goto done;
    }
    for (size_t i = 0; i < rev->count; i++)
        if (rev->items[i].type == NU_J_INT && rev->items[i].num == rseq)
        {
            rc = NU_E_REVOKED;
            goto done;
        }
    if (rseq < minrel)
    {
        rc = NU_E_BELOW_MIN;
        goto done;
    }
    if (rseq < st->installed_seq)
    {
        rc = NU_E_RELEASE_OLDER;
        goto done;
    }
    mbase = rel->min_base_seq;
    if (st->installed_seq < mbase)
    {
        rc = NU_E_BASE_TOO_OLD;
        goto done;
    }

    out->root_version = cur->version;
    out->channel_seq = cseq;
    out->signed_at = sa;
    out->http_allowed = cur->allow_http;
    out->release = rel;
    out->release_bytes = rb;
    out->release_len = rbl;
    out->root = cur;
    rel = NULL;
    rb = NULL;
    cur = NULL;
    rc = NU_OK;
done:
    free(b);
    free(cb);
    free(rb);
    nu_json_free(cd);
    root_free(nr);
    root_free(cur);
    nu_release_free(rel);
    if (rc)
        nu_verified_free(out);
    if (rc == NU_E_BASE_TOO_OLD)
        out->need_base = mbase;
    return rc;
}

size_t nu_root_mirrors(const nu_root *r, const char *const **list)
{
    *list = r->mirrors;
    return r->nmirrors;
}

const char *nu_root_min_engine(const nu_root *r)
{
    return r->min_engine ? r->min_engine : "0";
}

int nu_root_allows_http(const uint8_t *buf, size_t len, const char *const *test_ids, size_t ntest)
{
    nu_root *r = NULL;
    int allow = 0;

    if (!ntest || !test_ids || root_parse(buf, len, &r))
        return 0;
    if (r->allow_http && r->nkeys && root_keys(r) == NU_OK)
    {
        allow = 1;
        for (size_t i = 0; i < r->nkeys && allow; i++)
        {
            size_t k;
            for (k = 0; k < ntest; k++)
                if (!strcmp(test_ids[k], r->keys[i].id))
                    break;
            if (k == ntest)
                allow = 0;                                  /* a key that is not test material: the field is ignored */
        }
    }
    root_free(r);
    return allow;
}

/* the mirrors a root file names, as copies (the caller frees each string and the array); the file is not verified here */
int nu_root_file_mirrors(const uint8_t *buf, size_t len, char ***list, size_t *n)
{
    nu_root *r = NULL;
    int rc = root_parse(buf, len, &r);
    char **l;

    *list = NULL;
    *n = 0;
    if (rc)
        return rc;
    l = calloc(r->nmirrors ? r->nmirrors : 1, sizeof(char *));
    if (!l)
    {
        root_free(r);
        return NU_E_NOMEM;
    }
    for (size_t i = 0; i < r->nmirrors; i++)
    {
        size_t ml = strlen(r->mirrors[i]) + 1;

        l[i] = malloc(ml);
        if (l[i])
            memcpy(l[i], r->mirrors[i], ml);
        else
        {
            for (size_t k = 0; k < i; k++)
                free(l[k]);
            free(l);
            root_free(r);
            return NU_E_NOMEM;
        }
    }
    *n = r->nmirrors;
    *list = l;
    root_free(r);
    return NU_OK;
}

/* ---- blobs ---- */
int nu_verify_blob(const nu_file *f, const uint8_t *blob, size_t bloblen, nu_sink_fn sink, void *ctx)
{
    uint8_t digest[32];
    nu_sha256 sh;
    z_stream z;
    uint8_t out[16384];
    uint64_t total = 0;
    int zr, rc = NU_OK;

    if ((uint64_t)bloblen != f->blob_size || (uint64_t)bloblen > 0xFFFFFFFFu)
        return NU_E_BLOB_SIZE;
    nu_sha256_buf(blob, bloblen, digest);
    if (memcmp(digest, f->blob_sha256, 32))
        return NU_E_BLOB_HASH;

    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, 15 + 16) != Z_OK)                  /* gzip only */
        return NU_E_NOMEM;
    nu_sha256_init(&sh);
    z.next_in = (Bytef *)blob;
    z.avail_in = (uInt)bloblen;                              /* blobs are far below 4 GiB; checked by the callers' size caps */
    do
    {
        size_t got;
        z.next_out = out;
        z.avail_out = sizeof(out);
        zr = inflate(&z, Z_NO_FLUSH);
        if (zr != Z_OK && zr != Z_STREAM_END)
        {
            rc = NU_E_FILE_HASH;
            break;
        }
        got = sizeof(out) - z.avail_out;
        total += got;
        if (total > f->size)
        {
            rc = NU_E_FILE_SIZE;                             /* bounded: never produce more than the signed size */
            break;
        }
        nu_sha256_update(&sh, out, got);
        if (sink && got && sink(ctx, out, got))
        {
            rc = NU_E_NOMEM;
            break;
        }
        if (zr == Z_OK && got == 0 && z.avail_in == 0)
        {
            rc = NU_E_FILE_HASH;                             /* truncated stream */
            break;
        }
    } while (zr != Z_STREAM_END);
    if (!rc && z.avail_in != 0)
        rc = NU_E_FILE_HASH;                                 /* data after the end of the gzip stream */
    inflateEnd(&z);
    nu_sha256_final(&sh, digest);
    if (rc)
        return rc;
    if (total != f->size)
        return NU_E_FILE_SIZE;
    if (memcmp(digest, f->sha256, 32))
        return NU_E_FILE_HASH;
    return NU_OK;
}

/* ---- the persisted root chain ---- */
#define ROOTCACHE_MAX_FILES (2 * NU_MAX_ROOT_STEPS)

void nu_rootcache_free(nu_rootcache *c)
{
    for (size_t i = 0; i < c->n; i++)
    {
        free(c->path[i]);
        free(c->data[i]);
    }
    free(c->path);
    free(c->data);
    free(c->len);
    memset(c, 0, sizeof(*c));
}

/* "root/<digits>.root.json" with an optional ".sig" */
static int rootcache_path_ok(const char *p)
{
    size_t i = 5;

    if (strncmp(p, "root/", 5))
        return 0;
    if (p[i] < '1' || p[i] > '9')
        return 0;
    while (p[i] >= '0' && p[i] <= '9')
        i++;
    if (i - 5 > 18 || strncmp(p + i, ".root.json", 10))
        return 0;
    i += 10;
    return !p[i] || !strcmp(p + i, ".sig");
}

static int rootcache_add(nu_rootcache *c, const char *path, const uint8_t *data, size_t len)
{
    char **np;
    uint8_t **nd;
    size_t *nl;

    for (size_t i = 0; i < c->n; i++)
        if (!strcmp(c->path[i], path))
            return NU_OK;                                   /* the first answer of a walk stays */
    if (c->n >= ROOTCACHE_MAX_FILES)
        return NU_E_TOO_BIG;
    np = realloc(c->path, (c->n + 1) * sizeof(*np));
    if (np) c->path = np;
    nd = realloc(c->data, (c->n + 1) * sizeof(*nd));
    if (nd) c->data = nd;
    nl = realloc(c->len, (c->n + 1) * sizeof(*nl));
    if (nl) c->len = nl;
    if (!np || !nd || !nl)
        return NU_E_NOMEM;
    c->path[c->n] = malloc(strlen(path) + 1);
    c->data[c->n] = malloc(len ? len : 1);
    if (!c->path[c->n] || !c->data[c->n])
    {
        free(c->path[c->n]);
        free(c->data[c->n]);
        return NU_E_NOMEM;
    }
    strcpy(c->path[c->n], path);
    if (len) memcpy(c->data[c->n], data, len);
    c->len[c->n] = len;
    c->n++;
    return NU_OK;
}

int nu_rootcache_parse(const uint8_t *buf, size_t len, nu_rootcache *c)
{
    nu_json_doc *d = NULL;
    const nu_jv *r, *v, *files;
    int rc;

    memset(c, 0, sizeof(*c));
    rc = nu_json_parse(buf, len, &d);
    if (rc)
        return rc;
    r = nu_json_root(d);
    if (r->type != NU_J_OBJ || !(v = nu_jget(r, "v")) || v->type != NU_J_INT || v->num != 1 ||
        !(files = nu_jget(r, "files")) || files->type != NU_J_ARR || files->count > ROOTCACHE_MAX_FILES)
    {
        nu_json_free(d);
        return NU_E_BAD_JSON;
    }
    for (size_t i = 0; i < files->count && !rc; i++)
    {
        const nu_jv *e = &files->items[i];
        const char *p = e->type == NU_J_OBJ ? nu_jstr(nu_jget(e, "p")) : NULL;
        const char *hx = e->type == NU_J_OBJ ? nu_jstr(nu_jget(e, "h")) : NULL;
        size_t hl = hx ? strlen(hx) : 1;
        uint8_t *b;

        if (!p || !hx || (hl & 1) || !rootcache_path_ok(p) || hl / 2 > NU_MAX_META_SMALL)
        {
            rc = NU_E_BAD_JSON;
            break;
        }
        b = malloc(hl / 2 + 1);
        if (!b) { rc = NU_E_NOMEM; break; }
        if (hl && !nu_unhex(hx, b, hl / 2))
            rc = NU_E_BAD_JSON;
        else
            rc = rootcache_add(c, p, b, hl / 2);
        free(b);
    }
    nu_json_free(d);
    if (rc)
        nu_rootcache_free(c);
    return rc;
}

static size_t rc_put(char *p, size_t n, const char *t)
{
    size_t l = strlen(t);

    memcpy(p + n, t, l);
    return n + l;
}

int nu_rootcache_format(const nu_rootcache *c, uint8_t **out, size_t *outlen)
{
    size_t cap = 64, n = 0;
    char *p;

    for (size_t i = 0; i < c->n; i++)
        cap += strlen(c->path[i]) + 2 * c->len[i] + 24;
    p = malloc(cap);
    if (!p)
        return NU_E_NOMEM;
    n = rc_put(p, n, "{\"v\":1,\"files\":[");
    for (size_t i = 0; i < c->n; i++)
    {
        n = rc_put(p, n, i ? ",{\"p\":\"" : "{\"p\":\"");
        n = rc_put(p, n, c->path[i]);
        n = rc_put(p, n, "\",\"h\":\"");
        nu_hex(c->data[i], c->len[i], p + n);
        n += 2 * c->len[i];
        n = rc_put(p, n, "\"}");
    }
    n = rc_put(p, n, "]}\n");
    *out = (uint8_t *)p;
    *outlen = n;
    return NU_OK;
}

int nu_rootcache_equal(const nu_rootcache *a, const nu_rootcache *b)
{
    if (a->n != b->n)
        return 0;
    for (size_t i = 0; i < a->n; i++)
    {
        size_t k;

        for (k = 0; k < b->n; k++)
            if (!strcmp(a->path[i], b->path[k]))
                break;
        if (k == b->n || a->len[i] != b->len[k] || (a->len[i] && memcmp(a->data[i], b->data[k], a->len[i])))
            return 0;
    }
    return 1;
}

static int chainsrc_fetch(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len)
{
    nu_chainsrc *s = ctx;
    int rc = s->base.fetch(s->base.ctx, rel, maxlen, data, len);

    if (rc == NU_E_MISSING && s->cache && rootcache_path_ok(rel))
        for (size_t i = 0; i < s->cache->n; i++)
            if (!strcmp(s->cache->path[i], rel))
            {
                if (s->cache->len[i] > maxlen)
                    return NU_E_TOO_BIG;
                *data = malloc(s->cache->len[i] ? s->cache->len[i] : 1);
                if (!*data)
                    return NU_E_NOMEM;
                if (s->cache->len[i]) memcpy(*data, s->cache->data[i], s->cache->len[i]);
                *len = s->cache->len[i];
                s->used = 1;
                rc = NU_OK;
                break;
            }
    if (rc == NU_OK && rootcache_path_ok(rel))
        rootcache_add(&s->rec, rel, *data, *len);
    return rc;
}

void nu_chainsrc_init(nu_chainsrc *s, const nu_source *base, const nu_rootcache *cache)
{
    memset(s, 0, sizeof(*s));
    s->base = *base;
    s->cache = cache;
    s->pub.fetch = chainsrc_fetch;
    s->pub.ctx = s;
}

void nu_chainsrc_free(nu_chainsrc *s)
{
    nu_rootcache_free(&s->rec);
}
