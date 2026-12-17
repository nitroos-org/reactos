/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The deployment service's records, per-user registration, removal and recovery (DESIGN 2.4, 2.6, 2.9; the
 *              disk, crash and security rows D, C and S of stage 1 that do not need the RPC surface)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The functions run in this process as an administrator, on a package root and a store of their own (a directory below
 * %TEMP%, a key below HKLM). The "user" is the test's own account; its Start menu folder and Software\Classes are a
 * directory and a key of the test's too. The security rows use a token of the same account without its administrator
 * rights, which is what a standard user's token is for the machine's keys and the test's protected directory.
 * A crash is simulated by the env's step hook (the operation stops at once, nothing is cleaned), then appx_recover runs.
 */

#define COBJMACROS
#include <apitest.h>
#include <sddl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <rpc.h>
#include <winsvc.h>
#include <netfw.h>
#include <lm.h>
#include "appxpkg.h"
#include "appxdeploy.h"
#include "appxcore.h"
#include "appxsvc_s.h"

/* System.AppUserModel.ID (propkey.h declares it extern only) */
static const PROPERTYKEY pkey_aumid = { { 0x9f4c2855, 0x9f79, 0x4B39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };

#define FULL_NAME   L"Orm5.DeployTest_1.0.0.0_x64__0123456789abc"
#define FULL_NAME2  L"Orm5.DeployTest_2.0.0.0_x64__0123456789abc"
#define FULL_OTHER  L"Orm5.Other_1.0.0.0_x64__0123456789abc"
#define FAMILY_OTHER L"Orm5.Other_0123456789abc"
#define FULL_OLD    L"Orm5.DeployTest_0.9.0.0_x64__0123456789abc"
#define FAMILY      L"Orm5.DeployTest_0123456789abc"
#define SID2        L"S-1-5-21-111111111-222222222-333333333-1001"

static WCHAR g_base[MAX_PATH], g_root[MAX_PATH], g_staging[MAX_PATH], g_programs[MAX_PATH], g_outside[MAX_PATH];
static WCHAR g_store[200], g_classes_path[200], g_sid[200];
static struct appx_env g_env;
static struct appx_user_target g_target, g_target2;     /* the first user's places, and a second user's (SID2) */
static WCHAR g_programs2[MAX_PATH];
static HANDLE g_admin_token, g_std_token;
static HKEY g_classes_root;
static int g_guid_n;

static GUID next_guid(void)
{
    GUID g;

    memset(&g, 0, sizeof(g));
    g.Data1 = GetCurrentProcessId();
    g.Data2 = (WORD)(++g_guid_n);
    g.Data3 = 0x4141;
    return g;
}

static void enable_privilege(const WCHAR *name)
{
    HANDLE token;
    TOKEN_PRIVILEGES tp;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    CloseHandle(token);
}

LONG NTAPI NtDeleteKey(HANDLE KeyHandle);

/* deletes a registry link key itself (RegDeleteKey would follow it) */
static void delete_link_key(HKEY parent, const WCHAR *name)
{
    HKEY k;

    if (RegOpenKeyExW(parent, name, REG_OPTION_OPEN_LINK, DELETE, &k) == ERROR_SUCCESS)
    {
        NtDeleteKey(k);
        RegCloseKey(k);
    }
}

static void make_dir(const WCHAR *path)
{
    BOOL r = CreateDirectoryW(path, NULL);

    ok(r || GetLastError() == ERROR_ALREADY_EXISTS, "CreateDirectory(%ls): %lu\n", path, GetLastError());
}

static BOOL path_exists(const WCHAR *dir, const WCHAR *rel)
{
    WCHAR p[MAX_PATH * 2];

    _snwprintf(p, _countof(p), L"%ls\\%ls", dir, rel);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static int count_entries(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int n = 0;

    _snwprintf(pattern, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do
    {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

/* the account the test runs as, as a SID string, and two tokens of it: all rights, and without the administrators */
static BOOL make_tokens(void)
{
    HANDLE process, primary = NULL, restricted = NULL;
    BYTE buf[256];
    DWORD size;
    LPWSTR text = NULL;
    BYTE admin_sid[SECURITY_MAX_SID_SIZE];
    DWORD admin_size = sizeof(admin_sid);
    SID_AND_ATTRIBUTES disable;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &process)) return FALSE;
    if (!GetTokenInformation(process, TokenUser, buf, sizeof(buf), &size) || !ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &text))
    {
        CloseHandle(process);
        return FALSE;
    }
    wcscpy(g_sid, text);
    LocalFree(text);
    if (!DuplicateTokenEx(process, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &g_admin_token)) { CloseHandle(process); return FALSE; }
    /* the same account without the administrators group (deny-only) and without privileges: a standard user's token, for what is
     * protected for administrators */
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &admin_size);
    disable.Sid = admin_sid;
    disable.Attributes = 0;
    if (!CreateRestrictedToken(process, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 0, NULL, &restricted)) restricted = NULL;
    CloseHandle(process);
    if (restricted)
    {
        DuplicateTokenEx(restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &g_std_token);
        CloseHandle(restricted);
    }
    (void)primary;
    return TRUE;
}

static BOOL setup(void)
{
    WCHAR temp[MAX_PATH];
    DWORD d, error;
    HKEY k;

    enable_privilege(L"SeRestorePrivilege");
    enable_privilege(L"SeTakeOwnershipPrivilege");
    if (!make_tokens()) return FALSE;
    GetTempPathW(MAX_PATH, temp);
    _snwprintf(g_base, MAX_PATH, L"%lsappxdeploy2-%lu", temp, GetCurrentProcessId());
    _snwprintf(g_root, MAX_PATH, L"%ls\\root", g_base);
    _snwprintf(g_staging, MAX_PATH, L"%ls\\.nitro-staging", g_root);
    _snwprintf(g_programs, MAX_PATH, L"%ls\\programs", g_base);
    _snwprintf(g_outside, MAX_PATH, L"%ls\\outside", g_base);
    make_dir(g_base);
    make_dir(g_root);
    make_dir(g_staging);
    make_dir(g_programs);
    make_dir(g_outside);
    _snwprintf(g_store, _countof(g_store), L"SOFTWARE\\ReactOS\\Nitro\\AppxTest-%lu", GetCurrentProcessId());
    error = appx_store_open(g_store);
    ok(error == ERROR_SUCCESS, "appx_store_open: %lu\n", error);
    if (error) return FALSE;
    _snwprintf(g_classes_path, _countof(g_classes_path), L"SOFTWARE\\appxdeploy-test-%lu\\Classes", GetCurrentProcessId());
    error = RegCreateKeyExW(HKEY_CURRENT_USER, g_classes_path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, &d);
    ok(error == ERROR_SUCCESS, "classes key: %lu\n", error);
    if (error) return FALSE;
    g_classes_root = k;
    g_target.classes = k;
    wcscpy(g_target.programs, g_programs);
    {
        WCHAR p[300];

        _snwprintf(p, _countof(p), L"SOFTWARE\\appxdeploy-test-%lu\\Records", GetCurrentProcessId());
        error = RegCreateKeyExW(HKEY_CURRENT_USER, p, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &g_target.records, &d);
        ok(error == ERROR_SUCCESS, "records key: %lu\n", error);
        _snwprintf(p, _countof(p), L"SOFTWARE\\appxdeploy-test-%lu\\Classes2", GetCurrentProcessId());
        error = RegCreateKeyExW(HKEY_CURRENT_USER, p, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &g_target2.classes, &d);
        ok(error == ERROR_SUCCESS, "classes2 key: %lu\n", error);
        _snwprintf(p, _countof(p), L"SOFTWARE\\appxdeploy-test-%lu\\Records2", GetCurrentProcessId());
        error = RegCreateKeyExW(HKEY_CURRENT_USER, p, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &g_target2.records, &d);
        ok(error == ERROR_SUCCESS, "records2 key: %lu\n", error);
        _snwprintf(g_programs2, MAX_PATH, L"%ls\\programs2", g_base);
        make_dir(g_programs2);
        wcscpy(g_target2.programs, g_programs2);
    }
    g_env.root = g_root;
    g_env.staging = g_staging;
    g_env.store = g_store;
    g_env.test_administrators = TRUE;
    return TRUE;
}

static void cleanup(void)
{
    WCHAR parent[MAX_PATH], key[200];
    const WCHAR *slash = wcsrchr(g_base, L'\\');

    if (g_classes_root) RegCloseKey(g_classes_root);
    if (g_target.records) RegCloseKey(g_target.records);
    if (g_target2.classes) RegCloseKey(g_target2.classes);
    if (g_target2.records) RegCloseKey(g_target2.records);
    _snwprintf(key, _countof(key), L"SOFTWARE\\appxdeploy-test-%lu", GetCurrentProcessId());
    appx_reg_delete_tree(HKEY_CURRENT_USER, key);
    appx_reg_delete_tree(HKEY_LOCAL_MACHINE, g_store);
    if (slash)
    {
        wcsncpy(parent, g_base, slash - g_base);
        parent[slash - g_base] = 0;
        appx_delete_tree(parent, slash + 1);
    }
}

/* ---- packages ---- */

static struct appxrec_application g_app;
static struct appxrec_application g_two[2];       /* g_two_apps: App (listed) and Helper (AppListEntry none) */
static BOOL g_two_apps;
static struct appxrec_extension g_ext[8];
static DWORD g_svc_flags;                        /* the StartupType and account flags of the service a row adds (0: manual, LocalService) */
static struct appxrec_extension g_more[4];     /* extensions a row adds (services, rules, tasks) */
static DWORD g_more_n;
static BYTE *g_exe;                              /* a real image for app.exe (NULL: ten zero bytes) */
static DWORD g_exe_size;
static char g_manifest[1000];                      /* the content of AppxManifest.xml the rows write (empty: an empty file) */
static BOOL g_manifest_verified = TRUE;        /* run_add: the service could read the signed manifest (it parses it itself) */
static void (*g_lie)(struct appxrec_package *worker);   /* run_add: what a worker that was taken over does to its summary */
static BOOL g_force_derive;                    /* run_add: the service derives the summary from the signed manifest also for a package without privileged parts (as the service always does)
 */
static BOOL g_run_admin;                       /* run_add: the caller is an elevated administrator */
static struct appxrec_package g_pkg;
static WCHAR g_display[300];

static void make_package_record(const WCHAR *display, const WCHAR *protocol)
{
    memset(&g_pkg, 0, sizeof(g_pkg));
    memset(&g_app, 0, sizeof(g_app));
    memset(g_ext, 0, sizeof(g_ext));
    wcscpy(g_display, display);
    g_app.id = (WCHAR *)L"App";
    g_app.executable = (WCHAR *)L"app.exe";
    g_app.display_name = g_display;
    g_pkg.name = (WCHAR *)L"Orm5.DeployTest";
    g_pkg.publisher = (WCHAR *)L"CN=Orm5 Test";
    g_pkg.resource_id = (WCHAR *)L"";
    g_pkg.version[0] = 1;
    g_pkg.architecture = 2;
    g_pkg.applications = &g_app;
    g_pkg.application_count = 1;
    if (g_two_apps)
    {
        g_two[0] = g_app;
        g_two[1] = g_app;
        g_two[1].id = (WCHAR *)L"Helper";
        g_two[1].display_name = (WCHAR *)L"Orm5 Helper";
        g_two[1].unlisted = TRUE;
        g_pkg.applications = g_two;
        g_pkg.application_count = 2;
    }
    if (protocol)
    {
        g_ext[0].application = 0;
        g_ext[0].kind = 1;                  /* APPXPKG_EXTENSION_PROTOCOL */
        g_ext[0].name = (WCHAR *)protocol;
        g_pkg.extensions = g_ext;
        g_pkg.extension_count = 1;
    }
    if (g_two_apps)
    {
        g_ext[g_pkg.extension_count].application = 1;       /* the unlisted application has a protocol of its own */
        g_ext[g_pkg.extension_count].kind = 1;
        g_ext[g_pkg.extension_count++].name = (WCHAR *)L"orm5helper";
        g_pkg.extensions = g_ext;
    }
    if (g_more_n)
    {
        DWORD i;

        for (i = 0; i < g_more_n; i++)
        {
            g_ext[g_pkg.extension_count++] = g_more[i];
            if (g_more[i].kind == 6 || g_more[i].kind == 7) g_pkg.needs_elevation = TRUE;   /* APPXPKG_EXTENSION_SERVICE, FIREWALL_RULE */
            if (g_more[i].kind == 6) g_pkg.capability_set |= 0x40;                           /* APPXPKG_CAP_PACKAGED_SERVICES */
        }
        g_pkg.extensions = g_ext;
    }
}

static const BYTE g_digest[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };

/* the package directory (by the writer, as the service makes it) and its record */
static BOOL install_package(const WCHAR *full, const WCHAR *family, WORD major, const WCHAR *display, const WCHAR *protocol)
{
    static struct appxrec_file files[2];
    struct appxrec_table table;
    struct appx_writer *w;
    struct appx_pkg_commit_info info;
    GUID id = next_guid();
    DWORD error, e2;
    BYTE data[10] = { 0 };

    memset(files, 0, sizeof(files));
    files[0].kind = 1; files[0].size = 10; files[0].path = (WCHAR *)L"app.exe"; files[0].path_len = 7;
    files[1].kind = 0; files[1].size = (DWORD)strlen(g_manifest); files[1].path = (WCHAR *)L"AppxManifest.xml"; files[1].path_len = 16;
    table.files = files; table.count = 2; table.total = 10 + files[1].size;
    error = appx_writer_begin(&g_env, &id, full, &table, &w);
    if (error) return FALSE;
    if (!appx_writer_file_begin(w, 0, &e2) || !appx_writer_data(w, 0, data, 10, &e2) || !appx_writer_file_end(w, 0, &e2) ||
        !appx_writer_file_begin(w, 1, &e2) || (g_manifest[0] && !appx_writer_data(w, 1, (const BYTE *)g_manifest, (DWORD)strlen(g_manifest), &e2)) ||
        !appx_writer_file_end(w, 1, &e2))
    {
        appx_writer_abort(w);
        return FALSE;
    }
    error = appx_writer_commit(w);
    appx_writer_abort(w);
    if (error) return FALSE;
    make_package_record(display, protocol);
    g_pkg.version[0] = major;
    memset(&info, 0, sizeof(info));
    info.full_name = full;
    info.family_name = family;
    info.package = &g_pkg;
    info.digest = g_digest;
    info.digest_length = sizeof(g_digest);
    info.signer_thumbprint = L"00";
    info.signer_subject = L"CN=Orm5 Test";
    error = appx_pkg_commit(&g_env, &info);
    ok(error == ERROR_SUCCESS, "appx_pkg_commit(%ls): %lu\n", full, error);
    return error == ERROR_SUCCESS;
}

static BOOL record_exists(const WCHAR *full)
{
    return appx_pkg_query(&g_env, full, NULL, NULL, NULL, 0) == ERROR_SUCCESS;
}

static BOOL dir_exists(const WCHAR *full)
{
    return path_exists(g_root, full);
}

static DWORD user_state(const WCHAR *sid, const WCHAR *full)
{
    DWORD state = 0;
    WCHAR *a = NULL;
    DWORD bytes;

    if (appx_user_get(&g_env, sid, full, &state, &a, &bytes) != ERROR_SUCCESS) return 0;
    HeapFree(GetProcessHeap(), 0, a);
    return state;
}

/* what the user's own record (in the user's hive, not the machine's store) says this user's part wrote for FULL; NULL: no record */
static WCHAR *user_artifacts(const WCHAR *sid, const WCHAR *full)
{
    const struct appx_user_target *t = !wcscmp(sid, SID2) ? &g_target2 : &g_target;
    DWORD type, size = 0;
    WCHAR *buf;

    if (RegQueryValueExW(t->records, full, NULL, &type, NULL, &size) != ERROR_SUCCESS || type != REG_MULTI_SZ) return NULL;
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
    if (buf && RegQueryValueExW(t->records, full, NULL, &type, (BYTE *)buf, &size) != ERROR_SUCCESS) { HeapFree(GetProcessHeap(), 0, buf); buf = NULL; }
    return buf;
}

/* the whole state of the test world back to nothing: the packages, their users, the staging directory, the user's places */
static void reset_world(void)
{
    WCHAR pattern[MAX_PATH * 2];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    HKEY k;
    DWORD i, error;
    WCHAR name[200];
    static const WCHAR *subkeys[] = { L"Packages", L"Users", L"Provisioned", L"Deprovisioned", L"Removed", L"Journal", L"Orphans" };

    for (i = 0; i < _countof(subkeys); i++)
    {
        WCHAR path[400];

        _snwprintf(path, _countof(path), L"%ls\\%ls", g_store, subkeys[i]);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ALL_ACCESS, &k) == ERROR_SUCCESS)
        {
            DWORD len;

            for (;;)
            {
                len = _countof(name);
                if (RegEnumKeyExW(k, 0, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                if (appx_reg_delete_tree(k, name) != ERROR_SUCCESS) break;
            }
            for (;;)
            {
                len = _countof(name);
                if (RegEnumValueW(k, 0, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                RegDeleteValueW(k, name);
            }
            RegCloseKey(k);
        }
    }
    _snwprintf(pattern, _countof(pattern), L"%ls\\*", g_root);
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..") && wcscmp(fd.cFileName, L".nitro-staging"))
                appx_delete_tree(g_root, fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    appx_staging_clean(&g_env);
    _snwprintf(pattern, _countof(pattern), L"%ls\\*", g_programs);
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) appx_delete_tree(g_programs, fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    {
        HKEY recs[2] = { g_target.records, g_target2.records };
        HKEY cls2 = g_target2.classes;

        for (i = 0; i < 2; i++)
            for (;;)
            {
                DWORD len = _countof(name);

                if (RegEnumValueW(recs[i], 0, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                RegDeleteValueW(recs[i], name);
            }
        for (;;)
        {
            DWORD len = _countof(name);

            if (RegEnumKeyExW(cls2, 0, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            if (appx_reg_delete_tree(cls2, name) != ERROR_SUCCESS) break;
        }
        _snwprintf(pattern, _countof(pattern), L"%ls\\*", g_programs2);
        h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) appx_delete_tree(g_programs2, fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    for (i = 0;;)
    {
        DWORD len = _countof(name);

        if (RegEnumKeyExW(g_classes_root, i, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        error = appx_reg_delete_tree(g_classes_root, name);
        if (error != ERROR_SUCCESS)
        {
            delete_link_key(g_classes_root, name);
            if (RegOpenKeyExW(g_classes_root, name, REG_OPTION_OPEN_LINK, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS)
            {
                RegCloseKey(k);
                ok(0, "reset: the class key %ls is still there (%lu)\n", name, error);
                i++;
            }
        }
    }
}

/* ---- reading back what was registered ---- */

static BOOL link_aumid(const WCHAR *name, WCHAR *aumid, DWORD units, WCHAR *target_path, DWORD tunits)
{
    WCHAR file[MAX_PATH * 2];
    IShellLinkW *link = NULL;
    IPersistFile *pf = NULL;
    IPropertyStore *props = NULL;
    PROPVARIANT pv;
    HRESULT hr;
    BOOL ok_ = FALSE;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    _snwprintf(file, _countof(file), L"%ls\\%ls", g_programs, name);
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link);
    if (SUCCEEDED(hr)) hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    if (SUCCEEDED(hr)) hr = IPersistFile_Load(pf, file, STGM_READ);
    if (SUCCEEDED(hr)) hr = IShellLinkW_GetPath(link, target_path, tunits, NULL, SLGP_RAWPATH);
    if (SUCCEEDED(hr)) hr = IShellLinkW_QueryInterface(link, &IID_IPropertyStore, (void **)&props);
    if (SUCCEEDED(hr))
    {
        PropVariantInit(&pv);
        hr = IPropertyStore_GetValue(props, &pkey_aumid, &pv);
        if (SUCCEEDED(hr) && pv.vt == VT_LPWSTR && pv.pwszVal)
        {
            wcsncpy(aumid, pv.pwszVal, units - 1);
            aumid[units - 1] = 0;
            ok_ = TRUE;
        }
        PropVariantClear(&pv);
    }
    if (props) IPropertyStore_Release(props);
    if (pf) IPersistFile_Release(pf);
    if (link) IShellLinkW_Release(link);
    CoUninitialize();
    return ok_;
}

static BOOL read_command(const WCHAR *scheme, WCHAR *out, DWORD units)
{
    HKEY k;
    WCHAR path[200];
    DWORD type, size = (units - 1) * sizeof(WCHAR);
    BOOL r = FALSE;

    _snwprintf(path, _countof(path), L"%ls\\shell\\open\\command", scheme);
    if (RegOpenKeyExW(g_classes_root, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    if (RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)out, &size) == ERROR_SUCCESS && type == REG_SZ)
    {
        out[size / sizeof(WCHAR)] = 0;
        r = TRUE;
    }
    RegCloseKey(k);
    return r;
}

static BOOL proto_key(const WCHAR *scheme)
{
    HKEY k;

    if (RegOpenKeyExW(g_classes_root, scheme, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    RegCloseKey(k);
    return TRUE;
}

static BOOL contains_prefix(const WCHAR *multi, const WCHAR *prefix)
{
    const WCHAR *e;

    for (e = multi; e && *e; e += wcslen(e) + 1)
        if (!wcsncmp(e, prefix, wcslen(prefix))) return TRUE;
    return FALSE;
}

/* ---- the local channel: the test's stand-in for the RPC (it lives here, not in the library: review split L2) ---- */

struct local
{
    const struct appx_env *env;
    WCHAR sid[200];
};

/* the channel is the service's side: it answers with the service's own identity, whatever the calling thread impersonates
 * (a test's stand-in for the RPC; the real server never runs with the client's token) */
static HANDLE leave_thread_token(void)
{
    HANDLE t = NULL;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_IMPERSONATE | TOKEN_QUERY, TRUE, &t)) return NULL;
    SetThreadToken(NULL, NULL);
    return t;
}

static void restore_thread_token(HANDLE t)
{
    if (!t) return;
    SetThreadToken(NULL, t);
    CloseHandle(t);
}

static DWORD local_list(void *context, appx_pending_callback callback, void *callback_context)
{
    struct local *l = context;
    HANDLE t = leave_thread_token();
    DWORD error = appx_user_keys(l->env, l->sid, callback, callback_context);

    restore_thread_token(t);
    return error;
}

static DWORD local_report(void *context, const WCHAR *full_name, DWORD outcome)
{
    struct local *l = context;
    HANDLE t = leave_thread_token();
    DWORD error = appx_machine_report(l->env, l->sid, full_name, outcome);

    restore_thread_token(t);
    return error;
}

static void appx_user_channel_local(const struct appx_env *env, const WCHAR *sid, struct appx_user_channel *channel)
{
    static struct local l;          /* single-threaded users only (the tests); the wiring has its own RPC channel */

    l.env = env;
    wcsncpy(l.sid, sid, _countof(l.sid) - 1);
    channel->list = local_list;
    channel->report = local_report;
    channel->context = &l;
}

/* ---- the two parts together: what a client does after the service's machine part ---- */

static DWORD sync_user_env(const struct appx_env *env, HANDLE token, const WCHAR *sid, const struct appx_user_target *t)
{
    struct appx_user_channel ch;
    DWORD error;

    if (!wcscmp(sid, SID2) && t == &g_target) t = &g_target2;           /* the second user has places of their own */
    appx_user_channel_local(env, sid, &ch);
    if (token) SetThreadToken(NULL, token);
    error = appx_user_sync(env, sid, t, &ch);
    if (token) SetThreadToken(NULL, NULL);
    return error;
}

static DWORD sync_user(HANDLE token, const WCHAR *sid, const struct appx_user_target *t)
{
    return sync_user_env(&g_env, token, sid, t);
}

static DWORD reg_both(const struct appx_env *env, const GUID *op, HANDLE token, const WCHAR *sid, const WCHAR *full,
                      const struct appx_user_target *t)
{
    DWORD error = appx_op_register(env, op, sid, full, TRUE);

    if (error) return error;
    return sync_user_env(env, token, sid, t);
}

static DWORD rem_both(const struct appx_env *env, const GUID *op, HANDLE token, const WCHAR *sid, const WCHAR *full, BOOL all,
                      const struct appx_user_target *t)
{
    DWORD error = appx_op_remove(env, op, sid, full, all, TRUE);

    if (error) return error;
    return sync_user_env(env, token, sid, t);
}

static DWORD prov_both(const struct appx_env *env, const GUID *op, BOOL admin, HANDLE token, const WCHAR *sid, const WCHAR *family,
                       const struct appx_user_target *t)
{
    DWORD error = appx_op_provision(env, op, admin, sid, family);

    if (error) return error;
    return sync_user_env(env, token, sid, t);
}

/* ---- rows ---- */

static DWORD WINAPI SyncThread(PVOID unused)
{
    return appx_registered_sync(&g_env);
}

static void test_records(void)
{
    struct appx_pkg_commit_info info;
    DWORD state, error;
    ULONGLONG version;
    WCHAR family[100];
    BOOL same, in_use;
    HKEY k;
    WCHAR path[400];
    WCHAR *artifacts;
    DWORD bytes;
    static const WCHAR bad_names[] = L"..";

    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "S1: install\n");
    error = appx_pkg_query(&g_env, FULL_NAME, &state, &version, family, _countof(family));
    ok(error == ERROR_SUCCESS && state == APPX_PKG_STAGED, "S1: query %lu state %lu\n", error, state);
    ok(version == ((ULONGLONG)1 << 48), "S1: version %I64x\n", version);
    ok(!wcscmp(family, FAMILY), "S1: family %ls\n", family);
    ok(appx_pkg_same_digest(&g_env, FULL_NAME, g_digest, sizeof(g_digest), &same) == ERROR_SUCCESS && same, "S1: same digest\n");
    {
        BYTE other[8] = { 9, 9, 9, 9, 9, 9, 9, 9 };
        ok(appx_pkg_same_digest(&g_env, FULL_NAME, other, sizeof(other), &same) == ERROR_SUCCESS && !same, "S1: other digest taken as the same\n");
    }
    make_package_record(L"x", NULL);
    memset(&info, 0, sizeof(info));
    info.full_name = FULL_NAME; info.family_name = FAMILY; info.package = &g_pkg; info.digest = g_digest;
    info.digest_length = sizeof(g_digest); info.signer_thumbprint = L"00"; info.signer_subject = L"CN=x";
    ok(appx_pkg_commit(&g_env, &info) == ERROR_ALREADY_EXISTS, "S1: a second commit of the name was not refused\n");
    /* names that become key names */
    info.full_name = L"..\\evil"; ok(appx_pkg_commit(&g_env, &info) == ERROR_INVALID_PARAMETER, "S1: a full name with a backslash was taken\n");
    info.full_name = L"a b"; ok(appx_pkg_commit(&g_env, &info) == ERROR_INVALID_PARAMETER, "S1: a full name with a space was taken\n");
    info.full_name = FULL_NAME2; info.family_name = L"Orm5\\x"; ok(appx_pkg_commit(&g_env, &info) == ERROR_INVALID_PARAMETER, "S1: a family name with a backslash was taken\n");
    info.family_name = FAMILY;
    g_app.id = (WCHAR *)L"A\\B"; ok(appx_pkg_commit(&g_env, &info) == ERROR_INVALID_PARAMETER, "S1: an application id with a backslash was taken\n");
    g_app.id = (WCHAR *)L"App";
    ok(!record_exists(FULL_NAME2), "S1: a refused commit left a record\n");
    ok(appx_pkg_query(&g_env, bad_names, NULL, NULL, NULL, 0) == ERROR_INVALID_PARAMETER, "S1: query of '..'\n");

    /* S2: families */
    ok(appx_pkg_check_family(&g_env, FAMILY, (ULONGLONG)2 << 48, FULL_NAME2) == ERROR_PACKAGE_ALREADY_EXISTS, "S2: a higher version was not refused with 15611\n");
    ok(appx_pkg_check_family(&g_env, FAMILY, (ULONGLONG)1 << 47, FULL_OLD) == ERROR_INSTALL_PACKAGE_DOWNGRADE, "S2: a lower version was not refused with 15622\n");
    ok(appx_pkg_check_family(&g_env, FAMILY, (ULONGLONG)1 << 48, FULL_NAME) == ERROR_SUCCESS, "S2: the record's own name counted\n");
    ok(appx_pkg_check_family(&g_env, L"Other_0123456789abc", (ULONGLONG)1 << 48, FULL_NAME2) == ERROR_SUCCESS, "S2: another family counted\n");

    /* S3: a record cut before its State is not a package and is replaced */
    reset_world();
    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls", g_store, FULL_NAME);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(k, L"Name", 0, REG_SZ, (const BYTE *)L"x", 4);
        RegCloseKey(k);
    }
    ok(appx_pkg_query(&g_env, FULL_NAME, &state, NULL, NULL, 0) == ERROR_FILE_NOT_FOUND, "S3: a record without State is a package\n");
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", NULL), "S3: install over the cut record\n");

    /* S4: users */
    ok(appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_REGISTERED, L"lnk:a|\0proto:b|c\0", 36) == ERROR_SUCCESS, "S4: user_set\n");
    error = appx_user_get(&g_env, g_sid, FULL_NAME, &state, &artifacts, &bytes);
    ok(error == ERROR_SUCCESS && state == APPX_USER_REGISTERED && artifacts && contains_prefix(artifacts, L"proto:b"), "S4: user_get %lu\n", error);
    HeapFree(GetProcessHeap(), 0, artifacts);
    ok(appx_user_set(&g_env, L"..\\x", FULL_NAME, APPX_USER_REGISTERED, NULL, 0) == ERROR_INVALID_PARAMETER, "S4: a SID with a backslash was taken\n");
    ok(appx_user_set(&g_env, L"S-1-5-21-1-2\\3", FULL_NAME, APPX_USER_REGISTERED, NULL, 0) == ERROR_INVALID_PARAMETER, "S4: a malformed SID was taken\n");
    ok(appx_user_set(&g_env, L"hello", FULL_NAME, APPX_USER_REGISTERED, NULL, 0) == ERROR_INVALID_PARAMETER, "S4: a non-SID was taken\n");
    ok(appx_user_set(&g_env, g_sid, L"a\\b", APPX_USER_REGISTERED, NULL, 0) == ERROR_INVALID_PARAMETER, "S4: a bad full name was taken\n");
    /* the user's key: SYSTEM and administrators only, no entry for the user (E2) */
    _snwprintf(path, _countof(path), L"%ls\\Users\\%ls", g_store, g_sid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, READ_CONTROL, &k) == ERROR_SUCCESS)
    {
        BYTE sd[1024];
        DWORD size = sizeof(sd);
        PACL dacl = NULL;
        BOOL present, defaulted;
        SECURITY_DESCRIPTOR_CONTROL control;
        DWORD revision;

        if (RegGetKeySecurity(k, DACL_SECURITY_INFORMATION, sd, &size) == ERROR_SUCCESS)
        {
            GetSecurityDescriptorControl(sd, &control, &revision);
            ok(control & SE_DACL_PROTECTED, "S4: the user's key DACL is not protected\n");
            GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
            ok(present && dacl && dacl->AceCount == 2, "S4: the user's key has %u entries, expected 2 (E2: none for the user)\n", dacl ? dacl->AceCount : 0);
        }
        RegCloseKey(k);
    }
    else
        ok(0, "S4: Users\\<SID> missing\n");

    /* S4b: the "registered" record the user's process start reads: an empty key Registered\<SID>\<FullName> while State is 1 */
    {
        WCHAR rp[700], rsid[700];
        HKEY rk;
        DWORD nvals = 99, nsubs = 99, error2;

        _snwprintf(rsid, _countof(rsid), L"%ls\\Registered\\%ls", g_store, g_sid);
        _snwprintf(rp, _countof(rp), L"%ls\\%ls", rsid, FULL_NAME);
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS, "S4b: no registered record for a State 1 key\n");
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS)
        {
            RegQueryInfoKeyW(rk, NULL, NULL, NULL, &nsubs, NULL, NULL, &nvals, NULL, NULL, NULL, NULL);
            ok(nvals == 0 && nsubs == 0, "S4b: the record holds %lu values and %lu keys, expected none\n", nvals, nsubs);
            RegCloseKey(rk);
        }
        /* the key of the SID: SYSTEM, administrators and READ for that user; the record below it inherits */
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, rsid, 0, READ_CONTROL, &rk) == ERROR_SUCCESS)
        {
            BYTE sd[1024];
            DWORD size = sizeof(sd);
            PACL dacl = NULL;
            BOOL present, defaulted;

            if (RegGetKeySecurity(rk, DACL_SECURITY_INFORMATION, sd, &size) == ERROR_SUCCESS &&
                GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl)
            {
                ACCESS_ALLOWED_ACE *ace = NULL;
                PSID user = NULL;

                ok(dacl->AceCount == 3, "S4b: Registered\\<SID> has %u entries, expected 3\n", dacl->AceCount);
                if (dacl->AceCount == 3 && GetAce(dacl, 2, (LPVOID *)&ace) && ConvertStringSidToSidW(g_sid, &user))
                {
                    ok(EqualSid((PSID)&ace->SidStart, user), "S4b: the third entry is not the user's\n");
                    ok(!(ace->Mask & (KEY_SET_VALUE | KEY_CREATE_SUB_KEY | WRITE_DAC | WRITE_OWNER | DELETE)),
                       "S4b: the user's entry has write rights: 0x%08lx\n", (ULONG)ace->Mask);
                    LocalFree(user);
                }
            }
            RegCloseKey(rk);
        }
        else
            ok(0, "S4b: Registered\\<SID> missing\n");
        /* migration: a registration made before the records are there; the service's start makes it */
        appx_reg_delete_tree(HKEY_LOCAL_MACHINE, rp);
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) != ERROR_SUCCESS, "S4b setup: the record is still there\n");
        error2 = appx_registered_sync(&g_env);
        ok(error2 == ERROR_SUCCESS && RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS, "S4b: sync made no record for an old registration (%lu)\n", error2);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS) RegCloseKey(rk);
        /* a pending removal and a deletion take it away; a record with no State 1 key behind it goes at the next sync */
        appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_PENDING_UNREG, NULL, 0);
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) != ERROR_SUCCESS, "S4b: the record stayed for a removal-pending key\n");
        appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_REGISTERED, L"lnk:a|\0proto:b|c\0", 36);
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS, "S4b: no record after registering again\n");
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, rp, 0, KEY_READ, &rk) == ERROR_SUCCESS) RegCloseKey(rk);
        {
            HKEY stray;
            WCHAR sp[700];

            _snwprintf(sp, _countof(sp), L"%ls\\Registered\\%ls\\Orm5.Stray_1.0.0.0_x64__0123456789abc", g_store, g_sid);
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, sp, 0, NULL, 0, KEY_READ, NULL, &stray, NULL) == ERROR_SUCCESS) RegCloseKey(stray);
            ok(appx_registered_sync(&g_env) == ERROR_SUCCESS && RegOpenKeyExW(HKEY_LOCAL_MACHINE, sp, 0, KEY_READ, &stray) != ERROR_SUCCESS,
               "S4b: a record with no registration behind it survived the sync\n");
        }
        /* a stale record that cannot be deleted is stepped over: the sync ends, and does not wait on it */
        {
            WCHAR up[700], upk[700];
            HKEY k1, k2;
            SECURITY_ATTRIBUTES sa2 = { sizeof(sa2), NULL, FALSE };
            HANDLE th;
            DWORD wait = WAIT_FAILED;

            _snwprintf(up, _countof(up), L"%ls\\Registered\\%ls\\Orm5.Undel_1.0.0.0_x64__0123456789abc", g_store, g_sid);
            _snwprintf(upk, _countof(upk), L"%ls\\sub", up);
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, up, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k1, NULL) == ERROR_SUCCESS &&
                ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;SD;;;WD)(A;;KA;;;WD)", SDDL_REVISION_1, &sa2.lpSecurityDescriptor, NULL))
            {
                if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, upk, 0, NULL, 0, KEY_ALL_ACCESS | WRITE_DAC, &sa2, &k2, NULL) == ERROR_SUCCESS)
                {
                    RegCloseKey(k2);
                    th = CreateThread(NULL, 0, SyncThread, NULL, 0, NULL);
                    if (th)
                    {
                        wait = WaitForSingleObject(th, 20000);
                        if (wait != WAIT_OBJECT_0) TerminateThread(th, 1);
                        CloseHandle(th);
                    }
                    ok(wait == WAIT_OBJECT_0, "S4b: the sync did not end with a stale record that cannot be deleted\n");
                    /* clean up: the owner gives itself the right back */
                    LocalFree(sa2.lpSecurityDescriptor);
                    sa2.lpSecurityDescriptor = NULL;
                    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;KA;;;WD)", SDDL_REVISION_1, &sa2.lpSecurityDescriptor, NULL) &&
                        RegOpenKeyExW(HKEY_LOCAL_MACHINE, upk, 0, WRITE_DAC, &k2) == ERROR_SUCCESS)
                    {
                        RegSetKeySecurity(k2, DACL_SECURITY_INFORMATION, sa2.lpSecurityDescriptor);
                        RegCloseKey(k2);
                    }
                }
                else
                    skip("S4b: no key that cannot be deleted\n");
                RegCloseKey(k1);
                if (sa2.lpSecurityDescriptor) LocalFree(sa2.lpSecurityDescriptor);
                appx_reg_delete_tree(HKEY_LOCAL_MACHINE, up);
            }
        }
    }

    /* S5: what keeps the files */
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && in_use, "S5: a registered user did not count\n");
    appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_PENDING_UNREG, NULL, 0);
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && !in_use, "S5: a pending key counted\n");
    appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_REGISTERING, NULL, 0);
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && !in_use, "S5: a half-made key counted\n");
    appx_user_delete(&g_env, g_sid, FULL_NAME);
    ok(appx_provisioned_set(&g_env, FAMILY, FULL_NAME) == ERROR_SUCCESS, "S5: provisioned_set\n");
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && in_use, "S5: a provisioned entry did not count\n");
    ok(appx_pkg_remove_files(&g_env, FULL_NAME) == ERROR_PACKAGES_IN_USE, "S5: a provisioned package's files went\n");
    ok(dir_exists(FULL_NAME) && record_exists(FULL_NAME), "S5: a refused removal changed something\n");
}

/* the machine record's value of one application: -1 absent, else the DWORD */
static int app_list_value(const WCHAR *full, const WCHAR *app)
{
    WCHAR path[700];
    HKEY k;
    DWORD v = 0, size = sizeof(v), type;
    int r = -2;

    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls\\Applications\\%ls", g_store, full, app);
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return -2;
    if (RegQueryValueExW(k, L"Executable", NULL, NULL, NULL, NULL) != ERROR_SUCCESS) r = -3;
    else if (RegQueryValueExW(k, L"AppListEntry", NULL, &type, (BYTE *)&v, &size) == ERROR_SUCCESS && type == REG_DWORD) r = (int)v;
    else r = -1;
    RegCloseKey(k);
    return r;
}

/* K37: an application the manifest keeps out of the app list gets no Start menu link; the record keeps the setting; both start by id and protocol */
static void test_app_list_entry(void)
{
    WCHAR aumid[400], target_path[MAX_PATH * 2];
    WCHAR *artifacts;
    GUID op;
    DWORD error;

    reset_world();
    g_two_apps = TRUE;
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "L1: install\n");
    g_two_apps = FALSE;
    ok(app_list_value(FULL_NAME, L"App") == -1, "L1: App has AppListEntry %d\n", app_list_value(FULL_NAME, L"App"));
    ok(app_list_value(FULL_NAME, L"Helper") == 0, "L1: Helper has AppListEntry %d\n", app_list_value(FULL_NAME, L"Helper"));
    op = next_guid();
    error = reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    ok(error == ERROR_SUCCESS, "L2: register %lu\n", error);
    ok(count_entries(g_programs) == 1, "L2: %d entries in the Start menu folder (one expected)\n", count_entries(g_programs));
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "L2: no link for the listed application\n");
    ok(!path_exists(g_programs, L"Orm5 Helper.lnk"), "L2: a link for the application with AppListEntry none\n");
    aumid[0] = 0;
    if (link_aumid(L"Orm5 Test App.lnk", aumid, _countof(aumid), target_path, _countof(target_path)))
        ok(!wcscmp(aumid, FAMILY L"!App"), "L2: AUMID %ls\n", aumid);
    ok(proto_key(L"orm5test") && proto_key(L"orm5helper"), "L3: the protocol of an application is missing (both start by protocol)\n");
    artifacts = user_artifacts(g_sid, FULL_NAME);
    ok(artifacts && contains_prefix(artifacts, L"lnk:Orm5 Test App.lnk|") && !wcsstr(artifacts, L"Helper"), "L2: the artifacts name a link for the unlisted application\n");
    HeapFree(GetProcessHeap(), 0, artifacts);
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS && count_entries(g_programs) == 1, "L4: a second registration changed the links\n");
    op = next_guid();
    ok(rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target) == ERROR_SUCCESS, "L5: remove\n");
    ok(count_entries(g_programs) == 0 && !proto_key(L"orm5helper"), "L5: links or protocols are left\n");

    /* L6: a package registered before the setting was kept has a link for every application; once the record says "none" the next
     * registration of the user makes the links again, without the one */
    reset_world();
    g_two_apps = TRUE;
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "L6: install\n");
    g_two_apps = FALSE;
    {
        WCHAR path[700];
        HKEY k;
        DWORD zero = 0;

        _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls\\Applications\\Helper", g_store, FULL_NAME);
        path[_countof(path) - 1] = 0;
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS, "L6: no Helper key\n");
        if (k)
        {
            RegDeleteValueW(k, L"AppListEntry");            /* the record as the earlier service wrote it */
            op = next_guid();
            ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "L6: register\n");
            ok(count_entries(g_programs) == 2, "L6: %d links for a record without the setting (two expected)\n", count_entries(g_programs));
            RegSetValueExW(k, L"AppListEntry", 0, REG_DWORD, (BYTE *)&zero, sizeof(zero));
            RegCloseKey(k);
            op = next_guid();
            ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "L6: register again\n");
            ok(count_entries(g_programs) == 1 && path_exists(g_programs, L"Orm5 Test App.lnk"),
               "L6: %d links after the record said none (one expected)\n", count_entries(g_programs));
            op = next_guid();
            ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS && count_entries(g_programs) == 1,
               "L6: the converged state is not stable\n");
        }
    }
}

static void test_register_remove(void)
{
    WCHAR aumid[400], target_path[MAX_PATH * 2], cmd[MAX_PATH * 2], expect[MAX_PATH * 2];
    WCHAR *artifacts;
    DWORD bytes, state, error;
    GUID op;
    HANDLE f;
    HKEY k = NULL;

    (void)bytes; (void)state;
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "R1: install\n");
    op = next_guid();
    error = reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    ok(error == ERROR_SUCCESS, "R1: register %lu\n", error);
    ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "R1: the user's key is not State 1\n");
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "R1: no Start menu link\n");
    aumid[0] = 0;
    if (link_aumid(L"Orm5 Test App.lnk", aumid, _countof(aumid), target_path, _countof(target_path)))
    {
        ok(!wcscmp(aumid, FAMILY L"!App"), "R1: AUMID %ls\n", aumid);
        WCHAR longexp[MAX_PATH * 2];

        _snwprintf(expect, _countof(expect), L"%ls\\%ls\\app.exe", g_root, FULL_NAME);
        /* the link keeps the path it was given (the test's temp directory in its short form) and reads back long */
        if (!GetLongPathNameW(expect, longexp, _countof(longexp))) wcscpy(longexp, expect);
        ok(!_wcsicmp(target_path, expect) || !_wcsicmp(target_path, longexp), "R1: link target %ls, expected %ls\n", target_path, expect);
    }
    else
        ok(0, "R1: the link could not be read back\n");
    ok(proto_key(L"orm5test"), "R1: no protocol key\n");
    _snwprintf(expect, _countof(expect), L"\"%ls\\%ls\\app.exe\" \"%%1\"", g_root, FULL_NAME);
    ok(read_command(L"orm5test", cmd, _countof(cmd)) && !wcscmp(cmd, expect), "R1: command line %ls\n", cmd);
    if (RegOpenKeyExW(g_classes_root, L"orm5test", 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS)
    {
        ok(RegQueryValueExW(k, L"URL Protocol", NULL, NULL, NULL, NULL) == ERROR_SUCCESS, "R1: no URL Protocol value\n");
        RegCloseKey(k);
    }
    ok((artifacts = user_artifacts(g_sid, FULL_NAME)) != NULL && contains_prefix(artifacts, L"lnk:Orm5 Test App.lnk|") &&
       contains_prefix(artifacts, L"proto:orm5test|"), "R1: the artifacts do not name the link and the protocol\n");
    if (artifacts)
    {
        const WCHAR *h = wcsstr(artifacts, L"lnk:Orm5 Test App.lnk|");

        ok(h && wcslen(h + 22) >= 64 && h[22] != 0, "R1: the link has no hash in the record\n");
    }
    HeapFree(GetProcessHeap(), 0, artifacts);
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "R2: a second registration failed\n");
    ok(count_entries(g_programs) == 1, "R2: %d entries in the Start menu folder\n", count_entries(g_programs));
    {
        HKEY j;
        _snwprintf(expect, _countof(expect), L"%ls\\Journal", g_store);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, expect, 0, KEY_READ, &j) == ERROR_SUCCESS)
        {
            DWORD n = 0;
            RegQueryInfoKeyW(j, NULL, NULL, NULL, &n, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
            ok(n == 0, "R2: %lu journal entries are left\n", n);
            RegCloseKey(j);
        }
    }

    /* D1: removal */
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    ok(error == ERROR_SUCCESS, "D1: remove %lu\n", error);
    ok(count_entries(g_programs) == 0, "D1: %d entries left in the Start menu folder\n", count_entries(g_programs));
    ok(!proto_key(L"orm5test"), "D1: the protocol key is left\n");
    ok(!user_state(g_sid, FULL_NAME), "D1: the user's key is left\n");
    ok(!record_exists(FULL_NAME), "D1: the package record is left\n");
    ok(!dir_exists(FULL_NAME), "D1: the package directory is left\n");
    ok(count_entries(g_staging) == 0, "D1: staging holds %d entries\n", count_entries(g_staging));
    op = next_guid();
    ok(rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target) == ERROR_FILE_NOT_FOUND, "D1: a second removal gave another answer\n");

    /* R3, R4: what is not ours stays */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "R3: install\n");
    RegCreateKeyExW(g_classes_root, L"orm5test", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL);
    RegSetValueExW(k, L"Foreign", 0, REG_SZ, (const BYTE *)L"x", 4);
    RegCloseKey(k);
    {
        WCHAR p[MAX_PATH * 2];
        _snwprintf(p, _countof(p), L"%ls\\Orm5 Test App.lnk", g_programs);
        f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, "foreign", 7, &w, NULL); CloseHandle(f); }
    }
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "R3: register\n");
    ok(!read_command(L"orm5test", cmd, _countof(cmd)), "R3: a foreign protocol key was given a command\n");
    ok(proto_key(L"orm5test"), "R3: the foreign key is gone\n");
    ok(path_exists(g_programs, L"Orm5 Test App (2).lnk"), "R4: the second link name was not used\n");
    ok((artifacts = user_artifacts(g_sid, FULL_NAME)) != NULL && !contains_prefix(artifacts, L"proto:"),
       "R3: the foreign protocol was recorded as ours\n");
    HeapFree(GetProcessHeap(), 0, artifacts);
    op = next_guid();
    ok(rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target) == ERROR_SUCCESS, "R4: remove\n");
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "R4: the foreign file was deleted\n");
    ok(!path_exists(g_programs, L"Orm5 Test App (2).lnk"), "R4: our link is left\n");
    ok(proto_key(L"orm5test"), "R3: removal deleted the foreign key\n");

    /* a link that was changed after it was written is not deleted by removal (it is not what was written) */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", NULL), "R4b: install\n");
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "R4b: register\n");
    {
        WCHAR p[MAX_PATH * 2];
        _snwprintf(p, _countof(p), L"%ls\\Orm5 Test App.lnk", g_programs);
        f = CreateFileW(p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) { DWORD w; SetFilePointer(f, 0, NULL, FILE_END); WriteFile(f, "x", 1, &w, NULL); CloseHandle(f); }
    }
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "R4b: a link that is not what was written was deleted\n");
}

/* R5: display names are never path components or key names */
static void test_display_names(void)
{
    static const struct { const WCHAR *display; const WCHAR *file; } cases[] =
    {
        { L"..\\..\\evil", L"App.lnk" },
        { L"a/b", L"App.lnk" },
        { L"CON", L"App.lnk" },
        { L"nul.txt", L"App.lnk" },
        { L"trailing.", L"App.lnk" },
        { L"ms-resource:AppName", L"App.lnk" },
        { L"", L"App.lnk" },
        { L"Fine Name", L"Fine Name.lnk" },
    };
    DWORD i;
    GUID op;

    for (i = 0; i < _countof(cases); i++)
    {
        reset_world();
        if (!install_package(FULL_NAME, FAMILY, 1, cases[i].display, NULL)) { ok(0, "R5: install %lu\n", i); continue; }
        op = next_guid();
        ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "R5: register for display name \"%ls\"\n", cases[i].display);
        ok(count_entries(g_programs) == 1 && path_exists(g_programs, cases[i].file), "R5: display name \"%ls\" gave another file name than %ls\n", cases[i].display, cases[i].file);
        ok(count_entries(g_base) == 4, "R5: something was made outside the Start menu folder (%d entries in the test directory)\n", count_entries(g_base));
    }
}

/* S: a link and a junction planted by the user, as that user */
static void test_user_plants(void)
{
    WCHAR junction[MAX_PATH * 2], protected_dir[MAX_PATH * 2];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    struct appx_user_target t;
    GUID op;
    DWORD error;
    HKEY k;
    WCHAR vpath[300];

    if (!g_std_token)
    {
        skip("no restricted token\n");
        return;
    }
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5link"), "S6: install\n");
    /* the Start menu folder is replaced by a junction to a folder this token cannot write (administrators and SYSTEM only) */
    _snwprintf(protected_dir, _countof(protected_dir), L"%ls\\protected", g_base);
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
    CreateDirectoryW(protected_dir, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    t = g_target;
    _snwprintf(junction, _countof(junction), L"%ls\\progjunction", g_base);
    {
        /* a junction made as the mklink /j does: reuse the writer test's way through cmd is not available, so use the
         * reparse ioctl */
        typedef struct { DWORD Tag; WORD Len; WORD Res; WORD SubOff, SubLen, PrintOff, PrintLen; WCHAR Path[1]; } MP;
        BYTE buf[2048];
        MP *r = (MP *)buf;
        WCHAR sub[MAX_PATH + 8];
        HANDLE h;
        DWORD got;
        WORD sublen;
        BOOL made = FALSE;

        if (CreateDirectoryW(junction, NULL))
        {
            _snwprintf(sub, _countof(sub), L"\\??\\%ls", protected_dir);
            sublen = (WORD)(wcslen(sub) * sizeof(WCHAR));
            memset(buf, 0, sizeof(buf));
            r->Tag = 0xA0000003;
            r->SubLen = sublen;
            r->PrintOff = sublen + sizeof(WCHAR);
            memcpy(r->Path, sub, sublen);
            r->Len = (WORD)(8 + sublen + 2 * sizeof(WCHAR));
            h = CreateFileW(junction, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (h != INVALID_HANDLE_VALUE)
            {
                made = DeviceIoControl(h, 0x000900A4 /* FSCTL_SET_REPARSE_POINT */, buf, 8 + 8 + sublen + 2 * sizeof(WCHAR), NULL, 0, &got, NULL);
                CloseHandle(h);
            }
        }
        if (!made)
            skip("no junctions on this file system\n");
        else
        {
            wcscpy(t.programs, junction);
            op = next_guid();
            error = reg_both(&g_env, &op, g_std_token, g_sid, FULL_NAME, &t);
            ok(error != ERROR_SUCCESS, "S3: registration through a junction to a protected folder succeeded\n");
            ok(count_entries(protected_dir) == 0, "S3: something was written below the protected folder (%d entries)\n", count_entries(protected_dir));
            ok(user_state(g_sid, FULL_NAME) == APPX_USER_PENDING_REG, "S3: the key is not pending after the failed user part\n");
        }
    }

    /* S2: a registry link planted at the scheme, to a machine key that does not exist yet; the token cannot create it */
    reset_world();
    _snwprintf(vpath, _countof(vpath), L"SOFTWARE\\appxdeploy-victim-%lu", GetCurrentProcessId());
    if (RegCreateKeyExW(g_classes_root, L"orm5link", 0, NULL, REG_OPTION_CREATE_LINK, KEY_ALL_ACCESS, NULL, &k, NULL) == ERROR_SUCCESS)
    {
        WCHAR target[400];

        _snwprintf(target, _countof(target), L"\\Registry\\Machine\\%ls", vpath);
        RegSetValueExW(k, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)target, (DWORD)wcslen(target) * sizeof(WCHAR));
        RegCloseKey(k);
        op = next_guid();
        error = reg_both(&g_env, &op, g_std_token, g_sid, FULL_NAME, &g_target);
        (void)error;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, vpath, 0, KEY_READ, &k) == ERROR_SUCCESS)
        {
            ok(0, "S2: a machine key was made through the user's link\n");
            RegCloseKey(k);
        }
        op = next_guid();
        rem_both(&g_env, &op, g_std_token, g_sid, FULL_NAME, FALSE, &g_target);
        delete_link_key(g_classes_root, L"orm5link");
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, vpath);
    }
    else
        skip("no registry links\n");
}

/* review M3: a package does not take a scheme the system owns, nor one the machine's classes already define */
static void test_protocol_guards(void)
{
    HKEY k;
    DWORD d;
    GUID op;
    WCHAR cmd[MAX_PATH * 2];
    static const WCHAR machine[] = L"SOFTWARE\\Classes\\orm5machine";

    reset_world();
    ok(RegCreateKeyExW(HKEY_LOCAL_MACHINE, machine, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, &d) == ERROR_SUCCESS, "PG: machine key\n");
    RegCloseKey(k);
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5machine");
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "PG: register\n");
    ok(!proto_key(L"orm5machine") && !read_command(L"orm5machine", cmd, _countof(cmd)), "PG: a scheme the machine defines was taken\n");
    ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "PG: the package was not registered\n");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, machine);
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"http");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    ok(!proto_key(L"http"), "PG: a reserved scheme was taken\n");
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5free");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    ok(proto_key(L"orm5free"), "PG: a free scheme was not registered\n");
}

static void test_two_users(void)
{
    GUID op;
    DWORD error;
    WCHAR *artifacts;
    DWORD bytes, state;

    (void)bytes; (void)state;
    /* D2: the package stays while another user has it */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "D2: install\n");
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target) == ERROR_SUCCESS, "D2: register 1\n");
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target) == ERROR_SUCCESS, "D2: register 2\n");
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    ok(error == ERROR_SUCCESS, "D2: remove 1: %lu\n", error);
    ok(dir_exists(FULL_NAME) && record_exists(FULL_NAME), "D2: the files went while another user has the package\n");
    ok(!user_state(g_sid, FULL_NAME) && user_state(SID2, FULL_NAME) == APPX_USER_REGISTERED, "D2: the users' keys are wrong\n");
    op = next_guid();
    ok(rem_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, FALSE, &g_target) == ERROR_SUCCESS, "D2: remove 2\n");
    ok(!dir_exists(FULL_NAME) && !record_exists(FULL_NAME), "D2: the files stayed after the last user\n");
    ok(count_entries(g_programs) == 0, "D2: %d entries left in the Start menu folder\n", count_entries(g_programs));

    /* D3: removal for all users with the second user logged off */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "D3: install\n");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    ok(error == ERROR_SUCCESS, "D3: remove for all users: %lu\n", error);
    ok(!dir_exists(FULL_NAME) && !record_exists(FULL_NAME), "D3: the files stayed\n");
    ok(user_state(SID2, FULL_NAME) == APPX_USER_PENDING_UNREG, "D3: the other user's key is not pending (%lu)\n", user_state(SID2, FULL_NAME));
    ok(count_entries(g_programs2) == 1, "D3: the other user's link is gone before that user's own part ran (%d)\n", count_entries(g_programs2));
    ok((artifacts = user_artifacts(SID2, FULL_NAME)) != NULL, "D3: the other user's own record is gone before its own part ran\n");
    HeapFree(GetProcessHeap(), 0, artifacts);
    error = sync_user(g_admin_token, SID2, &g_target);
    ok(error == ERROR_SUCCESS, "D3: unregister_pending %lu\n", error);
    ok(!user_state(SID2, FULL_NAME), "D3: the other user's key is left\n");
    ok(count_entries(g_programs2) == 0 && count_entries(g_programs) == 0, "D3: a link is left (%d, %d)\n", count_entries(g_programs2), count_entries(g_programs));
}

static void test_in_use_file(void)
{
    WCHAR p[MAX_PATH * 2];
    HANDLE f;
    GUID op;
    DWORD error;

    /* D4: a file of the package is open without FILE_SHARE_DELETE (a running image is) */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "D4: install\n");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    _snwprintf(p, _countof(p), L"%ls\\%ls\\app.exe", g_root, FULL_NAME);
    f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(f != INVALID_HANDLE_VALUE, "D4: open %lu\n", GetLastError());
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    ok(error == ERROR_SUCCESS, "D4: remove while a file is open: %lu\n", error);
    ok(!user_state(g_sid, FULL_NAME) && count_entries(g_programs) == 0, "D4: the registration is left\n");
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    error = appx_recover(&g_env);
    ok(error == ERROR_SUCCESS, "D4: recover %lu\n", error);
    ok(!record_exists(FULL_NAME) && !dir_exists(FULL_NAME), "D4: the package is left after the recovery\n");
    ok(count_entries(g_staging) == 0, "D4: staging holds %d entries after the recovery\n", count_entries(g_staging));
}

/* ---- crash rows ---- */

struct crash
{
    int target;             /* stop at the target-th step; < 0: only count */
    int seen;
    char names[40][40];
};

static BOOL crash_hook(void *context, const char *step)
{
    struct crash *c = context;

    if (c->seen < 40) { strncpy(c->names[c->seen], step, 39); c->names[c->seen][39] = 0; }
    c->seen++;
    return c->target < 0 || c->seen != c->target;
}

static void check_invariants(const char *what, int k, const char *step)
{
    DWORD st = user_state(g_sid, FULL_NAME);
    BOOL rec = record_exists(FULL_NAME), dir = dir_exists(FULL_NAME);
    WCHAR cmd[MAX_PATH * 2];

    if (st == APPX_USER_REGISTERED)
    {
        ok(rec && dir, "%s step %d (%s): registered but record %d dir %d\n", what, k, step, rec, dir);
        ok(path_exists(g_programs, L"Orm5 Test App.lnk") && read_command(L"orm5test", cmd, _countof(cmd)),
           "%s step %d (%s): registered without its link or protocol key\n", what, k, step);
    }
    else
    {
        ok(!st, "%s step %d (%s): the user's key is left in State %lu after the cleanup\n", what, k, step, st);
        ok(!path_exists(g_programs, L"Orm5 Test App.lnk"), "%s step %d (%s): a link is left\n", what, k, step);
        ok(!proto_key(L"orm5test"), "%s step %d (%s): the protocol key is left\n", what, k, step);
    }
    ok(!rec || dir, "%s step %d (%s): a record without its directory\n", what, k, step);
    ok(!dir || rec, "%s step %d (%s): a directory without its record\n", what, k, step);
    ok(count_entries(g_staging) == 0, "%s step %d (%s): staging holds %d entries\n", what, k, step, count_entries(g_staging));
}

static void test_crashes(void)
{
    struct crash c;
    struct appx_env env = g_env;
    int total, k;
    GUID op;
    DWORD error;

    env.step_hook = crash_hook;
    env.step_context = &c;

    /* C: registration cut at every step */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    c.target = -1; c.seen = 0;
    op = next_guid();
    reg_both(&env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    total = c.seen;
    ok(total >= 5, "C: a registration has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        c.target = k; c.seen = 0;
        op = next_guid();
        error = reg_both(&env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "C register step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "C register step %d (%s): recover %lu\n", k, step, error);
        error = sync_user(g_admin_token, g_sid, &g_target);
        ok(error == ERROR_SUCCESS, "C register step %d (%s): pending %lu\n", k, step, error);
        check_invariants("C register", k, step);
    }

    /* C: removal cut at every step */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    c.target = -1; c.seen = 0;
    op = next_guid();
    rem_both(&env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    total = c.seen;
    ok(total >= 8, "C: a removal has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        op = next_guid();
        reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
        c.target = k; c.seen = 0;
        op = next_guid();
        error = rem_both(&env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "C remove step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "C remove step %d (%s): recover %lu\n", k, step, error);
        error = sync_user(g_admin_token, g_sid, &g_target);
        ok(error == ERROR_SUCCESS, "C remove step %d (%s): pending %lu\n", k, step, error);
        check_invariants("C remove", k, step);
        /* and a removal that was cut can be asked again: the package ends up gone when the user asked for it */
        if (user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED)
        {
            op = next_guid();
            error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
            ok(error == ERROR_SUCCESS && !record_exists(FULL_NAME) && !dir_exists(FULL_NAME), "C remove step %d (%s): the second removal %lu\n", k, step, error);
        }
    }

    /* C: an add cut before and after the commit (the journal as the add of the next step writes it) */
    {
        static const struct { DWORD kind; DWORD step; BOOL record; BOOL dir; BOOL expect_dir; } rows[] =
        {
            { 1, 1, FALSE, FALSE, FALSE },      /* begun, nothing in the root */
            { 1, 2, FALSE, TRUE, FALSE },       /* renamed, no record: the directory is ours and goes */
            { 1, 3, TRUE, TRUE, FALSE },        /* committed, nobody registered: an add that did not finish is undone */
            { 1, 2, TRUE, TRUE, FALSE },        /* committed (step 3 not written), nobody registered: undone as well */
            { 1, 1, TRUE, TRUE, TRUE },         /* a reuse add that found the package staged and died: the package stays (review M1) */
            { 2, 3, TRUE, TRUE, TRUE },         /* a stage that was committed stays */
            { 2, 2, FALSE, TRUE, FALSE },
        };
        DWORD i;

        for (i = 0; i < _countof(rows); i++)
        {
            reset_world();
            if (rows[i].dir && !rows[i].record)
            {
                WCHAR p[MAX_PATH * 2];

                _snwprintf(p, _countof(p), L"%ls\\%ls", g_root, FULL_NAME);
                CreateDirectoryW(p, NULL);
            }
            if (rows[i].record) install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", NULL);
            op = next_guid();
            appx_journal_begin(g_store, &op, rows[i].kind, FULL_NAME, g_sid);
            appx_journal_step(g_store, &op, rows[i].step);
            error = appx_recover(&g_env);
            ok(error == ERROR_SUCCESS, "C add row %lu: recover %lu\n", i, error);
            ok(dir_exists(FULL_NAME) == rows[i].expect_dir, "C add row %lu (kind %lu step %lu): directory exists %d, expected %d\n", i, rows[i].kind, rows[i].step, dir_exists(FULL_NAME), rows[i].expect_dir);
            ok(record_exists(FULL_NAME) == rows[i].expect_dir, "C add row %lu: record exists %d, expected %d\n", i, record_exists(FULL_NAME), rows[i].expect_dir);
        }
    }

    /* recovery: a leftover in staging, a State 2 package, an orphan directory that stays */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", NULL);
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_REMOVING);
    {
        WCHAR p[MAX_PATH * 2];
        HKEY k2 = NULL;

        _snwprintf(p, _countof(p), L"%ls\\leftover", g_staging);
        CreateDirectoryW(p, NULL);
        _snwprintf(p, _countof(p), L"%ls\\orphan-dir", g_root);
        CreateDirectoryW(p, NULL);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "recover %lu\n", error);
        ok(!record_exists(FULL_NAME) && !dir_exists(FULL_NAME), "a package in State 2 was not finished\n");
        ok(count_entries(g_staging) == 0, "staging holds %d entries after the recovery\n", count_entries(g_staging));
        ok(dir_exists(L"orphan-dir"), "an orphan directory was deleted\n");
        _snwprintf(p, _countof(p), L"%ls\\Orphans", g_store);
        ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, p, 0, KEY_QUERY_VALUE, &k2) == ERROR_SUCCESS, "the orphan was not listed\n");
        if (k2) RegCloseKey(k2);
    }
}


/* ---- Stage and Add ---- */

static WCHAR g_afull[200], g_afamily[200];
static struct appxrec_file g_afiles[2];
static struct appxrec_table g_atable;
static const BYTE g_digest_b[8] = { 8, 7, 6, 5, 4, 3, 2, 1 };

static void make_add_package(WORD major, const WCHAR *name)
{
    make_package_record(L"Orm5 Test App", L"orm5test");
    g_pkg.version[0] = major;
    g_pkg.name = (WCHAR *)name;
    memset(g_afiles, 0, sizeof(g_afiles));
    g_afiles[0].kind = 1; g_afiles[0].size = g_exe ? g_exe_size : 10; g_afiles[0].path = (WCHAR *)L"app.exe"; g_afiles[0].path_len = 7;
    g_afiles[1].kind = 0; g_afiles[1].size = (DWORD)strlen(g_manifest); g_afiles[1].path = (WCHAR *)L"AppxManifest.xml"; g_afiles[1].path_len = 16;
    g_atable.files = g_afiles;
    g_atable.count = 2;
    g_atable.total = g_afiles[0].size + g_afiles[1].size;
    appx_package_names(&g_pkg, g_afull, _countof(g_afull), g_afamily, _countof(g_afamily));
}

/* The writer takes at most APPXW_MAX_DATA bytes per data call (the stream carries the bytes in records of that size): a service image
 * larger than that, as the image of a Debug build is, goes in pieces. */
static BOOL feed_data(struct appx_add *a, DWORD index, const BYTE *data, DWORD length, DWORD *e)
{
    DWORD part;

    while (length)
    {
        part = min(length, APPXW_MAX_DATA);
        if (!appx_add_data(a, index, data, part, e)) return FALSE;
        data += part;
        length -= part;
    }
    return TRUE;
}

static BOOL feed_files(struct appx_add *a)
{
    DWORD e = 0;
    BYTE data[10] = { 0 };

    return appx_add_file_begin(a, 0, &e) && feed_data(a, 0, g_exe ? g_exe : data, g_exe ? g_exe_size : 10, &e) && appx_add_file_end(a, 0, &e) &&
           appx_add_file_begin(a, 1, &e) && (!g_manifest[0] || feed_data(a, 1, (const BYTE *)g_manifest, (DWORD)strlen(g_manifest), &e)) &&
           appx_add_file_end(a, 1, &e);
}

static DWORD journal_count(void)
{
    HKEY j;
    WCHAR path[400];
    DWORD n = 0;

    _snwprintf(path, _countof(path), L"%ls\\Journal", g_store);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &j) == ERROR_SUCCESS)
    {
        RegQueryInfoKeyW(j, NULL, NULL, NULL, &n, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        RegCloseKey(j);
    }
    return n;
}


/* ---- the signed manifest the service parses itself ----
 *
 * A package with a service, firewall rules or a startup task is installed from the service's own summary of its signed manifest, and the
 * worker's must be the same in every field. The rows have the summary the worker would send as g_pkg; here the manifest a signed package
 * with that summary would have is written (its identity, its application and its extensions), the service parses it (the way manifesttie.c
 * does) and the worker's summary of the run is the one made from it, so an honest worker is exact and a row alters it with g_lie. */

static BOOL privileged_package(const struct appxrec_package *p)
{
    DWORD i;

    for (i = 0; i < p->extension_count; i++)
        if (p->extensions[i].kind == APPXPKG_EXTENSION_STARTUP_TASK || p->extensions[i].kind == APPXPKG_EXTENSION_SERVICE ||
            p->extensions[i].kind == APPXPKG_EXTENSION_FIREWALL_RULE)
            return TRUE;
    return FALSE;
}

static char *signed_manifest_xml(const struct appxrec_package *p)
{
    static const char *const archs[] = { "neutral", "x86", "x64" };
    char *x = malloc(16384);
    DWORD i, n = 0;
    BOOL svc = FALSE, lss = FALSE;

    for (i = 0; i < p->extension_count; i++)
        if (p->extensions[i].kind == APPXPKG_EXTENSION_SERVICE)
        {
            svc = TRUE;
            if (p->extensions[i].flags & APPXPKG_SVC_LOCAL_SYSTEM) lss = TRUE;
        }
    n += sprintf(x + n, "<?xml version=\"1.0\" encoding=\"utf-8\"?><Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
                 " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
                 " xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\""
                 " xmlns:desktop2=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2\""
                 " xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\""
                 " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
                 " IgnorableNamespaces=\"uap uap5 desktop2 desktop6 rescap\">");
    n += sprintf(x + n, "<Identity Name=\"%ls\" Version=\"%u.%u.%u.%u\" ProcessorArchitecture=\"%s\" Publisher=\"%ls\"", p->name, p->version[0],
                 p->version[1], p->version[2], p->version[3], archs[p->architecture], p->publisher);
    if (p->resource_id && p->resource_id[0]) n += sprintf(x + n, " ResourceId=\"%ls\"", p->resource_id);
    n += sprintf(x + n, "/><Properties><DisplayName>Orm5</DisplayName><PublisherDisplayName>Orm5</PublisherDisplayName>"
                 "<Logo>Assets\\Logo.png</Logo></Properties><Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.0.0\""
                 " MaxVersionTested=\"10.0.22621.0\"/></Dependencies><Resources><Resource Language=\"en-us\"/></Resources><Capabilities>"
                 "<rescap:Capability Name=\"runFullTrust\"/>");
    if (svc) n += sprintf(x + n, "<rescap:Capability Name=\"packagedServices\"/>");
    if (lss) n += sprintf(x + n, "<rescap:Capability Name=\"localSystemServices\"/>");
    n += sprintf(x + n, "</Capabilities><Applications><Application Id=\"%ls\" Executable=\"%ls\" EntryPoint=\"Windows.FullTrustApplication\">"
                 "<uap:VisualElements DisplayName=\"%ls\" Description=\"d\" BackgroundColor=\"transparent\" Square150x150Logo=\"Assets\\Logo.png\""
                 " Square44x44Logo=\"Assets\\Logo.png\"/><Extensions>", p->applications[0].id, p->applications[0].executable,
                 p->applications[0].display_name);
    for (i = 0; i < p->extension_count; i++)
    {
        const struct appxrec_extension *e = &p->extensions[i];

        if (e->kind == APPXPKG_EXTENSION_PROTOCOL)
            n += sprintf(x + n, "<uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"%ls\"/></uap:Extension>", e->name);
        else if (e->kind == APPXPKG_EXTENSION_STARTUP_TASK)
            n += sprintf(x + n, "<uap5:Extension Category=\"windows.startupTask\"><uap5:StartupTask TaskId=\"%ls\" Enabled=\"%s\" DisplayName=\"t\"/>"
                         "</uap5:Extension>", e->name, (e->flags & APPXPKG_EXT_ENABLED) ? "true" : "false");
        else if (e->kind == APPXPKG_EXTENSION_SERVICE)
            n += sprintf(x + n, "<desktop6:Extension Category=\"windows.service\" Executable=\"%ls\" EntryPoint=\"Windows.FullTrustApplication\">"
                         "<desktop6:Service Name=\"%ls\" StartupType=\"%s\" StartAccount=\"%s\"/></desktop6:Extension>", e->value, e->name,
                         (e->flags & APPXPKG_SVC_START_AUTO) ? "auto" : (e->flags & APPXPKG_SVC_START_DISABLED) ? "disabled" : "manual",
                         (e->flags & APPXPKG_SVC_LOCAL_SYSTEM) ? "localSystem" : (e->flags & APPXPKG_SVC_NETWORK_SERVICE) ? "networkService" : "localService");
    }
    n += sprintf(x + n, "</Extensions></Application></Applications><Extensions>");
    for (i = 0; i < p->extension_count; i++)
    {
        const struct appxrec_extension *e = &p->extensions[i];

        if (e->kind != APPXPKG_EXTENSION_FIREWALL_RULE) continue;
        n += sprintf(x + n, "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"%ls\"><desktop2:Rule"
                     " Direction=\"%s\" IPProtocol=\"%s\" Profile=\"%s%s%s\" LocalPortMin=\"%lu\" LocalPortMax=\"%lu\" RemotePortMin=\"%lu\""
                     " RemotePortMax=\"%lu\"/></desktop2:FirewallRules></desktop2:Extension>", e->name,
                     (e->flags & APPXPKG_FW_IN) ? "in" : "out", (e->flags & APPXPKG_FW_UDP) ? "UDP" : "TCP",
                     (e->flags & APPXPKG_FW_DOMAIN) ? "domain " : "", (e->flags & APPXPKG_FW_PRIVATE) ? "private " : "",
                     (e->flags & APPXPKG_FW_PUBLIC) ? "public" : "", e->port_min, e->port_max, e->remote_min, e->remote_max);
    }
    n += sprintf(x + n, "</Extensions></Package>");
    return x;
}

/* the worker's summary of a run: made from the signed manifest of P (the honest worker), then altered by G_LIE. WORKER's arrays are its
 * own copies; the strings are the derived summary's, which DERIVED keeps. */
static BOOL worker_summary(const struct appxrec_package *p, struct appxrec_package *derived, struct appxrec_package *worker,
                           struct appxpkg_manifest *m, DWORD *status)
{
    struct appxpkg_file file;
    struct appxpkg_table table;
    static const WORD version[4] = { 10, 0, 19045, 0 };
    char *xml = signed_manifest_xml(p);

    memset(&file, 0, sizeof(file));
    file.name.path = L"app.exe";
    file.name.len = 7;
    file.entry = 0;
    memset(&table, 0, sizeof(table));
    table.files = &file;
    table.count = 1;
    *status = appxpkg_parse_manifest(xml, (DWORD)strlen(xml), &table, version, m);
    if (*status) { free(xml); return FALSE; }
    m->data = xml;
    *status = appx_package_from_manifest(m, derived);
    if (*status) { appxpkg_free_manifest(m); return FALSE; }
    *worker = *derived;
    worker->applications = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)derived->application_count + 1) * sizeof(*worker->applications));
    worker->extensions = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)derived->extension_count + 1) * sizeof(*worker->extensions));
    memcpy(worker->applications, derived->applications, ((SIZE_T)derived->application_count + 1) * sizeof(*worker->applications));
    memcpy(worker->extensions, derived->extensions, (SIZE_T)derived->extension_count * sizeof(*worker->extensions));
    if (g_lie) g_lie(worker);
    return TRUE;
}

/* a whole add: begin, table, files, finish. *TABLE_ERROR: what the table step said. */
static DWORD run_add(const struct appx_env *env, DWORD kind, const WCHAR *sid, const BYTE *digest, DWORD digest_len, HANDLE token,
                     const struct appx_user_target *target, DWORD *table_error)
{
    struct appx_add_input in;
    struct appx_add *a;
    GUID op = next_guid();
    DWORD error, terr = 0;
    BOOL good;

    memset(&in, 0, sizeof(in));
    in.kind = kind; in.sid = sid; in.digest = digest; in.digest_length = digest_len;
    in.signer_thumbprint = L"00"; in.signer_subject = L"CN=Orm5 Test";
    in.caller_administrator = g_run_admin;
    error = appx_add_begin(env, &op, &in, &a);
    if (error) return error;
    if (g_manifest_verified && (g_force_derive || privileged_package(&g_pkg)))
    {
        struct appxpkg_manifest m;
        struct appxrec_package derived, worker;
        DWORD status;

        if (worker_summary(&g_pkg, &derived, &worker, &m, &status))
        {
            /* the compare, then the table of what the service made from the manifest */
            status = appx_add_manifest(a, &m, &worker);
            good = !status && appx_add_table(a, &worker, &g_atable, &terr) && feed_files(a);
            if (status) terr = status;
            if (table_error) *table_error = good ? 0 : terr;
            error = appx_add_finish(a, good ? ERROR_SUCCESS : (terr ? terr : ERROR_INSTALL_FAILED));
            if (!error && kind == APPXSVC_OP_ADD) error = sync_user_env(env, token, sid, target);
            HeapFree(GetProcessHeap(), 0, worker.applications);
            HeapFree(GetProcessHeap(), 0, worker.extensions);
            appxrec_free_package(&derived);
            appxpkg_free_manifest(&m);
            return error;
        }
        ok(0, "the signed manifest of the row does not parse: %lu\n", status);
        appx_add_abort(a);
        return status;
    }
    good = appx_add_table(a, &g_pkg, &g_atable, &terr) && feed_files(a);
    if (table_error) *table_error = good ? 0 : terr;
    error = appx_add_finish(a, good ? ERROR_SUCCESS : (terr ? terr : ERROR_INSTALL_FAILED));
    if (!error && kind == APPXSVC_OP_ADD) error = sync_user_env(env, token, sid, target);
    return error;
}

static void test_names(void)
{
    WCHAR id[14], full[200], family[200];

    ok(appx_publisher_id(L"CN=Orm5Probe", id) == ERROR_SUCCESS && !wcscmp(id, L"0p58frx9e3epj"), "N1: publisher id %ls\n", id);
    make_package_record(L"x", NULL);
    g_pkg.name = (WCHAR *)L"Orm5.Probe";
    g_pkg.publisher = (WCHAR *)L"CN=Orm5Probe";
    ok(appx_package_names(&g_pkg, full, _countof(full), family, _countof(family)) == ERROR_SUCCESS &&
       !wcscmp(full, L"Orm5.Probe_1.0.0.0_x64__0p58frx9e3epj") && !wcscmp(family, L"Orm5.Probe_0p58frx9e3epj"), "N1: names %ls %ls\n", full, family);
    g_pkg.resource_id = (WCHAR *)L"en-us";
    ok(appx_package_names(&g_pkg, full, _countof(full), family, _countof(family)) == ERROR_SUCCESS &&
       !wcscmp(full, L"Orm5.Probe_1.0.0.0_x64_en-us_0p58frx9e3epj"), "N1: full name with a resource id %ls\n", full);
    g_pkg.resource_id = (WCHAR *)L"";
    g_pkg.name = (WCHAR *)L"Evil\\..\\x";
    ok(appx_package_names(&g_pkg, full, _countof(full), family, _countof(family)) == ERROR_INSTALL_INVALID_PACKAGE, "N1: a name with a backslash was taken\n");
    g_pkg.name = (WCHAR *)L"Orm5.Probe";
    g_pkg.architecture = 7;
    ok(appx_package_names(&g_pkg, full, _countof(full), family, _countof(family)) == ERROR_INSTALL_INVALID_PACKAGE, "N1: an architecture of 7 was taken\n");
}

static void test_add(void)
{
    DWORD error, terr, state;
    BOOL same;
    WCHAR *artifacts;
    DWORD bytes;

    (void)bytes; (void)state;
    reset_world();
    make_add_package(1, L"Orm5.DeployTest");
    /* A1: Add */
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "A1: add %lu (table %lu)\n", error, terr);
    ok(record_exists(g_afull) && dir_exists(g_afull), "A1: record or directory missing\n");
    ok(user_state(g_sid, g_afull) == APPX_USER_REGISTERED, "A1: the caller is not registered\n");
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "A1: no link\n");
    ok(count_entries(g_staging) == 0 && journal_count() == 0, "A1: staging %d, journal %lu\n", count_entries(g_staging), journal_count());
    ok(appx_pkg_same_digest(&g_env, g_afull, g_digest, sizeof(g_digest), &same) == ERROR_SUCCESS && same, "A1: the digest was not recorded\n");
    ok((artifacts = user_artifacts(g_sid, g_afull)) != NULL && contains_prefix(artifacts, L"lnk:"), "A1: artifacts\n");
    HeapFree(GetProcessHeap(), 0, artifacts);

    /* A2: the same package for a second user reuses it; other bytes under the same name are refused */
    error = run_add(&g_env, APPXSVC_OP_ADD, SID2, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "A2: second add %lu\n", error);
    ok(user_state(SID2, g_afull) == APPX_USER_REGISTERED && user_state(g_sid, g_afull) == APPX_USER_REGISTERED, "A2: users\n");
    error = run_add(&g_env, APPXSVC_OP_ADD, SID2, g_digest_b, sizeof(g_digest_b), g_admin_token, &g_target, &terr);
    ok(error == ERROR_PACKAGE_ALREADY_EXISTS && terr == ERROR_PACKAGE_ALREADY_EXISTS, "A2: other bytes under the same name gave %lu\n", error);
    ok(dir_exists(g_afull) && count_entries(g_staging) == 0 && journal_count() == 0, "A2: a refused add left something\n");

    /* A3: families */
    make_add_package(2, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_PACKAGE_ALREADY_EXISTS, "A3: a higher version of an installed family gave %lu\n", error);
    ok(!dir_exists(g_afull) && !record_exists(g_afull) && count_entries(g_staging) == 0 && journal_count() == 0, "A3: a refused add left something\n");
    make_add_package(0, L"Orm5.DeployTest");
    g_pkg.version[1] = 5;
    appx_package_names(&g_pkg, g_afull, _countof(g_afull), g_afamily, _countof(g_afamily));
    g_pkg.version[0] = 0;
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_INSTALL_PACKAGE_DOWNGRADE, "A3: a lower version gave %lu\n", error);

    /* A4: Stage does not register; the reader failing after some files leaves nothing */
    reset_world();
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), NULL, NULL, &terr);
    ok(error == ERROR_SUCCESS, "A4: stage %lu\n", error);
    ok(record_exists(g_afull) && dir_exists(g_afull) && !user_state(g_sid, g_afull) && count_entries(g_programs) == 0, "A4: a stage registered or did not stage\n");
    reset_world();
    {
        struct appx_add_input in;
        struct appx_add *a;
        GUID op = next_guid();
        DWORD e = 0;
        BYTE data[10] = { 0 };

        memset(&in, 0, sizeof(in));
        in.kind = APPXSVC_OP_ADD; in.sid = g_sid; in.digest = g_digest; in.digest_length = sizeof(g_digest);
        in.signer_thumbprint = L"00"; in.signer_subject = L"CN=x";
        ok(appx_add_begin(&g_env, &op, &in, &a) == ERROR_SUCCESS, "A4: begin\n");
        ok(appx_add_table(a, &g_pkg, &g_atable, &e), "A4: table %lu\n", e);
        appx_add_file_begin(a, 0, &e);
        appx_add_data(a, 0, data, 4, &e);
        ok(appx_add_finish(a, ERROR_TIMEOUT) == ERROR_TIMEOUT, "A4: the reader's error was changed\n");
        ok(!dir_exists(g_afull) && !record_exists(g_afull) && count_entries(g_staging) == 0 && journal_count() == 0, "A4: a failed add left something\n");
    }

    /* A5: the user part fails (the Start menu folder is not there): the machine part stands, the key stays State 4 (pending) and the
     * user's next sync, with working places, finishes it; a package another user has is never touched by this */
    {
        struct appx_user_target bad = g_target;

        wcscpy(bad.programs, g_programs);
        wcscat(bad.programs, L"\\nonexistent");
        reset_world();
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &bad, &terr);
        ok(error != ERROR_SUCCESS, "A5: the user part succeeded without a Start menu folder\n");
        ok(dir_exists(g_afull) && record_exists(g_afull) && user_state(g_sid, g_afull) == APPX_USER_PENDING_REG && journal_count() == 0 &&
           count_entries(g_staging) == 0,
           "A5: the machine part did not stand (dir %d record %d user %lu journal %lu)\n", dir_exists(g_afull), record_exists(g_afull), user_state(g_sid, g_afull), journal_count());
        ok(run_add(&g_env, APPXSVC_OP_ADD, SID2, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr) == ERROR_SUCCESS, "A5: add for the second user\n");
        ok(user_state(SID2, g_afull) == APPX_USER_REGISTERED && user_state(g_sid, g_afull) == APPX_USER_PENDING_REG, "A5: the second user's add changed the first's key\n");
        error = sync_user(g_admin_token, g_sid, &g_target);
        ok(error == ERROR_SUCCESS && user_state(g_sid, g_afull) == APPX_USER_REGISTERED && path_exists(g_programs, L"Orm5 Test App.lnk"),
           "A5: the next sync did not finish the registration (%lu)\n", error);
    }
}

static void test_add_crashes(void)
{
    struct crash c;
    struct appx_env env = g_env;
    int total, k;
    DWORD error, terr;

    env.step_hook = crash_hook;
    env.step_context = &c;
    reset_world();
    make_add_package(1, L"Orm5.DeployTest");
    c.target = -1; c.seen = 0;
    run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    total = c.seen;
    ok(total >= 10, "C add: only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];
        DWORD st;

        reset_world();
        make_add_package(1, L"Orm5.DeployTest");
        c.target = k; c.seen = 0;
        error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "C add step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "C add step %d (%s): recover %lu\n", k, step, error);
        error = sync_user(g_admin_token, g_sid, &g_target);
        ok(error == ERROR_SUCCESS, "C add step %d (%s): pending %lu\n", k, step, error);
        st = user_state(g_sid, g_afull);
        if (st == APPX_USER_REGISTERED)
        {
            ok(record_exists(g_afull) && dir_exists(g_afull) && path_exists(g_programs, L"Orm5 Test App.lnk"), "C add step %d (%s): registered but incomplete\n", k, step);
        }
        else
        {
            ok(!st && !record_exists(g_afull) && !dir_exists(g_afull), "C add step %d (%s): a half-made add survived (user %lu record %d dir %d)\n", k, step, st, record_exists(g_afull), dir_exists(g_afull));
            ok(!path_exists(g_programs, L"Orm5 Test App.lnk") && !proto_key(L"orm5test"), "C add step %d (%s): artifacts are left\n", k, step);
        }
        ok(count_entries(g_staging) == 0 && journal_count() == 0, "C add step %d (%s): staging %d journal %lu\n", k, step, count_entries(g_staging), journal_count());
    }
}


/* ---- provisioning for all users and the logon registration (step 3a) ---- */

static BOOL prov_is(const WCHAR *family, const WCHAR *full)
{
    WCHAR cur[260];

    return appx_provisioned_get(&g_env, family, cur, _countof(cur)) == ERROR_SUCCESS && (!full || !_wcsicmp(cur, full));
}

static BOOL depro_is(const WCHAR *family)
{
    BOOL present = FALSE;

    appx_deprovisioned_get(&g_env, family, &present);
    return present;
}

static BOOL removed_is(const WCHAR *sid, const WCHAR *family)
{
    BOOL present = FALSE;

    appx_removed_get(&g_env, sid, family, &present);
    return present;
}

static DWORD logon(const struct appx_env *env, HANDLE token, const WCHAR *sid)
{
    DWORD machine = appx_machine_logon(env, sid), user;

    if (machine == ERROR_PROCESS_ABORTED) return machine;
    user = sync_user_env(env, token, sid, &g_target);
    return machine ? machine : user;
}

static void test_provision(void)
{
    GUID op;
    DWORD error;
    WCHAR *artifacts;
    DWORD bytes, state;

    /* PV1: Provision by an administrator: the entry, the caller registered at once, nobody else */
    reset_world();
    ok(install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test"), "PV1: install\n");
    ok(!prov_is(FAMILY, NULL), "PV1: provisioned before the call\n");
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_SUCCESS, "PV1: provision %lu\n", error);
    ok(prov_is(FAMILY, FULL_NAME), "PV1: no entry\n");
    ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "PV1: the caller is not registered\n");
    ok(!user_state(SID2, FULL_NAME), "PV1: another user got it at the call\n");
    ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "PV1: no link for the caller\n");
    ok(journal_count() == 0, "PV1: journal entries left\n");
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_SUCCESS && prov_is(FAMILY, FULL_NAME), "PV1: provision again %lu\n", error);

    /* PV2: a standard user: access denied, nothing changed */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    error = prov_both(&g_env, &op, FALSE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_ACCESS_DENIED, "PV2: provision by a standard user %lu\n", error);
    ok(!prov_is(FAMILY, NULL) && !user_state(g_sid, FULL_NAME) && journal_count() == 0, "PV2: something changed\n");
    op = next_guid();
    error = appx_op_deprovision(&g_env, &op, FALSE, g_sid, FAMILY);
    ok(error == APPX_E_PACKAGE_NOT_FOUND, "PV2: deprovision by a standard user of a family that is not provisioned (W37-06) %lu\n", error);
    op = next_guid();
    ok(prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target) == ERROR_SUCCESS, "PV2: provision for the next row\n");
    op = next_guid();
    error = appx_op_deprovision(&g_env, &op, FALSE, g_sid, FAMILY);
    ok(error == APPX_E_ELEVATION_REQUIRED && prov_is(FAMILY, FULL_NAME), "PV2: deprovision by a standard user of a provisioned family %lu\n", error);

    /* PV3: a family that is not staged; the highest staged version is taken; a package being removed is not */
    reset_world();
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == APPX_E_PACKAGE_NOT_FOUND && journal_count() == 0, "PV3: provision of nothing (W37-06) %lu\n", error);
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, L"..\\x", &g_target);
    ok(error == ERROR_INVALID_PARAMETER, "PV3: a bad family %lu\n", error);
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    install_package(FULL_NAME2, FAMILY, 2, L"Orm5 Test App", L"orm5test2");
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_SUCCESS && prov_is(FAMILY, FULL_NAME2), "PV3: the highest version is not provisioned (%lu)\n", error);
    ok(user_state(g_sid, FULL_NAME2) == APPX_USER_REGISTERED && !user_state(g_sid, FULL_NAME), "PV3: the caller has the wrong version\n");
    appx_pkg_set_state(&g_env, FULL_NAME2, APPX_PKG_REMOVING);
    appx_provisioned_delete(&g_env, FAMILY);
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_SUCCESS && prov_is(FAMILY, FULL_NAME), "PV3: a package being removed was taken (%lu)\n", error);

    /* PV4: Deprovision keeps the registrations and the files; the marker; a later Provision clears it */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    op = next_guid();
    error = appx_op_deprovision(&g_env, &op, TRUE, g_sid, FAMILY);
    ok(error == ERROR_SUCCESS, "PV4: deprovision %lu\n", error);
    ok(!prov_is(FAMILY, NULL) && depro_is(FAMILY), "PV4: entry %d marker %d\n", prov_is(FAMILY, NULL), depro_is(FAMILY));
    ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED && dir_exists(FULL_NAME) && record_exists(FULL_NAME), "PV4: the registration or the files went\n");
    op = next_guid();
    ok(appx_op_deprovision(&g_env, &op, TRUE, g_sid, FAMILY) == APPX_E_PACKAGE_NOT_FOUND, "PV4: deprovision of a family that is not provisioned (W37-06)\n");
    ok(journal_count() == 0, "PV4: journal entries left\n");
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    ok(error == ERROR_SUCCESS && prov_is(FAMILY, FULL_NAME) && !depro_is(FAMILY), "PV4: provision after deprovision %lu\n", error);

    /* PV5: the logon registration */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS, "PV5: logon %lu\n", error);
    ok(user_state(SID2, FULL_NAME) == APPX_USER_REGISTERED, "PV5: the user was not registered\n");
    ok(journal_count() == 0, "PV5: journal entries left\n");
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS && user_state(SID2, FULL_NAME) == APPX_USER_REGISTERED, "PV5: the second logon %lu\n", error);
    ok(count_entries(g_programs) == 2 || count_entries(g_programs) == 1, "PV5: %d links\n", count_entries(g_programs));
    /* the same with the restricted token (a standard user's) for the caller who is registered already: nothing to do */
    if (g_std_token)
    {
        error = logon(&g_env, g_std_token, g_sid);
        ok(error == ERROR_SUCCESS, "PV5: logon with the restricted token %lu\n", error);
    }

    /* PV6: not for a user who removed it, not when deprovisioned, not for a package being removed or of another family */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    logon(&g_env, g_admin_token, SID2);
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, FALSE, &g_target);
    ok(error == ERROR_SUCCESS, "PV6: remove %lu\n", error);
    ok(removed_is(SID2, FAMILY), "PV6: no marker after a user removed a provisioned package\n");
    ok(prov_is(FAMILY, FULL_NAME) && dir_exists(FULL_NAME) && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "PV6: the removal touched the others\n");
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS && !user_state(SID2, FULL_NAME), "PV6: the user got it back at the logon (%lu)\n", error);
    /* the user asks for it again: the marker goes */
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target) == ERROR_SUCCESS, "PV6: register\n");
    ok(!removed_is(SID2, FAMILY), "PV6: the marker stayed after a registration\n");
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, FALSE, &g_target);
    ok(removed_is(SID2, FAMILY), "PV6: no marker (2)\n");
    /* a package that is not provisioned: no marker */
    appx_removed_delete(&g_env, SID2, FAMILY);
    appx_provisioned_delete(&g_env, FAMILY);
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, FALSE, &g_target);
    ok(!removed_is(SID2, FAMILY), "PV6: a marker for a package that is not provisioned\n");
    /* entries the logon must not register */
    appx_provisioned_set(&g_env, FAMILY, FULL_NAME);
    appx_deprovisioned_set(&g_env, FAMILY);
    logon(&g_env, g_admin_token, SID2);
    ok(!user_state(SID2, FULL_NAME), "PV6: registered although deprovisioned\n");
    appx_deprovisioned_delete(&g_env, FAMILY);
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_REMOVING);
    logon(&g_env, g_admin_token, SID2);
    ok(!user_state(SID2, FULL_NAME), "PV6: registered a package being removed\n");
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_STAGED);
    appx_provisioned_delete(&g_env, FAMILY);
    appx_provisioned_set(&g_env, L"Other.Family_0123456789abc", FULL_NAME);        /* an entry under the wrong family */
    logon(&g_env, g_admin_token, SID2);
    ok(!user_state(SID2, FULL_NAME), "PV6: registered through an entry of another family\n");
    appx_provisioned_delete(&g_env, L"Other.Family_0123456789abc");
    appx_provisioned_set(&g_env, FAMILY, L"Orm5.Gone_1.0.0.0_x64__0123456789abc");   /* an entry naming no package */
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS, "PV6: an entry naming no package: %lu\n", error);

    /* PV7: the logon cleans what a removal for all users left for that user */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    ok(user_state(SID2, FULL_NAME) == APPX_USER_PENDING_UNREG, "PV7: not pending\n");
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS && !user_state(SID2, FULL_NAME) && count_entries(g_programs) == 0, "PV7: the logon left the other removal's leftovers (%lu, %d)\n", error, count_entries(g_programs));

    /* PV8: remove for all users of a provisioned package: the entry goes with the marker, the files go */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    logon(&g_env, g_admin_token, SID2);
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    ok(error == ERROR_SUCCESS, "PV8: remove for all users %lu\n", error);
    ok(!prov_is(FAMILY, NULL) && depro_is(FAMILY), "PV8: entry %d marker %d\n", prov_is(FAMILY, NULL), depro_is(FAMILY));
    ok(!record_exists(FULL_NAME) && !dir_exists(FULL_NAME), "PV8: the files stayed\n");
    ok(user_state(SID2, FULL_NAME) == APPX_USER_PENDING_UNREG, "PV8: the other user is not pending\n");
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS && !user_state(SID2, FULL_NAME), "PV8: logon %lu\n", error);
    /* the order of the installer: deprovision, then remove for all users */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    op = next_guid();
    appx_op_deprovision(&g_env, &op, TRUE, g_sid, FAMILY);
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    ok(error == ERROR_SUCCESS && !record_exists(FULL_NAME) && !dir_exists(FULL_NAME), "PV8: deprovision then remove: %lu\n", error);
    /* a provisioned package removed by one user is not removed for the others */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, FALSE, &g_target);
    ok(record_exists(FULL_NAME) && dir_exists(FULL_NAME) && prov_is(FAMILY, FULL_NAME), "PV8: a provisioned package went with its last user\n");
    ok(removed_is(g_sid, FAMILY), "PV8: no marker\n");
    (void)artifacts; (void)bytes; (void)state;
}

/* the state a cut operation must leave after the recovery and the user's cleanup */
static void prov_invariants(const char *what, int k, const char *step)
{
    ok(journal_count() == 0, "%s step %d (%s): journal entries left\n", what, k, step);
    ok(!(prov_is(FAMILY, NULL) && depro_is(FAMILY)), "%s step %d (%s): provisioned and deprovisioned\n", what, k, step);
    if (prov_is(FAMILY, NULL))
    {
        WCHAR cur[260];

        appx_provisioned_get(&g_env, FAMILY, cur, _countof(cur));
        ok(record_exists(cur) && dir_exists(cur), "%s step %d (%s): the entry names a package that is gone\n", what, k, step);
    }
    ok(!record_exists(FULL_NAME) || dir_exists(FULL_NAME), "%s step %d (%s): a record without its directory\n", what, k, step);
    ok(!dir_exists(FULL_NAME) || record_exists(FULL_NAME), "%s step %d (%s): a directory without its record\n", what, k, step);
    {
        DWORD st = user_state(g_sid, FULL_NAME);

        ok(!st || st == APPX_USER_REGISTERED, "%s step %d (%s): the caller's key is in State %lu\n", what, k, step, st);
        if (st == APPX_USER_REGISTERED)
            ok(path_exists(g_programs, L"Orm5 Test App.lnk"), "%s step %d (%s): registered without its link\n", what, k, step);
        else
            ok(!path_exists(g_programs, L"Orm5 Test App.lnk"), "%s step %d (%s): a link is left\n", what, k, step);
    }
    ok(count_entries(g_staging) == 0, "%s step %d (%s): staging holds %d entries\n", what, k, step, count_entries(g_staging));
}

static void test_provision_crashes(void)
{
    struct crash c;
    struct appx_env env = g_env;
    int total, k;
    GUID op;
    DWORD error;

    env.step_hook = crash_hook;
    env.step_context = &c;

    /* Provision cut at every step */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    appx_deprovisioned_set(&g_env, FAMILY);
    c.target = -1; c.seen = 0;
    op = next_guid();
    prov_both(&env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    total = c.seen;
    ok(total >= 6, "a provisioning has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        appx_deprovisioned_set(&g_env, FAMILY);
        c.target = k; c.seen = 0;
        op = next_guid();
        error = prov_both(&env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "provision step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "provision step %d (%s): recover %lu\n", k, step, error);
        error = sync_user(g_admin_token, g_sid, &g_target);
        ok(error == ERROR_SUCCESS, "provision step %d (%s): pending %lu\n", k, step, error);
        prov_invariants("provision", k, step);
        /* whatever was cut, the caller can provision again */
        op = next_guid();
        error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
        ok(error == ERROR_SUCCESS && prov_is(FAMILY, FULL_NAME) && !depro_is(FAMILY) &&
           user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "provision step %d (%s): provision again %lu\n", k, step, error);
    }

    /* Deprovision cut at every step */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    c.target = -1; c.seen = 0;
    op = next_guid();
    appx_op_deprovision(&env, &op, TRUE, g_sid, FAMILY);
    total = c.seen;
    ok(total >= 3, "a deprovisioning has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        op = next_guid();
        prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
        c.target = k; c.seen = 0;
        op = next_guid();
        error = appx_op_deprovision(&env, &op, TRUE, g_sid, FAMILY);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "deprovision step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "deprovision step %d (%s): recover %lu\n", k, step, error);
        prov_invariants("deprovision", k, step);
        ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "deprovision step %d (%s): the registration went\n", k, step);
        op = next_guid();
        error = appx_op_deprovision(&g_env, &op, TRUE, g_sid, FAMILY);
        ok((error == ERROR_SUCCESS || error == APPX_E_PACKAGE_NOT_FOUND) && !prov_is(FAMILY, NULL), "deprovision step %d (%s): deprovision again %lu\n", k, step, error);   /* recovery may have finished it: then not provisioned (W37-06) */
    }

    /* the logon registration cut at every step */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    appx_provisioned_set(&g_env, FAMILY, FULL_NAME);
    c.target = -1; c.seen = 0;
    logon(&env, g_admin_token, g_sid);
    total = c.seen;
    ok(total >= 5, "a logon registration has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        appx_provisioned_set(&g_env, FAMILY, FULL_NAME);
        c.target = k; c.seen = 0;
        error = logon(&env, g_admin_token, g_sid);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "logon step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "logon step %d (%s): recover %lu\n", k, step, error);
        error = logon(&g_env, g_admin_token, g_sid);
        ok(error == ERROR_SUCCESS, "logon step %d (%s): the next logon %lu\n", k, step, error);
        prov_invariants("logon", k, step);
        ok(user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED, "logon step %d (%s): not registered after the next logon\n", k, step);
    }

    /* a removal for all users of a provisioned package cut at every step, two users */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    c.target = -1; c.seen = 0;
    op = next_guid();
    rem_both(&env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    total = c.seen;
    ok(total >= 10, "a removal for all users has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
        op = next_guid();
        prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target);
        op = next_guid();
        reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
        c.target = k; c.seen = 0;
        op = next_guid();
        error = rem_both(&env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "remove-all step %d (%s): the operation went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "remove-all step %d (%s): recover %lu\n", k, step, error);
        sync_user(g_admin_token, g_sid, &g_target);
        sync_user(g_admin_token, SID2, &g_target);
        prov_invariants("remove-all", k, step);
        {
            DWORD s2 = user_state(SID2, FULL_NAME);

            ok(!s2 || s2 == APPX_USER_REGISTERED, "remove-all step %d (%s): the other user's key is in State %lu\n", k, step, s2);
        }
    }
}


/* ---- the split (EARLY-R37-IFACE4) and the conditions of REVIEW-MSIX-DECISION-E ---- */

static BOOL as_std_open(const WCHAR *sub, REGSAM access, DWORD *error)
{
    HKEY k;
    WCHAR path[500];
    BOOL opened;

    _snwprintf(path, _countof(path), L"%ls\\%ls", g_store, sub);
    SetThreadToken(NULL, g_std_token);
    *error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, access, &k);
    SetThreadToken(NULL, NULL);
    opened = *error == ERROR_SUCCESS;
    if (opened) RegCloseKey(k);
    return opened;
}

static void test_split(void)
{
    GUID op;
    DWORD error, err2;
    BOOL in_use;
    WCHAR sub[400], file[MAX_PATH * 2];

    /* SP1: the client dies between the two parts: the machine part's key is State 4, nothing of the user's is there; the logon
     * function (the sync) finishes it */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    error = appx_op_register(&g_env, &op, g_sid, FULL_NAME, TRUE);
    ok(error == ERROR_SUCCESS, "SP1: machine part %lu\n", error);
    ok(user_state(g_sid, FULL_NAME) == APPX_USER_PENDING_REG && count_entries(g_programs) == 0 && !proto_key(L"orm5test"), "SP1: the machine part wrote user things (state %lu)\n", user_state(g_sid, FULL_NAME));
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && in_use, "SP1: a pending registration does not hold the files\n");
    ok(appx_pkg_remove_files(&g_env, FULL_NAME) == ERROR_PACKAGES_IN_USE, "SP1: the files went under a pending registration\n");
    error = logon(&g_env, g_admin_token, g_sid);
    ok(error == ERROR_SUCCESS && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED && path_exists(g_programs, L"Orm5 Test App.lnk") && proto_key(L"orm5test"),
       "SP1: the logon function did not finish it (%lu)\n", error);

    /* SP2: removal for all users: the caller's side goes at once, the other user's key is State 2 and its side stays until its own sync;
     * the sync of A never touches B */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);
    ok(error == ERROR_SUCCESS && !user_state(g_sid, FULL_NAME) && count_entries(g_programs) == 0, "SP2: the caller's side is left (%lu)\n", error);
    ok(user_state(SID2, FULL_NAME) == APPX_USER_PENDING_UNREG && count_entries(g_programs2) == 1, "SP2: the other user's side changed before its own sync\n");
    error = sync_user(g_admin_token, g_sid, &g_target);
    ok(error == ERROR_SUCCESS && user_state(SID2, FULL_NAME) == APPX_USER_PENDING_UNREG && count_entries(g_programs2) == 1,
       "SP2: the sync of A touched B (%lu)\n", error);
    error = logon(&g_env, g_admin_token, SID2);
    ok(error == ERROR_SUCCESS && !user_state(SID2, FULL_NAME) && count_entries(g_programs2) == 0, "SP2: B's leftovers did not go at B's logon (%lu)\n", error);

    /* SP3 (E2): a standard user cannot change machine records and cannot read the users' keys; the package records it needs are readable */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    if (!g_std_token)
        skip("no restricted token\n");
    else
    {
        _snwprintf(sub, _countof(sub), L"Packages\\%ls", FULL_NAME);
        ok(as_std_open(sub, KEY_QUERY_VALUE, &err2), "SP3: a standard user cannot read the package record (%lu)\n", err2);
        ok(!as_std_open(sub, KEY_SET_VALUE, &err2) && err2 == ERROR_ACCESS_DENIED, "SP3: a standard user can write the package record (%lu)\n", err2);
        _snwprintf(sub, _countof(sub), L"Users\\%ls\\%ls", g_sid, FULL_NAME);
        ok(!as_std_open(sub, KEY_SET_VALUE, &err2) && err2 == ERROR_ACCESS_DENIED, "SP3: a standard user can write its own machine key (%lu)\n", err2);
        ok(!as_std_open(sub, KEY_QUERY_VALUE, &err2) && err2 == ERROR_ACCESS_DENIED, "SP3/E2: a standard user can read the users' keys (%lu)\n", err2);
        _snwprintf(sub, _countof(sub), L"Users\\%ls", SID2);
        ok(!as_std_open(sub, KEY_QUERY_VALUE, &err2), "SP3/E2: a standard user can read another user's key\n");
        ok(!as_std_open(L"Provisioned", KEY_SET_VALUE, &err2) && !as_std_open(L"Journal", KEY_QUERY_VALUE, &err2), "SP3: a standard user can reach the provisioned set or the journal\n");
        /* the registered records: the user reads its own, makes nothing (neither a key under Registered nor under its own SID) */
        _snwprintf(sub, _countof(sub), L"Registered\\%ls\\%ls", g_sid, FULL_NAME);
        ok(as_std_open(sub, KEY_QUERY_VALUE, &err2), "SP3: a standard user cannot read its own registered record (%lu)\n", err2);
        _snwprintf(sub, _countof(sub), L"Registered\\%ls", SID2);
        ok(!as_std_open(sub, KEY_QUERY_VALUE, &err2), "SP3: a standard user can read another user's registered key\n");
        {
            HKEY k;
            WCHAR path[500];
            LONG r1, r2;

            SetThreadToken(NULL, g_std_token);
            _snwprintf(path, _countof(path), L"%ls\\Registered\\Orm5.Forged_1.0.0.0_x64__0123456789abc", g_store);
            r1 = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ, NULL, &k, NULL);
            if (r1 == ERROR_SUCCESS) RegCloseKey(k);
            _snwprintf(path, _countof(path), L"%ls\\Registered\\%ls\\Orm5.Forged_1.0.0.0_x64__0123456789abc", g_store, g_sid);
            r2 = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ, NULL, &k, NULL);
            if (r2 == ERROR_SUCCESS) RegCloseKey(k);
            SetThreadToken(NULL, NULL);
            ok(r1 != ERROR_SUCCESS, "SP3: a standard user made a key under Registered\n");
            ok(r2 != ERROR_SUCCESS, "SP3: a standard user made a record under its own registered key\n");
        }
    }

    /* E1: nothing machine-side trusts the report */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    ok(appx_machine_report(&g_env, g_sid, FULL_NAME, APPX_REPORT_REMOVED) == ERROR_SUCCESS && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED,
       "E1: a false 'removed' report changed a registered key\n");
    ok(appx_pkg_in_use(&g_env, FULL_NAME, FAMILY, &in_use) == ERROR_SUCCESS && in_use && appx_pkg_remove_files(&g_env, FULL_NAME) == ERROR_PACKAGES_IN_USE,
       "E1: a false report released the files\n");
    ok(appx_machine_report(&g_env, SID2, FULL_NAME, APPX_REPORT_REGISTERED) == ERROR_SUCCESS && !user_state(SID2, FULL_NAME) && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED,
       "E1: a report created a key or changed another SID's\n");
    ok(appx_machine_report(&g_env, g_sid, L"Orm5.Nothing_1.0.0.0_x64__0123456789abc", APPX_REPORT_REGISTERED) == ERROR_SUCCESS &&
       !user_state(g_sid, L"Orm5.Nothing_1.0.0.0_x64__0123456789abc"), "E1: a report for an unknown package made a key\n");
    ok(appx_machine_report(&g_env, g_sid, FULL_NAME, 99) == ERROR_INVALID_PARAMETER, "E1: an unknown outcome was taken\n");
    appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_PENDING_UNREG, NULL, 0);
    ok(appx_machine_report(&g_env, g_sid, FULL_NAME, APPX_REPORT_REGISTERED) == ERROR_SUCCESS && user_state(g_sid, FULL_NAME) == APPX_USER_PENDING_UNREG,
       "E1: a 'registered' report revived a removal-pending key\n");
    appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_PENDING_REG, NULL, 0);
    ok(appx_machine_report(&g_env, g_sid, FULL_NAME, APPX_REPORT_REGISTERED) == ERROR_SUCCESS && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED,
       "E1: the report did not clear the pending flag\n");
    /* the logon function always runs the idempotent sync, also when nothing is pending: a link the user lost comes back */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    _snwprintf(file, _countof(file), L"%ls\\Orm5 Test App.lnk", g_programs);
    ok(DeleteFileW(file), "E1: could not delete the link\n");
    error = logon(&g_env, g_admin_token, g_sid);
    ok(error == ERROR_SUCCESS && path_exists(g_programs, L"Orm5 Test App.lnk") && user_state(g_sid, FULL_NAME) == APPX_USER_REGISTERED,
       "E1: the logon function did not repair a registered user (%lu)\n", error);
    /* a record planted in the user's own hive is not an instruction: the command line comes from the machine record */
    {
        static const WCHAR evil[] = L"proto:orm5test|\"C:\\evil.exe\" \"%1\"\0lnk:Orm5 Test App.lnk|0000\0";

        RegSetValueExW(g_target.records, FULL_NAME, 0, REG_MULTI_SZ, (const BYTE *)evil, sizeof(evil));
        DeleteFileW(file);
        error = sync_user(g_admin_token, g_sid, &g_target);
        {
            WCHAR cmd[MAX_PATH * 2], expect[MAX_PATH * 2];

            _snwprintf(expect, _countof(expect), L"\"%ls\\%ls\\app.exe\" \"%%1\"", g_root, FULL_NAME);
            ok(error == ERROR_SUCCESS && read_command(L"orm5test", cmd, _countof(cmd)) && !wcscmp(cmd, expect) && path_exists(g_programs, L"Orm5 Test App.lnk"),
               "E1: a planted record changed what was registered (%lu)\n", error);
        }
    }

    /* E3: a key whose package is gone or being removed is not registered (nothing is written), and stays for the machine part to clean */
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    appx_user_set(&g_env, g_sid, FULL_NAME2, APPX_USER_PENDING_REG, NULL, 0);          /* no record for FULL_NAME2 */
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_REMOVING);
    appx_user_set(&g_env, g_sid, FULL_NAME, APPX_USER_PENDING_REG, NULL, 0);
    error = sync_user(g_admin_token, g_sid, &g_target);
    ok(error == ERROR_SUCCESS && count_entries(g_programs) == 0 && !proto_key(L"orm5test") && user_state(g_sid, FULL_NAME) == APPX_USER_PENDING_REG &&
       user_state(g_sid, FULL_NAME2) == APPX_USER_PENDING_REG, "E3: a handler was written for a package that is gone or being removed (%lu)\n", error);

    /* L4 (review split): the machine part's recovery turns a State 4 key whose package record is gone into a pending removal,
     * so the user's own part cleans it; a State 4 key holds its package (FULL_NAME is being removed but the key keeps it) and
     * the key of a package that is there stays */
    install_package(FULL_NAME2, FAMILY, 2, L"Orm5 Test App", L"orm5test2");
    appx_user_set(&g_env, g_sid, FULL_NAME2, APPX_USER_PENDING_REG, NULL, 0);
    appx_pkg_delete(&g_env, FULL_NAME2);                /* the record goes, the key stays */
    install_package(FULL_OTHER, FAMILY_OTHER, 1, L"Orm5 Other", NULL);
    appx_user_set(&g_env, g_sid, FULL_OTHER, APPX_USER_PENDING_REG, NULL, 0);
    error = appx_recover(&g_env);
    ok(error == ERROR_SUCCESS && user_state(g_sid, FULL_NAME2) == APPX_USER_PENDING_UNREG && user_state(g_sid, FULL_NAME) == APPX_USER_PENDING_REG &&
       user_state(g_sid, FULL_OTHER) == APPX_USER_PENDING_REG,
       "L4: a key of a missing package stayed State 4 or a live one changed (%lu, %lu, %lu, %lu)\n", error, user_state(g_sid, FULL_NAME2), user_state(g_sid, FULL_NAME), user_state(g_sid, FULL_OTHER));
}


/* ---- the queries (step 3b) ---- */


struct found_list
{
    DWORD count;
    WCHAR names[8][260];
    DWORD users[8];
    BOOL provisioned[8];
    WCHAR first_user[8][190];
    DWORD first_state[8];
    ULONGLONG version[8];
    BOOL stop_after_first;
};

static BOOL collect_found(void *context, const struct appx_found *f)
{
    struct found_list *l = context;

    if (l->count < 8)
    {
        wcscpy(l->names[l->count], f->details.full_name);
        l->users[l->count] = f->user_count;
        l->provisioned[l->count] = f->provisioned;
        l->version[l->count] = f->details.version;
        wcscpy(l->first_user[l->count], f->user_count ? f->users[0].sid : L"");
        l->first_state[l->count] = f->user_count ? f->users[0].state : 0;
    }
    l->count++;
    return !l->stop_after_first;
}

static DWORD find(struct found_list *l, DWORD kind, const WCHAR *value, const WCHAR *caller, BOOL admin)
{
    struct appx_find_query q;

    memset(l, 0, sizeof(*l));
    q.kind = kind;
    q.value = value;
    q.caller_sid = caller;
    q.caller_administrator = admin;
    return appx_find(&g_env, &q, collect_found, l);
}

static int index_of(const struct found_list *l, const WCHAR *full)
{
    DWORD i;

    for (i = 0; i < l->count && i < 8; i++) if (!_wcsicmp(l->names[i], full)) return (int)i;
    return -1;
}

#define SID3 L"S-1-5-21-111111111-222222222-333333333-1002"

static void test_find(void)
{
    struct found_list l;
    GUID op;
    DWORD error;
    int i;

    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    install_package(FULL_NAME2, FAMILY, 2, L"Orm5 Test App", L"orm5test2");
    install_package(FULL_OTHER, FAMILY_OTHER, 1, L"Orm5 Other", NULL);
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, &g_target);
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, SID2, FULL_OTHER, &g_target);

    /* by full name: an administrator sees every user; a user only themselves; a user without it nothing */
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 1 && l.users[0] == 2, "FD1: admin by full name: %lu, %lu found, %lu users\n", error, l.count, l.users[0]);
    ok(l.version[0] == ((ULONGLONG)1 << 48), "FD1: version %I64x\n", l.version[0]);
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME, SID2, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD2: a user by full name (W37-07a/b, access denied): %lu, %lu found\n", error, l.count);
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME, SID3, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD3: a user without the package by full name: %lu\n", error);
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME2, SID2, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD3: a user by the full name of a staged package nobody has: %lu\n", error);
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME2, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 1 && l.users[0] == 0, "FD3: the administrator does not see a staged package\n");
    error = find(&l, APPX_FIND_FULL_NAME, L"Orm5.Nothing_1.0.0.0_x64__0123456789abc", g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 0, "FD3: a package that is not there\n");
    error = find(&l, APPX_FIND_FULL_NAME, L"..\\x", g_sid, TRUE);
    ok(error == ERROR_INVALID_PARAMETER, "FD3: a bad full name %lu\n", error);

    /* by family */
    error = find(&l, APPX_FIND_FAMILY, FAMILY, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 2 && index_of(&l, FULL_NAME) >= 0 && index_of(&l, FULL_NAME2) >= 0, "FD4: admin by family: %lu, %lu\n", error, l.count);
    error = find(&l, APPX_FIND_FAMILY, FAMILY, SID2, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD4: a user by family (W37-07a/b, access denied): %lu, %lu\n", error, l.count);
    error = find(&l, APPX_FIND_FAMILY, L"..\\x", SID2, FALSE);
    ok(error == ERROR_ACCESS_DENIED, "FD4: a user, a bad family: access denied first (%lu)\n", error);
    error = find(&l, APPX_FIND_FAMILY, L"orm5.deploytest_0123456789ABC", g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 2, "FD4: a family name in another case: %lu\n", l.count);

    /* by user: own ok, another user's needs an administrator (measured P24) */
    error = find(&l, APPX_FIND_USER, SID2, SID2, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 2 && index_of(&l, FULL_NAME) >= 0 && index_of(&l, FULL_OTHER) >= 0, "FD5: own packages: %lu, %lu\n", error, l.count);
    error = find(&l, APPX_FIND_USER, SID2, g_sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD5: another user's packages by a standard user: %lu\n", error);
    error = find(&l, APPX_FIND_USER, SID2, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 2 && l.users[0] == 1, "FD5: another user's packages by an administrator: %lu, %lu, users %lu\n", error, l.count, l.users[0]);
    error = find(&l, APPX_FIND_USER, SID3, SID3, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 0, "FD5: a user with nothing\n");
    error = find(&l, APPX_FIND_USER, L"not a sid", g_sid, TRUE);
    ok(error == ERROR_INVALID_PARAMETER, "FD5: a bad SID %lu\n", error);

    /* all: administrator only (measured P24) */
    error = find(&l, APPX_FIND_ALL, NULL, g_sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED && l.count == 0, "FD6: all by a standard user: %lu\n", error);
    error = find(&l, APPX_FIND_ALL, NULL, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 3, "FD6: all by an administrator: %lu, %lu\n", error, l.count);
    l.count = 0;
    {
        struct appx_find_query q = { APPX_FIND_ALL, NULL, g_sid, TRUE };

        memset(&l, 0, sizeof(l));
        l.stop_after_first = TRUE;
        error = appx_find(&g_env, &q, collect_found, &l);
        ok(error == ERROR_SUCCESS && l.count == 1, "FD6: the callback did not stop the query: %lu found\n", l.count);
    }

    /* a pending removal is listed with its state; a package being removed is not listed at all */
    op = next_guid(); rem_both(&g_env, &op, g_admin_token, g_sid, FULL_NAME, TRUE, &g_target);      /* SID2 pending, files gone */
    error = find(&l, APPX_FIND_USER, SID2, SID2, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 1 && index_of(&l, FULL_OTHER) == 0, "FD7: after remove for all users: %lu found\n", l.count);
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid(); reg_both(&g_env, &op, g_admin_token, SID2, FULL_NAME, &g_target);
    appx_user_set(&g_env, SID2, FULL_NAME, APPX_USER_PENDING_UNREG, NULL, 0);
    error = find(&l, APPX_FIND_USER, SID2, SID2, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 1 && l.first_state[0] == APPX_USER_PENDING_UNREG, "FD7: a pending user: %lu found, state %lu\n", l.count, l.first_state[0]);
    appx_user_set(&g_env, SID2, FULL_NAME, APPX_USER_REGISTERING, NULL, 0);
    error = find(&l, APPX_FIND_USER, SID2, SID2, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 0, "FD7: a registration in progress is listed\n");
    appx_user_set(&g_env, SID2, FULL_NAME, APPX_USER_REGISTERED, NULL, 0);
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_REMOVING);
    error = find(&l, APPX_FIND_ALL, NULL, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 0, "FD7: a package being removed is listed (%lu)\n", l.count);
    error = find(&l, APPX_FIND_USER, SID2, SID2, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 0, "FD7: a package being removed is listed for its user\n");
    appx_pkg_set_state(&g_env, FULL_NAME, APPX_PKG_STAGED);

    /* the provisioned flag and the provisioned list */
    op = next_guid();
    ok(prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, FAMILY, &g_target) == ERROR_SUCCESS, "FD8: provision\n");
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME, g_sid, TRUE);
    ok(error == ERROR_SUCCESS && l.count == 1 && l.provisioned[0], "FD8: no provisioned flag\n");
    i = 0;
    {
        struct appx_find_query q = { APPX_FIND_USER, SID2, SID2, FALSE };

        memset(&l, 0, sizeof(l));
        appx_find(&g_env, &q, collect_found, &l);
        i = l.count == 1 && l.provisioned[0];
    }
    ok(i, "FD8: a user does not see the provisioned flag\n");
    {
        struct found_list pl;

        memset(&pl, 0, sizeof(pl));
        error = appx_find_provisioned(&g_env, FALSE, (appx_provisioned_callback)NULL, &pl);
        ok(error == ERROR_ACCESS_DENIED, "FD8: the provisioned list for a standard user: %lu\n", error);
    }
}


/* ---- services and firewall rules of a package (step 3c) ---- */

static BOOL service_exists_named(const WCHAR *name)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s;
    BOOL found = FALSE;

    if (!scm) return FALSE;
    s = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
    if (s) { found = TRUE; CloseServiceHandle(s); }
    CloseServiceHandle(scm);
    return found;
}

/* the image path, start type and account of a service */
static BOOL service_config(const WCHAR *name, WCHAR *path, DWORD units, DWORD *start, WCHAR *account, DWORD aunits)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s;
    QUERY_SERVICE_CONFIGW *cfg;
    DWORD need = 0;
    BOOL ok_ = FALSE;

    if (!scm) return FALSE;
    s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG);
    if (s)
    {
        QueryServiceConfigW(s, NULL, 0, &need);
        cfg = need ? HeapAlloc(GetProcessHeap(), 0, need) : NULL;
        if (cfg && QueryServiceConfigW(s, cfg, need, &need))
        {
            wcsncpy(path, cfg->lpBinaryPathName, units - 1); path[units - 1] = 0;
            *start = cfg->dwStartType;
            wcsncpy(account, cfg->lpServiceStartName ? cfg->lpServiceStartName : L"", aunits - 1); account[aunits - 1] = 0;
            ok_ = TRUE;
        }
        HeapFree(GetProcessHeap(), 0, cfg);
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return ok_;
}

static void delete_service_named(const WCHAR *name)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS), s;

    if (!scm) return;
    s = OpenServiceW(scm, name, DELETE);
    if (s) { DeleteService(s); CloseServiceHandle(s); }
    CloseServiceHandle(scm);
}

static BOOL create_foreign_service(const WCHAR *name)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS), s;

    if (!scm) return FALSE;
    s = CreateServiceW(scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL,
                       L"C:\\foreign\\orm5foreign.exe", NULL, NULL, NULL, NULL, NULL);
    if (s) CloseServiceHandle(s);
    CloseServiceHandle(scm);
    return s != NULL;
}

static const GUID t_clsid_policy2 = { 0xE2B3C97F, 0x6AE1, 0x41AC, { 0x81, 0x7A, 0xF6, 0xF9, 0x21, 0x66, 0xD7, 0xDD } };
static const GUID t_clsid_rule    = { 0x2C5BC43E, 0x3369, 0x4C33, { 0xAB, 0x0C, 0xBE, 0x94, 0x69, 0x67, 0x7A, 0xF4 } };
static const GUID t_iid_policy2   = { 0x98325047, 0xC671, 0x4174, { 0x8D, 0x81, 0xDE, 0xFC, 0xD3, 0xF0, 0x31, 0x86 } };
static const GUID t_iid_rule      = { 0xAF230D27, 0xBABA, 0x4E42, { 0xAC, 0xED, 0xF5, 0x24, 0xF2, 0x2C, 0xFC, 0xE2 } };

static INetFwRules *fw_rules(INetFwPolicy2 **policy)
{
    INetFwRules *r = NULL;

    *policy = NULL;
    if (FAILED(CoCreateInstance(&t_clsid_policy2, NULL, CLSCTX_INPROC_SERVER, &t_iid_policy2, (void **)policy))) return NULL;
    if (FAILED(INetFwPolicy2_get_Rules(*policy, &r))) { INetFwPolicy2_Release(*policy); *policy = NULL; return NULL; }
    return r;
}

/* the rule NAME: its program (a BSTR the caller frees), protocol and direction; FALSE when there is none */
static WCHAR g_fw_remote[40];                      /* fw_rule_info: the remote ports of the rule it found */

static BOOL fw_rule_info(const WCHAR *name, WCHAR *program, DWORD units, LONG *protocol, LONG *direction, LONG *profiles, WCHAR *ports, DWORD punits)
{
    INetFwPolicy2 *p;
    INetFwRules *r = fw_rules(&p);
    INetFwRule *rule = NULL;
    BSTR b = SysAllocString(name), app = NULL, lp = NULL, rp = NULL;
    BOOL found = FALSE;

    g_fw_remote[0] = 0;
    if (r && SUCCEEDED(INetFwRules_Item(r, b, &rule)) && rule)
    {
        found = TRUE;
        program[0] = 0; ports[0] = 0;
        if (SUCCEEDED(INetFwRule_get_RemotePorts(rule, &rp)) && rp) { wcsncpy(g_fw_remote, rp, _countof(g_fw_remote) - 1); g_fw_remote[_countof(g_fw_remote) - 1] = 0; }
        SysFreeString(rp);
        if (SUCCEEDED(INetFwRule_get_ApplicationName(rule, &app)) && app) { wcsncpy(program, app, units - 1); program[units - 1] = 0; }
        if (SUCCEEDED(INetFwRule_get_LocalPorts(rule, &lp)) && lp) { wcsncpy(ports, lp, punits - 1); ports[punits - 1] = 0; }
        INetFwRule_get_Protocol(rule, protocol);
        { NET_FW_RULE_DIRECTION d = 0; INetFwRule_get_Direction(rule, &d); *direction = d; }
        INetFwRule_get_Profiles(rule, profiles);
        SysFreeString(app); SysFreeString(lp);
        INetFwRule_Release(rule);
    }
    SysFreeString(b);
    if (r) INetFwRules_Release(r);
    if (p) INetFwPolicy2_Release(p);
    return found;
}

static BOOL fw_rule_exists(const WCHAR *name)
{
    WCHAR program[600], ports[40];
    LONG a, b, c;

    return fw_rule_info(name, program, _countof(program), &a, &b, &c, ports, _countof(ports));
}

static void fw_rule_remove(const WCHAR *name)
{
    INetFwPolicy2 *p;
    INetFwRules *r = fw_rules(&p);
    BSTR b = SysAllocString(name);

    if (r) INetFwRules_Remove(r, b);
    SysFreeString(b);
    if (r) INetFwRules_Release(r);
    if (p) INetFwPolicy2_Release(p);
}

static BOOL fw_rule_add_foreign(const WCHAR *name, const WCHAR *program)
{
    INetFwPolicy2 *p;
    INetFwRules *r = fw_rules(&p);
    INetFwRule *rule = NULL;
    BSTR b;
    BOOL good = FALSE;

    if (r && SUCCEEDED(CoCreateInstance(&t_clsid_rule, NULL, CLSCTX_INPROC_SERVER, &t_iid_rule, (void **)&rule)))
    {
        b = SysAllocString(name); INetFwRule_put_Name(rule, b); SysFreeString(b);
        b = SysAllocString(program); INetFwRule_put_ApplicationName(rule, b); SysFreeString(b);
        INetFwRule_put_Direction(rule, NET_FW_RULE_DIR_OUT);
        INetFwRule_put_Protocol(rule, 6);
        INetFwRule_put_Action(rule, NET_FW_ACTION_ALLOW);
        INetFwRule_put_Enabled(rule, VARIANT_TRUE);
        good = SUCCEEDED(INetFwRules_Add(r, rule));
        INetFwRule_Release(rule);
    }
    if (r) INetFwRules_Release(r);
    if (p) INetFwPolicy2_Release(p);
    return good;
}

#define X_SVC   L"Orm5SvcT1"
#define X_FOREIGN L"Orm5SvcForeign"

static void set_extras(BOOL service, BOOL rule, BOOL task)
{
    g_more_n = 0;
    g_manifest[0] = 0;
    if (service)
    {
        memset(&g_more[g_more_n], 0, sizeof(g_more[0]));
        g_more[g_more_n].application = 0;
        g_more[g_more_n].kind = 6;                      /* APPXPKG_EXTENSION_SERVICE */
        g_more[g_more_n].category = (WCHAR *)L"";
        g_more[g_more_n].name = (WCHAR *)X_SVC;
        g_more[g_more_n].value = (WCHAR *)L"app.exe";
        g_more[g_more_n].flags = g_svc_flags ? g_svc_flags : (0x20 | 0x200);     /* default: manual, LocalService */
        g_more_n++;
    }
    if (rule)
    {
        memset(&g_more[g_more_n], 0, sizeof(g_more[0]));
        g_more[g_more_n].application = 0xffffffff;      /* APPXPKG_PACKAGE_LEVEL */
        g_more[g_more_n].kind = 7;                      /* APPXPKG_EXTENSION_FIREWALL_RULE */
        g_more[g_more_n].category = (WCHAR *)L"";
        g_more[g_more_n].name = (WCHAR *)L"app.exe";
        g_more[g_more_n].value = (WCHAR *)L"";
        g_more[g_more_n].flags = 0x2000 | 0x4000 | 0x10000 | 0x20000 | 0x40000;     /* out, TCP, all profiles */
        g_more[g_more_n].port_min = 0;
        g_more[g_more_n].port_max = 65535;
        g_more[g_more_n].remote_min = 0;
        g_more[g_more_n].remote_max = 65535;
        g_more_n++;
    }
    if (task)
    {
        memset(&g_more[g_more_n], 0, sizeof(g_more[0]));
        g_more[g_more_n].application = 0;
        g_more[g_more_n].kind = 5;                      /* APPXPKG_EXTENSION_STARTUP_TASK */
        g_more[g_more_n].category = (WCHAR *)L"";
        g_more[g_more_n].name = (WCHAR *)L"Orm5Task";
        g_more[g_more_n].flags = 1;
        g_more_n++;
    }
}

static void rule_name(const WCHAR *full, DWORD n, WCHAR *out, DWORD units)
{
    _snwprintf(out, units, L"NitroAppx %ls %lu", full, n);
    out[units - 1] = 0;
}

/* nothing of a package with extras is left: no record, no directory, no service, no rule */
static BOOL extras_gone(const WCHAR *full)
{
    WCHAR rn[300];

    rule_name(full, 0, rn, _countof(rn));
    return !record_exists(full) && !dir_exists(full) && !service_exists_named(X_SVC) && !fw_rule_exists(rn);
}

/* what a worker that was taken over does to its summary (worker_summary hands them a copy that is theirs to change) */
static struct appxrec_extension *ext_of(struct appxrec_package *w, DWORD kind)
{
    DWORD i;

    for (i = 0; i < w->extension_count; i++)
        if (w->extensions[i].kind == kind) return &w->extensions[i];
    return NULL;
}
static void lie_account(struct appxrec_package *w)
{
    struct appxrec_extension *e = ext_of(w, APPXPKG_EXTENSION_SERVICE);

    e->flags = (e->flags & ~APPXPKG_SVC_LOCAL_SERVICE) | APPXPKG_SVC_LOCAL_SYSTEM;
}
static void lie_rule_ports(struct appxrec_package *w) { struct appxrec_extension *e = ext_of(w, APPXPKG_EXTENSION_FIREWALL_RULE); e->port_min = 1; e->port_max = 65535; }
static void lie_rule_remote(struct appxrec_package *w) { struct appxrec_extension *e = ext_of(w, APPXPKG_EXTENSION_FIREWALL_RULE); e->remote_min = 1; }
static void lie_rule_direction(struct appxrec_package *w)
{
    struct appxrec_extension *e = ext_of(w, APPXPKG_EXTENSION_FIREWALL_RULE);

    e->flags = (e->flags & ~(APPXPKG_FW_OUT | APPXPKG_FW_PRIVATE)) | APPXPKG_FW_IN | APPXPKG_FW_PUBLIC;
}
static void lie_extra_rule(struct appxrec_package *w)
{
    struct appxrec_extension *e = ext_of(w, APPXPKG_EXTENSION_FIREWALL_RULE);

    w->extensions[w->extension_count] = *e;
    w->extension_count++;
}
static void lie_capability(struct appxrec_package *w) { w->capability_set |= APPXPKG_CAP_LOCAL_SYSTEM_SERVICES; }
static void lie_extras_dropped(struct appxrec_package *w)
{
    DWORD i, n = 0;

    for (i = 0; i < w->extension_count; i++)
        if (w->extensions[i].kind != APPXPKG_EXTENSION_SERVICE && w->extensions[i].kind != APPXPKG_EXTENSION_FIREWALL_RULE)
            w->extensions[n++] = w->extensions[i];
    w->extension_count = n;
    w->needs_elevation = FALSE;
    w->capability_set = APPXPKG_CAP_RUN_FULL_TRUST;
}
static void lie_name(struct appxrec_package *w) { w->name = (WCHAR *)L"Orm5.DeployTest2"; }
static void lie_service_executable(struct appxrec_package *w) { ext_of(w, APPXPKG_EXTENSION_SERVICE)->value = (WCHAR *)L"other.exe"; }

/* the startup tasks of the package's record: the value is there or not */
/* turns the stored FirewallRules of FULL into the older format (no remote ports on the line), as a record made before the service derived
 * them looks; returns FALSE when there is no such record or line */
static BOOL plant_old_rules(const WCHAR *full)
{
    WCHAR path[600], buf[1400], *bar = NULL, *r;
    DWORD type, size = sizeof(buf) - 4, i;
    HKEY k;
    BOOL done = FALSE;

    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls", g_store, full);
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k)) return FALSE;
    memset(buf, 0, sizeof(buf));
    if (!RegQueryValueExW(k, L"FirewallRules", NULL, &type, (BYTE *)buf, &size) && type == REG_MULTI_SZ)
    {
        r = buf;
        for (i = 0; i < 4 && r; i++) { bar = wcschr(r, L'|'); r = bar ? bar + 1 : NULL; }
        /* r: "rmin|rmax|path" */
        if (r)
        {
            WCHAR *b1 = wcschr(r, L'|'), *b2 = b1 ? wcschr(b1 + 1, L'|') : NULL;

            if (b2)
            {
                memmove(r, b2 + 1, (wcslen(b2 + 1) + 1) * sizeof(WCHAR));
                size = (DWORD)((wcslen(buf) + 2) * sizeof(WCHAR));
                buf[wcslen(buf) + 1] = 0;
                done = !RegSetValueExW(k, L"FirewallRules", 0, REG_MULTI_SZ, (const BYTE *)buf, size);
            }
        }
    }
    RegCloseKey(k);
    return done;
}

static BOOL task_recorded(const WCHAR *full)
{
    WCHAR path[700];
    HKEY k;
    DWORD type, size = 0;
    BOOL has = FALSE;

    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls", g_store, full);
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    has = RegQueryValueExW(k, L"StartupTasks", NULL, &type, NULL, &size) == ERROR_SUCCESS;
    RegCloseKey(k);
    return has;
}

/* ---- the reconcile of a package that is staged already (review R1) ---- */

static void fw_rule_set_remote(const WCHAR *name, const WCHAR *ports)
{
    INetFwPolicy2 *p;
    INetFwRules *r = fw_rules(&p);
    INetFwRule *rule = NULL;
    BSTR b = SysAllocString(name), v;

    if (r && SUCCEEDED(INetFwRules_Item(r, b, &rule)) && rule)
    {
        v = SysAllocString(ports);
        INetFwRule_put_RemotePorts(rule, v);
        SysFreeString(v);
        INetFwRule_Release(rule);
    }
    SysFreeString(b);
    if (r) INetFwRules_Release(r);
    if (p) INetFwPolicy2_Release(p);
}

struct named_step
{
    const char *name;           /* the step that is cut (or acted on) */
    DWORD nth, seen;
    BOOL cut;                   /* TRUE: the operation stops there (as a crash); FALSE: ACTION runs and it goes on */
    const WCHAR *foreign_rule;  /* ACTION: a rule of another program with this name is made */
    DWORD service_created, rule_added;
};

static BOOL named_hook(void *context, const char *step)
{
    struct named_step *n = context;

    if (!strcmp(step, "service-created")) n->service_created++;
    if (!strcmp(step, "rule-added")) n->rule_added++;
    if (n->name && !strcmp(step, n->name) && ++n->seen == n->nth)
    {
        if (n->cut) return FALSE;
        if (n->foreign_rule) fw_rule_add_foreign(n->foreign_rule, L"C:\\foreign-orm5.exe");
    }
    return TRUE;
}

/* a package with a service and a rule (local 5000-5001, remote 6000-6001) is staged; its record is made the older shape (no remote ports on the
 * line) and the real rule is made the older shape too (any remote port) */
static void reconcile_plant(WCHAR *rn)
{
    DWORD error, terr;

    g_run_admin = TRUE;
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    g_more[1].remote_min = 6000;
    g_more[1].remote_max = 6001;
    g_more[1].port_min = 5000;
    g_more[1].port_max = 5001;
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, 300);
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "R1: stage %lu\n", error);
    ok(plant_old_rules(g_afull), "R1: the old-style record was not planted\n");
    fw_rule_set_remote(rn, L"*");
}

static void reconcile_check(const char *what, const WCHAR *rn, const WCHAR *remote, BOOL new_record)
{
    WCHAR program[600], ports[40];
    LONG proto = 0, dir = 0, profiles = 0;

    ok(service_exists_named(X_SVC), "%s: the service is gone\n", what);
    if (fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)))
        ok(!wcscmp(g_fw_remote, remote), "%s: remote ports '%ls', expected '%ls'\n", what, g_fw_remote, remote);
    else ok(0, "%s: no rule %ls\n", what, rn);
    ok(plant_old_rules(g_afull) == new_record, "%s: the record is %s\n", what, new_record ? "not in the new format" : "not the old one");
    ok(journal_count() == 0, "%s: journal %lu\n", what, journal_count());
}

static void reconcile_end(const char *what)
{
    GUID op = next_guid();

    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
    ok(extras_gone(g_afull), "%s: something stayed after the removal\n", what);
}

static BOOL load_service_image(void);
static DWORD service_state_named(const WCHAR *name);
static void stop_service_named(const WCHAR *name);

static BOOL wait_service_state(const WCHAR *name, DWORD want)
{
    DWORD i;

    for (i = 0; i < 60; i++)
    {
        if (service_state_named(name) == want) return TRUE;
        Sleep(500);
    }
    return FALSE;
}

static void test_reconcile(void)
{
    static const struct { const char *name; DWORD nth; const WCHAR *remote; BOOL new_record; const char *what; } cuts[] =
    {
        { "extras-reconcile-begun",   1, L"*",         FALSE, "R1 cut at the start" },
        { "extras-reconcile-removed", 1, L"*",         FALSE, "R1 cut after the removal, before the record" },
        { "extras-reconciled",        1, L"6000-6001", TRUE,  "R1 cut after the record" },
        { "rule-added",               1, L"6000-6001", TRUE,  "R1 cut while the rule is made" },
    };
    WCHAR rn[300], program[600], ports[40];
    LONG proto = 0, dir = 0, profiles = 0;
    DWORD error, terr, i;
    struct named_step n;
    struct appx_env env = g_env;
    GUID op;

    env.step_hook = named_hook;
    env.step_context = &n;

    /* a cut inside the reconcile is finished by the replay: the machine and the record agree, whichever the cut, and the add can be repeated */
    for (i = 0; i < ARRAYSIZE(cuts); i++)
    {
        reconcile_plant(rn);
        memset(&n, 0, sizeof(n));
        n.name = cuts[i].name; n.nth = cuts[i].nth; n.cut = TRUE;
        error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_PROCESS_ABORTED, "%s: the operation went on (%lu)\n", cuts[i].what, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "%s: recover %lu\n", cuts[i].what, error);
        reconcile_check(cuts[i].what, rn, cuts[i].remote, cuts[i].new_record);
        /* the add again ends in the declared state */
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS, "%s: add again %lu\n", cuts[i].what, error);
        reconcile_check(cuts[i].what, rn, L"6000-6001", TRUE);
        reconcile_end(cuts[i].what);
    }

    /* a failure while the rule is made (its name was taken in the meantime by a rule of another program): the add fails, the old record is back,
     * the service is as it was, the other program's rule is untouched */
    reconcile_plant(rn);
    memset(&n, 0, sizeof(n));
    n.name = "extras-reconcile-removed"; n.nth = 1; n.foreign_rule = rn;
    error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error != ERROR_SUCCESS && error != ERROR_PROCESS_ABORTED, "R1 failure while making: %lu\n", error);
    ok(service_exists_named(X_SVC), "R1 failure while making: the service is gone\n");
    ok(!plant_old_rules(g_afull), "R1 failure while making: the record is not the old one\n");
    ok(fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)) && !_wcsicmp(program, L"C:\\foreign-orm5.exe"),
       "R1 failure while making: the other program's rule is not as it was ('%ls')\n", program);
    ok(user_state(g_sid, g_afull) != APPX_USER_REGISTERED && journal_count() == 0, "R1 failure while making: registered or journal left\n");
    fw_rule_remove(rn);
    reconcile_end("R1 failure while making");

    /* the plain case: only the rule is made again (the declared remote ports), the service is not stopped, deleted or made again */
    reconcile_plant(rn);
    memset(&n, 0, sizeof(n));
    error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "R1 plain: add %lu\n", error);
    ok(n.service_created == 0 && n.rule_added == 1, "R1 plain: %lu services and %lu rules were made\n", n.service_created, n.rule_added);
    if (fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)))
        ok(!wcscmp(ports, L"5000-5001") && !wcscmp(g_fw_remote, L"6000-6001"), "R1 plain: local ports '%ls', remote ports '%ls' (the rule was '*')\n", ports, g_fw_remote);
    else ok(0, "R1 plain: no rule %ls\n", rn);
    ok(service_exists_named(X_SVC) && plant_old_rules(g_afull), "R1 plain: service %d or record format\n", service_exists_named(X_SVC));
    reconcile_end("R1 plain");

    /* F-1: the converge of the replay fails (the rule's name is taken by another program after the cut) and the journal entry is gone; an add
     * whose record matches the manifest then makes the machine what the record says */
    reconcile_plant(rn);
    memset(&n, 0, sizeof(n));
    n.name = "extras-reconciled"; n.nth = 1; n.cut = TRUE;
    error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_PROCESS_ABORTED, "F-1: the operation went on (%lu)\n", error);
    ok(fw_rule_add_foreign(rn, L"C:\\foreign-orm5.exe"), "F-1: the other program's rule was not made\n");
    error = appx_recover(&g_env);
    ok(error == ERROR_SUCCESS, "F-1: recover %lu\n", error);
    ok(journal_count() == 0, "F-1: the journal entry stays (%lu)\n", journal_count());
    ok(fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)) && !_wcsicmp(program, L"C:\\foreign-orm5.exe"),
       "F-1: the other program's rule was touched ('%ls')\n", program);
    fw_rule_remove(rn);
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "F-1: add again %lu\n", error);
    reconcile_check("F-1 add again after a failed replay", rn, L"6000-6001", TRUE);
    reconcile_end("F-1 add again after a failed replay");

    /* F-2a: a second user has the package registered while a reconcile of the first user's add is cut: after the replay the machine and the
     * record agree and the second user still has the package */
    reconcile_plant(rn);
    op = next_guid();
    error = reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target);
    ok(error == ERROR_SUCCESS && user_state(SID2, g_afull) == APPX_USER_REGISTERED, "F-2: the second user's registration: %lu\n", error);
    memset(&n, 0, sizeof(n));
    n.name = "extras-reconcile-removed"; n.nth = 1; n.cut = TRUE;
    error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_PROCESS_ABORTED, "F-2 second user: the operation went on (%lu)\n", error);
    error = appx_recover(&g_env);
    ok(error == ERROR_SUCCESS, "F-2 second user: recover %lu\n", error);
    ok(user_state(SID2, g_afull) == APPX_USER_REGISTERED && record_exists(g_afull) && dir_exists(g_afull), "F-2 second user: the package or the second user's registration is gone\n");
    reconcile_check("F-2 second user, after the replay", rn, L"*", FALSE);
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && user_state(SID2, g_afull) == APPX_USER_REGISTERED && user_state(g_sid, g_afull) == APPX_USER_REGISTERED,
       "F-2 second user: add again %lu\n", error);
    reconcile_check("F-2 second user, add again", rn, L"6000-6001", TRUE);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
    ok(extras_gone(g_afull), "F-2 second user: something stayed after the removal\n");

    /* F-2b: a RUNNING service is taken away by a reconcile that is cut after the removal: the replay makes it again and starts it again (it ran
     * before; the machine is as it was, apart from what the manifest changes) */
    if (load_service_image())
    {
        SC_HANDLE scm, svc;

        reset_world();
        delete_service_named(X_SVC);
        g_run_admin = TRUE;
        set_extras(TRUE, FALSE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "F-2 running service: stage %lu\n", error);
        scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
        svc = scm ? OpenServiceW(scm, X_SVC, SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP) : NULL;
        ok(svc && StartServiceW(svc, 0, NULL) && wait_service_state(X_SVC, SERVICE_RUNNING), "F-2 running service: it does not run before the cut\n");
        /* no handle stays open: a service whose handle is open is only marked for deletion */
        if (svc) CloseServiceHandle(svc);
        if (scm) CloseServiceHandle(scm);
        svc = NULL; scm = NULL;
        /* the manifest of the add that follows declares the service to start by itself: the record's line differs from it */
        g_svc_flags = 0x10 | 0x200;
        set_extras(TRUE, FALSE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        g_svc_flags = 0;
        g_force_derive = TRUE;
        memset(&n, 0, sizeof(n));
        n.name = "extras-reconcile-removed"; n.nth = 1; n.cut = TRUE;
        error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_PROCESS_ABORTED, "F-2 running service: the operation went on (%lu)\n", error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "F-2 running service: recover %lu, the service is not made again\n", error);
        ok(wait_service_state(X_SVC, SERVICE_RUNNING), "F-2 running service: the service is %lu after the replay, not running again\n", service_state_named(X_SVC));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "F-2 running service: add again %lu\n", error);
        ok(wait_service_state(X_SVC, SERVICE_RUNNING), "F-2 running service: the service is %lu after the add, not running\n", service_state_named(X_SVC));
        g_force_derive = FALSE;
        if (svc) CloseServiceHandle(svc);
        if (scm) CloseServiceHandle(scm);
        stop_service_named(X_SVC);
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "F-2 running service: something stayed after the removal\n");
        HeapFree(GetProcessHeap(), 0, g_exe);
        g_exe = NULL;
        g_more_n = 0;
        g_manifest[0] = 0;
    }
    else skip("F-2: appxdeploy_svctest.exe is not next to the test\n");
    g_run_admin = TRUE;

    /* a standard user never removes a machine-wide service or rule: the record has them, the signed manifest declares none */
    g_run_admin = TRUE;
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC) && fw_rule_exists(rn), "R1 standard user: stage %lu\n", error);
    set_extras(FALSE, FALSE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    g_force_derive = TRUE;
    g_run_admin = FALSE;
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == APPX_E_ELEVATION_REQUIRED, "R1 standard user: %lu (expected %lu)\n", error, (DWORD)APPX_E_ELEVATION_REQUIRED);
    ok(service_exists_named(X_SVC) && fw_rule_exists(rn) && appx_extras_present(&g_env, g_afull) && user_state(g_sid, g_afull) != APPX_USER_REGISTERED &&
       journal_count() == 0, "R1 standard user: something changed\n");
    g_run_admin = TRUE;
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && !service_exists_named(X_SVC) && !fw_rule_exists(rn) && !appx_extras_present(&g_env, g_afull),
       "R1 administrator: %lu, service %d, rule %d\n", error, service_exists_named(X_SVC), fw_rule_exists(rn));
    g_force_derive = FALSE;
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
    ok(extras_gone(g_afull), "R1 administrator: something stayed after the removal\n");
}

static void test_extras(void)
{
    DWORD error, terr, start;
    WCHAR path[600], account[100], expect[700], rn[300], program[600], ports[40];
    LONG proto = 0, dir = 0, profiles = 0;
    GUID op;
    BOOL good;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    delete_service_named(X_SVC);
    delete_service_named(X_FOREIGN);
    g_run_admin = TRUE;

    /* X1: an elevated administrator's Add: the service, the rule, the registration */
    reset_world();
    set_extras(TRUE, TRUE, TRUE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "X1: add %lu (table %lu)\n", error, terr);
    ok(user_state(g_sid, g_afull) == APPX_USER_REGISTERED, "X1: not registered\n");
    ok(service_exists_named(X_SVC), "X1: no service\n");
    if (service_config(X_SVC, path, _countof(path), &start, account, _countof(account)))
    {
        _snwprintf(expect, _countof(expect), L"\"%ls\\%ls\\app.exe\"", g_root, g_afull);
        ok(!_wcsicmp(path, expect), "X1: image path %ls, expected %ls\n", path, expect);
        ok(start == SERVICE_DEMAND_START, "X1: start type %lu\n", start);
        ok(!_wcsicmp(account, L"NT AUTHORITY\\LocalService"), "X1: account %ls\n", account);
    }
    else ok(0, "X1: the service cannot be queried\n");
    if (fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)))
    {
        _snwprintf(expect, _countof(expect), L"%ls\\%ls\\app.exe", g_root, g_afull);
        ok(!_wcsicmp(program, expect), "X1: rule program %ls\n", program);
        ok(proto == 6 && dir == 2 && (profiles == 7 || profiles == 0x7fffffff) && (!ports[0] || !wcscmp(ports, L"*")), "X1: rule protocol %ld direction %ld profiles %ld ports %ls\n", proto, dir, profiles, ports);
    }
    else ok(0, "X1: no firewall rule %ls (COM %08lx)\n", rn, hr);
    ok(appx_extras_present(&g_env, g_afull), "X1: no record of the extras\n");

    /* X2: the last user's removal takes the service and the rule with the files */
    op = next_guid();
    error = rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(error == ERROR_SUCCESS, "X2: remove %lu\n", error);
    ok(extras_gone(g_afull), "X2: record %d dir %d service %d rule %d\n", record_exists(g_afull), dir_exists(g_afull), service_exists_named(X_SVC), fw_rule_exists(rn));

    /* X3: a standard user: refused with the measured code before anything is written */
    reset_world();
    g_run_admin = FALSE;
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_std_token ? g_std_token : g_admin_token, &g_target, &terr);
    ok(error == APPX_E_ELEVATION_REQUIRED && terr == APPX_E_ELEVATION_REQUIRED, "X3: a standard user's add: %lu (table %lu)\n", error, terr);
    ok(extras_gone(g_afull) && journal_count() == 0 && count_entries(g_staging) == 0, "X3: something was written\n");
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == APPX_E_ELEVATION_REQUIRED, "X3: a standard user's stage: %lu\n", error);
    /* the same package without a service or rule is allowed for a standard user */
    set_extras(FALSE, FALSE, TRUE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && !service_exists_named(X_SVC), "X3: a package with a startup task only: %lu\n", error);
    ok(appx_extras_present(&g_env, g_afull) == FALSE, "X3: a startup task is a service or rule record\n");
    g_run_admin = TRUE;

    /* X4: a service of that name exists: the install fails, the service is not touched, nothing of the package stays */
    reset_world();
    ok(create_foreign_service(X_SVC), "X4: cannot make the foreign service\n");
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SERVICE_EXISTS && terr == ERROR_SERVICE_EXISTS, "X4: %lu (table %lu)\n", error, terr);
    ok(!record_exists(g_afull) && !dir_exists(g_afull) && !fw_rule_exists(rn) && journal_count() == 0, "X4: something of the package stays\n");
    ok(service_config(X_SVC, path, _countof(path), &start, account, _countof(account)) && !_wcsicmp(path, L"C:\\foreign\\orm5foreign.exe"), "X4: the foreign service changed (%ls)\n", path);
    delete_service_named(X_SVC);

    /* X5: the name is taken between the check and the creation: the install fails, and the removal leaves the foreign service alone */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    ok(install_package(g_afull, g_afamily, 1, L"Orm5 Test App", L"orm5test") || TRUE, "X5\n");
    good = record_exists(g_afull);
    ok(good, "X5: no record\n");
    ok(create_foreign_service(X_SVC), "X5: cannot make the foreign service\n");
    error = appx_extras_install(&g_env, g_afull);
    ok(error == ERROR_SERVICE_EXISTS, "X5: install over a foreign service: %lu\n", error);
    error = appx_extras_remove(&g_env, g_afull);
    ok(error == ERROR_SUCCESS, "X5: remove: %lu\n", error);
    ok(service_config(X_SVC, path, _countof(path), &start, account, _countof(account)) && !_wcsicmp(path, L"C:\\foreign\\orm5foreign.exe"), "X5: the foreign service was deleted or changed (%ls)\n", path);
    ok(!fw_rule_exists(rn), "X5: the rule of the failed install stayed\n");
    delete_service_named(X_SVC);

    /* X6: a rule of our name for another program is not ours to remove */
    reset_world();
    set_extras(FALSE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && fw_rule_exists(rn), "X6: add %lu\n", error);
    fw_rule_remove(rn);
    ok(fw_rule_add_foreign(rn, L"C:\\foreign\\other.exe"), "X6: cannot make the foreign rule\n");
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(!record_exists(g_afull) && fw_rule_exists(rn), "X6: the foreign rule was removed (or the package stayed)\n");
    fw_rule_remove(rn);

    /* X7: a Stage of such a package by an administrator makes them too; the file phase removes them */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC) && fw_rule_exists(rn) && !user_state(g_sid, g_afull), "X7: stage %lu\n", error);
    error = appx_pkg_remove_files(&g_env, g_afull);
    ok(error == ERROR_SUCCESS && extras_gone(g_afull), "X7: remove files %lu\n", error);
    /* the service stays while another user has the package, goes with the last */
    reset_world();
    make_add_package(1, L"Orm5.DeployTest");
    run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    op = next_guid();
    reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(service_exists_named(X_SVC) && fw_rule_exists(rn), "X7: the service or rule went while another user has the package\n");
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "X7: the service or rule stayed after the last user\n");

    /* X8: a bare key of that name below Services (not listed by the service manager) refuses the install (review D3) */
    reset_world();
    {
        HKEY sk;
        DWORD disp;
        static const WCHAR skey[] = L"SYSTEM\\CurrentControlSet\\Services\\" X_SVC;

        set_extras(TRUE, FALSE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, skey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sk, &disp) == ERROR_SUCCESS)
        {
            RegCloseKey(sk);
            error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
            ok(error == ERROR_SERVICE_EXISTS, "X8: a bare Services key: %lu\n", error);
            ok(!record_exists(g_afull) && !service_exists_named(X_SVC), "X8: something was made\n");
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, skey);
        }
        else ok(0, "X8: cannot make the key\n");
    }
    /* a name the system's ACLs may name is refused */
    set_extras(TRUE, FALSE, FALSE);
    g_more[0].name = (WCHAR *)L"TrustedInstaller";
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SERVICE_EXISTS && !record_exists(g_afull), "X8: TrustedInstaller: %lu\n", error);

    /* X9: the service parses the signed manifest itself; when it could not read it, a package with a service or rules is refused and a package
     * without them gets no startup task recorded */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    g_manifest_verified = FALSE;
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE && extras_gone(g_afull) && journal_count() == 0, "X9: unreadable manifest, service and rule: %lu\n", error);
    set_extras(FALSE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE && extras_gone(g_afull), "X9: unreadable manifest, rule only: %lu\n", error);
    set_extras(FALSE, FALSE, TRUE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && record_exists(g_afull) && !task_recorded(g_afull), "X9: unreadable manifest, startup task: %lu, recorded %d\n", error, task_recorded(g_afull));
    g_manifest_verified = TRUE;
    reset_world();
    set_extras(FALSE, FALSE, TRUE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && task_recorded(g_afull), "X9: readable manifest, startup task: %lu, recorded %d\n", error, task_recorded(g_afull));

    /* X9b: a worker summary that differs from the signed manifest in any field is refused before the journal begins, whatever the field
     * (B3 at the library level: the process level is AppxLyingWorker). Nothing is made. */
    {
        static void (*const lies[])(struct appxrec_package *) = { lie_account, lie_rule_ports, lie_rule_remote, lie_rule_direction, lie_extra_rule,
                                                                  lie_capability, lie_extras_dropped, lie_name, lie_service_executable };
        static const char *const names[] = { "a service account", "a rule's local ports", "a rule's remote ports", "a rule's direction and profile",
                                             "an extra rule", "the capability set", "the extras dropped", "the identity's name",
                                             "a service's executable" };
        DWORD i;

        for (i = 0; i < ARRAYSIZE(lies); i++)
        {
            reset_world();
            set_extras(TRUE, TRUE, TRUE);
            make_add_package(1, L"Orm5.DeployTest");
            g_lie = lies[i];
            error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
            g_lie = NULL;
            ok(error == ERROR_INSTALL_INVALID_PACKAGE && extras_gone(g_afull) && journal_count() == 0, "X9b: %s: %lu\n", names[i], error);
        }
    }

    /* X9c: what is recorded and made comes from the manifest: the rule has the remote ports it declares */
    reset_world();
    set_extras(FALSE, TRUE, FALSE);
    g_more[0].remote_min = 6000;
    g_more[0].remote_max = 6001;
    g_more[0].port_min = 5000;
    g_more[0].port_max = 5001;
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "X9c: add %lu\n", error);
    if (fw_rule_info(rn, program, _countof(program), &proto, &dir, &profiles, ports, _countof(ports)))
        ok(!wcscmp(ports, L"5000-5001") && !wcscmp(g_fw_remote, L"6000-6001"), "X9c: local ports '%ls', remote ports '%ls'\n", ports, g_fw_remote);
    else ok(0, "X9c: no rule %ls\n", rn);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "X9c: the rule stayed after the removal\n");

    /* X9e: a package staged with a service record, added again with the manifest unreadable: refused, no registration (what the staging made
     * is the staging's, and goes with the package) */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "X9e: stage %lu\n", error);
    g_manifest_verified = FALSE;
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    g_manifest_verified = TRUE;
    ok(error == ERROR_INSTALL_INVALID_PACKAGE && user_state(g_sid, g_afull) != APPX_USER_REGISTERED && journal_count() == 0,
       "X9e: untied reuse: %lu, state %lu\n", error, user_state(g_sid, g_afull));
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
    ok(extras_gone(g_afull), "X9e: something stayed after the removal\n");

    test_reconcile();

    /* X10: a second administrator's Add of the same package (reuse) neither fails on the service nor touches it (review D4) */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "X10: stage %lu\n", error);
    error = run_add(&g_env, APPXSVC_OP_ADD, SID2, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && user_state(SID2, g_afull) == APPX_USER_REGISTERED, "X10: second add %lu (table %lu)\n", error, terr);
    ok(service_exists_named(X_SVC) && fw_rule_exists(rn), "X10: the service or the rule is gone\n");
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "X10: the service or rule stayed after the last user\n");

    /* X11: a standard user neither registers nor removes a package that has a service or rules (review 3c M1) */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "X11: admin add %lu\n", error);
    op = next_guid();
    error = appx_op_register(&g_env, &op, SID2, g_afull, FALSE);
    ok(error == APPX_E_ELEVATION_REQUIRED && !user_state(SID2, g_afull) && journal_count() == 0, "X11: a standard user registered it (%lu)\n", error);
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X11: admin registers for the second user\n");
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    op = next_guid();
    error = appx_op_remove(&g_env, &op, SID2, g_afull, FALSE, FALSE);
    ok(error == APPX_E_ELEVATION_REQUIRED && service_exists_named(X_SVC) && fw_rule_exists(rn) && user_state(SID2, g_afull), "X11: a standard user removed the last holder (%lu)\n", error);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "X11: the administrator's removal left something\n");

    /* X12: the provisioning holds ANOTHER version of the family than the one a standard user has registered: the provisioned entry does not
     * keep his package, so his removal for himself is refused with the elevation answer and nothing changes. (The service does not stage a second
     * version beside the first, so the entry is planted in the test store.) */
    reset_world();
    set_extras(TRUE, TRUE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "X12: admin add %lu\n", error);
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X12: admin registers for the second user\n");
    {
        WCHAR family[260], other[300], *v;

        wcscpy(family, g_afamily);
        wcscpy(other, g_afull);
        v = wcsstr(other, L"_1.0.0.0_");
        ok(v != NULL, "X12: no version in %ls\n", g_afull);
        if (v)
        {
            v[5] = L'1';                                    /* 1.0.1.0 */
            ok(appx_provisioned_set(&g_env, family, other) == ERROR_SUCCESS, "X12: plant the other version\n");
            op = next_guid();
            error = appx_op_remove(&g_env, &op, SID2, g_afull, FALSE, FALSE);
            ok(error == APPX_E_ELEVATION_REQUIRED && service_exists_named(X_SVC) && fw_rule_exists(rn) && user_state(SID2, g_afull) == APPX_USER_REGISTERED && dir_exists(g_afull),
               "X12: a standard user's removal of a version the provisioning does not hold: %lu\n", error);
            ok(appx_provisioned_delete(&g_env, family) == ERROR_SUCCESS, "X12: drop the planted entry\n");
        }
    }
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, SID2, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "X12: the administrators' removals left something\n");

    g_more_n = 0;
    g_manifest[0] = 0;
    g_run_admin = FALSE;
    reset_world();
    delete_service_named(X_SVC);
    if (SUCCEEDED(hr)) CoUninitialize();
}

/* ---- D5: a package service with a real image reaches RUNNING; a real second standard account ---- */

/* The mode file of the test service image (svctest.c). The image runs as LocalService: the file is made readable by everyone, or the
 * image never sees its mode and every mode row passes for the wrong reason. */
static HANDLE create_mode_file(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE file;

    DeleteFileW(L"C:\\Windows\\Temp\\orm5svc.mode");
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        sa.lpSecurityDescriptor = NULL;
    file = CreateFileW(L"C:\\Windows\\Temp\\orm5svc.mode", GENERIC_WRITE, 0, &sa, CREATE_ALWAYS, 0, NULL);
    LocalFree(sa.lpSecurityDescriptor);
    return file;
}

static BOOL load_service_image(void)
{
    WCHAR path[MAX_PATH], *slash;
    HANDLE h;
    DWORD got = 0;

    if (g_exe) return TRUE;
    if (!GetModuleFileNameW(NULL, path, _countof(path))) return FALSE;
    slash = wcsrchr(path, L'\\');
    if (!slash) return FALSE;
    wcscpy(slash + 1, L"appxdeploy_svctest.exe");
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    g_exe_size = GetFileSize(h, NULL);
    if (g_exe_size == INVALID_FILE_SIZE || !g_exe_size || g_exe_size > 4 * 1024 * 1024 || !(g_exe = HeapAlloc(GetProcessHeap(), 0, g_exe_size)) ||
        !ReadFile(h, g_exe, g_exe_size, &got, NULL) || got != g_exe_size)
    {
        if (g_exe) HeapFree(GetProcessHeap(), 0, g_exe);
        g_exe = NULL;
        CloseHandle(h);
        return FALSE;
    }
    CloseHandle(h);
    return TRUE;
}

static void test_service_runs(void)
{
    SC_HANDLE scm, svc;
    SERVICE_STATUS st;
    DWORD error, terr, i, state = 0;
    GUID op;

    if (!load_service_image()) { skip("D5: appxdeploy_svctest.exe is not next to the test\n"); return; }
    reset_world();
    delete_service_named(X_SVC);
    g_run_admin = TRUE;
    set_extras(TRUE, FALSE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "D5: add of a package with a real service image: %lu\n", error);
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    svc = scm ? OpenServiceW(scm, X_SVC, SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP) : NULL;
    if (svc)
    {
        ok(StartServiceW(svc, 0, NULL), "D5: the LocalService package service does not start (%lu)\n", GetLastError());
        for (i = 0; i < 40; i++)
        {
            if (QueryServiceStatus(svc, &st)) state = st.dwCurrentState;
            if (state == SERVICE_RUNNING) break;
            Sleep(500);
        }
        ok(state == SERVICE_RUNNING, "D5: the service state is %lu, not RUNNING\n", state);
        ControlService(svc, SERVICE_CONTROL_STOP, &st);
        for (i = 0; i < 40 && QueryServiceStatus(svc, &st) && st.dwCurrentState != SERVICE_STOPPED; i++) Sleep(500);
        CloseServiceHandle(svc);
    }
    else ok(0, "D5: no service to open (%lu)\n", GetLastError());
    if (scm) CloseServiceHandle(scm);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "D5: the service stayed after the removal\n");
    HeapFree(GetProcessHeap(), 0, g_exe);
    g_exe = NULL;
    g_more_n = 0;
    g_manifest[0] = 0;
    g_run_admin = FALSE;
}

static DWORD service_state_named(const WCHAR *name)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SERVICE_STATUS st;
    DWORD state = 0;

    if (!scm) return 0;
    if ((svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS)))
    {
        if (QueryServiceStatus(svc, &st)) state = st.dwCurrentState;
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return state;
}

static void stop_service_named(const WCHAR *name)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    SERVICE_STATUS st;
    DWORD i;

    if (!scm) return;
    if ((svc = OpenServiceW(scm, name, SERVICE_STOP | SERVICE_QUERY_STATUS)))
    {
        ControlService(svc, SERVICE_CONTROL_STOP, &st);
        for (i = 0; i < 40 && QueryServiceStatus(svc, &st) && st.dwCurrentState != SERVICE_STOPPED; i++) Sleep(500);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

/* D6: a service with StartupType auto is created AUTO_START and is running after the registration of the caller (rows A3); a manual
 * one is created DEMAND_START and is not started; D7: the same for the registration that Provision makes for the caller */
static void test_service_autostart(void)
{
    DWORD error, terr, i, state = 0, start = 0;
    WCHAR path[600], account[100];
    GUID op;

    if (!load_service_image()) { skip("D6: appxdeploy_svctest.exe is not next to the test\n"); return; }
    g_run_admin = TRUE;

    reset_world();
    delete_service_named(X_SVC);
    g_svc_flags = 0x10 | 0x200;                                     /* auto, LocalService */
    set_extras(TRUE, FALSE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "D6: add %lu (table %lu)\n", error, terr);
    ok(service_config(X_SVC, path, _countof(path), &start, account, _countof(account)) && start == SERVICE_AUTO_START, "D6: start type %lu\n", start);
    for (i = 0; i < 40; i++)
    {
        if ((state = service_state_named(X_SVC)) == SERVICE_RUNNING) break;
        Sleep(500);
    }
    ok(state == SERVICE_RUNNING, "D6: the auto-start service is not running after the add (state %lu)\n", state);
    stop_service_named(X_SVC);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "D6: the service stayed after the removal\n");

    /* a manual service is not started by the registration */
    reset_world();
    g_svc_flags = 0x20 | 0x200;
    set_extras(TRUE, FALSE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "D6: add of a manual service %lu\n", error);
    ok(service_config(X_SVC, path, _countof(path), &start, account, _countof(account)) && start == SERVICE_DEMAND_START, "D6: manual start type %lu\n", start);
    Sleep(1500);
    ok(service_state_named(X_SVC) == SERVICE_STOPPED, "D6: a manual service was started (state %lu)\n", service_state_named(X_SVC));
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    ok(extras_gone(g_afull), "D6: the manual service stayed after the removal\n");

    /* D7: Stage, then Provision: the caller's registration starts the auto-start service */
    reset_world();
    g_svc_flags = 0x10 | 0x200;
    set_extras(TRUE, FALSE, FALSE);
    make_add_package(1, L"Orm5.DeployTest");
    error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "D7: stage %lu (table %lu)\n", error, terr);
    ok(service_state_named(X_SVC) == SERVICE_STOPPED, "D7: the service runs after a stage (state %lu)\n", service_state_named(X_SVC));
    op = next_guid();
    error = prov_both(&g_env, &op, TRUE, g_admin_token, g_sid, g_afamily, &g_target);
    ok(error == ERROR_SUCCESS, "D7: provision %lu\n", error);
    for (i = 0, state = 0; i < 40; i++)
    {
        if ((state = service_state_named(X_SVC)) == SERVICE_RUNNING) break;
        Sleep(500);
    }
    ok(state == SERVICE_RUNNING, "D7: the auto-start service is not running after the provision (state %lu)\n", state);
    stop_service_named(X_SVC);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
    ok(extras_gone(g_afull), "D7: the service stayed after the removal\n");

    /* D8: a service that hangs in its start (8 s in START_PENDING): the add completes at once, the operation is not held;
     * a service that exits at once: the add completes and nothing is left unfinished */
    {
        static const char hang = 'h', quick = 'x';
        DWORD t0, elapsed;
        HANDLE file;

        file = create_mode_file();
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD put;

            WriteFile(file, &hang, 1, &put, NULL);
            CloseHandle(file);
            reset_world();
            g_svc_flags = 0x10 | 0x200;
            set_extras(TRUE, FALSE, FALSE);
            make_add_package(1, L"Orm5.DeployTest");
            t0 = GetTickCount();
            error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
            elapsed = GetTickCount() - t0;
            ok(error == ERROR_SUCCESS, "D8: add with a hanging service %lu (table %lu)\n", error, terr);
            ok(elapsed < 5000, "D8: the add was held %lu ms by the hanging start\n", elapsed);
            ok(user_state(g_sid, g_afull) != 0, "D8: the caller is not registered after the add\n");
            for (i = 0, state = 0; i < 40; i++)
            {
                if ((state = service_state_named(X_SVC)) == SERVICE_RUNNING) break;
                Sleep(500);
            }
            ok(state == SERVICE_RUNNING, "D8: the service never came to running (state %lu)\n", state);
            stop_service_named(X_SVC);
            op = next_guid();
            rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
            ok(extras_gone(g_afull), "D8: the service stayed after the removal\n");

            file = create_mode_file();
            if (file != INVALID_HANDLE_VALUE)
            {
                WriteFile(file, &quick, 1, &put, NULL);
                CloseHandle(file);
                reset_world();
                g_svc_flags = 0x10 | 0x200;
                set_extras(TRUE, FALSE, FALSE);
                make_add_package(1, L"Orm5.DeployTest");
                error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
                ok(error == ERROR_SUCCESS, "D8: add with a service that exits at once %lu (table %lu)\n", error, terr);
                ok(user_state(g_sid, g_afull) != 0, "D8: the caller is not registered after the add (exit)\n");
                Sleep(1500);
                op = next_guid();
                rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
                ok(extras_gone(g_afull), "D8: the quick service stayed after the removal\n");
            }
            /* L1: an image that never connects to the service controller (35 s in main before the dispatcher): the add completes at once,
             * and the next operation is not held by the start that times out (30 s). On code that starts the service inside the operation the
             * add takes 30 s (the service manager waits for the connection) and this row fails. */
            {
                static const char never = 'n';
                DWORD t_add;

                file = create_mode_file();
                if (file != INVALID_HANDLE_VALUE)
                {
                    WriteFile(file, &never, 1, &put, NULL);
                    CloseHandle(file);
                    reset_world();
                    g_svc_flags = 0x10 | 0x200;
                    set_extras(TRUE, FALSE, FALSE);
                    make_add_package(1, L"Orm5.DeployTest");
                    t0 = t_add = GetTickCount();
                    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
                    elapsed = GetTickCount() - t0;
                    ok(error == ERROR_SUCCESS, "L1: add with an image that never connects %lu (table %lu)\n", error, terr);
                    trace("L1: add took %lu ms, service state %lu\n", elapsed, service_state_named(X_SVC));
                    ok(elapsed < 5000, "L1: the add was held %lu ms by the start\n", elapsed);
                    ok(user_state(g_sid, g_afull) != 0, "L1: the caller is not registered after the add\n");
                    op = next_guid();
                    t0 = GetTickCount();
                    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
                    elapsed = GetTickCount() - t0;
                    trace("L1: removal took %lu ms, service state %lu\n", elapsed, service_state_named(X_SVC));
                    ok(elapsed < 10000, "L1: the next operation waited %lu ms for the start\n", elapsed);
                    /* the start (30 s) and the image (35 s) go on after the removal: the service entry and the package folder are gone when they
                     * have ended, and the next rows wait for that */
                    while (GetTickCount() - t_add < 40000) Sleep(500);
                    ok(extras_gone(g_afull), "L1: the service stayed after the removal\n");
                }
            }
            DeleteFileW(L"C:\\Windows\\Temp\\orm5svc.mode");
        }
    }

    HeapFree(GetProcessHeap(), 0, g_exe);
    g_exe = NULL;
    g_svc_flags = 0;
    g_more_n = 0;
    g_manifest[0] = 0;
    g_run_admin = FALSE;
}

#define R38_USER L"orm5r38b"

static BOOL real_account_sid(HANDLE *token, WCHAR *sid, DWORD units)
{
    USER_INFO_1 ui;
    DWORD err = 0, len = 0;
    WCHAR pw[40];
    TOKEN_USER *tu;
    WCHAR *str = NULL;
    NET_API_STATUS st;
    BOOL ok_ = FALSE;

    _snwprintf(pw, _countof(pw), L"Orm5!%08lx%04lx", GetTickCount(), GetCurrentProcessId() & 0xffff);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = (LPWSTR)R38_USER;
    ui.usri1_password = pw;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    st = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err);
    if (st == NERR_UserExists) { NetUserDel(NULL, R38_USER); st = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err); }
    if (st != NERR_Success) return FALSE;
    if (!LogonUserW(R38_USER, L".", pw, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, token) &&
        !LogonUserW(R38_USER, L".", pw, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, token))
    {
        NetUserDel(NULL, R38_USER);
        return FALSE;
    }
    GetTokenInformation(*token, TokenUser, NULL, 0, &len);
    tu = len ? HeapAlloc(GetProcessHeap(), 0, len) : NULL;
    if (tu && GetTokenInformation(*token, TokenUser, tu, len, &len) && ConvertSidToStringSidW(tu->User.Sid, &str))
    {
        wcsncpy(sid, str, units - 1);
        sid[units - 1] = 0;
        LocalFree(str);
        ok_ = TRUE;
    }
    if (tu) HeapFree(GetProcessHeap(), 0, tu);
    if (!ok_) { CloseHandle(*token); NetUserDel(NULL, R38_USER); }
    return ok_;
}

/* a standard user that is a real account (not a restricted copy of the test's own): what the service library decides for
 * the caller's SID and the queue's administrator flag */
static void test_real_account(void)
{
    HANDLE token = NULL;
    WCHAR sid[200];
    struct found_list l;
    DWORD error;
    GUID op;

    if (!real_account_sid(&token, sid, _countof(sid))) { skip("R38: cannot create or log on a second account\n"); return; }
    reset_world();
    install_package(FULL_NAME, FAMILY, 1, L"Orm5 Test App", L"orm5test");
    op = next_guid();
    ok(appx_op_register(&g_env, &op, sid, FULL_NAME, FALSE) == ERROR_SUCCESS, "R38: a real standard account registers a package without extras\n");
    error = find(&l, APPX_FIND_USER, sid, sid, FALSE);
    ok(error == ERROR_SUCCESS && l.count == 1, "R38: own packages by the real account: %lu, %lu\n", error, l.count);
    error = find(&l, APPX_FIND_USER, g_sid, sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED, "R38: another user's packages by the real account: %lu\n", error);
    error = find(&l, APPX_FIND_FULL_NAME, FULL_NAME, sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED, "R38: full name by the real account (W37-07a/b): %lu\n", error);
    error = find(&l, APPX_FIND_FAMILY, FAMILY, sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED, "R38: family by the real account (W37-07a/b): %lu\n", error);
    error = find(&l, APPX_FIND_ALL, NULL, sid, FALSE);
    ok(error == ERROR_ACCESS_DENIED, "R38: all by the real account: %lu\n", error);
    op = next_guid();
    ok(appx_op_provision(&g_env, &op, FALSE, sid, FAMILY) == ERROR_ACCESS_DENIED, "R38: provision by the real account\n");
    op = next_guid();
    ok(appx_op_deprovision(&g_env, &op, FALSE, sid, FAMILY) == APPX_E_PACKAGE_NOT_FOUND, "R38: deprovision of a family not provisioned (W37-06)\n");
    /* the real account cannot read the machine's key of its own package (E2), nor another's */
    if (ImpersonateLoggedOnUser(token))
    {
        HKEY k;
        WCHAR path[500];
        LONG r;

        _snwprintf(path, _countof(path), L"%ls\\Users\\%ls", g_store, sid);
        r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &k);
        ok(r == ERROR_ACCESS_DENIED, "R38: the real account opened its own users key: %ld\n", r);
        if (r == ERROR_SUCCESS) RegCloseKey(k);
        RevertToSelf();
    }
    CloseHandle(token);
    NetUserDel(NULL, R38_USER);
    reset_world();
}

static void test_extras_crashes(void)
{
    struct crash c;
    struct appx_env env = g_env;
    int total, k;
    DWORD error, terr;
    GUID op;
    WCHAR rn[300];
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    env.step_hook = crash_hook;
    env.step_context = &c;
    g_run_admin = TRUE;
    delete_service_named(X_SVC);

    /* an Add with a service and a rule cut at every step */
    reset_world();
    set_extras(TRUE, TRUE, TRUE);
    make_add_package(1, L"Orm5.DeployTest");
    rule_name(g_afull, 0, rn, _countof(rn));
    c.target = -1; c.seen = 0;
    run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    total = c.seen;
    ok(total >= 12, "an add with extras has only %d steps\n", total);
    op = next_guid();
    rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        delete_service_named(X_SVC);
        fw_rule_remove(rn);
        make_add_package(1, L"Orm5.DeployTest");
        c.target = k; c.seen = 0;
        error = run_add(&env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "extras add step %d (%s): went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "extras add step %d (%s): recover %lu\n", k, step, error);
        sync_user(g_admin_token, g_sid, &g_target);
        ok(journal_count() == 0 && count_entries(g_staging) == 0, "extras add step %d (%s): journal %lu staging %d\n", k, step, journal_count(), count_entries(g_staging));
        if (user_state(g_sid, g_afull) == APPX_USER_REGISTERED)
            ok(record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn),
               "extras add step %d (%s): registered but record %d dir %d service %d rule %d\n", k, step, record_exists(g_afull), dir_exists(g_afull), service_exists_named(X_SVC), fw_rule_exists(rn));
        else
            ok(extras_gone(g_afull), "extras add step %d (%s): not registered, but record %d dir %d service %d rule %d\n", k, step, record_exists(g_afull), dir_exists(g_afull), service_exists_named(X_SVC), fw_rule_exists(rn));
    }

    /* a removal cut at every step */
    reset_world();
    delete_service_named(X_SVC);
    fw_rule_remove(rn);
    make_add_package(1, L"Orm5.DeployTest");
    run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    c.target = -1; c.seen = 0;
    op = next_guid();
    rem_both(&env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
    total = c.seen;
    ok(total >= 9, "a removal with extras has only %d steps\n", total);
    for (k = 1; k <= total; k++)
    {
        char step[40];

        reset_world();
        delete_service_named(X_SVC);
        fw_rule_remove(rn);
        make_add_package(1, L"Orm5.DeployTest");
        run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        c.target = k; c.seen = 0;
        op = next_guid();
        error = rem_both(&env, &op, g_admin_token, g_sid, g_afull, FALSE, &g_target);
        strcpy(step, c.names[k - 1]);
        ok(error == ERROR_PROCESS_ABORTED, "extras remove step %d (%s): went on (%lu)\n", k, step, error);
        error = appx_recover(&g_env);
        ok(error == ERROR_SUCCESS, "extras remove step %d (%s): recover %lu\n", k, step, error);
        sync_user(g_admin_token, g_sid, &g_target);
        ok(journal_count() == 0, "extras remove step %d (%s): journal left\n", k, step);
        if (user_state(g_sid, g_afull) == APPX_USER_REGISTERED)
            ok(record_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn), "extras remove step %d (%s): registered but record %d service %d rule %d\n", k, step, record_exists(g_afull), service_exists_named(X_SVC), fw_rule_exists(rn));
        else
            ok(extras_gone(g_afull), "extras remove step %d (%s): record %d dir %d service %d rule %d\n", k, step, record_exists(g_afull), dir_exists(g_afull), service_exists_named(X_SVC), fw_rule_exists(rn));
    }
    g_more_n = 0;
    g_manifest[0] = 0;
    g_run_admin = FALSE;
    reset_world();
    delete_service_named(X_SVC);
    fw_rule_remove(rn);
    if (SUCCEEDED(hr)) CoUninitialize();
}

/* ---- the quota of staged packages and the sweep (quota.c) ---- */

static void plant_pkg_value(const WCHAR *full, const WCHAR *name, const ULONGLONG *qword, BOOL remove)
{
    WCHAR path[500];
    HKEY k;

    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls", g_store, full);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) { ok(0, "quota: no record to plant in: %ls\n", full); return; }
    if (remove) RegDeleteValueW(k, name);
    else RegSetValueExW(k, name, 0, REG_QWORD, (const BYTE *)qword, sizeof(*qword));
    RegCloseKey(k);
}

static ULONGLONG now_value(void)
{
    FILETIME ft;

    GetSystemTimeAsFileTime(&ft);
    return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static void make_old(const WCHAR *full)
{
    ULONGLONG t = now_value() - 8ULL * 24 * 3600 * 10000000ULL;

    plant_pkg_value(full, L"StagedTime", &t, FALSE);
}

/* the Nth plain package of the rows, staged by SID: the error of the whole operation; FULL gets its full name */
static DWORD stage_quota(const WCHAR *sid, int index, WCHAR *full, DWORD *table_error)
{
    WCHAR name[40];
    DWORD error;

    _snwprintf(name, _countof(name), L"Orm5.Quota%02d", index);
    make_add_package(1, name);
    if (full) wcscpy(full, g_afull);
    error = run_add(&g_env, APPXSVC_OP_STAGE, sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, table_error);
    return error;
}

static void quota_nothing_left(const WCHAR *what, const WCHAR *full)
{
    ok(!record_exists(full) && !dir_exists(full) && count_entries(g_staging) == 0 && journal_count() == 0, "%ls: a refused stage left something (record %d dir %d staging %d journal %lu)\n",
       what, record_exists(full), dir_exists(full), count_entries(g_staging), journal_count());
}

static void test_quota(void)
{
    static WCHAR fulls[40][200];
    DWORD error, terr, count, removed, i;
    ULONGLONG bytes, limit, t;
    struct named_step n;
    struct appx_env env = g_env;
    GUID op;

    env.step_hook = named_hook;
    env.step_context = &n;
    g_run_admin = FALSE;
    g_manifest[0] = 0;
    g_more_n = 0;
    limit = appx_quota_limit_bytes(&g_env);
    ok(limit && limit <= APPX_QUOTA_BYTES_MAX, "Q: the limit is %I64u\n", limit);

    /* Q1: sixteen packages are staged by a standard user, the next is refused and leaves nothing */
    reset_world();
    for (i = 0; i < APPX_QUOTA_PACKAGES; i++)
    {
        error = stage_quota(g_sid, (int)i, fulls[i], &terr);
        ok(error == ERROR_SUCCESS, "Q1: stage %lu gave %lu (table %lu)\n", i, error, terr);
    }
    ok(appx_pkg_charge(&g_env, g_sid, &count, &bytes) == ERROR_SUCCESS && count == 16 && bytes > 0, "Q1: charge %lu packages %I64u bytes\n", count, bytes);
    ok(appx_pkg_charge(&g_env, SID2, &count, &bytes) == ERROR_SUCCESS && count == 0 && bytes == 0, "Q1: the other user is charged %lu\n", count);
    error = stage_quota(g_sid, 16, fulls[16], &terr);
    ok(error == ERROR_INSTALL_OUT_OF_DISK_SPACE && terr == ERROR_INSTALL_OUT_OF_DISK_SPACE, "Q1: the 17th gave %lu (table %lu)\n", error, terr);
    quota_nothing_left(L"Q1", fulls[16]);
    /* an ADD is not checked: it ends registered, so it is not charged */
    make_add_package(1, L"Orm5.Quota16");
    error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
    ok(error == ERROR_SUCCESS, "Q1: an add at the limit gave %lu\n", error);

    /* Q2: registering one frees its place; the 18th is refused again */
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, fulls[0], &g_target) == ERROR_SUCCESS, "Q2: register\n");
    ok(appx_pkg_charge(&g_env, g_sid, &count, &bytes) == ERROR_SUCCESS && count == 15, "Q2: charge %lu\n", count);
    error = stage_quota(g_sid, 17, fulls[17], &terr);
    ok(error == ERROR_SUCCESS, "Q2: the 17th after a register gave %lu\n", error);
    error = stage_quota(g_sid, 18, fulls[18], &terr);
    ok(error == ERROR_INSTALL_OUT_OF_DISK_SPACE, "Q2: the 18th gave %lu\n", error);
    quota_nothing_left(L"Q2", fulls[18]);

    /* Q2b: a second user is not affected by the first one's charge */
    error = stage_quota(SID2, 19, fulls[19], &terr);
    ok(error == ERROR_SUCCESS, "Q2b: the second user's stage gave %lu\n", error);
    ok(appx_pkg_charge(&g_env, SID2, &count, &bytes) == ERROR_SUCCESS && count == 1, "Q2b: charge %lu\n", count);

    /* Q5: an elevated administrator is not bounded (a limited one is the caller of the rows above: the flag is the queue's) */
    reset_world();
    g_run_admin = TRUE;
    for (i = 0; i <= APPX_QUOTA_PACKAGES + 1; i++)
    {
        error = stage_quota(g_sid, (int)i, fulls[i], &terr);
        ok(error == ERROR_SUCCESS, "Q5: an administrator's stage %lu gave %lu\n", i, error);
    }
    g_run_admin = FALSE;

    /* Q6: records of an earlier build have no StagedBy: charged to nobody, so a user with sixteen of them can stage */
    reset_world();
    for (i = 0; i < APPX_QUOTA_PACKAGES; i++) stage_quota(g_sid, (int)i, fulls[i], &terr);
    for (i = 0; i < APPX_QUOTA_PACKAGES; i++)
    {
        plant_pkg_value(fulls[i], L"StagedBy", NULL, TRUE);
        plant_pkg_value(fulls[i], L"StagedBytes", NULL, TRUE);
    }
    ok(appx_pkg_charge(&g_env, g_sid, &count, &bytes) == ERROR_SUCCESS && count == 0, "Q6: old records are charged: %lu\n", count);
    error = stage_quota(g_sid, 16, fulls[16], &terr);
    ok(error == ERROR_SUCCESS, "Q6: a stage after sixteen old records gave %lu\n", error);

    /* Q3: the bytes. The package that crosses the limit by a byte is refused with nothing written, the one that reaches it is not; a package
     * larger than the limit by itself is refused when nothing is charged */
    reset_world();
    error = stage_quota(g_sid, 0, fulls[0], &terr);
    ok(error == ERROR_SUCCESS, "Q3: first stage %lu\n", error);
    make_add_package(1, L"Orm5.Quota01");
    t = limit - g_atable.total + 1;
    plant_pkg_value(fulls[0], L"StagedBytes", &t, FALSE);
    error = stage_quota(g_sid, 1, fulls[1], &terr);
    ok(error == ERROR_INSTALL_OUT_OF_DISK_SPACE, "Q3: one byte over the limit gave %lu\n", error);
    quota_nothing_left(L"Q3", fulls[1]);
    t = limit - g_atable.total;
    plant_pkg_value(fulls[0], L"StagedBytes", &t, FALSE);
    error = stage_quota(g_sid, 1, fulls[1], &terr);
    ok(error == ERROR_SUCCESS, "Q3: a package that reaches the limit gave %lu\n", error);
    reset_world();
    make_add_package(1, L"Orm5.Quota02");
    wcscpy(fulls[2], g_afull);
    g_atable.total = limit + 1;
    {
        struct appx_add_input in;
        struct appx_add *a;
        GUID g = next_guid();
        DWORD terr2 = 0;
        BOOL good;

        memset(&in, 0, sizeof(in));
        in.kind = APPXSVC_OP_STAGE; in.sid = g_sid; in.digest = g_digest; in.digest_length = sizeof(g_digest);
        in.signer_thumbprint = L"00"; in.signer_subject = L"CN=Orm5 Test";
        ok(appx_add_begin(&g_env, &g, &in, &a) == ERROR_SUCCESS, "Q3: begin\n");
        good = appx_add_table(a, &g_pkg, &g_atable, &terr2);
        ok(!good && terr2 == ERROR_INSTALL_OUT_OF_DISK_SPACE, "Q3: a package larger than the limit: %d, %lu\n", good, terr2);
        appx_add_abort(a);
    }
    make_add_package(1, L"Orm5.Quota02");
    quota_nothing_left(L"Q3", fulls[2]);

    /* Q4: the sweep. A abandoned, B registered, C provisioned, D a user key in State 2, E an old record, G young, H from the future, F (a service
     * and a rule) staged by an administrator */
    reset_world();
    for (i = 0; i < 5; i++) stage_quota(g_sid, (int)i, fulls[i], &terr);
    for (i = 0; i < 5; i++) make_old(fulls[i]);
    op = next_guid();
    ok(reg_both(&g_env, &op, g_admin_token, g_sid, fulls[1], &g_target) == ERROR_SUCCESS, "Q4: register B\n");
    {
        WCHAR family[260];

        make_add_package(1, L"Orm5.Quota02");
        wcscpy(family, g_afamily);
        ok(appx_provisioned_set(&g_env, family, fulls[2]) == ERROR_SUCCESS, "Q4: provision C\n");
    }
    ok(appx_user_set(&g_env, SID2, fulls[3], APPX_USER_PENDING_UNREG, NULL, 0) == ERROR_SUCCESS, "Q4: a removal-pending key for D\n");
    plant_pkg_value(fulls[4], L"StagedBy", NULL, TRUE);
    plant_pkg_value(fulls[4], L"StagedTime", NULL, TRUE);
    stage_quota(g_sid, 5, fulls[5], &terr);                         /* G: young */
    stage_quota(g_sid, 6, fulls[6], &terr);                         /* H: a time ahead of the clock */
    t = now_value() + 24ULL * 3600 * 10000000ULL;
    plant_pkg_value(fulls[6], L"StagedTime", &t, FALSE);
    removed = 0;
    if (load_service_image())
    {
        delete_service_named(X_SVC);
        g_run_admin = TRUE;
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        wcscpy(fulls[7], g_afull);
        error = run_add(&g_env, APPXSVC_OP_STAGE, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS && service_exists_named(X_SVC), "Q4: stage F %lu\n", error);
        g_run_admin = FALSE;
        make_old(fulls[7]);
    }
    else
    {
        fulls[7][0] = 0;                /* F is not staged: the name there is an earlier row's, and the count below is for A and E only */
        skip("Q4: appxdeploy_svctest.exe is not next to the test: no package with a service\n");
    }
    error = appx_sweep(&g_env, NULL, APPX_SWEEP_BATCH, NULL, &removed);
    ok(error == ERROR_SUCCESS, "Q4: sweep %lu\n", error);
    ok(removed == (fulls[7][0] ? 3UL : 2UL), "Q4: %lu removed\n", removed);
    ok(!record_exists(fulls[0]) && !dir_exists(fulls[0]), "Q4: A (abandoned) is still there\n");
    ok(record_exists(fulls[1]) && dir_exists(fulls[1]), "Q4: B (registered) was removed\n");
    ok(record_exists(fulls[2]) && dir_exists(fulls[2]), "Q4: C (provisioned) was removed\n");
    ok(record_exists(fulls[3]) && dir_exists(fulls[3]), "Q4: D (a removal pending for a user) was removed\n");
    ok(!record_exists(fulls[4]) && !dir_exists(fulls[4]), "Q4: E (no StagedBy, no time) is still there\n");
    ok(record_exists(fulls[5]) && dir_exists(fulls[5]), "Q4: G (young) was removed\n");
    ok(record_exists(fulls[6]) && dir_exists(fulls[6]), "Q4: H (a time in the future) was removed\n");
    if (fulls[7][0] && !record_exists(fulls[7]))
        ok(extras_gone(fulls[7]) && !service_exists_named(X_SVC), "Q4: the service or the rule of F is still there\n");
    ok(count_entries(g_staging) == 0 && journal_count() == 0, "Q4: staging %d, journal %lu\n", count_entries(g_staging), journal_count());
    memset(fulls[7], 0, sizeof(fulls[7]));
    stop_service_named(X_SVC);
    delete_service_named(X_SVC);
    HeapFree(GetProcessHeap(), 0, g_exe);
    g_exe = NULL;
    g_more_n = 0;
    g_manifest[0] = 0;
    g_force_derive = FALSE;

    /* Q4: a pass takes at most MAX, a cut in the middle of a removal is finished by the recovery, the rest by the next pass */
    reset_world();
    for (i = 0; i < 3; i++) { stage_quota(g_sid, (int)i, fulls[i], &terr); make_old(fulls[i]); }
    ok(appx_sweep(&g_env, NULL, 1, NULL, &removed) == ERROR_SUCCESS && removed == 1, "Q4: a pass of one removed %lu\n", removed);
    memset(&n, 0, sizeof(n));
    n.name = "package-removing"; n.nth = 1; n.cut = TRUE;
    error = appx_sweep(&env, NULL, APPX_SWEEP_BATCH, NULL, &removed);
    ok(error == ERROR_PROCESS_ABORTED, "Q4: the cut sweep gave %lu\n", error);
    error = appx_recover(&g_env);
    ok(error == ERROR_SUCCESS, "Q4: recover %lu\n", error);
    ok(appx_sweep(&g_env, NULL, APPX_SWEEP_BATCH, NULL, &removed) == ERROR_SUCCESS, "Q4: the pass after the restart\n");
    for (i = 0; i < 3; i++) ok(!record_exists(fulls[i]) && !dir_exists(fulls[i]), "Q4: package %lu is there after the cut and the restart\n", i);
    ok(count_entries(g_staging) == 0 && journal_count() == 0, "Q4: staging %d, journal %lu after the cut\n", count_entries(g_staging), journal_count());
    /* the hooks: begun, removed (after each), done */
    for (i = 0; i < 2; i++) { stage_quota(g_sid, (int)i, fulls[i], &terr); make_old(fulls[i]); }
    memset(&n, 0, sizeof(n));
    n.name = "sweep-removed"; n.nth = 1; n.cut = TRUE;
    error = appx_sweep(&env, NULL, APPX_SWEEP_BATCH, NULL, &removed);
    ok(error == ERROR_PROCESS_ABORTED && removed == 1, "Q4: a cut after the first removal: %lu, %lu removed\n", error, removed);
    ok(appx_sweep(&g_env, NULL, APPX_SWEEP_BATCH, NULL, &removed) == ERROR_SUCCESS && removed == 1, "Q4: the pass after a cut after a removal removed %lu\n", removed);

    /* Q4b: the sweep a refused Stage makes is the caller's own packages only */
    reset_world();
    stage_quota(SID2, 30, fulls[30], &terr);
    g_run_admin = TRUE;
    stage_quota(SID2, 31, fulls[31], &terr);                 /* an administrator is another user: the sweep of g_sid does not take theirs */
    g_run_admin = FALSE;
    make_old(fulls[30]);
    make_old(fulls[31]);
    for (i = 0; i < APPX_QUOTA_PACKAGES; i++) { error = stage_quota(g_sid, (int)i, fulls[i], &terr); ok(error == ERROR_SUCCESS, "Q4b: stage %lu gave %lu\n", i, error); }
    error = stage_quota(g_sid, 16, fulls[16], &terr);
    ok(error == ERROR_INSTALL_OUT_OF_DISK_SPACE, "Q4b: the 17th with nothing old gave %lu\n", error);
    make_old(fulls[0]);
    error = stage_quota(g_sid, 16, fulls[16], &terr);
    ok(error == ERROR_SUCCESS, "Q4b: the 17th with an old package of its own gave %lu\n", error);
    ok(!record_exists(fulls[0]) && record_exists(fulls[16]), "Q4b: the old package stayed or the new one is missing\n");
    ok(record_exists(fulls[30]) && record_exists(fulls[31]), "Q4b: the Stage of one user removed the old package of another user or of an administrator\n");
    g_run_admin = TRUE;
}

/* ---- a startup task line that does not fit the record (review 17-L3) ---- */

/* the record of a package with one startup task of that TaskId, as a service install from its signed manifest records it */
static DWORD commit_task_package(const WCHAR *task)
{
    struct appx_pkg_commit_info info;

    g_more_n = 0;
    g_manifest[0] = 0;
    memset(&g_more[0], 0, sizeof(g_more[0]));
    g_more[0].application = 0;
    g_more[0].kind = 5;                                 /* APPXPKG_EXTENSION_STARTUP_TASK */
    g_more[0].category = (WCHAR *)L"";
    g_more[0].name = (WCHAR *)task;
    g_more[0].flags = 1;                                /* APPXPKG_EXT_ENABLED */
    g_more_n = 1;
    make_package_record(L"Orm5 Test App", NULL);
    memset(&info, 0, sizeof(info));
    info.full_name = FULL_NAME;
    info.family_name = FAMILY;
    info.package = &g_pkg;
    info.manifest_derived = TRUE;
    info.digest = g_digest;
    info.digest_length = sizeof(g_digest);
    info.signer_thumbprint = L"00";
    info.signer_subject = L"CN=Orm5 Test";
    return appx_pkg_commit(&g_env, &info);
}

/* the StartupTasks value of the package record (a heap copy; NULL when there is none) */
static WCHAR *recorded_tasks(const WCHAR *full, DWORD *bytes)
{
    WCHAR path[700];
    HKEY k;
    DWORD type, size = 0;
    WCHAR *buf = NULL;

    *bytes = 0;
    _snwprintf(path, _countof(path), L"%ls\\Packages\\%ls", g_store, full);
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return NULL;
    if (RegQueryValueExW(k, L"StartupTasks", NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ && size)
    {
        buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
        if (buf && RegQueryValueExW(k, L"StartupTasks", NULL, &type, (BYTE *)buf, &size) == ERROR_SUCCESS) *bytes = size;
    }
    RegCloseKey(k);
    return buf;
}

static void test_extras_line(void)
{
    static WCHAR task[1601];
    WCHAR expect[300], *tasks;
    DWORD error, bytes, i;

    /* L1: a TaskId of 255 units (the reader's limit) is recorded whole, with its "|1" */
    reset_world();
    for (i = 0; i < 255; i++) task[i] = L'T';
    task[255] = 0;
    error = commit_task_package(task);
    ok(error == ERROR_SUCCESS, "L1: commit %lu\n", error);
    tasks = recorded_tasks(FULL_NAME, &bytes);
    _snwprintf(expect, _countof(expect), L"%ls|1", task);
    expect[_countof(expect) - 1] = 0;
    ok(tasks && !wcscmp(tasks, expect) && bytes == (wcslen(expect) + 2) * sizeof(WCHAR), "L1: StartupTasks %ls (%lu bytes)\n",
       tasks ? (wcslen(tasks) > 20 ? L"(other)" : tasks) : L"(none)", bytes);
    HeapFree(GetProcessHeap(), 0, tasks);

    /* L2: a task id of 1,600 units makes a line longer than the record's line (1,400 units): refused, not cut, no record of
     * the package */
    reset_world();
    for (i = 0; i < 1600; i++) task[i] = L'T';
    task[1600] = 0;
    error = commit_task_package(task);
    ok(error == ERROR_INVALID_PARAMETER, "L2: commit %lu, expected ERROR_INVALID_PARAMETER\n", error);
    ok(!record_exists(FULL_NAME), "L2: a record of the package was written\n");
    tasks = recorded_tasks(FULL_NAME, &bytes);
    ok(!tasks, "L2: a StartupTasks value of %lu bytes was written\n", bytes);
    HeapFree(GetProcessHeap(), 0, tasks);
    reset_world();
}

/* Makes a user's key of the test store unreadable for everybody (LOCK), or puts back the descriptor it had before (not LOCK). The caller owns the
 * key, so READ_CONTROL and WRITE_DAC are always open to it. */
static BYTE g_saved_sd[2048];
static SECURITY_INFORMATION g_saved_info;

static BOOL lock_user_key(const WCHAR *sid, BOOL lock)
{
    WCHAR path[400];
    HKEY key;
    PSECURITY_DESCRIPTOR deny = NULL;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD length = sizeof(g_saved_sd), revision;
    BOOL done = FALSE;

    _snwprintf(path, _countof(path), L"%ls\\Users\\%ls", g_store, sid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, WRITE_DAC | READ_CONTROL | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return FALSE;
    if (lock)
    {
        g_saved_info = 0;
        if (RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, g_saved_sd, &length) == ERROR_SUCCESS)
        {
            g_saved_info = DACL_SECURITY_INFORMATION;
            if (GetSecurityDescriptorControl((PSECURITY_DESCRIPTOR)g_saved_sd, &control, &revision))
                g_saved_info |= (control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION;
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(D;;KA;;;WD)", SDDL_REVISION_1, &deny, NULL))
                done = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION, deny) == ERROR_SUCCESS;
            LocalFree(deny);
        }
    }
    else if (g_saved_info) done = RegSetKeySecurity(key, g_saved_info, g_saved_sd) == ERROR_SUCCESS;
    RegCloseKey(key);
    return done;
}

static void test_uninstall(void)
{
    DWORD error, terr;
    WCHAR rn[300];
    GUID op;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    delete_service_named(X_SVC);
    g_run_admin = TRUE;

    /* X13: the uninstall (appx_op_uninstall) of the last holder takes the package with it, for an elevated administrator only */
    {
        WCHAR cur[300];
        BOOL marked = FALSE;

        /* (a) an administrator, the only holder, the package provisioned: record, folder, service, rule and the provisioning entry go */
        reset_world();
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS && service_exists_named(X_SVC) && fw_rule_exists(rn), "X13a: add %lu\n", error);
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13a: provision\n");
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE);
        ok(error == ERROR_SUCCESS, "X13a: uninstall %lu\n", error);
        ok(sync_user_env(&g_env, g_admin_token, g_sid, &g_target) == ERROR_SUCCESS, "X13a: the user part\n");
        ok(!record_exists(g_afull) && !dir_exists(g_afull) && extras_gone(g_afull), "X13a: the record, the folder, the service or the rule stayed\n");
        ok(appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) != ERROR_SUCCESS, "X13a: the provisioning entry stayed\n");
        ok(appx_deprovisioned_get(&g_env, g_afamily, &marked) == ERROR_SUCCESS && marked, "X13a: no deprovisioned marker\n");
        ok(!user_state(g_sid, g_afull) && journal_count() == 0, "X13a: the user's key stayed (%lu) or a journal entry\n", user_state(g_sid, g_afull));

        /* (b) an administrator while a second user holds it: as the removal for the caller only (the package stays, provisioned) */
        reset_world();
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS, "X13b: add %lu\n", error);
        op = next_guid();
        ok(reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X13b: register the second user\n");
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13b: provision\n");
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE);
        ok(error == ERROR_SUCCESS, "X13b: uninstall %lu\n", error);
        ok(record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn), "X13b: the package, the service or the rule went\n");
        ok(user_state(g_sid, g_afull) == APPX_USER_PENDING_UNREG && user_state(SID2, g_afull) == APPX_USER_REGISTERED, "X13b: states %lu %lu\n",
           user_state(g_sid, g_afull), user_state(SID2, g_afull));
        ok(appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) == ERROR_SUCCESS, "X13b: the provisioning entry went\n");
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, SID2, g_afull, TRUE, &g_target);
        op = next_guid();
        sync_user_env(&g_env, g_admin_token, g_sid, &g_target);
        ok(extras_gone(g_afull), "X13b: the clean-up left something\n");

        /* (c) a standard user: as today (provisioned: stays staged; not provisioned: the elevation answer) */
        reset_world();
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS, "X13c: add %lu\n", error);
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, FALSE);
        ok(error == APPX_E_ELEVATION_REQUIRED && user_state(g_sid, g_afull) == APPX_USER_REGISTERED && service_exists_named(X_SVC) && fw_rule_exists(rn),
           "X13c: a standard user, not provisioned: %lu\n", error);
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13c: provision\n");
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, FALSE);
        ok(error == ERROR_SUCCESS && record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn) &&
           user_state(g_sid, g_afull) == APPX_USER_PENDING_UNREG, "X13c: a standard user, provisioned: %lu\n", error);
        ok(appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) == ERROR_SUCCESS, "X13c: the provisioning entry went\n");
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "X13c: the administrator's all-users removal left something\n");

        /* (d) an administrator removed it for himself while B held it; B, a standard user, then removes his: today the package stays staged,
         * nobody holds it, the provisioning keeps it, and its service and rule stay until an administrator removes it for all users */
        reset_world();
        delete_service_named(X_SVC);
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS, "X13d: add %lu\n", error);
        op = next_guid();
        ok(reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X13d: register B\n");
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13d: provision\n");
        op = next_guid();
        ok(appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE) == ERROR_SUCCESS, "X13d: the administrator's uninstall\n");
        sync_user_env(&g_env, g_admin_token, g_sid, &g_target);
        ok(user_state(g_sid, g_afull) == 0 && user_state(SID2, g_afull) == APPX_USER_REGISTERED, "X13d: states %lu %lu\n", user_state(g_sid, g_afull), user_state(SID2, g_afull));
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, SID2, g_afull, FALSE);
        ok(error == ERROR_SUCCESS && record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn),
           "X13d: B (standard) removes his: %lu, the staged package or its service or rule went\n", error);
        ok(appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) == ERROR_SUCCESS, "X13d: the provisioning entry went\n");
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "X13d: the administrator's all-users removal left something\n");
        /* the same, B an administrator: no other holder (A's key is gone, his Removed marker holds nothing): everything goes */
        reset_world();
        delete_service_named(X_SVC);
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        op = next_guid();
        ok(reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X13d2: register B\n");
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13d2: provision\n");
        op = next_guid();
        ok(appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE) == ERROR_SUCCESS, "X13d2: A's uninstall\n");
        sync_user_env(&g_env, g_admin_token, g_sid, &g_target);
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, SID2, g_afull, TRUE);
        ok(error == ERROR_SUCCESS && !record_exists(g_afull) && !dir_exists(g_afull) && extras_gone(g_afull) &&
           appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) != ERROR_SUCCESS, "X13d2: B (administrator) removes his: %lu\n", error);

        /* (e) a caller with no key of his own finds nothing and changes nothing, administrator or not */
        reset_world();
        delete_service_named(X_SVC);
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        ok(error == ERROR_SUCCESS, "X13e: add %lu\n", error);
        op = next_guid();
        error = appx_op_uninstall(&g_env, &op, SID2, g_afull, TRUE);
        ok(error == ERROR_FILE_NOT_FOUND && record_exists(g_afull) && user_state(g_sid, g_afull) == APPX_USER_REGISTERED && !user_state(SID2, g_afull) &&
           service_exists_named(X_SVC) && fw_rule_exists(rn), "X13e: %lu\n", error);
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "X13e: the clean-up left something\n");

        /* (f) a filtered administrator (the administrators group deny-only in the token): sole holder, the uninstall is the removal for the
         * caller only, as a standard user's; the package is provisioned, so it stays */
        if (g_std_token)
        {
            struct appx_caller caller;

            reset_world();
            delete_service_named(X_SVC);
            set_extras(TRUE, TRUE, FALSE);
            make_add_package(1, L"Orm5.DeployTest");
            rule_name(g_afull, 0, rn, _countof(rn));
            error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
            ok(error == ERROR_SUCCESS, "X13f: add %lu\n", error);
            ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13f: provision\n");
            error = appx_caller_from_token(g_std_token, &caller);
            ok(error == ERROR_SUCCESS, "X13f: classify the filtered token: %lu\n", error);
            if (error == ERROR_SUCCESS)
            {
                ok(!caller.administrator && caller.admin_account, "X13f: the filtered token is classified elevated (%d) or not an administrator account (%d)\n",
                   caller.administrator, caller.admin_account);
                op = next_guid();
                error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, caller.administrator);
                ok(error == ERROR_SUCCESS && record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn) &&
                   user_state(g_sid, g_afull) == APPX_USER_PENDING_UNREG, "X13f: the filtered administrator's uninstall: %lu\n", error);
                ok(appx_provisioned_get(&g_env, g_afamily, cur, _countof(cur)) == ERROR_SUCCESS, "X13f: the provisioning entry went\n");
                appx_caller_free(&caller);
            }
            op = next_guid();
            rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
            ok(extras_gone(g_afull), "X13f: the clean-up left something\n");
        }
        else skip("X13f: no filtered token\n");

        /* (g) another user's key that exists but cannot be opened counts as a holder: the uninstall of an administrator is the removal for himself only */
        reset_world();
        delete_service_named(X_SVC);
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        op = next_guid();
        ok(error == ERROR_SUCCESS && reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X13g: add and register B: %lu\n", error);
        ok(appx_provisioned_set(&g_env, g_afamily, g_afull) == ERROR_SUCCESS, "X13g: provision\n");
        if (lock_user_key(SID2, TRUE))
        {
            HKEY k;
            WCHAR kp[400];
            LONG o;

            _snwprintf(kp, _countof(kp), L"%ls\\Users\\%ls", g_store, SID2);
            o = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kp, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | KEY_WOW64_64KEY, &k);
            if (o == ERROR_SUCCESS) RegCloseKey(k);
            ok(o == ERROR_ACCESS_DENIED, "X13g: the locked key opens (%ld)\n", o);
            op = next_guid();
            error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE);
            lock_user_key(SID2, FALSE);
            ok(error == ERROR_SUCCESS && record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn),
               "X13g: a holder that cannot be read was not counted: %lu, the package went\n", error);
            ok(user_state(SID2, g_afull) == APPX_USER_REGISTERED && user_state(g_sid, g_afull) == APPX_USER_PENDING_UNREG, "X13g: states %lu %lu\n",
               user_state(g_sid, g_afull), user_state(SID2, g_afull));
        }
        else skip("X13g: the key of the second user cannot be locked\n");
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, SID2, g_afull, TRUE, &g_target);
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "X13g: the clean-up left something\n");

        /* (h) the same on a package that is NOT provisioned: the file phase of the caller's removal counts the unreadable holder too, so the files,
         * the service and the rule stay */
        reset_world();
        delete_service_named(X_SVC);
        set_extras(TRUE, TRUE, FALSE);
        make_add_package(1, L"Orm5.DeployTest");
        rule_name(g_afull, 0, rn, _countof(rn));
        error = run_add(&g_env, APPXSVC_OP_ADD, g_sid, g_digest, sizeof(g_digest), g_admin_token, &g_target, &terr);
        op = next_guid();
        ok(error == ERROR_SUCCESS && reg_both(&g_env, &op, g_admin_token, SID2, g_afull, &g_target) == ERROR_SUCCESS, "X13h: add and register B: %lu\n", error);
        if (lock_user_key(SID2, TRUE))
        {
            op = next_guid();
            error = appx_op_uninstall(&g_env, &op, g_sid, g_afull, TRUE);
            ok(lock_user_key(SID2, FALSE), "X13h: the key's own descriptor was not put back\n");
            ok(error == ERROR_SUCCESS && record_exists(g_afull) && dir_exists(g_afull) && service_exists_named(X_SVC) && fw_rule_exists(rn),
               "X13h: an unreadable holder of an unprovisioned package was not counted: %lu, the files, the service or the rule went\n", error);
            ok(user_state(SID2, g_afull) == APPX_USER_REGISTERED && user_state(g_sid, g_afull) == APPX_USER_PENDING_UNREG, "X13h: states %lu %lu\n",
               user_state(g_sid, g_afull), user_state(SID2, g_afull));
        }
        else skip("X13h: the key of the second user cannot be locked\n");
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, SID2, g_afull, TRUE, &g_target);
        op = next_guid();
        rem_both(&g_env, &op, g_admin_token, g_sid, g_afull, TRUE, &g_target);
        ok(extras_gone(g_afull), "X13h: the clean-up left something\n");
    }

    g_more_n = 0;
    g_manifest[0] = 0;
    g_run_admin = FALSE;
    reset_world();
    delete_service_named(X_SVC);
    if (SUCCEEDED(hr)) CoUninitialize();
}

START_TEST(AppxExtrasLine)
{
    if (!setup())
    {
        skip("no test environment\n");
        cleanup();
        return;
    }
    test_extras_line();
    cleanup();
}

START_TEST(AppxUninstall)
{
    if (!setup())
    {
        skip("no test environment\n");
        cleanup();
        return;
    }
    test_uninstall();
    cleanup();
}

START_TEST(AppxAppListEntry)
{
    if (!setup())
    {
        skip("no test environment\n");
        cleanup();
        return;
    }
    test_app_list_entry();
    cleanup();
}

START_TEST(AppxDeploy)
{
    if (!setup())
    {
        skip("no test environment\n");
        cleanup();
        return;
    }
    test_records();
    test_register_remove();
    test_display_names();
    test_user_plants();
    test_two_users();
    test_protocol_guards();
    test_in_use_file();
    test_crashes();
    test_names();
    test_add();
    test_add_crashes();
    test_provision();
    test_provision_crashes();
    test_split();
    test_find();
    test_extras();
    test_service_runs();
    test_service_autostart();
    test_real_account();
    test_extras_crashes();
    test_quota();
    cleanup();
}
