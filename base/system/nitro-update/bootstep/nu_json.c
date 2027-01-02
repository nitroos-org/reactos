/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Strict JSON parser: UTF-8 validated, no duplicate keys, integers only, bounded depth and size
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"

typedef struct arena_chunk { struct arena_chunk *next; size_t used, cap; } arena_chunk;

struct nu_json_doc
{
    arena_chunk *chunks;
    nu_jv        root;
    size_t       nodes;
};

typedef struct parser
{
    const uint8_t *p, *end;
    nu_json_doc   *doc;
    int            err;
} parser;

#define ALIGN8(n) (((n) + 7u) & ~(size_t)7u)

static void *arena_alloc(nu_json_doc *d, size_t n)
{
    arena_chunk *c = d->chunks;
    size_t need = ALIGN8(n ? n : 1);
    if (!c || c->cap - c->used < need)
    {
        size_t cap = need > 65536 ? need : 65536;
        c = malloc(sizeof(*c) + cap);
        if (!c)
            return NULL;
        c->next = d->chunks;
        c->used = 0;
        c->cap = cap;
        d->chunks = c;
    }
    void *r = (uint8_t *)(c + 1) + c->used;
    c->used += need;
    return r;
}

static int fail(parser *ps, int code)
{
    if (!ps->err)
        ps->err = code;
    return 0;
}

static void skip_ws(parser *ps)
{
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r'))
        ps->p++;
}

/* append a code point as UTF-8 */
static size_t put_utf8(uint8_t *o, uint32_t cp)
{
    if (cp < 0x80) { o[0] = (uint8_t)cp; return 1; }
    if (cp < 0x800) { o[0] = 0xC0 | (cp >> 6); o[1] = 0x80 | (cp & 0x3F); return 2; }
    if (cp < 0x10000) { o[0] = 0xE0 | (cp >> 12); o[1] = 0x80 | ((cp >> 6) & 0x3F); o[2] = 0x80 | (cp & 0x3F); return 3; }
    o[0] = 0xF0 | (cp >> 18); o[1] = 0x80 | ((cp >> 12) & 0x3F); o[2] = 0x80 | ((cp >> 6) & 0x3F); o[3] = 0x80 | (cp & 0x3F);
    return 4;
}

static int hex4(const uint8_t *p, uint32_t *v)
{
    uint32_t r = 0;
    for (int i = 0; i < 4; i++)
    {
        uint8_t c = p[i];
        r <<= 4;
        if (c >= '0' && c <= '9') r |= c - '0';
        else if (c >= 'a' && c <= 'f') r |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') r |= c - 'A' + 10;
        else return 0;
    }
    *v = r;
    return 1;
}

/* validates one UTF-8 sequence starting at p (first byte >= 0x80); returns its length or 0 */
static size_t utf8_len(const uint8_t *p, const uint8_t *end)
{
    uint8_t c = *p;
    if (c >= 0xC2 && c <= 0xDF)
        return (end - p >= 2 && (p[1] & 0xC0) == 0x80) ? 2 : 0;
    if (c >= 0xE0 && c <= 0xEF)
    {
        if (end - p < 3 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return 0;
        if (c == 0xE0 && p[1] < 0xA0) return 0;         /* overlong */
        if (c == 0xED && p[1] > 0x9F) return 0;         /* surrogates */
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4)
    {
        if (end - p < 4 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return 0;
        if (c == 0xF0 && p[1] < 0x90) return 0;
        if (c == 0xF4 && p[1] > 0x8F) return 0;
        return 4;
    }
    return 0;
}

/* parses a string at ps->p (on the opening quote); result allocated in the arena */
static int parse_string(parser *ps, const char **str, size_t *outlen)
{
    const uint8_t *p = ps->p + 1;
    size_t cap = 0, n = 0;
    const uint8_t *q;
    char *buf;

    /* the decoded string is never longer than the source text */
    for (q = p; q < ps->end && *q != '"'; q++)
        if (*q == '\\' && q + 1 < ps->end)
            q++;
    if (q >= ps->end)
        return fail(ps, NU_E_BAD_JSON);
    cap = (size_t)(q - p) + 1;
    buf = arena_alloc(ps->doc, cap);
    if (!buf)
        return fail(ps, NU_E_NOMEM);

    while (p < ps->end)
    {
        uint8_t c = *p;
        if (c == '"')
        {
            buf[n] = 0;
            *str = buf;
            *outlen = n;
            ps->p = p + 1;
            return 1;
        }
        if (c < 0x20)
            return fail(ps, NU_E_BAD_JSON);
        if (c == '\\')
        {
            if (++p >= ps->end)
                return fail(ps, NU_E_BAD_JSON);
            switch (*p)
            {
                case '"': buf[n++] = '"'; p++; break;
                case '\\': buf[n++] = '\\'; p++; break;
                case '/': buf[n++] = '/'; p++; break;
                case 'b': buf[n++] = '\b'; p++; break;
                case 'f': buf[n++] = '\f'; p++; break;
                case 'n': buf[n++] = '\n'; p++; break;
                case 'r': buf[n++] = '\r'; p++; break;
                case 't': buf[n++] = '\t'; p++; break;
                case 'u':
                {
                    uint32_t cp, lo;
                    if (ps->end - p < 5 || !hex4(p + 1, &cp))
                        return fail(ps, NU_E_BAD_JSON);
                    p += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF)
                    {
                        if (ps->end - p < 6 || p[0] != '\\' || p[1] != 'u' || !hex4(p + 2, &lo) || lo < 0xDC00 || lo > 0xDFFF)
                            return fail(ps, NU_E_BAD_JSON);
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                    else if (cp >= 0xDC00 && cp <= 0xDFFF)
                        return fail(ps, NU_E_BAD_JSON);
                    if (cp == 0)
                        return fail(ps, NU_E_BAD_JSON);     /* no NUL inside a string */
                    n += put_utf8((uint8_t *)buf + n, cp);
                    break;
                }
                default:
                    return fail(ps, NU_E_BAD_JSON);
            }
            continue;
        }
        if (c >= 0x80)
        {
            size_t l = utf8_len(p, ps->end);
            if (!l)
                return fail(ps, NU_E_BAD_JSON);
            memcpy(buf + n, p, l);
            n += l;
            p += l;
            continue;
        }
        buf[n++] = (char)c;
        p++;
    }
    return fail(ps, NU_E_BAD_JSON);
}

static int parse_value(parser *ps, nu_jv *out, int depth);

static int parse_int(parser *ps, nu_jv *out)
{
    const uint8_t *p = ps->p;
    int neg = 0;
    uint64_t v = 0;
    size_t digits = 0;

    if (p < ps->end && *p == '-') { neg = 1; p++; }
    if (p >= ps->end || *p < '0' || *p > '9')
        return fail(ps, NU_E_BAD_JSON);
    if (*p == '0' && p + 1 < ps->end && p[1] >= '0' && p[1] <= '9')
        return fail(ps, NU_E_BAD_JSON);                     /* leading zero */
    while (p < ps->end && *p >= '0' && *p <= '9')
    {
        uint64_t d = *p - '0';
        if (v > (UINT64_MAX - d) / 10 || ++digits > 19)
            return fail(ps, NU_E_BAD_JSON);
        v = v * 10 + d;
        p++;
    }
    if (p < ps->end && (*p == '.' || *p == 'e' || *p == 'E'))
        return fail(ps, NU_E_BAD_JSON);                     /* integers only */
    if (v > (uint64_t)INT64_MAX + (neg ? 1u : 0u))
        return fail(ps, NU_E_BAD_JSON);
    out->type = NU_J_INT;
    out->num = neg ? (int64_t)(0 - v) : (int64_t)v;
    ps->p = p;
    return 1;
}

static int literal(parser *ps, const char *lit)
{
    size_t n = strlen(lit);
    if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, lit, n))
        return fail(ps, NU_E_BAD_JSON);
    ps->p += n;
    return 1;
}

typedef struct vec { nu_jv *v; const char **k; size_t n, cap; } vec;

static int vec_push(vec *a, int want_keys, const nu_jv *item, const char *key)
{
    if (a->n == a->cap)
    {
        size_t nc = a->cap ? a->cap * 2 : 8;
        nu_jv *nv = realloc(a->v, nc * sizeof(*nv));
        if (!nv)
            return 0;
        a->v = nv;
        if (want_keys)
        {
            const char **nk = realloc(a->k, nc * sizeof(*nk));
            if (!nk)
                return 0;
            a->k = nk;
        }
        a->cap = nc;
    }
    a->v[a->n] = *item;
    if (want_keys)
        a->k[a->n] = key;
    a->n++;
    return 1;
}

static int cmp_key(const void *x, const void *y)
{
    return strcmp(*(const char *const *)x, *(const char *const *)y);
}

static int parse_container(parser *ps, nu_jv *out, int depth, int is_obj)
{
    vec a = { 0 };
    uint8_t close = is_obj ? '}' : ']';
    int ok = 0;

    ps->p++;                                                /* [ or { */
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == close)
    {
        ps->p++;
    }
    else for (;;)
    {
        nu_jv item = { 0 };
        const char *key = NULL;
        size_t klen = 0;

        skip_ws(ps);
        if (is_obj)
        {
            if (ps->p >= ps->end || *ps->p != '"' || !parse_string(ps, &key, &klen))
            {
                fail(ps, NU_E_BAD_JSON);
                goto done;
            }
            if (a.n >= 4096)
            {
                fail(ps, NU_E_BAD_JSON);                    /* metadata objects are small; also bounds the duplicate check */
                goto done;
            }
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':')
            {
                fail(ps, NU_E_BAD_JSON);
                goto done;
            }
            ps->p++;
        }
        if (!parse_value(ps, &item, depth + 1))
            goto done;
        if (!vec_push(&a, is_obj, &item, key))
        {
            fail(ps, NU_E_NOMEM);
            goto done;
        }
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == ',')
        {
            ps->p++;
            continue;
        }
        if (ps->p < ps->end && *ps->p == close)
        {
            ps->p++;
            break;
        }
        fail(ps, NU_E_BAD_JSON);
        goto done;
    }

    if (is_obj && a.n > 1)
    {
        /* duplicate keys: sort the names, then look at neighbours (n log n; a linear scan per key cost seconds on a 1 MiB object) */
        const char **sorted = malloc(a.n * sizeof(*sorted));
        size_t i;

        if (!sorted)
        {
            fail(ps, NU_E_NOMEM);
            goto done;
        }
        memcpy(sorted, a.k, a.n * sizeof(*sorted));
        qsort(sorted, a.n, sizeof(*sorted), cmp_key);
        for (i = 1; i < a.n; i++)
            if (!strcmp(sorted[i - 1], sorted[i]))
                break;
        free(sorted);
        if (i < a.n)
        {
            fail(ps, NU_E_BAD_JSON);                        /* duplicate key */
            goto done;
        }
    }

    out->type = is_obj ? NU_J_OBJ : NU_J_ARR;
    out->count = a.n;
    if (a.n)
    {
        out->items = arena_alloc(ps->doc, a.n * sizeof(nu_jv));
        if (is_obj)
            out->keys = arena_alloc(ps->doc, a.n * sizeof(char *));
        if (!out->items || (is_obj && !out->keys))
        {
            fail(ps, NU_E_NOMEM);
            goto done;
        }
        memcpy(out->items, a.v, a.n * sizeof(nu_jv));
        if (is_obj)
            memcpy(out->keys, a.k, a.n * sizeof(char *));
    }
    ok = 1;
done:
    free(a.v);
    free(a.k);
    return ok;
}

static int parse_value(parser *ps, nu_jv *out, int depth)
{
    if (depth >= NU_JSON_MAX_DEPTH)
        return fail(ps, NU_E_BAD_JSON);
    if (++ps->doc->nodes > NU_JSON_MAX_NODES)
        return fail(ps, NU_E_BAD_JSON);
    skip_ws(ps);
    if (ps->p >= ps->end)
        return fail(ps, NU_E_BAD_JSON);
    switch (*ps->p)
    {
        case '{': return parse_container(ps, out, depth, 1);
        case '[': return parse_container(ps, out, depth, 0);
        case '"':
            out->type = NU_J_STR;
            return parse_string(ps, &out->str, &out->len);
        case 't': out->type = NU_J_BOOL; out->num = 1; return literal(ps, "true");
        case 'f': out->type = NU_J_BOOL; out->num = 0; return literal(ps, "false");
        case 'n': out->type = NU_J_NULL; return literal(ps, "null");
        default: return parse_int(ps, out);
    }
}

int nu_json_parse(const uint8_t *buf, size_t len, nu_json_doc **doc)
{
    parser ps;
    nu_json_doc *d = calloc(1, sizeof(*d));

    *doc = NULL;
    if (!d)
        return NU_E_NOMEM;
    ps.p = buf;
    ps.end = buf + len;
    ps.doc = d;
    ps.err = 0;
    if (parse_value(&ps, &d->root, 0))
    {
        skip_ws(&ps);
        if (ps.p != ps.end)
            ps.err = NU_E_BAD_JSON;                         /* trailing data */
    }
    if (ps.err || !d->root.type)
    {
        int e = ps.err ? ps.err : NU_E_BAD_JSON;
        nu_json_free(d);
        return e;
    }
    *doc = d;
    return NU_OK;
}

const nu_jv *nu_json_root(const nu_json_doc *doc)
{
    return &doc->root;
}

void nu_json_free(nu_json_doc *doc)
{
    arena_chunk *c, *n;
    if (!doc)
        return;
    for (c = doc->chunks; c; c = n)
    {
        n = c->next;
        free(c);
    }
    free(doc);
}

const nu_jv *nu_jget(const nu_jv *obj, const char *key)
{
    if (!obj || obj->type != NU_J_OBJ)
        return NULL;
    for (size_t i = 0; i < obj->count; i++)
        if (!strcmp(obj->keys[i], key))
            return &obj->items[i];
    return NULL;
}

const char *nu_jstr(const nu_jv *v)
{
    return v && v->type == NU_J_STR ? v->str : NULL;
}
