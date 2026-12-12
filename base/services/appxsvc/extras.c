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

#define SERVICE_STOP_WAIT_MS    10000      /* a bounded wait; the wiring's watchdog must cover appx_pkg_remove_files */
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

DWORD appx_extras_record(const struct appx_env *env, HKEY key, const WCHAR *full_name, const struct appxrec_package *pkg)
{
    WCHAR *services = NULL, *rules = NULL, *tasks = NULL;
    DWORD su = 0, sc = 0, ru = 0, rc = 0, tu = 0, tc = 0, i, error = ERROR_SUCCESS, rule_n = 0;
    WCHAR path[MAX_PATH_UNITS], line[1400];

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
            _snwprintf(line, _countof(line), L"%ls|%lx|\"%ls\"", e->name, e->flags, path);
            line[_countof(line) - 1] = 0;
            error = multi_append(&services, &su, &sc, line);
        }
        else if (e->kind == APPXPKG_EXTENSION_FIREWALL_RULE)
        {
            if (!e->name || !package_path(env, full_name, e->name, path, _countof(path))) { error = ERROR_INVALID_PARAMETER; break; }
            _snwprintf(line, _countof(line), L"NitroAppx %ls %lu|%lx|%lu|%lu|%ls", full_name, rule_n++, e->flags,
                       (DWORD)e->port_min, (DWORD)e->port_max, path);
            line[_countof(line) - 1] = 0;
            error = multi_append(&rules, &ru, &rc, line);
        }
        else if (e->kind == APPXPKG_EXTENSION_STARTUP_TASK && e->name)
        {
            _snwprintf(line, _countof(line), L"%ls|%u", e->name, (e->flags & APPXPKG_EXT_ENABLED) ? 1 : 0);
            line[_countof(line) - 1] = 0;
            error = multi_append(&tasks, &tu, &tc, line);
        }
    }
    if (!error) error = put_multi(key, L"Services", services, su);
    if (!error) error = put_multi(key, L"FirewallRules", rules, ru);
    if (!error) error = put_multi(key, L"StartupTasks", tasks, tu);
    HeapFree(GetProcessHeap(), 0, services);
    HeapFree(GetProcessHeap(), 0, rules);
    HeapFree(GetProcessHeap(), 0, tasks);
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

static DWORD install_services(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi = read_multi(env, full_name, L"Services"), *p, *next;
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
        if (services_key_exists(name)) { error = ERROR_SERVICE_EXISTS; break; }      /* even if the manager does not list it */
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

static DWORD WINAPI extras_start_thread(void *param)
{
    WCHAR *multi = param, *p, *next;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);

    for (p = multi, next = p + wcslen(p) + 1; scm && *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, need = 0;
        QUERY_SERVICE_CONFIGW *cfg;
        SC_HANDLE s;
        BOOL ours;

        if (!split_service(p, &name, &flags, &path) || !(flags & APPXPKG_SVC_START_AUTO)) continue;
        if (!(s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG | SERVICE_START))) continue;
        QueryServiceConfigW(s, NULL, 0, &need);
        cfg = need ? HeapAlloc(GetProcessHeap(), 0, need) : NULL;
        ours = cfg && QueryServiceConfigW(s, cfg, need, &need) && cfg->lpBinaryPathName && !_wcsicmp(cfg->lpBinaryPathName, path) &&
               cfg->dwStartType == SERVICE_AUTO_START;
        HeapFree(GetProcessHeap(), 0, cfg);
        if (ours) StartServiceW(s, 0, NULL);
        CloseServiceHandle(s);
    }
    if (scm) CloseServiceHandle(scm);
    HeapFree(GetProcessHeap(), 0, multi);
    return 0;
}

/* After a registration (and after the operation's journal end): the services of the package that start automatically are started (rows
 * A3: the measured package's AUTO_START service goes STOPPED to RUNNING within a second of the registration, with the installer still
 * running, and nothing in the installer's log starts it). Only a service of our own record whose image path is the recorded one. The
 * start runs on a thread of its own: a service that hangs in its start never holds the operation or the queue; a failure to start is
 * not a failure of the deployment (the service manager starts it at the next boot anyway). */
void appx_extras_start(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi;
    HANDLE thread;

    if (!appx_valid_name(full_name) || !(multi = read_multi(env, full_name, L"Services"))) return;
    thread = CreateThread(NULL, 0, extras_start_thread, multi, 0, NULL);
    if (thread) CloseHandle(thread);
    else HeapFree(GetProcessHeap(), 0, multi);
}

static DWORD remove_services(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi = read_multi(env, full_name, L"Services"), *p, *next;
    SC_HANDLE scm;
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
        BOOL ours;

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
            if (!DeleteService(s))
            {
                DWORD e = GetLastError();

                if (e != ERROR_SERVICE_MARKED_FOR_DELETE) result = e;
            }
        }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    HeapFree(GetProcessHeap(), 0, multi);
    return result;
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

/* "name|flags|pmin|pmax|path" */
static BOOL split_rule(WCHAR *line, WCHAR **name, DWORD *flags, DWORD *pmin, DWORD *pmax, WCHAR **path)
{
    WCHAR *p[4], *end;
    DWORD i;

    p[0] = line;
    for (i = 0; i < 4; i++)
    {
        WCHAR *bar = wcschr(p[i], L'|');

        if (!bar) return FALSE;
        *bar = 0;
        if (i < 3) p[i + 1] = bar + 1;
        else *path = bar + 1;
    }
    *name = line;
    *flags = wcstoul(p[1], &end, 16);
    if (*end) return FALSE;
    *pmin = wcstoul(p[2], &end, 10);
    if (*end) return FALSE;
    *pmax = wcstoul(p[3], &end, 10);
    if (*end || *pmin > 65535 || *pmax > 65535 || *pmin > *pmax) return FALSE;
    return wcsncmp(*name, L"NitroAppx ", 10) == 0;
}

static DWORD fw_add(struct fw *f, const WCHAR *name, DWORD flags, DWORD pmin, DWORD pmax, const WCHAR *path)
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
    if (SUCCEEDED(hr) && rule) { INetFwRule_Release(rule); return ERROR_ALREADY_EXISTS; }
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
        if (pmin == pmax) _snwprintf(ports, _countof(ports), L"%lu", pmin);
        else _snwprintf(ports, _countof(ports), L"%lu-%lu", pmin, pmax);
        ports[_countof(ports) - 1] = 0;
        b = SysAllocString(ports); hr = INetFwRule_put_LocalPorts(rule, b); SysFreeString(b);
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

static DWORD install_rules(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi = read_multi(env, full_name, L"FirewallRules"), *p, *next;
    struct fw f;
    DWORD error = ERROR_SUCCESS;

    if (!multi) return ERROR_SUCCESS;
    error = fw_open(&f);
    for (p = multi, next = p + wcslen(p) + 1; !error && *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, pmin, pmax;

        if (!split_rule(p, &name, &flags, &pmin, &pmax, &path)) { error = ERROR_INVALID_DATA; break; }
        error = fw_add(&f, name, flags, pmin, pmax, path);
        if (!error) error = appx_hook(env, "rule-added");
    }
    fw_close(&f);
    HeapFree(GetProcessHeap(), 0, multi);
    return error;
}

static DWORD remove_rules(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR *multi = read_multi(env, full_name, L"FirewallRules"), *p, *next;
    struct fw f;
    DWORD result;

    if (!multi) return ERROR_SUCCESS;
    result = fw_open(&f);
    if (result) { HeapFree(GetProcessHeap(), 0, multi); return result; }
    for (p = multi, next = p + wcslen(p) + 1; *p; p = next, next = p + wcslen(p) + 1)
    {
        WCHAR *name, *path;
        DWORD flags, pmin, pmax;
        INetFwRule *rule = NULL;
        BSTR b, app = NULL;
        HRESULT hr;

        if (!split_rule(p, &name, &flags, &pmin, &pmax, &path)) continue;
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

/* ---- the signed manifest says so (review D1) ---- */

static BOOL contains(const BYTE *hay, DWORD hay_len, const char *needle)
{
    DWORD n = (DWORD)strlen(needle), i;

    if (!n || hay_len < n) return FALSE;
    for (i = 0; i + n <= hay_len; i++)
        if (!memcmp(hay + i, needle, n)) return TRUE;
    return FALSE;
}

static BOOL contains_w(const BYTE *hay, DWORD hay_len, const WCHAR *text)
{
    char a[600];
    DWORD i, n = (DWORD)wcslen(text);

    if (!n || n >= sizeof(a)) return FALSE;
    for (i = 0; i < n; i++)
    {
        if (text[i] > 0x7f) return FALSE;
        a[i] = (char)text[i];
    }
    a[n] = 0;
    return contains(hay, hay_len, a);
}

/* The worker's word decides what runs as SYSTEM, so the service does not take that a package declares a service or rules from
 * the worker alone: it reads the AppxManifest.xml it wrote (up to 1 MB) and needs the categories (windows.service,
 * windows.firewallRules) and every service name, Executable and rule program to be in its bytes. This only means something once
 * the caller has verified that those bytes are the signed ones (the block map entry of AppxManifest.xml against the signature's
 * block map digest): appx_add_input.manifest_verified says so, and without it a package with extras is refused. */
DWORD appx_extras_verify_manifest(const struct appx_env *env, const WCHAR *full_name, const struct appxrec_package *pkg)
{
    WCHAR path[MAX_PATH_UNITS];
    HANDLE h;
    BYTE *buf;
    DWORD size, got = 0, i, error = ERROR_SUCCESS;
    BOOL need_service = FALSE, need_firewall = FALSE;

    for (i = 0; i < pkg->extension_count; i++)
    {
        if (pkg->extensions[i].kind == APPXPKG_EXTENSION_SERVICE) need_service = TRUE;
        if (pkg->extensions[i].kind == APPXPKG_EXTENSION_FIREWALL_RULE) need_firewall = TRUE;
    }
    if (!need_service && !need_firewall) return ERROR_SUCCESS;
    if (_snwprintf(path, _countof(path), L"%ls\\%ls\\AppxManifest.xml", env->root, full_name) < 0) return ERROR_INSTALL_INVALID_PACKAGE;
    path[_countof(path) - 1] = 0;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return ERROR_INSTALL_INVALID_PACKAGE;
    size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || !size || size > 1024 * 1024) { CloseHandle(h); return ERROR_INSTALL_INVALID_PACKAGE; }
    buf = HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf || !ReadFile(h, buf, size, &got, NULL) || got != size) error = ERROR_INSTALL_INVALID_PACKAGE;
    CloseHandle(h);
    if (!error && need_service && !contains(buf, size, "windows.service")) error = ERROR_INSTALL_INVALID_PACKAGE;
    if (!error && need_firewall && !contains(buf, size, "windows.firewallRules")) error = ERROR_INSTALL_INVALID_PACKAGE;
    for (i = 0; !error && i < pkg->extension_count; i++)
    {
        const struct appxrec_extension *e = &pkg->extensions[i];

        if (e->kind == APPXPKG_EXTENSION_SERVICE &&
            (!contains_w(buf, size, e->name) || !contains_w(buf, size, e->value)))
            error = ERROR_INSTALL_INVALID_PACKAGE;
        /* the account and the capability the manifest bytes themselves name (review 3c M2, extension): a table that is wrong
         * about the account must not produce a LocalSystem service from an honest LocalService manifest */
        if (!error && e->kind == APPXPKG_EXTENSION_SERVICE)
        {
            if (e->flags & APPXPKG_SVC_LOCAL_SYSTEM)
            {
                if (!contains(buf, size, "localSystemServices") || !contains(buf, size, "\"localSystem\"")) error = ERROR_INSTALL_INVALID_PACKAGE;
            }
            else if (e->flags & APPXPKG_SVC_LOCAL_SERVICE)
            {
                if (!contains(buf, size, "packagedServices") || !contains(buf, size, "\"localService\"")) error = ERROR_INSTALL_INVALID_PACKAGE;
            }
            else if (e->flags & APPXPKG_SVC_NETWORK_SERVICE)
            {
                if (!contains(buf, size, "packagedServices") || !contains(buf, size, "\"networkService\"")) error = ERROR_INSTALL_INVALID_PACKAGE;
            }
        }
        if (e->kind == APPXPKG_EXTENSION_FIREWALL_RULE && !contains_w(buf, size, e->name)) error = ERROR_INSTALL_INVALID_PACKAGE;
    }
    HeapFree(GetProcessHeap(), 0, buf);
    return error;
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
