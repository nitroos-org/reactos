/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a package makes on the machine beyond its files: its services and firewall rules; its startup tasks
 *              are recorded and never run (step 3c; reviewer note EARLY-R37-3C.md)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Everything here runs in the LocalSystem service on behalf of an elevated administrator's Stage or Add (the caller is
 * checked by appx_add_table, never here) and on data from an untrusted package, so:
 *  - a name that becomes a service name or a rule name is checked here once more (appxpkg_service_name_valid; the
 *    rule name is made by us from the package's full name and the position of the rule, never from the manifest);
 *  - a path is never a manifest string: it is the package root + the full name + a relative path that passed
 *    appxpkg_check_path again, ends in .exe, and is a regular file of the package (not a directory, not a reparse point);
 *  - a service is created Manual (Disabled when the manifest says disabled) with the declared account, the image path
 *    only, no arguments, nothing from the manifest's triggers or parameters;
 *  - what is going to be created is recorded in the package record BEFORE it is created, and removal deletes a service
 *    or a rule only if it is still the recorded one (same image path / same program); a service of that name that
 *    exists already makes the install fail and is never opened for change.
 */

#define COBJMACROS
#include <windows.h>
#include <winsvc.h>
#include <winerror.h>
#include <ole2.h>
#include <oleauto.h>
#include <netfw.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxpkg.h"

/* the classes and interfaces of the public firewall COM interface (INetFwPolicy2, INetFwRule) */
static const GUID fw_clsid_policy2 = { 0xE2B3C97F, 0x6AE1, 0x41AC, { 0x81, 0x7A, 0xF6, 0xF9, 0x21, 0x66, 0xD7, 0xDD } };
static const GUID fw_clsid_rule    = { 0x2C5BC43E, 0x3369, 0x4C33, { 0xAB, 0x0C, 0xBE, 0x94, 0x69, 0x67, 0x7A, 0xF4 } };
static const GUID fw_iid_policy2   = { 0x98325047, 0xC671, 0x4174, { 0x8D, 0x81, 0xDE, 0xFC, 0xD3, 0xF0, 0x31, 0x86 } };
static const GUID fw_iid_rule      = { 0xAF230D27, 0xBABA, 0x4E42, { 0xAC, 0xED, 0xF5, 0x24, 0xF2, 0x2C, 0xFC, 0xE2 } };

#define SERVICE_STOP_WAIT_MS    10000      /* a bounded wait, for the stop and again for the end of the deletion; the wiring's watchdog must cover appx_pkg_remove_files */
#define MAX_PATH_UNITS          520

/* ---- the record ---- */

/* "<root>\<full name>\<relative path>": the relative path passes the package path rule and names a .exe */
static BOOL package_path(const struct appx_env *env, const WCHAR *full_name, const WCHAR *relative, WCHAR *out, DWORD units)
{
    DWORD len = (DWORD)wcslen(relative);
    int n;

    if (!env->root || !len || len > 260 || appxpkg_check_path(relative, len)) return FALSE;
    if (len < 4 || _wcsicmp(relative + len - 4, L".exe")) return FALSE;
    n = _snwprintf(out, units, L"%ls\\%ls\\%ls", env->root, full_name, relative);
    if (n < 0 || (DWORD)n >= units) return FALSE;
    return TRUE;
}

/* one line of a list in LINE (UNITS units): FALSE when it does not fit. A line is never cut: the record must say what the manifest says */
static BOOL format_line(WCHAR *line, DWORD units, const WCHAR *format, ...)
{
    va_list args;
    int n;

    va_start(args, format);
    n = _vsnwprintf(line, units, format, args);
    va_end(args);
    if (n < 0 || (DWORD)n >= units) return FALSE;
    line[n] = 0;
    return TRUE;
}

static DWORD multi_append(WCHAR **buf, DWORD *used, DWORD *cap, const WCHAR *line)
{
    DWORD l = (DWORD)wcslen(line) + 1;

    if (*used + l + 1 > *cap)
    {
        DWORD ncap = (*cap + l + 1) * 2;
        WCHAR *n = *buf ? HeapReAlloc(GetProcessHeap(), 0, *buf, ncap * sizeof(WCHAR)) : HeapAlloc(GetProcessHeap(), 0, ncap * sizeof(WCHAR));

        if (!n) return ERROR_OUTOFMEMORY;
        *buf = n;
        *cap = ncap;
    }
    memcpy(*buf + *used, line, l * sizeof(WCHAR));
    *used += l;
    (*buf)[*used] = 0;
    return ERROR_SUCCESS;
}

static DWORD put_multi(HKEY key, const WCHAR *name, WCHAR *buf, DWORD used)
{
    if (!used) return ERROR_SUCCESS;
    return RegSetValueExW(key, name, 0, REG_MULTI_SZ, (const BYTE *)buf, (used + 1) * sizeof(WCHAR));
}

/* Names whose NT SERVICE\\<name> SID the system's own ACLs may grant (review D3, L2): generated from the services this tree
 * installs, the NT SERVICE names its code and .inf files use, and the names Windows images ship (gen-reserved-services.sh). */
static BOOL reserved_service_name(const WCHAR *name)
{
    static const WCHAR *const list[] =
    {
#include "reserved_services.h"
    };
    DWORD i;

    for (i = 0; i < _countof(list); i++)
        if (!_wcsicmp(name, list[i])) return TRUE;
    return FALSE;
}

/* a key below HKLM\SYSTEM\CurrentControlSet\Services of that name, whether or not the service manager lists it (review D3) */
static BOOL services_key_exists(const WCHAR *name)
{
    WCHAR path[200];
    HKEY k;

    if (_snwprintf(path, _countof(path), L"SYSTEM\\CurrentControlSet\\Services\\%ls", name) < 0) return TRUE;
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
    RegCloseKey(k);
    return TRUE;
}

/* what the package record says about the machine-wide parts: the three MULTI_SZ lists of PKG (NULL when empty) */
struct extras_lists
{
    WCHAR *services, *rules, *tasks;
    DWORD su, ru, tu;
};

static void free_lists(struct extras_lists *l)
{
    HeapFree(GetProcessHeap(), 0, l->services);
    HeapFree(GetProcessHeap(), 0, l->rules);
    HeapFree(GetProcessHeap(), 0, l->tasks);
    memset(l, 0, sizeof(*l));
}

static DWORD build_lists(const struct appx_env *env, const WCHAR *full_name, const struct appxrec_package *pkg, BOOL manifest_derived,
                         struct extras_lists *out)
{
    WCHAR *services = NULL, *rules = NULL, *tasks = NULL;
    DWORD su = 0, sc = 0, ru = 0, rc = 0, tu = 0, tc = 0, i, error = ERROR_SUCCESS, rule_n = 0;
    WCHAR path[MAX_PATH_UNITS], line[1400];

    memset(out, 0, sizeof(*out));

    for (i = 0; !error && i < pkg->extension_count; i++)
    {
        const struct appxrec_extension *e = &pkg->extensions[i];

        if (e->kind == APPXPKG_EXTENSION_SERVICE)
        {
            if (!e->name || !e->value || !appxpkg_service_name_valid(NULL, e->name, (DWORD)wcslen(e->name)) ||
                !package_path(env, full_name, e->value, path, _countof(path)) || reserved_service_name(e->name) ||
                ((e->flags & APPXPKG_SVC_LOCAL_SYSTEM) && !(pkg->capability_set & APPXPKG_CAP_LOCAL_SYSTEM_SERVICES)) ||
                ((e->flags & (APPXPKG_SVC_LOCAL_SERVICE | APPXPKG_SVC_NETWORK_SERVICE)) && !(pkg->capability_set & APPXPKG_CAP_PACKAGED_SERVICES)))
            { error = ERROR_INVALID_PARAMETER; break; }
            if (!format_line(line, _countof(line), L"%ls|%lx|\"%ls\"", e->name, e->flags, path)) { error = ERROR_INVALID_PARAMETER; break; }
            error = multi_append(&services, &su, &sc, line);
        }
        else if (e->kind == APPXPKG_EXTENSION_FIREWALL_RULE)
        {
            if (!e->name || !package_path(env, full_name, e->name, path, _countof(path))) { error = ERROR_INVALID_PARAMETER; break; }
            if (!format_line(line, _countof(line), L"NitroAppx %ls %lu|%lx|%lu|%lu|%lu|%lu|%ls", full_name, rule_n++, e->flags,
                             e->port_min, e->port_max, e->remote_min, e->remote_max, path))
            { error = ERROR_INVALID_PARAMETER; break; }
            error = multi_append(&rules, &ru, &rc, line);
        }
        else if (e->kind == APPXPKG_EXTENSION_STARTUP_TASK && e->name && manifest_derived)
        {
            /* a task whose line does not fit is refused like the other lines, not cut (the "|1" would be lost) */
            if (!format_line(line, _countof(line), L"%ls|%u", e->name, (e->flags & APPXPKG_EXT_ENABLED) ? 1 : 0)) { error = ERROR_INVALID_PARAMETER; break; }
            error = multi_append(&tasks, &tu, &tc, line);
        }
    }
    out->services = services; out->rules = rules; out->tasks = tasks;
    out->su = su; out->ru = ru; out->tu = tu;
    if (error) free_lists(out);
    return error;
}

DWORD appx_extras_record(const struct appx_env *env, HKEY key, const WCHAR *full_name, const struct appxrec_package *pkg,
                         BOOL manifest_derived)
{
    struct extras_lists l;
    DWORD error = build_lists(env, full_name, pkg, manifest_derived, &l);

    if (error) return error;
    error = put_multi(key, L"Services", l.services, l.su);
    if (!error) error = put_multi(key, L"FirewallRules", l.rules, l.ru);
    if (!error) error = put_multi(key, L"StartupTasks", l.tasks, l.tu);
    free_lists(&l);
    return error;
}

/* a MULTI_SZ value of the package key: a heap copy (NULL when there is none) */
static WCHAR *read_multi(const struct appx_env *env, const WCHAR *full_name, const WCHAR *value)
{
    WCHAR path[700];
    HKEY key;
    DWORD type, size = 0;
    WCHAR *buf = NULL;

    if (appx_store_path(env, L"Packages", full_name, NULL, path, _countof(path))) return NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return NULL;
    if (RegQueryValueExW(key, value, NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ && size >= 2 * sizeof(WCHAR) && size < 65536)
    {
        buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
        if (buf && (RegQueryValueExW(key, value, NULL, &type, (BYTE *)buf, &size) != ERROR_SUCCESS || type != REG_MULTI_SZ))
        {
            HeapFree(GetProcessHeap(), 0, buf);
            buf = NULL;
        }
    }
    RegCloseKey(key);
    return buf;
}

/* the same list of lines (NULL is the empty list) */
static BOOL multi_equal(const WCHAR *a, const WCHAR *b)
{
    static const WCHAR empty[2] = { 0, 0 };

    if (!a) a = empty;
    if (!b) b = empty;
    while (*a || *b)
    {
        if (wcscmp(a, b)) return FALSE;
        a += wcslen(a) + 1;
        b += wcslen(b) + 1;
    }
    return TRUE;
}

static DWORD set_multi(HKEY key, const WCHAR *name, WCHAR *buf, DWORD used)
{
    DWORD error = used ? put_multi(key, name, buf, used) : RegDeleteValueW(key, name);

    return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
}

BOOL appx_extras_present(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *a = read_multi(env, full_name, L"Services"), *b = read_multi(env, full_name, L"FirewallRules");
    BOOL present = a || b;

    HeapFree(GetProcessHeap(), 0, a);
    HeapFree(GetProcessHeap(), 0, b);
    return present;
}

/* ---- services ---- */

/* "name|flags|path" */
static BOOL split_service(WCHAR *line, WCHAR **name, DWORD *flags, WCHAR **path)
{
    WCHAR *p1 = wcschr(line, L'|'), *p2;
    WCHAR *end;

    if (!p1) return FALSE;
    *p1++ = 0;
    p2 = wcschr(p1, L'|');
    if (!p2) return FALSE;
    *p2++ = 0;
    *flags = wcstoul(p1, &end, 16);
    if (*end || !appxpkg_service_name_valid(NULL, line, (DWORD)wcslen(line))) return FALSE;
    *name = line;
    *path = p2;
    return TRUE;
}

/* a regular file of the package: not a directory, not a reparse point */
static BOOL regular_file(const WCHAR *quoted_path)
{
    WCHAR path[MAX_PATH_UNITS];
    DWORD attr, len = (DWORD)wcslen(quoted_path);

    if (len < 3 || quoted_path[0] != L'"' || quoted_path[len - 1] != L'"' || len - 1 >= _countof(path)) return FALSE;
    memcpy(path, quoted_path + 1, (len - 2) * sizeof(WCHAR));
    path[len - 2] = 0;
    attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

static DWORD service_exists(SC_HANDLE scm, const WCHAR *name)
{
    SC_HANDLE s;
    DWORD error;

    /* OWNER DECISION PENDING (W37-05, duplicate service name): on Windows 10 (measured 2026-12-12) installing a second package that
     * declares the name of an existing service COMPLETES and repoints that service's image path to the second package. Ours refuses
     * (a service takeover shape) until the owner answers. */
    if (reserved_service_name(name) || services_key_exists(name)) return ERROR_SERVICE_EXISTS;
    s = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
    if (s) { CloseServiceHandle(s); return ERROR_SERVICE_EXISTS; }
    error = GetLastError();
    return error == ERROR_SERVICE_DOES_NOT_EXIST ? ERROR_SUCCESS : error;
}

DWORD appx_extras_precheck(const struct appx_env *env, const struct appxrec_package *pkg)
{
    SC_HANDLE scm = NULL;
    DWORD i, error = ERROR_SUCCESS;

    (void)env;
    for (i = 0; !error && i < pkg->extension_count; i++)
    {
        const struct appxrec_extension *e = &pkg->extensions[i];

        if (e->kind != APPXPKG_EXTENSION_SERVICE) continue;
        if (!scm && !(scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT))) return GetLastError();
        error = service_exists(scm, e->name);
    }
    if (scm) CloseServiceHandle(scm);
    return error;
}

/* a service of that name whose image path is the recorded one */
static BOOL service_is_ours(SC_HANDLE scm, const WCHAR *name, const WCHAR *path)
{
    SC_HANDLE s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG);
    DWORD need = 0;
    QUERY_SERVICE_CONFIGW *cfg;
    BOOL ours = FALSE;

    if (!s) return FALSE;
    QueryServiceConfigW(s, NULL, 0, &need);
    cfg = need ? HeapAlloc(GetProcessHeap(), 0, need) : NULL;
    ours = cfg && QueryServiceConfigW(s, cfg, need, &need) && cfg->lpBinaryPathName && !_wcsicmp(cfg->lpBinaryPathName, path);
    HeapFree(GetProcessHeap(), 0, cfg);
    CloseServiceHandle(s);
    return ours;
}

/* MULTI (heap, freed here) lists the services to create. CONVERGE: one that exists and is the recorded one counts as made (a replay or a
 * rewrite of the record may find the work half done); a service of that name that is not ours is still ERROR_SERVICE_EXISTS. */
static DWORD install_services_in(const struct appx_env *env, WCHAR *multi, BOOL converge)
{
    WCHAR *p, *next;
    SC_HANDLE scm;
    DWORD error = ERROR_SUCCESS;

    if (!multi) return ERROR_SUCCESS;
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
    if (!scm) { error = GetLastError(); HeapFree(GetProcessHeap(), 0, multi); return error; }
    for (p = multi, next = p + wcslen(p) + 1; !error && *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, start;
        const WCHAR *account;
        SC_HANDLE s;

        if (!split_service(p, &name, &flags, &path)) { error = ERROR_INVALID_DATA; break; }
        if (!regular_file(path)) { error = ERROR_INVALID_DATA; break; }
        /* the manifest's StartupType (rows A3: the packaged service of the measured package is AUTO_START) */
        start = (flags & APPXPKG_SVC_START_DISABLED) ? SERVICE_DISABLED : (flags & APPXPKG_SVC_START_AUTO) ? SERVICE_AUTO_START : SERVICE_DEMAND_START;
        account = (flags & APPXPKG_SVC_LOCAL_SERVICE) ? L"NT AUTHORITY\\LocalService" :
                  (flags & APPXPKG_SVC_NETWORK_SERVICE) ? L"NT AUTHORITY\\NetworkService" : NULL;
        if (services_key_exists(name))                                              /* even if the manager does not list it */
        {
            if (converge && service_is_ours(scm, name, path)) continue;
            error = ERROR_SERVICE_EXISTS;
            break;
        }
        s = CreateServiceW(scm, name, name, SERVICE_QUERY_CONFIG | DELETE, SERVICE_WIN32_OWN_PROCESS, start, SERVICE_ERROR_NORMAL,
                           path, NULL, NULL, NULL, account, NULL);
        if (!s)
        {
            error = GetLastError();
            if (error == ERROR_DUPLICATE_SERVICE_NAME) error = ERROR_SERVICE_EXISTS;
            break;
        }
        CloseServiceHandle(s);
        error = appx_hook(env, "service-created");
    }
    CloseServiceHandle(scm);
    HeapFree(GetProcessHeap(), 0, multi);
    return error;
}

struct start_job
{
    WCHAR *multi;
    BOOL any;           /* every line is started (a service made again that ran before), not only the auto-start ones */
};

static DWORD WINAPI extras_start_thread(void *param)
{
    struct start_job *job = param;
    WCHAR *multi = job->multi, *p, *next;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);

    for (p = multi, next = p + wcslen(p) + 1; scm && *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, need = 0;
        QUERY_SERVICE_CONFIGW *cfg;
        SC_HANDLE s;
        BOOL ours;

        if (!split_service(p, &name, &flags, &path) || (!job->any && !(flags & APPXPKG_SVC_START_AUTO))) continue;
        if (!(s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG | SERVICE_START))) continue;
        QueryServiceConfigW(s, NULL, 0, &need);
        cfg = need ? HeapAlloc(GetProcessHeap(), 0, need) : NULL;
        ours = cfg && QueryServiceConfigW(s, cfg, need, &need) && cfg->lpBinaryPathName && !_wcsicmp(cfg->lpBinaryPathName, path) &&
               (job->any || cfg->dwStartType == SERVICE_AUTO_START);
        HeapFree(GetProcessHeap(), 0, cfg);
        if (ours) StartServiceW(s, 0, NULL);
        CloseServiceHandle(s);
    }
    if (scm) CloseServiceHandle(scm);
    HeapFree(GetProcessHeap(), 0, multi);
    HeapFree(GetProcessHeap(), 0, job);
    return 0;
}

/* MULTI (heap, taken over) on a thread of its own */
static void start_multi(WCHAR *multi, BOOL any)
{
    struct start_job *job = multi ? HeapAlloc(GetProcessHeap(), 0, sizeof(*job)) : NULL;
    HANDLE thread;

    if (!job) { HeapFree(GetProcessHeap(), 0, multi); return; }
    job->multi = multi;
    job->any = any;
    thread = CreateThread(NULL, 0, extras_start_thread, job, 0, NULL);
    if (thread) CloseHandle(thread);
    else { HeapFree(GetProcessHeap(), 0, multi); HeapFree(GetProcessHeap(), 0, job); }
}

/* After a registration (and after the operation's journal end): the services of the package that start automatically are started (rows
 * A3: the measured package's AUTO_START service goes STOPPED to RUNNING within a second of the registration, with the installer still
 * running, and nothing in the installer's log starts it). Only a service of our own record whose image path is the recorded one. The
 * start runs on a thread of its own: a service that hangs in its start never holds the operation or the queue; a failure to start is
 * not a failure of the deployment (the service manager starts it at the next boot anyway). */
void appx_extras_start(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi;

    if (!appx_valid_name(full_name) || !(multi = read_multi(env, full_name, L"Services"))) return;
    start_multi(multi, FALSE);
}

/* MULTI (a heap buffer, freed here; NULL is nothing) lists the services to stop and delete */
static DWORD remove_services_in(const struct appx_env *env, WCHAR *multi)
{
    WCHAR *p, *next;
    SC_HANDLE scm;

    (void)env;
    DWORD result = ERROR_SUCCESS;

    if (!multi) return ERROR_SUCCESS;
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) { result = GetLastError(); HeapFree(GetProcessHeap(), 0, multi); return result; }
    for (p = multi, next = p + wcslen(p) + 1; *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, need = 0, waited;
        SC_HANDLE s;
        QUERY_SERVICE_CONFIGW *cfg;
        SERVICE_STATUS st;
        BOOL ours, leaving = FALSE;

        if (!split_service(p, &name, &flags, &path)) continue;
        s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG | SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
        if (!s)
        {
            DWORD e = GetLastError();

            if (e != ERROR_SERVICE_DOES_NOT_EXIST && e != ERROR_ACCESS_DENIED) result = e;
            continue;
        }
        QueryServiceConfigW(s, NULL, 0, &need);
        cfg = need ? HeapAlloc(GetProcessHeap(), 0, need) : NULL;
        ours = cfg && QueryServiceConfigW(s, cfg, need, &need) && cfg->lpBinaryPathName && !_wcsicmp(cfg->lpBinaryPathName, path);
        HeapFree(GetProcessHeap(), 0, cfg);
        if (ours)
        {
            /* the identity is the image path; only then is it ours to stop and delete */
            if (ControlService(s, SERVICE_CONTROL_STOP, &st))
            {
                for (waited = 0; waited < SERVICE_STOP_WAIT_MS; waited += 250)
                {
                    if (!QueryServiceStatus(s, &st) || st.dwCurrentState == SERVICE_STOPPED) break;
                    Sleep(250);
                }
            }
            leaving = QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_STOPPED && st.dwWin32ExitCode != ERROR_SERVICE_NEVER_STARTED;
            if (!DeleteService(s))
            {
                DWORD e = GetLastError();

                if (e != ERROR_SERVICE_MARKED_FOR_DELETE) { result = e; leaving = FALSE; }
            }
        }
        CloseServiceHandle(s);
        /* The service manager may still hold a service that it already shows as stopped; until it lets go, the service is only marked and
         * still there under its name. Who makes the services again must not take that one for made. A service in its first start is shown
         * as stopped too, with the exit code of one that never ran: it is not waited for, its start can take long, and nothing here holds
         * the next operation for it. */
        for (waited = 0; leaving && services_key_exists(name) && waited < SERVICE_STOP_WAIT_MS; waited += 50) Sleep(50);
    }
    CloseServiceHandle(scm);
    HeapFree(GetProcessHeap(), 0, multi);
    return result;
}

static DWORD remove_services(const struct appx_env *env, const WCHAR *full_name)
{
    return remove_services_in(env, read_multi(env, full_name, L"Services"));
}

/* ---- firewall rules (INetFwPolicy2) ---- */

struct fw
{
    BOOL com_init;
    INetFwPolicy2 *policy;
    INetFwRules *rules;
};

static void fw_close(struct fw *f)
{
    if (f->rules) INetFwRules_Release(f->rules);
    if (f->policy) INetFwPolicy2_Release(f->policy);
    if (f->com_init) CoUninitialize();
    memset(f, 0, sizeof(*f));
}

static DWORD fw_open(struct fw *f)
{
    HRESULT hr;

    memset(f, 0, sizeof(*f));
    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) f->com_init = TRUE;
    else if (hr != RPC_E_CHANGED_MODE) return ERROR_GEN_FAILURE;
    hr = CoCreateInstance(&fw_clsid_policy2, NULL, CLSCTX_INPROC_SERVER, &fw_iid_policy2, (void **)&f->policy);
    if (SUCCEEDED(hr)) hr = INetFwPolicy2_get_Rules(f->policy, &f->rules);
    if (FAILED(hr)) { fw_close(f); return ERROR_GEN_FAILURE; }
    return ERROR_SUCCESS;
}

/* "name|flags|pmin|pmax|rmin|rmax|path"; a record made before the remote ports were kept has "name|flags|pmin|pmax|path" (remote 0-65535) */
static BOOL split_rule(WCHAR *line, WCHAR **name, DWORD *flags, DWORD *pmin, DWORD *pmax, DWORD *rmin, DWORD *rmax, WCHAR **path)
{
    WCHAR *p[4], *end, *rest, *bar;
    DWORD i;

    p[0] = line;
    for (i = 0; i < 4; i++)
    {
        bar = wcschr(p[i], L'|');

        if (!bar) return FALSE;
        *bar = 0;
        if (i < 3) p[i + 1] = bar + 1;
        else rest = bar + 1;
    }
    *name = line;
    *flags = wcstoul(p[1], &end, 16);
    if (*end) return FALSE;
    *pmin = wcstoul(p[2], &end, 10);
    if (*end) return FALSE;
    *pmax = wcstoul(p[3], &end, 10);
    if (*end || *pmin > 65535 || *pmax > 65535 || *pmin > *pmax) return FALSE;
    *rmin = 0;
    *rmax = 65535;
    *path = rest;
    /* two numbers and a bar each, then the path (a path never starts with digits and a bar) */
    {
        WCHAR *n1 = rest, *e1, *e2;
        DWORD v1 = wcstoul(n1, &e1, 10), v2;

        if (e1 != n1 && *e1 == L'|')
        {
            WCHAR *n2 = e1 + 1;

            v2 = wcstoul(n2, &e2, 10);
            if (e2 != n2 && *e2 == L'|')
            {
                if (v1 > 65535 || v2 > 65535 || v1 > v2) return FALSE;
                *e1 = 0;
                *e2 = 0;
                *rmin = v1;
                *rmax = v2;
                *path = e2 + 1;
            }
        }
    }
    return wcsncmp(*name, L"NitroAppx ", 10) == 0;
}

static void port_range(WCHAR *out, DWORD units, DWORD min, DWORD max)
{
    if (min == max) _snwprintf(out, units, L"%lu", min);
    else _snwprintf(out, units, L"%lu-%lu", min, max);
    out[units - 1] = 0;
}

static BOOL ports_are(BSTR got, const WCHAR *want)
{
    if (!wcscmp(want, L"*")) return !got || !got[0] || !wcscmp(got, L"*");
    return got && !wcscmp(got, want);
}

/* CONVERGE: a rule of that name for the same program with the same ports counts as made, with other ports it is removed and made again,
 * for another program it is not ours (ERROR_ALREADY_EXISTS) */
static DWORD fw_add(struct fw *f, const WCHAR *name, DWORD flags, DWORD pmin, DWORD pmax, DWORD rmin, DWORD rmax, const WCHAR *path, BOOL converge)
{
    INetFwRule *rule = NULL;
    HRESULT hr;
    BSTR b;
    LONG profiles = 0;
    WCHAR ports[24];

    /* a rule of that name that exists is never re-pointed (review D7) */
    b = SysAllocString(name);
    hr = INetFwRules_Item(f->rules, b, &rule);
    SysFreeString(b);
    if (SUCCEEDED(hr) && rule)
    {
        BSTR app = NULL, lp = NULL, rp = NULL;
        BOOL ours, same = FALSE;
        WCHAR want_l[24], want_r[24];

        if (!converge) { INetFwRule_Release(rule); return ERROR_ALREADY_EXISTS; }
        ours = SUCCEEDED(INetFwRule_get_ApplicationName(rule, &app)) && app && !_wcsicmp(app, path);
        if (ours)
        {
            if (pmin == 0 && pmax == 65535) wcscpy(want_l, L"*"); else port_range(want_l, _countof(want_l), pmin, pmax);
            if (rmin == 0 && rmax == 65535) wcscpy(want_r, L"*"); else port_range(want_r, _countof(want_r), rmin, rmax);
            INetFwRule_get_LocalPorts(rule, &lp);
            INetFwRule_get_RemotePorts(rule, &rp);
            same = ports_are(lp, want_l) && ports_are(rp, want_r);
        }
        SysFreeString(app); SysFreeString(lp); SysFreeString(rp);
        INetFwRule_Release(rule);
        if (!ours) return ERROR_ALREADY_EXISTS;
        if (same) return ERROR_SUCCESS;
        b = SysAllocString(name);
        hr = INetFwRules_Remove(f->rules, b);
        SysFreeString(b);
        if (FAILED(hr)) return ERROR_GEN_FAILURE;
    }
    rule = NULL;
    hr = CoCreateInstance(&fw_clsid_rule, NULL, CLSCTX_INPROC_SERVER, &fw_iid_rule, (void **)&rule);
    if (FAILED(hr)) return ERROR_GEN_FAILURE;
    b = SysAllocString(name); hr = INetFwRule_put_Name(rule, b); SysFreeString(b);
    if (SUCCEEDED(hr)) { b = SysAllocString(path); hr = INetFwRule_put_ApplicationName(rule, b); SysFreeString(b); }
    if (SUCCEEDED(hr)) hr = INetFwRule_put_Direction(rule, (flags & APPXPKG_FW_IN) ? NET_FW_RULE_DIR_IN : NET_FW_RULE_DIR_OUT);
    if (SUCCEEDED(hr)) hr = INetFwRule_put_Protocol(rule, (flags & APPXPKG_FW_UDP) ? 17 : 6);
    if (flags & APPXPKG_FW_DOMAIN) profiles |= NET_FW_PROFILE2_DOMAIN;
    if (flags & APPXPKG_FW_PRIVATE) profiles |= NET_FW_PROFILE2_PRIVATE;
    if (flags & APPXPKG_FW_PUBLIC) profiles |= NET_FW_PROFILE2_PUBLIC;
    if (SUCCEEDED(hr)) hr = INetFwRule_put_Profiles(rule, profiles);
    if (SUCCEEDED(hr)) hr = INetFwRule_put_Action(rule, NET_FW_ACTION_ALLOW);
    if (SUCCEEDED(hr) && (pmin != 0 || pmax != 65535))
    {
        port_range(ports, _countof(ports), pmin, pmax);
        b = SysAllocString(ports); hr = INetFwRule_put_LocalPorts(rule, b); SysFreeString(b);
    }
    /* the remote ports as declared ("*", the default of a rule, only for all of them) */
    if (SUCCEEDED(hr) && (rmin != 0 || rmax != 65535))
    {
        port_range(ports, _countof(ports), rmin, rmax);
        b = SysAllocString(ports); hr = INetFwRule_put_RemotePorts(rule, b); SysFreeString(b);
    }
    /* the content is pinned (review D8): no edge traversal, any remote address, all interface types, no group */
    if (SUCCEEDED(hr)) hr = INetFwRule_put_EdgeTraversal(rule, VARIANT_FALSE);
    if (SUCCEEDED(hr)) { b = SysAllocString(L"*"); hr = INetFwRule_put_RemoteAddresses(rule, b); SysFreeString(b); }
    if (SUCCEEDED(hr)) { b = SysAllocString(L"All"); hr = INetFwRule_put_InterfaceTypes(rule, b); SysFreeString(b); }
    if (SUCCEEDED(hr)) { b = SysAllocString(L""); hr = INetFwRule_put_Grouping(rule, b); SysFreeString(b); }
    if (SUCCEEDED(hr)) hr = INetFwRule_put_Enabled(rule, VARIANT_TRUE);
    if (SUCCEEDED(hr)) hr = INetFwRules_Add(f->rules, rule);
    INetFwRule_Release(rule);
    return SUCCEEDED(hr) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
}

/* MULTI (heap, freed here) lists the rules to make; CONVERGE as for fw_add */
static DWORD install_rules_in(const struct appx_env *env, WCHAR *multi, BOOL converge)
{
    WCHAR *p, *next;
    struct fw f;
    DWORD error = ERROR_SUCCESS;

    if (!multi) return ERROR_SUCCESS;
    error = fw_open(&f);
    for (p = multi, next = p + wcslen(p) + 1; !error && *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, pmin, pmax, rmin, rmax;

        if (!split_rule(p, &name, &flags, &pmin, &pmax, &rmin, &rmax, &path)) { error = ERROR_INVALID_DATA; break; }
        error = fw_add(&f, name, flags, pmin, pmax, rmin, rmax, path, converge);
        if (!error) error = appx_hook(env, "rule-added");
    }
    fw_close(&f);
    HeapFree(GetProcessHeap(), 0, multi);
    return error;
}

/* MULTI (a heap buffer, freed here; NULL is nothing) lists the rules to remove */
static DWORD remove_rules_in(const struct appx_env *env, WCHAR *multi)
{
    WCHAR *p, *next;
    struct fw f;
    DWORD result;

    (void)env;
    if (!multi) return ERROR_SUCCESS;
    result = fw_open(&f);
    if (result) { HeapFree(GetProcessHeap(), 0, multi); return result; }
    for (p = multi, next = p + wcslen(p) + 1; *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, pmin, pmax, rmin, rmax;
        INetFwRule *rule = NULL;
        BSTR b, app = NULL;
        HRESULT hr;

        if (!split_rule(p, &name, &flags, &pmin, &pmax, &rmin, &rmax, &path)) continue;
        b = SysAllocString(name);
        hr = INetFwRules_Item(f.rules, b, &rule);
        if (SUCCEEDED(hr) && rule)
        {
            /* the identity is the program: a rule of that name for another program is not ours */
            if (SUCCEEDED(INetFwRule_get_ApplicationName(rule, &app)) && app && !_wcsicmp(app, path))
            {
                hr = INetFwRules_Remove(f.rules, b);
                if (FAILED(hr)) result = ERROR_GEN_FAILURE;
            }
            SysFreeString(app);
            INetFwRule_Release(rule);
        }
        SysFreeString(b);
    }
    fw_close(&f);
    HeapFree(GetProcessHeap(), 0, multi);
    return result;
}

static DWORD remove_rules(const struct appx_env *env, const WCHAR *full_name)
{
    return remove_rules_in(env, read_multi(env, full_name, L"FirewallRules"));
}

static DWORD install_services(const struct appx_env *env, const WCHAR *full_name)
{
    return install_services_in(env, read_multi(env, full_name, L"Services"), FALSE);
}

static DWORD install_rules(const struct appx_env *env, const WCHAR *full_name)
{
    return install_rules_in(env, read_multi(env, full_name, L"FirewallRules"), FALSE);
}

/* ---- the entry points ---- */

DWORD appx_extras_install(const struct appx_env *env, const WCHAR *full_name)
{
    DWORD error;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = install_services(env, full_name);
    if (!error) error = install_rules(env, full_name);
    return error;
}

/* Rules first, then services (the order of the note); both are tried, the first error is returned. A thing that is gone or
 * that is not the recorded one is left alone and is not an error. */
DWORD appx_extras_remove(const struct appx_env *env, const WCHAR *full_name)
{
    DWORD e1, e2;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    e1 = remove_rules(env, full_name);
    e2 = remove_services(env, full_name);
    return e1 ? e1 : e2;
}

static DWORD multi_units(const WCHAR *m)
{
    DWORD n = 0;

    if (!m) return 0;
    while (*m) { DWORD l = (DWORD)wcslen(m) + 1; n += l; m += l; }
    return n;
}

static WCHAR *multi_dup(const WCHAR *m)
{
    DWORD n = multi_units(m);
    WCHAR *d;

    if (!n) return NULL;
    d = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (d) { memcpy(d, m, n * sizeof(WCHAR)); d[n] = 0; }
    return d;
}

/* a rule line in the newer format ("name|flags|pmin|pmax|rmin|rmax|path"): an older line has no remote ports, which is all of them */
static void canon_rule(const WCHAR *line, WCHAR *out, DWORD units)
{
    WCHAR tmp[1500], *name, *path;
    DWORD flags, pmin, pmax, rmin, rmax;

    wcsncpy(tmp, line, _countof(tmp) - 1);
    tmp[_countof(tmp) - 1] = 0;
    if (split_rule(tmp, &name, &flags, &pmin, &pmax, &rmin, &rmax, &path))
        _snwprintf(out, units, L"%ls|%lx|%lu|%lu|%lu|%lu|%ls", name, flags, pmin, pmax, rmin, rmax, path);
    else
        wcsncpy(out, line, units - 1);
    out[units - 1] = 0;
}

static BOOL same_line(const WCHAR *a, const WCHAR *b, BOOL rules)
{
    WCHAR ca[1500], cb[1500];

    if (!rules) return !wcscmp(a, b);
    canon_rule(a, ca, _countof(ca));
    canon_rule(b, cb, _countof(cb));
    return !wcscmp(ca, cb);
}

/* the lines of A that are no line of B (heap multi; NULL when there are none) */
static WCHAR *multi_minus(const WCHAR *a, const WCHAR *b, BOOL rules)
{
    WCHAR *out = NULL;
    DWORD used = 0, cap = 0;

    for (; a && *a; a += wcslen(a) + 1)
    {
        const WCHAR *q;
        BOOL found = FALSE;

        for (q = b; q && *q; q += wcslen(q) + 1)
            if (same_line(a, q, rules)) { found = TRUE; break; }
        if (!found && multi_append(&out, &used, &cap, a)) break;
    }
    return out;
}

static BOOL name_listed(const WCHAR *names, const WCHAR *name)
{
    for (; names && *names; names += wcslen(names) + 1)
        if (!wcscmp(names, name)) return TRUE;
    return FALSE;
}

/* the names of the services in LINES that are not stopped */
static WCHAR *names_running(const WCHAR *lines)
{
    WCHAR *out = NULL;
    DWORD used = 0, cap = 0;
    SC_HANDLE scm;

    if (!lines || !*lines || !(scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT))) return NULL;
    for (; *lines; lines += wcslen(lines) + 1)
    {
        WCHAR tmp[1500], *name, *path;
        DWORD flags;
        SC_HANDLE s;
        SERVICE_STATUS st;

        wcsncpy(tmp, lines, _countof(tmp) - 1);
        tmp[_countof(tmp) - 1] = 0;
        if (!split_service(tmp, &name, &flags, &path)) continue;
        s = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
        if (!s) continue;
        if (QueryServiceStatus(s, &st) && st.dwCurrentState != SERVICE_STOPPED) multi_append(&out, &used, &cap, name);
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return out;
}

/* the lines of SERVICES that were running before, or start by themselves */
static WCHAR *services_to_start(const WCHAR *services, const WCHAR *running)
{
    WCHAR *out = NULL;
    DWORD used = 0, cap = 0;

    for (; services && *services; services += wcslen(services) + 1)
    {
        WCHAR tmp[1500], *name, *path;
        DWORD flags;

        wcsncpy(tmp, services, _countof(tmp) - 1);
        tmp[_countof(tmp) - 1] = 0;
        if (!split_service(tmp, &name, &flags, &path)) continue;
        if ((flags & APPXPKG_SVC_START_AUTO) || name_listed(running, name))
            if (multi_append(&out, &used, &cap, services)) break;
    }
    return out;
}

/* The names of the services that were running when a reconcile took them away (they are made again stopped). They are kept in the record until
 * the machine is made what the record says: the replay of a cut, or a re-add after a failure, starts them again. */
static DWORD set_ran(const struct appx_env *env, const WCHAR *full_name, WCHAR *names)
{
    WCHAR path[700];
    HKEY key;
    DWORD error = appx_store_path(env, L"Packages", full_name, NULL, path, _countof(path));

    if (!error) error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &key);
    if (error) return error;
    error = set_multi(key, L"RanBeforeReconcile", names, multi_units(names));
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

static void start_ran(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *ran = read_multi(env, full_name, L"RanBeforeReconcile"), *services, *start;

    if (!ran) return;
    services = read_multi(env, full_name, L"Services");
    start = services_to_start(services, ran);
    start_multi(start, TRUE);
    set_ran(env, full_name, NULL);
    HeapFree(GetProcessHeap(), 0, services);
    HeapFree(GetProcessHeap(), 0, ran);
}

static DWORD put_record(const struct appx_env *env, const WCHAR *full_name, WCHAR *s, WCHAR *r, WCHAR *t)
{
    WCHAR path[700];
    HKEY key;
    DWORD error = appx_store_path(env, L"Packages", full_name, NULL, path, _countof(path));

    if (!error) error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &key);
    if (error) return error;
    error = set_multi(key, L"Services", s, multi_units(s));
    if (!error) error = set_multi(key, L"FirewallRules", r, multi_units(r));
    if (!error) error = set_multi(key, L"StartupTasks", t, multi_units(t));
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

/* The machine is brought to what the record says: a service or rule that is there and is the recorded one counts as made, a rule with other
 * ports is made again, a missing one is made. Safe to repeat (the replay of a journal entry that was cut inside a reconcile). */
DWORD appx_extras_converge(const struct appx_env *env, const WCHAR *full_name)
{
    DWORD error;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = install_services_in(env, read_multi(env, full_name, L"Services"), TRUE);
    if (!error) error = install_rules_in(env, read_multi(env, full_name, L"FirewallRules"), TRUE);
    /* made: the services that ran before a reconcile took them away run again */
    if (!error) start_ran(env, full_name);
    return error;
}

DWORD appx_extras_reconcile(const struct appx_env *env, const WCHAR *full_name, const struct appxrec_package *derived, BOOL administrator,
                            const GUID *op)
{
    struct extras_lists l;
    WCHAR *so, *ro, *to, *rem_s, *rem_r, *add_s, *add_r, *running = NULL, *start;
    DWORD error;
    BOOL machine, record;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = build_lists(env, full_name, derived, TRUE, &l);
    if (error) return error;
    so = read_multi(env, full_name, L"Services");
    ro = read_multi(env, full_name, L"FirewallRules");
    to = read_multi(env, full_name, L"StartupTasks");
    rem_s = multi_minus(so, l.services, FALSE);
    add_s = multi_minus(l.services, so, FALSE);
    rem_r = multi_minus(ro, l.rules, TRUE);
    add_r = multi_minus(l.rules, ro, TRUE);
    machine = rem_s || add_s || rem_r || add_r;
    record = machine || !multi_equal(so, l.services) || !multi_equal(ro, l.rules) || !multi_equal(to, l.tasks);
    error = ERROR_SUCCESS;

    if (!record)
    {
        /* nothing differs: but an earlier reconcile may have been cut or failed after it wrote the record (the replay's converge failed, the
         * journal entry is gone): the machine is made what the record says, as far as it is not already */
        if (administrator) error = appx_extras_converge(env, full_name);
        goto done;
    }
    if (!machine)
    {
        /* only the text of the record differs (an older format, the tasks): nothing on the machine changes */
        error = put_record(env, full_name, l.services, l.rules, l.tasks);
        if (!error && administrator) error = appx_extras_converge(env, full_name);
        goto done;
    }
    /* what the record has and the signed manifest does not declare goes: a machine-wide change that an administrator's add makes, never a
     * standard user's (checked before anything is touched) */
    if ((rem_s || rem_r) && !administrator) { error = APPX_E_ELEVATION_REQUIRED; goto done; }

    /* The journal entry is marked first: a cut anywhere below is finished by the replay, which makes the machine what the record says. The
     * record is rewritten only after what it made goes, and only what differs is touched (a service that is unchanged is not stopped). */
    if (op) error = appx_journal_step(env->store, op, APPX_JSTEP_RECONCILE);
    if (!error) error = appx_hook(env, "extras-reconcile-begun");
    if (error) goto done;
    running = names_running(rem_s);
    if (running && (error = set_ran(env, full_name, running)) != ERROR_SUCCESS) goto done;
    error = remove_rules_in(env, multi_dup(rem_r));
    if (!error) error = remove_services_in(env, multi_dup(rem_s));
    if (!error) error = appx_hook(env, "extras-reconcile-removed");
    if (!error) error = put_record(env, full_name, l.services, l.rules, l.tasks);
    if (!error) error = appx_hook(env, "extras-reconciled");
    if (!error) error = appx_extras_converge(env, full_name);
    if (error == ERROR_PROCESS_ABORTED) goto done;              /* a cut (a test's): the replay finishes it */
    if (error)
    {
        /* a failure: what this made goes, the old record is written back and made again as far as it can be (a rule name taken in
         * the meantime by someone else stays theirs); the add fails */
        remove_rules_in(env, multi_dup(add_r));
        remove_services_in(env, multi_dup(add_s));
        put_record(env, full_name, so, ro, to);
        appx_extras_converge(env, full_name);
        goto done;
    }
    /* a service made again that ran before or starts by itself is started again */
    start = services_to_start(add_s, running);
    start_multi(start, TRUE);

done:
    free_lists(&l);
    HeapFree(GetProcessHeap(), 0, so);
    HeapFree(GetProcessHeap(), 0, ro);
    HeapFree(GetProcessHeap(), 0, to);
    HeapFree(GetProcessHeap(), 0, rem_s);
    HeapFree(GetProcessHeap(), 0, rem_r);
    HeapFree(GetProcessHeap(), 0, add_s);
    HeapFree(GetProcessHeap(), 0, add_r);
    HeapFree(GetProcessHeap(), 0, running);
    return error;
}
