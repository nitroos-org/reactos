/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads and checks the records of the package worker
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The worker may be under the control of the package it reads, so nothing it sends is believed: every length is
 * bounded before memory is taken, every record has its place, every name passes the path rules again, and data
 * never exceeds the size the table gave.
 */

#include <windows.h>
#include <wincrypt.h>
#include <winerror.h>
#include <wchar.h>
#include "appxpkg.h"
#include "appxhost.h"

#define MAX_TABLE_UNITS     (32 * 1024 * 1024)      /* UTF-16 units of all names of a table */
#define MAX_FOOTPRINT_SIZE  ((ULONGLONG)256 * 1024 * 1024)

struct appxrec_state
{
    struct appxrec_package package;
    struct appxrec_table table;
    BYTE *record;
    DWORD record_size;
};

/* ---- a record's bytes, read with bounds ---- */

struct cursor
{
    const BYTE *p, *end;
    BOOL bad;
};

static DWORD get32(struct cursor *c)
{
    DWORD v;

    if (c->end - c->p < 4) { c->bad = TRUE; return 0; }
    v = c->p[0] | (c->p[1] << 8) | (c->p[2] << 16) | ((DWORD)c->p[3] << 24);
    c->p += 4;
    return v;
}

static WORD get16(struct cursor *c)
{
    WORD v;

    if (c->end - c->p < 2) { c->bad = TRUE; return 0; }
    v = c->p[0] | (c->p[1] << 8);
    c->p += 2;
    return v;
}

static ULONGLONG get64(struct cursor *c)
{
    ULONGLONG low = get32(c);

    return low | ((ULONGLONG)get32(c) << 32);
}

/* A string: its length, then the units. Returns a NUL-terminated copy (NULL: malformed or no memory; c->bad set
 * for the first). MAX: the most units taken. NUL inside a string is refused. */
static WCHAR *get_string(struct cursor *c, DWORD max, DWORD *length, BOOL *no_memory)
{
    DWORD len = get32(c), i;
    WCHAR *s;

    if (c->bad || len > max || (SIZE_T)(c->end - c->p) < (SIZE_T)len * 2)
    {
        c->bad = TRUE;
        return NULL;
    }
    s = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)len + 1) * sizeof(WCHAR));
    if (!s)
    {
        *no_memory = TRUE;
        c->bad = TRUE;
        return NULL;
    }
    for (i = 0; i < len; i++)
    {
        s[i] = (WCHAR)(c->p[2 * i] | (c->p[2 * i + 1] << 8));
        if (!s[i])
        {
            HeapFree(GetProcessHeap(), 0, s);
            c->bad = TRUE;
            return NULL;
        }
    }
    s[len] = 0;
    c->p += (SIZE_T)len * 2;
    if (length) *length = len;
    return s;
}

void appxrec_free_package(struct appxrec_package *p)
{
    DWORD i;
#define F(x) HeapFree(GetProcessHeap(), 0, x)
    F(p->name); F(p->publisher); F(p->resource_id); F(p->display_name); F(p->publisher_display_name); F(p->logo);
    for (i = 0; p->applications && i < p->application_count; i++)
    {
        F(p->applications[i].id); F(p->applications[i].executable); F(p->applications[i].display_name);
    }
    F(p->applications);
    for (i = 0; p->extensions && i < p->extension_count; i++)
    {
        F(p->extensions[i].category); F(p->extensions[i].name); F(p->extensions[i].value);
    }
    F(p->extensions);
#undef F
    memset(p, 0, sizeof(*p));
}

static void free_table(struct appxrec_table *t)
{
    DWORD i;

    for (i = 0; t->files && i < t->count; i++)
        HeapFree(GetProcessHeap(), 0, t->files[i].path);
    HeapFree(GetProcessHeap(), 0, t->files);
    memset(t, 0, sizeof(*t));
}

void appxrec_free(struct appxrec_state *state)
{
    if (!state) return;
    appxrec_free_package(&state->package);
    free_table(&state->table);
    HeapFree(GetProcessHeap(), 0, state->record);
    HeapFree(GetProcessHeap(), 0, state);
}

const struct appxrec_package *appxrec_get_package(const struct appxrec_state *state) { return &state->package; }
const struct appxrec_table *appxrec_get_table(const struct appxrec_state *state) { return &state->table; }

/* ---- PACKAGE ---- */

#define ONE_OF(f, a, b, c) (((f) & ((a) | (b) | (c))) && !(((f) & ((a) | (b) | (c))) & (((f) & ((a) | (b) | (c))) - 1)))

/* what the worker says about one extension, for its kind: a closed set of flags and nothing where nothing belongs */
static BOOL check_extension(const struct appxrec_package *p, const struct appxrec_extension *e)
{
    DWORD f = e->flags;

    if (e->kind > APPXPKG_EXTENSION_FIREWALL_RULE) return FALSE;
    if (e->kind == APPXPKG_EXTENSION_FIREWALL_RULE)
    {
        DWORD dir = f & (APPXPKG_FW_IN | APPXPKG_FW_OUT), proto = f & (APPXPKG_FW_TCP | APPXPKG_FW_UDP);

        if (e->application != APPXPKG_PACKAGE_LEVEL) return FALSE;
        if (f & ~(APPXPKG_FW_IN | APPXPKG_FW_OUT | APPXPKG_FW_TCP | APPXPKG_FW_UDP | APPXPKG_FW_DOMAIN |
                  APPXPKG_FW_PRIVATE | APPXPKG_FW_PUBLIC))
            return FALSE;
        if (!dir || (dir & (dir - 1)) || !proto || (proto & (proto - 1))) return FALSE;
        if (!(f & (APPXPKG_FW_DOMAIN | APPXPKG_FW_PRIVATE | APPXPKG_FW_PUBLIC))) return FALSE;
        if (e->port_min > 65535 || e->port_max > 65535 || e->port_min > e->port_max) return FALSE;
        if (e->remote_min > 65535 || e->remote_max > 65535 || e->remote_min > e->remote_max) return FALSE;
        if (e->value[0]) return FALSE;
        return TRUE;
    }
    if (e->application >= p->application_count) return FALSE;
    if (e->port_min || e->port_max || e->remote_min || e->remote_max) return FALSE;
    if (e->kind == APPXPKG_EXTENSION_SERVICE)
    {
        if (f & ~(APPXPKG_SVC_START_AUTO | APPXPKG_SVC_START_MANUAL | APPXPKG_SVC_START_DISABLED |
                  APPXPKG_SVC_LOCAL_SYSTEM | APPXPKG_SVC_LOCAL_SERVICE | APPXPKG_SVC_NETWORK_SERVICE))
            return FALSE;
        if (!ONE_OF(f, APPXPKG_SVC_START_AUTO, APPXPKG_SVC_START_MANUAL, APPXPKG_SVC_START_DISABLED)) return FALSE;
        if (!ONE_OF(f, APPXPKG_SVC_LOCAL_SYSTEM, APPXPKG_SVC_LOCAL_SERVICE, APPXPKG_SVC_NETWORK_SERVICE)) return FALSE;
        /* the account needs its capability, whatever the worker says about the manifest (S2): LocalSystem the
         * localSystemServices one, the other two packagedServices */
        if ((f & APPXPKG_SVC_LOCAL_SYSTEM) && !(p->capability_set & APPXPKG_CAP_LOCAL_SYSTEM_SERVICES)) return FALSE;
        if ((f & (APPXPKG_SVC_LOCAL_SERVICE | APPXPKG_SVC_NETWORK_SERVICE)) && !(p->capability_set & APPXPKG_CAP_PACKAGED_SERVICES)) return FALSE;
        return appxpkg_service_name_valid(NULL, e->name, (DWORD)wcslen(e->name)) && e->value[0];
    }
    if (e->kind == APPXPKG_EXTENSION_ALIAS) return !f;       /* the value is the alias target, checked against the table */
    if (e->value[0]) return FALSE;
    if (e->kind == APPXPKG_EXTENSION_STARTUP_TASK) return !(f & ~APPXPKG_EXT_ENABLED);
    return !f;
}

/* the numbers of a summary, which bound what is taken for it */
static BOOL header_ok(const struct appxrec_package *p)
{
    return p->architecture <= APPXPKG_ARCH_X64 && p->full_trust_capability <= 1 &&
           p->application_count <= APPXPKG_MAX_APPLICATIONS && p->extension_count <= APPXPKG_MAX_EXTENSIONS &&
           p->capabilities <= APPXPKG_MAX_CAPABILITIES && !(p->capability_set & ~APPXPKG_CAP_ALL);
}

/* What a summary must be, whoever made it (the worker, or the service from the signed manifest): every string is there, the names are
 * not empty, every extension has what its kind allows, and the paths pass the path rule. Works out needs_elevation. The executables are
 * checked against the table once it is complete (check_table). */
static DWORD validate_package(struct appxrec_package *p)
{
    DWORD i;

    if (!header_ok(p) || !p->name || !p->publisher || !p->resource_id || !p->display_name || !p->publisher_display_name || !p->logo)
        return ERROR_INSTALL_FAILED;
    if (!p->name[0] || !p->publisher[0]) return ERROR_INSTALL_FAILED;
    p->needs_elevation = FALSE;
    for (i = 0; i < p->application_count; i++)
    {
        const struct appxrec_application *a = &p->applications[i];

        if (!a->id || !a->executable || !a->display_name || a->kind > APPXPKG_APP_UWP) return ERROR_INSTALL_FAILED;
        if (!a->id[0] || !a->executable[0]) return ERROR_INSTALL_FAILED;
    }
    for (i = 0; i < p->extension_count; i++)
    {
        const struct appxrec_extension *e = &p->extensions[i];

        if (!e->category || !e->name || !e->value) return ERROR_INSTALL_FAILED;
        if (!check_extension(p, e)) return ERROR_INSTALL_FAILED;
        if (e->kind == APPXPKG_EXTENSION_SERVICE || e->kind == APPXPKG_EXTENSION_FIREWALL_RULE) p->needs_elevation = TRUE;
    }
    if (p->capability_set & (APPXPKG_CAP_LOCAL_SYSTEM_SERVICES | APPXPKG_CAP_PACKAGED_SERVICES)) p->needs_elevation = TRUE;
    /* the paths the manifest names pass the same rule as the package's files */
    if (p->logo[0] && appxpkg_check_path(p->logo, (DWORD)wcslen(p->logo))) return ERROR_INSTALL_FAILED;
    return ERROR_SUCCESS;
}

/* the counts are read here; the executables are checked against the table once it is complete */
static DWORD parse_package(struct appxrec_state *st, const BYTE *data, DWORD len)
{
    struct appxrec_package *p = &st->package;
    struct cursor c = { data, data + len, FALSE };
    BOOL no_memory = FALSE;
    DWORD i, code;

    p->architecture = get32(&c);
    for (i = 0; i < 4; i++) p->version[i] = get16(&c);
    for (i = 0; i < 4; i++) p->min_version[i] = get16(&c);
    p->full_trust_capability = get32(&c);
    p->capabilities = get32(&c);
    p->capability_set = get32(&c);
    p->application_count = get32(&c);
    p->extension_count = get32(&c);
    if (c.bad || !header_ok(p)) return ERROR_INSTALL_FAILED;
    p->name = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    p->publisher = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    p->resource_id = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    p->display_name = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    p->publisher_display_name = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    p->logo = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
    if (c.bad) return no_memory ? ERROR_OUTOFMEMORY : ERROR_INSTALL_FAILED;

    p->applications = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (p->application_count + 1) * sizeof(*p->applications));
    p->extensions = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (p->extension_count + 1) * sizeof(*p->extensions));
    if (!p->applications || !p->extensions) return ERROR_OUTOFMEMORY;
    for (i = 0; i < p->application_count; i++)
    {
        struct appxrec_application *a = &p->applications[i];

        a->id = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        a->executable = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        a->display_name = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        a->file = get32(&c);
        a->kind = get32(&c);
        a->unlisted = (a->kind & APPXW_APP_UNLISTED) != 0;
        a->kind &= ~APPXW_APP_UNLISTED;
        if (c.bad) return no_memory ? ERROR_OUTOFMEMORY : ERROR_INSTALL_FAILED;
    }
    for (i = 0; i < p->extension_count; i++)
    {
        struct appxrec_extension *e = &p->extensions[i];

        e->application = get32(&c);
        e->kind = get32(&c);
        e->category = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        e->name = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        e->value = get_string(&c, APPXW_MAX_STRING, NULL, &no_memory);
        e->flags = get32(&c);
        e->port_min = get32(&c);
        e->port_max = get32(&c);
        e->remote_min = get32(&c);
        e->remote_max = get32(&c);
        if (c.bad) return no_memory ? ERROR_OUTOFMEMORY : ERROR_INSTALL_FAILED;
    }
    if (c.p != c.end) return ERROR_INSTALL_FAILED;
    code = validate_package(p);
    return code;
}

/* ---- the summary the service makes from the signed manifest ---- */

/* a manifest string (UTF-8, from the service's own parse) as a NUL-terminated UTF-16 copy, by the conversion the worker sends it with */
static WCHAR *utf16_of(const struct appxpkg_string *s, BOOL *failed)
{
    WCHAR *w;
    int n = 0;

    if (*failed) return NULL;
    if (s->len)
    {
        n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s->text, s->len, NULL, 0);
        if (n <= 0 || n > APPXW_MAX_STRING) { *failed = TRUE; return NULL; }
    }
    w = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)n + 1) * sizeof(WCHAR));
    if (!w) { *failed = TRUE; return NULL; }
    if (n && (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s->text, s->len, w, n) != n || wmemchr(w, 0, n)))
    {
        HeapFree(GetProcessHeap(), 0, w);
        *failed = TRUE;
        return NULL;
    }
    w[n] = 0;
    return w;
}

DWORD appx_package_from_manifest(const struct appxpkg_manifest *m, struct appxrec_package *p)
{
    BOOL failed = FALSE;
    DWORD i;

    memset(p, 0, sizeof(*p));
    p->architecture = m->architecture;
    for (i = 0; i < 4; i++) { p->version[i] = m->version[i]; p->min_version[i] = m->min_version[i]; }
    p->full_trust_capability = m->full_trust_capability ? 1 : 0;
    p->capabilities = m->capabilities;
    p->capability_set = m->capability_set;
    p->application_count = m->application_count;
    p->extension_count = m->extension_count;
    if (!header_ok(p)) { memset(p, 0, sizeof(*p)); return ERROR_INSTALL_INVALID_PACKAGE; }
    p->name = utf16_of(&m->name, &failed);
    p->publisher = utf16_of(&m->publisher, &failed);
    p->resource_id = utf16_of(&m->resource_id, &failed);
    p->display_name = utf16_of(&m->display_name, &failed);
    p->publisher_display_name = utf16_of(&m->publisher_display_name, &failed);
    p->logo = utf16_of(&m->logo, &failed);
    p->applications = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)p->application_count + 1) * sizeof(*p->applications));
    p->extensions = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)p->extension_count + 1) * sizeof(*p->extensions));
    if (!p->applications || !p->extensions) failed = TRUE;
    for (i = 0; !failed && i < m->application_count; i++)
    {
        const struct appxpkg_application *src = &m->applications[i];
        struct appxrec_application *a = &p->applications[i];

        a->id = utf16_of(&src->id, &failed);
        a->executable = utf16_of(&src->executable, &failed);
        a->display_name = utf16_of(&src->display_name, &failed);
        if (!src->file) failed = TRUE;
        else a->file = src->file->entry;
        a->kind = src->kind;
        a->unlisted = !src->app_list_entry;
    }
    for (i = 0; !failed && i < m->extension_count; i++)
    {
        const struct appxpkg_extension *src = &m->extensions[i];
        struct appxrec_extension *e = &p->extensions[i];

        e->application = src->application;
        e->kind = src->kind;
        e->category = utf16_of(&src->category, &failed);
        e->name = utf16_of(&src->name, &failed);
        e->value = utf16_of(&src->value, &failed);
        e->flags = src->flags;
        e->port_min = src->port_min;
        e->port_max = src->port_max;
        e->remote_min = src->remote_min;
        e->remote_max = src->remote_max;
    }
    if (failed || validate_package(p))
    {
        appxrec_free_package(p);
        return ERROR_INSTALL_INVALID_PACKAGE;
    }
    return ERROR_SUCCESS;
}

static BOOL same_text(const WCHAR *a, const WCHAR *b)
{
    return a && b && !wcscmp(a, b);
}

BOOL appx_package_same(const struct appxrec_package *a, const struct appxrec_package *b)
{
    DWORD i;

    if (a->architecture != b->architecture || memcmp(a->version, b->version, sizeof(a->version)) ||
        memcmp(a->min_version, b->min_version, sizeof(a->min_version)) || a->full_trust_capability != b->full_trust_capability ||
        a->capabilities != b->capabilities || a->capability_set != b->capability_set || !a->needs_elevation != !b->needs_elevation ||
        a->application_count != b->application_count || a->extension_count != b->extension_count)
        return FALSE;
    if (!same_text(a->name, b->name) || !same_text(a->publisher, b->publisher) || !same_text(a->resource_id, b->resource_id) ||
        !same_text(a->display_name, b->display_name) || !same_text(a->publisher_display_name, b->publisher_display_name) ||
        !same_text(a->logo, b->logo))
        return FALSE;
    for (i = 0; i < a->application_count; i++)
    {
        const struct appxrec_application *x = &a->applications[i], *y = &b->applications[i];

        if (!same_text(x->id, y->id) || !same_text(x->executable, y->executable) || !same_text(x->display_name, y->display_name) ||
            x->file != y->file || x->kind != y->kind || x->unlisted != y->unlisted)
            return FALSE;
    }
    for (i = 0; i < a->extension_count; i++)
    {
        const struct appxrec_extension *x = &a->extensions[i], *y = &b->extensions[i];

        if (x->application != y->application || x->kind != y->kind || !same_text(x->category, y->category) ||
            !same_text(x->name, y->name) || !same_text(x->value, y->value) || x->flags != y->flags ||
            x->port_min != y->port_min || x->port_max != y->port_max || x->remote_min != y->remote_min ||
            x->remote_max != y->remote_max)
            return FALSE;
    }
    return TRUE;
}

BOOL appx_package_matches_manifest(const struct appxrec_package *p, const struct appxpkg_manifest *m)
{
    struct appxrec_package d;
    BOOL same;

    if (appx_package_from_manifest(m, &d)) return FALSE;
    same = appx_package_same(p, &d);
    appxrec_free_package(&d);
    return same;
}

/* the table is complete: names, then what the manifest names must be in it */
static DWORD check_table(struct appxrec_state *st)
{
    struct appxrec_table *t = &st->table;
    struct appxrec_package *p = &st->package;
    struct appxpkg_path *paths;
    DWORD i, status;

    paths = HeapAlloc(GetProcessHeap(), 0, t->count * sizeof(*paths));
    if (!paths) return ERROR_OUTOFMEMORY;
    for (i = 0; i < t->count; i++)
    {
        paths[i].path = t->files[i].path;
        paths[i].len = t->files[i].path_len;
    }
    status = appxpkg_check_unique(paths, t->count, NULL, NULL);
    HeapFree(GetProcessHeap(), 0, paths);
    if (status) return ERROR_INSTALL_FAILED;

    for (i = 0; i < p->application_count; i++)
    {
        struct appxrec_application *a = &p->applications[i];
        struct appxpkg_path pair[2];
        DWORD exe_len = (DWORD)wcslen(a->executable);

        if (a->file >= t->count || t->files[a->file].kind != APPXW_KIND_PAYLOAD) return ERROR_INSTALL_FAILED;
        if (appxpkg_check_path(a->executable, exe_len)) return ERROR_INSTALL_FAILED;
        /* the executable is the file the table names: the same name without case */
        pair[0].path = a->executable; pair[0].len = exe_len;
        pair[1].path = t->files[a->file].path; pair[1].len = t->files[a->file].path_len;
        if (appxpkg_check_unique(pair, 2, NULL, NULL) != APPXPKG_E_DUPLICATE_NAME) return ERROR_INSTALL_FAILED;
    }
    /* a service's Executable, an alias target and a firewall rule's program are payload files of the table, ending in .exe */
    for (i = 0; i < p->extension_count; i++)
    {
        const struct appxrec_extension *e = &p->extensions[i];
        const WCHAR *exe = (e->kind == APPXPKG_EXTENSION_SERVICE || e->kind == APPXPKG_EXTENSION_ALIAS) ? e->value :
                           e->kind == APPXPKG_EXTENSION_FIREWALL_RULE ? e->name : NULL;
        struct appxpkg_path pair[2];
        DWORD exe_len, k;

        if (!exe) continue;
        if (e->kind == APPXPKG_EXTENSION_ALIAS && !exe[0]) continue;      /* an alias without a usable target */
        exe_len = (DWORD)wcslen(exe);
        if (!exe_len || appxpkg_check_path(exe, exe_len)) return ERROR_INSTALL_FAILED;
        if (exe_len < 4 || _wcsicmp(exe + exe_len - 4, L".exe")) return ERROR_INSTALL_FAILED;
        for (k = 0; k < t->count; k++)
        {
            if (t->files[k].kind != APPXW_KIND_PAYLOAD) continue;
            pair[0].path = exe; pair[0].len = exe_len;
            pair[1].path = t->files[k].path; pair[1].len = t->files[k].path_len;
            if (appxpkg_check_unique(pair, 2, NULL, NULL) == APPXPKG_E_DUPLICATE_NAME) break;
        }
        if (k == t->count) return ERROR_INSTALL_FAILED;
    }
    return ERROR_SUCCESS;
}

/* ---- the run ---- */

enum state { S_HELLO, S_PACKAGE, S_TABLE_BEGIN, S_TABLE_FILES, S_FILE, S_DATA, S_DONE };

DWORD appxrec_run(const struct appxrec_io *io, const struct appxhost_sink *sink, void *context, DWORD *extended,
                  struct appxrec_state **result)
{
    struct appxrec_state *st;
    enum state state = S_HELLO;
    DWORD status = ERROR_SUCCESS, code, error, table_next = 0, index = 0, units = 0;
    ULONGLONG written = 0;
    BYTE header[APPXW_HEADER_SIZE];

    *result = NULL;
    *extended = 0;
    st = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*st));
    if (!st) return ERROR_OUTOFMEMORY;

    for (;;)
    {
        struct cursor c;
        DWORD type, len;

        if (!io->read(io->context, header, APPXW_HEADER_SIZE, &error)) { status = error; goto fail; }
        type = header[0];
        len = header[1] | (header[2] << 8) | (header[3] << 16) | ((DWORD)header[4] << 24);
        if (len > APPXW_MAX_RECORD) { status = ERROR_INSTALL_FAILED; goto fail; }
        /* the buffer exists before the cursor is made from it (a record of length 0 is a cursor of no bytes, not NULL + 0) */
        if (!st->record || len > st->record_size)
        {
            DWORD want = len ? len : 1;
            BYTE *n = st->record ? HeapReAlloc(GetProcessHeap(), 0, st->record, want) : HeapAlloc(GetProcessHeap(), 0, want);

            if (!n) { status = ERROR_OUTOFMEMORY; goto fail; }
            st->record = n;
            st->record_size = want;
        }
        if (len && !io->read(io->context, st->record, len, &error)) { status = error; goto fail; }
        c.p = st->record;
        c.end = st->record + len;
        c.bad = FALSE;

        if (type == APPXW_DONE)
        {
            DWORD done_status = get32(&c), done_extended = get32(&c);

            if (c.bad || c.p != c.end) { status = ERROR_INSTALL_FAILED; goto fail; }
            if (done_status)
            {
                *extended = done_extended;
                status = done_status == ERROR_INSTALL_INVALID_PACKAGE ? ERROR_INSTALL_INVALID_PACKAGE : ERROR_INSTALL_FAILED;
                goto fail;
            }
            /* success only when everything was sent */
            if (state != S_FILE || index != st->table.count) { status = ERROR_INSTALL_FAILED; goto fail; }
            state = S_DONE;
            break;
        }

        switch (state)
        {
        case S_HELLO:
            if (type != APPXW_HELLO || get32(&c) != APPXW_VERSION || c.bad || c.p != c.end) { status = ERROR_INSTALL_FAILED; goto fail; }
            state = S_PACKAGE;
            break;
        case S_PACKAGE:
            if (type != APPXW_PACKAGE) { status = ERROR_INSTALL_FAILED; goto fail; }
            code = parse_package(st, st->record, len);
            if (code) { status = code; goto fail; }
            state = S_TABLE_BEGIN;
            break;
        case S_TABLE_BEGIN:
        {
            DWORD count, reserved;

            if (type != APPXW_TABLE_BEGIN) { status = ERROR_INSTALL_FAILED; goto fail; }
            count = get32(&c);
            reserved = get32(&c);
            if (c.bad || c.p != c.end || reserved || count == 0 || count > APPXW_MAX_FILES) { status = ERROR_INSTALL_FAILED; goto fail; }
            st->table.files = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)count * sizeof(*st->table.files));
            if (!st->table.files) { status = ERROR_OUTOFMEMORY; goto fail; }
            st->table.count = count;
            table_next = 0;
            state = S_TABLE_FILES;
            break;
        }
        case S_TABLE_FILES:
        {
            struct appxrec_file *f;
            DWORD i, kind, path_len = 0;
            ULONGLONG size;
            BOOL no_memory = FALSE;

            if (type != APPXW_TABLE_FILE) { status = ERROR_INSTALL_FAILED; goto fail; }
            f = &st->table.files[table_next];
            i = get32(&c);
            kind = get32(&c);
            size = get64(&c);
            if (c.bad || i != table_next || kind > APPXW_KIND_FOOTPRINT || size > APPXW_MAX_FILE_SIZE ||
                (kind == APPXW_KIND_FOOTPRINT && size > MAX_FOOTPRINT_SIZE))
            { status = ERROR_INSTALL_FAILED; goto fail; }
            f->path = get_string(&c, APPXPKG_MAX_PATH, &path_len, &no_memory);
            if (!f->path) { status = no_memory ? ERROR_OUTOFMEMORY : ERROR_INSTALL_FAILED; goto fail; }
            f->path_len = path_len;
            f->kind = kind;
            f->size = size;
            units += path_len;
            /* the whole record is the path; names that break the rules refuse the package here already */
            if (c.p != c.end || path_len == 0 || units > MAX_TABLE_UNITS || appxpkg_check_path(f->path, path_len))
            { status = ERROR_INSTALL_FAILED; goto fail; }
            st->table.total += size;
            if (++table_next == st->table.count)
            {
                code = check_table(st);
                if (code) { status = code; goto fail; }
                error = ERROR_INSTALL_FAILED;
                if (sink->table && !sink->table(context, &st->package, &st->table, &error))
                { status = error; goto fail; }
                index = 0;
                state = S_FILE;
            }
            break;
        }
        case S_FILE:
            /* FILE of the next file, in table order */
            if (type != APPXW_FILE || index >= st->table.count || get32(&c) != index || c.bad || c.p != c.end)
            { status = ERROR_INSTALL_FAILED; goto fail; }
            written = 0;
            error = ERROR_INSTALL_FAILED;
            if (sink->file_begin && !sink->file_begin(context, index, &error)) { status = error; goto fail; }
            state = S_DATA;
            break;
        case S_DATA:
            if (type == APPXW_DATA)
            {
                if (len == 0 || len > APPXW_MAX_DATA || len > st->table.files[index].size - written)
                { status = ERROR_INSTALL_FAILED; goto fail; }
                written += len;
                error = ERROR_INSTALL_FAILED;
                if (sink->data && !sink->data(context, index, st->record, len, &error)) { status = error; goto fail; }
            }
            else if (type == APPXW_END)
            {
                if (get32(&c) != index || c.bad || c.p != c.end || written != st->table.files[index].size)
                { status = ERROR_INSTALL_FAILED; goto fail; }
                error = ERROR_INSTALL_FAILED;
                if (sink->file_end && !sink->file_end(context, index, &error)) { status = error; goto fail; }
                index++;
                state = S_FILE;
            }
            else
            { status = ERROR_INSTALL_FAILED; goto fail; }
            break;
        default:
            status = ERROR_INSTALL_FAILED;
            goto fail;
        }
    }
    *result = st;
    return ERROR_SUCCESS;
fail:
    appxrec_free(st);
    return status;
}
