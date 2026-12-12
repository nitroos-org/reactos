/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service's reading of the package worker's records: what a worker that was taken over by a package may
 *              send is refused, and what is refused leaves nothing behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The records come from memory here, so every row is one byte stream; the process rows are in AppxWorker.
 */

#include <apitest.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>
#include "appxpkg.h"
#include "appxhost.h"

struct stream
{
    BYTE *d;
    DWORD n, cap, pos;
};

static void add(struct stream *s, const void *p, DWORD n)
{
    if (s->n + n > s->cap)
    {
        s->cap = (s->n + n) * 2 + 256;
        s->d = realloc(s->d, s->cap);
    }
    memcpy(s->d + s->n, p, n);
    s->n += n;
}

static void a16(struct stream *s, DWORD v) { BYTE x[2] = { (BYTE)v, (BYTE)(v >> 8) }; add(s, x, 2); }
static void a32(struct stream *s, DWORD v) { a16(s, v & 0xffff); a16(s, v >> 16); }
static void a64(struct stream *s, ULONGLONG v) { a32(s, (DWORD)v); a32(s, (DWORD)(v >> 32)); }
static void str(struct stream *s, const WCHAR *w)
{
    DWORD i, n = (DWORD)wcslen(w);

    a32(s, n);
    for (i = 0; i < n; i++) a16(s, w[i]);
}

static void record(struct stream *s, BYTE type, const struct stream *payload)
{
    add(s, &type, 1);
    a32(s, payload->n);
    if (payload->n) add(s, payload->d, payload->n);
}

static void index_record(struct stream *s, BYTE type, DWORD index)
{
    struct stream p = { 0 };

    a32(&p, index);
    record(s, type, &p);
    free(p.d);
}

static void data_record(struct stream *s, DWORD length)
{
    struct stream p = { 0 };
    DWORD i;

    for (i = 0; i < length; i++) { BYTE b = (BYTE)i; add(&p, &b, 1); }
    record(s, APPXW_DATA, &p);
    free(p.d);
}

static void done_record(struct stream *s, DWORD status, DWORD extended)
{
    struct stream p = { 0 };

    a32(&p, status);
    a32(&p, extended);
    record(s, APPXW_DONE, &p);
    free(p.d);
}

/* What a row changes in the good stream (zero values: as the good stream) */
struct variant
{
    DWORD hello_version;        /* default 1 */
    BOOL skip_hello;
    const WCHAR *path0, *path1; /* the table's names (default app\Tool.exe, AppxBlockMap.xml) */
    const WCHAR *exec;          /* the manifest's executable (default app\Tool.exe) */
    DWORD exec_file;            /* its table index (default 0); 99: none */
    BOOL exec_file_set;
    ULONGLONG size0;            /* declared size of file 0 (default 5) */
    BOOL size0_set;
    DWORD data0;                /* bytes sent for file 0 (default 5) */
    BOOL data0_set;
    DWORD table_count;          /* declared (default 2) */
    BOOL table_count_set;
    DWORD kind1;                /* default footprint */
    BOOL kind1_set;
    DWORD applications;         /* declared application count (default 1) */
    BOOL applications_set;
    BOOL data_before_file, swap_files, done_early, extra_data_record, empty_data, huge_data, huge_record;
    DWORD done_status, done_extended;   /* a failing DONE instead of the files */
    DWORD cut;                  /* bytes cut from the end of the stream */
    DWORD architecture;         /* default 2 */
    BOOL architecture_set;
    DWORD capset;               /* the capability set (default 0) */
    BOOL has_ext;               /* one extension: */
    DWORD ext_app, ext_kind, ext_flags, ext_pmin, ext_pmax, ext_rmin, ext_rmax;
    const WCHAR *ext_name, *ext_value;
};

static void package_record(struct stream *s, const struct variant *v)
{
    struct stream p = { 0 };
    DWORD i;

    a32(&p, v->architecture_set ? v->architecture : 2);
    for (i = 0; i < 4; i++) a16(&p, i == 0 ? 1 : 0);
    for (i = 0; i < 4; i++) a16(&p, 0);
    a32(&p, 1);
    a32(&p, 1);
    a32(&p, v->capset);
    a32(&p, v->applications_set ? v->applications : 1);
    a32(&p, v->has_ext ? 1 : 0);
    str(&p, L"Test.App");
    str(&p, L"CN=Test");
    str(&p, L"");
    str(&p, L"Test");
    str(&p, L"Test");
    str(&p, L"Assets\\Logo.png");
    /* one application (more declared than written is a truncated record) */
    str(&p, L"App");
    str(&p, v->exec ? v->exec : L"app\\Tool.exe");
    str(&p, L"Tool");
    a32(&p, v->exec_file_set ? v->exec_file : 0);
    a32(&p, 0);
    if (v->has_ext)
    {
        a32(&p, v->ext_app);
        a32(&p, v->ext_kind);
        str(&p, L"");
        str(&p, v->ext_name ? v->ext_name : L"");
        str(&p, v->ext_value ? v->ext_value : L"");
        a32(&p, v->ext_flags);
        a32(&p, v->ext_pmin);
        a32(&p, v->ext_pmax);
        a32(&p, v->ext_rmin);
        a32(&p, v->ext_rmax);
    }
    record(s, APPXW_PACKAGE, &p);
    free(p.d);
}

static void build(struct stream *s, const struct variant *v)
{
    struct stream p = { 0 };
    DWORD hello = v->hello_version ? v->hello_version : APPXW_VERSION;
    ULONGLONG size0 = v->size0_set ? v->size0 : 5;
    DWORD data0 = v->data0_set ? v->data0 : 5;
    DWORD i;

    if (v->huge_record)
    {
        BYTE type = APPXW_HELLO;
        DWORD len = APPXW_MAX_RECORD + 1;

        add(s, &type, 1);
        a32(s, len);
        return;
    }
    if (!v->skip_hello)
    {
        a32(&p, hello);
        record(s, APPXW_HELLO, &p);
        p.n = 0;
    }
    package_record(s, v);
    a32(&p, v->table_count_set ? v->table_count : 2);
    a32(&p, 0);
    record(s, APPXW_TABLE_BEGIN, &p);
    p.n = 0;
    a32(&p, 0); a32(&p, APPXW_KIND_PAYLOAD); a64(&p, size0);
    str(&p, v->path0 ? v->path0 : L"app\\Tool.exe");
    record(s, APPXW_TABLE_FILE, &p);
    p.n = 0;
    a32(&p, 1); a32(&p, v->kind1_set ? v->kind1 : APPXW_KIND_FOOTPRINT); a64(&p, 3);
    str(&p, v->path1 ? v->path1 : L"AppxBlockMap.xml");
    record(s, APPXW_TABLE_FILE, &p);
    free(p.d);
    if (v->done_status)
    {
        done_record(s, v->done_status, v->done_extended);
        return;
    }
    if (v->data_before_file) data_record(s, 3);
    if (v->swap_files)
    {
        index_record(s, APPXW_FILE, 1);
        data_record(s, 3);
        index_record(s, APPXW_END, 1);
    }
    index_record(s, APPXW_FILE, 0);
    if (v->done_early) { done_record(s, 0, 0); goto cut; }
    if (v->empty_data) data_record(s, 0);
    if (v->huge_data) data_record(s, APPXW_MAX_DATA + 1);
    if (data0) data_record(s, data0);
    if (v->extra_data_record) data_record(s, 1);
    index_record(s, APPXW_END, 0);
    if (!v->swap_files)
    {
        index_record(s, APPXW_FILE, 1);
        data_record(s, 3);
        index_record(s, APPXW_END, 1);
    }
    done_record(s, 0, 0);
cut:
    for (i = 0; i < v->cut && s->n; i++) s->n--;
}

static BOOL stream_read(void *context, void *buffer, DWORD length, DWORD *error)
{
    struct stream *s = context;

    if (s->n - s->pos < length)
    {
        *error = ERROR_BROKEN_PIPE;
        return FALSE;
    }
    memcpy(buffer, s->d + s->pos, length);
    s->pos += length;
    return TRUE;
}

struct counters
{
    DWORD tables, begins, datas, ends;
    DWORD reject;               /* 1: refuse data with ERROR_INSTALL_OUT_OF_DISK_SPACE */
    BOOL elevation;             /* what the service worked out */
};

static BOOL sink_table(void *context, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error)
{
    struct counters *c = context;
    c->tables++;
    c->elevation = package->needs_elevation;
    return TRUE;
}

static BOOL sink_begin(void *context, DWORD index, DWORD *error) { ((struct counters *)context)->begins++; return TRUE; }

static BOOL sink_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error)
{
    struct counters *c = context;

    c->datas++;
    if (c->reject)
    {
        *error = ERROR_INSTALL_OUT_OF_DISK_SPACE;
        return FALSE;
    }
    return TRUE;
}

static BOOL sink_end(void *context, DWORD index, DWORD *error) { ((struct counters *)context)->ends++; return TRUE; }

static const struct appxhost_sink g_sink = { sink_table, sink_begin, sink_data, sink_end };

static DWORD Run(const struct variant *v, struct counters *c, DWORD *extended)
{
    struct stream s = { 0 };
    struct appxrec_io io;
    struct appxrec_state *state = NULL;
    DWORD status;

    build(&s, v);
    io.read = stream_read;
    io.context = &s;
    memset(c, 0, sizeof(*c));
    status = appxrec_run(&io, &g_sink, c, extended, &state);
    ok((status == ERROR_SUCCESS) == (state != NULL), "state %p for status %lu\n", state, status);
    if (state) appxrec_free(state);
    free(s.d);
    return status;
}

/* ---- the service's own summary of the signed manifest: every field of the worker's summary that differs from it refuses ---- */

static const char compare_manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
    " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
    " xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\""
    " xmlns:desktop2=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2\""
    " xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\""
    " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
    " IgnorableNamespaces=\"uap uap5 desktop2 desktop6 rescap\">"
    "<Identity Name=\"Orm5.Compare\" Version=\"2.3.4.0\" ProcessorArchitecture=\"x64\" Publisher=\"CN=Compare Corp, O=Compare\"/>"
    "<Properties><DisplayName>Compare</DisplayName><PublisherDisplayName>Compare Corp</PublisherDisplayName>"
    "<Logo>Assets\\Logo.png</Logo></Properties>"
    "<Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.19041.0\" MaxVersionTested=\"10.0.22621.0\"/></Dependencies>"
    "<Resources><Resource Language=\"en-us\"/></Resources>"
    "<Capabilities><rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"localSystemServices\"/>"
    "<rescap:Capability Name=\"packagedServices\"/><Capability Name=\"internetClient\"/></Capabilities>"
    "<Applications><Application Id=\"Main\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"Main\" Description=\"d\" BackgroundColor=\"transparent\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/>"
    "<Extensions>"
    "<uap5:Extension Category=\"windows.startupTask\"><uap5:StartupTask TaskId=\"MainStartup\" Enabled=\"true\" DisplayName=\"Main\"/></uap5:Extension>"
    "<desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<desktop6:Service Name=\"OrmSvcA\" StartupType=\"manual\" StartAccount=\"localService\"/></desktop6:Extension>"
    "<desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<desktop6:Service Name=\"OrmSvcB\" StartupType=\"auto\" StartAccount=\"localSystem\"/></desktop6:Extension>"
    "</Extensions></Application></Applications>"
    "<Extensions>"
    "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app\\Tool.exe\">"
    "<desktop2:Rule Direction=\"in\" IPProtocol=\"TCP\" Profile=\"private\" LocalPortMin=\"5000\" LocalPortMax=\"5001\""
    " RemotePortMin=\"6000\" RemotePortMax=\"6001\"/></desktop2:FirewallRules></desktop2:Extension>"
    "</Extensions></Package>";

#define DIFF_STR(what, field) \
    do { WCHAR *saved_ = (field); (field) = (WCHAR *)L"x"; \
         ok(!appx_package_matches_manifest(&p, &m), "%s: not refused\n", what); (field) = saved_; } while (0)
#define DIFF_NUM(what, field) \
    do { DWORD saved_ = (DWORD)(field); (field) = saved_ ^ 1; \
         ok(!appx_package_matches_manifest(&p, &m), "%s: not refused\n", what); (field) = saved_; } while (0)

static void test_compare(void)
{
    static const WORD system_version[4] = { APPXW_SYSTEM_VERSION_0, APPXW_SYSTEM_VERSION_1, APPXW_SYSTEM_VERSION_2, APPXW_SYSTEM_VERSION_3 };
    static const WCHAR tool[] = L"app\\Tool.exe";
    struct appxpkg_file file;
    struct appxpkg_table table;
    struct appxpkg_manifest m;
    struct appxrec_package p;
    char *xml;
    DWORD status, i;
    char what[80];

    memset(&file, 0, sizeof(file));
    file.name.path = tool;
    file.name.len = ARRAYSIZE(tool) - 1;
    file.entry = 0;
    memset(&table, 0, sizeof(table));
    table.files = &file;
    table.count = 1;
    xml = _strdup(compare_manifest);
    status = appxpkg_parse_manifest(xml, (DWORD)strlen(xml), &table, system_version, &m);
    ok(status == 0, "the compare manifest: %lu\n", status);
    if (status) { free(xml); return; }
    m.data = xml;
    status = appx_package_from_manifest(&m, &p);
    ok(status == ERROR_SUCCESS, "the summary of the manifest: %lu\n", status);
    if (status) { appxpkg_free_manifest(&m); return; }
    ok(p.extension_count == 4 && p.needs_elevation, "%lu extensions, elevation %d\n", p.extension_count, p.needs_elevation);
    ok(p.extensions[3].kind == APPXPKG_EXTENSION_FIREWALL_RULE && p.extensions[3].remote_min == 6000 && p.extensions[3].remote_max == 6001 &&
       p.extensions[3].port_min == 5000 && p.extensions[3].port_max == 5001, "the rule's ports\n");
    ok(appx_package_matches_manifest(&p, &m), "the honest summary differs from the manifest\n");

    /* one changed field per row: identity */
    DIFF_STR("name", p.name);
    DIFF_STR("publisher", p.publisher);
    DIFF_STR("resource id", p.resource_id);
    DIFF_STR("display name", p.display_name);
    DIFF_STR("publisher display name", p.publisher_display_name);
    DIFF_STR("logo", p.logo);
    DIFF_NUM("architecture", p.architecture);
    for (i = 0; i < 4; i++)
    {
        sprintf(what, "version %lu", i);
        DIFF_NUM(what, p.version[i]);
        sprintf(what, "min version %lu", i);
        DIFF_NUM(what, p.min_version[i]);
    }
    DIFF_NUM("full trust", p.full_trust_capability);
    DIFF_NUM("capability count", p.capabilities);
    DIFF_NUM("capability set (internetClient)", p.capability_set);
    {
        DWORD saved = p.capability_set;

        p.capability_set = saved & ~APPXPKG_CAP_LOCAL_SYSTEM_SERVICES;
        ok(!appx_package_matches_manifest(&p, &m), "capability set without localSystemServices: not refused\n");
        p.capability_set = saved | APPXPKG_CAP_UNVIRTUALIZED_RESOURCES;
        ok(!appx_package_matches_manifest(&p, &m), "capability set with unvirtualizedResources: not refused\n");
        p.capability_set = saved;
    }
    DIFF_NUM("needs elevation", p.needs_elevation);
    /* applications */
    ok(p.application_count == 1, "%lu applications\n", p.application_count);
    DIFF_STR("application id", p.applications[0].id);
    DIFF_STR("application executable", p.applications[0].executable);
    DIFF_STR("application display name", p.applications[0].display_name);
    DIFF_NUM("application file", p.applications[0].file);
    DIFF_NUM("application kind", p.applications[0].kind);
    DIFF_NUM("application count", p.application_count);
    /* every field of every extension (a task, two services, a rule), and the list itself */
    for (i = 0; i < p.extension_count; i++)
    {
        sprintf(what, "extension %lu application", i); DIFF_NUM(what, p.extensions[i].application);
        sprintf(what, "extension %lu kind", i); DIFF_NUM(what, p.extensions[i].kind);
        sprintf(what, "extension %lu category", i); DIFF_STR(what, p.extensions[i].category);
        sprintf(what, "extension %lu name", i); DIFF_STR(what, p.extensions[i].name);
        sprintf(what, "extension %lu value", i); DIFF_STR(what, p.extensions[i].value);
        sprintf(what, "extension %lu flags", i); DIFF_NUM(what, p.extensions[i].flags);
        sprintf(what, "extension %lu port_min", i); DIFF_NUM(what, p.extensions[i].port_min);
        sprintf(what, "extension %lu port_max", i); DIFF_NUM(what, p.extensions[i].port_max);
        sprintf(what, "extension %lu remote_min", i); DIFF_NUM(what, p.extensions[i].remote_min);
        sprintf(what, "extension %lu remote_max", i); DIFF_NUM(what, p.extensions[i].remote_max);
    }
    DIFF_NUM("extension count (one dropped)", p.extension_count);
    p.extension_count++;
    ok(!appx_package_matches_manifest(&p, &m), "an extension that is not in the manifest: not refused\n");
    p.extension_count--;
    /* the service names swapped: each keeps its executable, the order is the manifest's */
    {
        WCHAR *a = p.extensions[1].name, *b = p.extensions[2].name;

        p.extensions[1].name = b;
        p.extensions[2].name = a;
        ok(!appx_package_matches_manifest(&p, &m), "service names swapped: not refused\n");
        p.extensions[1].name = a;
        p.extensions[2].name = b;
    }
    ok(appx_package_matches_manifest(&p, &m), "the honest summary differs after the rows\n");
    appxrec_free_package(&p);
    appxpkg_free_manifest(&m);
}

START_TEST(AppxRecords)
{
    test_compare();

    struct counters c;
    struct variant v;
    DWORD status, extended;
    DWORD i;
    static const WCHAR *bad_paths[] =
    {
        L"..\\x", L"a\\..\\x", L".", L"\\x", L"C:\\x", L"a:b", L"con", L"aux.txt", L"a\\\\b", L"a\\", L"a.", L"a b ",
        L"x*y", L"x?y", L"x|y", L"\\\\?\\C:\\x", L"a\x01z",
    };

    /* the good stream */
    memset(&v, 0, sizeof(v));
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS, "good stream: status %lu\n", status);
    ok(c.tables == 1 && c.begins == 2 && c.datas == 2 && c.ends == 2, "good stream: %lu %lu %lu %lu\n", c.tables, c.begins, c.datas, c.ends);

    /* the worker says it refused the package: the class and the reader's code come through */
    memset(&v, 0, sizeof(v));
    v.done_status = ERROR_INSTALL_INVALID_PACKAGE;
    v.done_extended = 42;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_INVALID_PACKAGE && extended == 42, "a refused package: %lu, %lu\n", status, extended);
    memset(&v, 0, sizeof(v));
    v.done_status = 5;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "another status: %lu\n", status);

    /* order */
    memset(&v, 0, sizeof(v)); v.skip_hello = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "no HELLO: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.hello_version = APPXW_VERSION + 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a newer version: %lu\n", status);
    /* the worker and the service change together: a worker of the version before this one (no remote ports in its extensions) is refused,
     * and nothing of what it sent is taken */
    memset(&v, 0, sizeof(v)); v.hello_version = APPXW_VERSION - 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED && c.tables == 0, "an older version: %lu, %lu tables\n", status, c.tables);
    memset(&v, 0, sizeof(v)); v.data_before_file = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED && c.datas == 0, "DATA before FILE: %lu, %lu pieces taken\n", status, c.datas);
    memset(&v, 0, sizeof(v)); v.swap_files = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED && c.begins == 0, "files out of order: %lu, %lu begun\n", status, c.begins);
    memset(&v, 0, sizeof(v)); v.done_early = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "DONE before the files: %lu\n", status);

    /* lengths */
    memset(&v, 0, sizeof(v)); v.huge_record = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a record over the limit: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.cut = 3;
    status = Run(&v, &c, &extended);
    ok(status != ERROR_SUCCESS, "a truncated stream: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.empty_data = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an empty DATA: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.huge_data = TRUE; v.size0_set = TRUE; v.size0 = 100000;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a DATA over 64 KB: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.data0_set = TRUE; v.data0 = 6;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "more data than the table's size: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.data0_set = TRUE; v.data0 = 4;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "less data than the table's size: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.extra_data_record = TRUE;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "one DATA more: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.size0_set = TRUE; v.size0 = APPXW_MAX_FILE_SIZE + 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a file of more than 2^40 bytes: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.table_count_set = TRUE; v.table_count = 0;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an empty table: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.table_count_set = TRUE; v.table_count = APPXW_MAX_FILES + 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a table of 1M + 1 files: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.applications_set = TRUE; v.applications = 101;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "101 applications: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.architecture_set = TRUE; v.architecture = 3;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "architecture 3: %lu\n", status);

    /* names: every path of the table passes the rules again */
    for (i = 0; i < ARRAYSIZE(bad_paths); i++)
    {
        memset(&v, 0, sizeof(v));
        v.path1 = bad_paths[i];
        status = Run(&v, &c, &extended);
        ok(status == ERROR_INSTALL_FAILED && c.tables == 0, "path %lu: status %lu\n", i, status);
    }
    memset(&v, 0, sizeof(v)); v.path1 = L"APP\\TOOL.EXE";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "two names that differ in case: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.path1 = L"app";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a file that is a directory of another: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.kind1_set = TRUE; v.kind1 = 2;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a kind 2: %lu\n", status);

    /* the manifest's executable is a payload file of the table */
    memset(&v, 0, sizeof(v)); v.exec_file_set = TRUE; v.exec_file = 5;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an executable outside the table: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.exec_file_set = TRUE; v.exec_file = 1; v.exec = L"AppxBlockMap.xml";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an executable that is a footprint part: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.exec = L"other\\Tool.exe";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an executable that is not the file of the table: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.exec = L"..\\Tool.exe";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an executable with ..: %lu\n", status);
    memset(&v, 0, sizeof(v)); v.exec = L"APP\\tool.EXE";
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS, "the executable in another case: %lu\n", status);

    /* extensions of protocol 2: each field is checked for its kind, and needs-elevation is the service's own */
#define EXT(kind_, flags_, name_, value_, app_, pmin_, pmax_) \
    memset(&v, 0, sizeof(v)); v.has_ext = TRUE; v.ext_kind = (kind_); v.ext_flags = (flags_); v.ext_name = (name_); \
    v.ext_value = (value_); v.ext_app = (app_); v.ext_pmin = (pmin_); v.ext_pmax = (pmax_); v.capset = (kind_) == APPXPKG_EXTENSION_SERVICE ? (APPXPKG_CAP_PACKAGED_SERVICES | APPXPKG_CAP_LOCAL_SYSTEM_SERVICES) : 0
#define SVC_OK (APPXPKG_SVC_START_MANUAL | APPXPKG_SVC_LOCAL_SERVICE)
#define FW_OK (APPXPKG_FW_OUT | APPXPKG_FW_TCP | APPXPKG_FW_PRIVATE)
    memset(&v, 0, sizeof(v));
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && !c.elevation, "no extension: %lu, elevation %d\n", status, c.elevation);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Tool.exe", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && c.elevation, "a service: %lu, elevation %d\n", status, c.elevation);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"APP\\tool.EXE", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS, "a service executable in another case: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Other.exe", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service executable not in the table: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"AppxBlockMap.xml", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service executable that is a footprint part: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"..\\Tool.exe", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service executable with ..: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service without an executable: %lu\n", status);
    {
        static const DWORD bad_flags[] =
        {
            0, APPXPKG_SVC_LOCAL_SERVICE, APPXPKG_SVC_START_MANUAL, SVC_OK | APPXPKG_SVC_START_AUTO,
            SVC_OK | APPXPKG_SVC_LOCAL_SYSTEM, SVC_OK | APPXPKG_FW_IN, SVC_OK | APPXPKG_EXT_ENABLED, SVC_OK | 0x80000000,
        };
        static const WCHAR *bad_names[] = { L"", L".x", L"a b", L"a/b", L"a\\b", L"\xe9", L"a\"b", L"Svc$" };

        for (i = 0; i < ARRAYSIZE(bad_flags); i++)
        {
            EXT(APPXPKG_EXTENSION_SERVICE, bad_flags[i], L"Orm5Svc", L"app\\Tool.exe", 0, 0, 0);
            status = Run(&v, &c, &extended);
            ok(status == ERROR_INSTALL_FAILED, "service flags %#lx: %lu\n", bad_flags[i], status);
        }
        for (i = 0; i < ARRAYSIZE(bad_names); i++)
        {
            EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, bad_names[i], L"app\\Tool.exe", 0, 0, 0);
            status = Run(&v, &c, &extended);
            ok(status == ERROR_INSTALL_FAILED, "service name %lu: %lu\n", i, status);
        }
    }
    {
        WCHAR longname[82];

        for (i = 0; i < 81; i++) longname[i] = 'a';
        longname[81] = 0;
        EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, longname + 1, L"app\\Tool.exe", 0, 0, 0);
        status = Run(&v, &c, &extended);
        ok(status == ERROR_SUCCESS, "a service name of 80 characters: %lu\n", status);
        EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, longname, L"app\\Tool.exe", 0, 0, 0);
        status = Run(&v, &c, &extended);
        ok(status == ERROR_INSTALL_FAILED, "a service name of 81 characters: %lu\n", status);
    }
    /* the account needs its capability (review P2) */
    EXT(APPXPKG_EXTENSION_SERVICE, APPXPKG_SVC_START_MANUAL | APPXPKG_SVC_LOCAL_SYSTEM, L"Orm5Svc", L"app\\Tool.exe", 0, 0, 0);
    v.capset = APPXPKG_CAP_PACKAGED_SERVICES;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "LocalSystem without localSystemServices: %lu\n", status);
    v.capset = APPXPKG_CAP_LOCAL_SYSTEM_SERVICES;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS, "LocalSystem with localSystemServices: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Tool.exe", 0, 0, 0);
    v.capset = APPXPKG_CAP_LOCAL_SYSTEM_SERVICES;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "LocalService without packagedServices: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc.", L"app\\Tool.exe", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service name with a trailing dot: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Tool.exe", 1, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service of application 1 of 1: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Tool.exe", 0, 1, 2);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service with ports: %lu\n", status);

    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && c.elevation, "a firewall rule: %lu, elevation %d\n", status, c.elevation);
    {
        static const DWORD bad_fw[] =
        {
            0, APPXPKG_FW_TCP | APPXPKG_FW_PRIVATE, APPXPKG_FW_OUT | APPXPKG_FW_PRIVATE, APPXPKG_FW_OUT | APPXPKG_FW_TCP,
            FW_OK | APPXPKG_FW_IN, FW_OK | APPXPKG_FW_UDP, FW_OK | APPXPKG_SVC_LOCAL_SYSTEM, FW_OK | 0x80000000,
        };

        for (i = 0; i < ARRAYSIZE(bad_fw); i++)
        {
            EXT(APPXPKG_EXTENSION_FIREWALL_RULE, bad_fw[i], L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
            status = Run(&v, &c, &extended);
            ok(status == ERROR_INSTALL_FAILED, "firewall flags %#lx: %lu\n", bad_fw[i], status);
        }
    }
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 5, 4);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "ports 5 > 4: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65536);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "port 65536: %lu\n", status);
    /* protocol 3: the remote ports of a rule */
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    v.ext_rmin = 6000; v.ext_rmax = 6001;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && c.elevation, "remote ports 6000-6001: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    v.ext_rmin = 0; v.ext_rmax = 65535;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS, "remote ports 0-65535: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    v.ext_rmin = 5; v.ext_rmax = 4;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "remote ports 5 > 4: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    v.ext_rmin = 0; v.ext_rmax = 65536;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "remote port 65536: %lu\n", status);
    EXT(APPXPKG_EXTENSION_SERVICE, SVC_OK, L"Orm5Svc", L"app\\Tool.exe", 0, 0, 0);
    v.ext_rmin = 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a service with a remote port: %lu\n", status);
    EXT(APPXPKG_EXTENSION_STARTUP_TASK, APPXPKG_EXT_ENABLED, L"Task1", L"", 0, 0, 0);
    v.ext_rmax = 1;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a startup task with a remote port: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"", 0, 0, 65535);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a firewall rule of an application: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Other.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a firewall program not in the table: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"C:\\Windows\\System32\\cmd.exe", L"", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a firewall program outside the package: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE, FW_OK, L"app\\Tool.exe", L"x", APPXPKG_PACKAGE_LEVEL, 0, 65535);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a firewall rule with a value: %lu\n", status);

    EXT(APPXPKG_EXTENSION_STARTUP_TASK, APPXPKG_EXT_ENABLED, L"Task1", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && !c.elevation, "a startup task: %lu, elevation %d\n", status, c.elevation);
    EXT(APPXPKG_EXTENSION_STARTUP_TASK, APPXPKG_SVC_START_AUTO, L"Task1", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a startup task with a service flag: %lu\n", status);
    EXT(APPXPKG_EXTENSION_PROTOCOL, 0, L"orm5", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && !c.elevation, "a protocol: %lu, elevation %d\n", status, c.elevation);
    EXT(APPXPKG_EXTENSION_PROTOCOL, 1, L"orm5", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a protocol with flags: %lu\n", status);
    EXT(APPXPKG_EXTENSION_PROTOCOL, 0, L"orm5", L"v", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "a protocol with a value: %lu\n", status);
    EXT(APPXPKG_EXTENSION_FIREWALL_RULE + 1, 0, L"x", L"", 0, 0, 0);
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an unknown kind: %lu\n", status);

    memset(&v, 0, sizeof(v)); v.capset = APPXPKG_CAP_PACKAGED_SERVICES;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && c.elevation, "packagedServices: %lu, elevation %d\n", status, c.elevation);
    memset(&v, 0, sizeof(v)); v.capset = APPXPKG_CAP_INTERNET_CLIENT | APPXPKG_CAP_RUN_FULL_TRUST;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_SUCCESS && !c.elevation, "plain capabilities: %lu, elevation %d\n", status, c.elevation);
    memset(&v, 0, sizeof(v)); v.capset = 0x80;
    status = Run(&v, &c, &extended);
    ok(status == ERROR_INSTALL_FAILED, "an unknown capability bit: %lu\n", status);

    /* a record of length 0, of each type and of types that do not exist, as the first record and after a good HELLO: refused, never a success
     * (the reader's cursor over an empty record holds no bytes; the buffer exists before the cursor is made) */
    {
        BYTE type;
        DWORD k;

        for (type = 0; type <= 10; type++)
            for (k = 0; k < 2; k++)
            {
                struct stream s = { 0 };
                struct stream empty = { 0 }, hello = { 0 };
                struct appxrec_io io;
                struct appxrec_state *state = NULL;
                struct counters counters = { 0 };

                if (k)
                {
                    a32(&hello, APPXW_VERSION);
                    record(&s, APPXW_HELLO, &hello);
                }
                record(&s, type, &empty);
                io.read = stream_read;
                io.context = &s;
                status = appxrec_run(&io, &g_sink, &counters, &extended, &state);
                ok(status != ERROR_SUCCESS && !state, "a record of length 0, type %u%s: %lu\n", type, k ? " after a HELLO" : "", status);
                free(s.d);
                free(hello.d);
            }
    }

    /* what the service does on its side with a refusal: the answer of the sink comes back, the reader stops */
    {
        struct stream s = { 0 };
        struct appxrec_io io;
        struct appxrec_state *state = NULL;
        struct counters counters = { 0 };

        memset(&v, 0, sizeof(v));
        build(&s, &v);
        io.read = stream_read;
        io.context = &s;
        counters.reject = 1;
        status = appxrec_run(&io, &g_sink, &counters, &extended, &state);
        ok(status == ERROR_INSTALL_OUT_OF_DISK_SPACE && !state, "the service refuses data: %lu\n", status);
        ok(counters.datas == 1, "data after the refusal: %lu\n", counters.datas);
        free(s.d);
    }
}
