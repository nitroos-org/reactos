/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The package and user records of the store (DESIGN 2.4)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Only the service writes these keys. Every name that becomes a key name is checked here (appx_valid_name), whatever
 * the caller says it is: the strings come from a package a user chose. A display name is a value, never a key name.
 * The commit of a package is the value State, written last.
 */

#include <windows.h>
#include <sddl.h>
#include <winerror.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxpkg.h"

DWORD appx_hook(const struct appx_env *env, const char *step)
{
    if (env->step_hook && !env->step_hook(env->step_context, step)) return ERROR_PROCESS_ABORTED;
    return ERROR_SUCCESS;
}

/* a SID string is used as a key name: S-1-<digits and dashes>, canonical (it survives a round trip) */
BOOL appx_valid_sid(const WCHAR *sid)
{
    PSID p;
    LPWSTR back = NULL;
    BOOL ok = FALSE;

    if (!sid || wcslen(sid) > 184 || sid[0] != L'S' || sid[1] != L'-') return FALSE;
    if (!ConvertStringSidToSidW(sid, &p)) return FALSE;
    if (ConvertSidToStringSidW(p, &back))
    {
        ok = !wcscmp(back, sid);
        LocalFree(back);
    }
    LocalFree(p);
    return ok;
}

/* ROOT\A\B\C (A, B, C may be NULL from the right) */
DWORD appx_store_path(const struct appx_env *env, const WCHAR *a, const WCHAR *b, const WCHAR *c, WCHAR *out, DWORD count)
{
    int n = _snwprintf(out, count, L"%ls%ls%ls%ls%ls%ls%ls", env->store ? env->store : APPX_STORE_ROOT, a ? L"\\" : L"",
                       a ? a : L"", b ? L"\\" : L"", b ? b : L"", c ? L"\\" : L"", c ? c : L"");

    if (n < 0 || (DWORD)n >= count) return ERROR_FILENAME_EXCED_RANGE;
    return ERROR_SUCCESS;
}

static DWORD open_key(const struct appx_env *env, const WCHAR *a, const WCHAR *b, const WCHAR *c, REGSAM access, HKEY *key)
{
    WCHAR path[700];
    DWORD error = appx_store_path(env, a, b, c, path, _countof(path));

    /* the machine's own record, whatever the caller's bitness: a 32-bit caller (the user part of a register or remove runs in the client)
     * reads the same keys as a 64-bit one, not its Wow6432Node copy (the flag is ignored in a 64-bit process) */
    return error ? error : RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, access | KEY_WOW64_64KEY, key);
}

static DWORD put_dword(HKEY key, const WCHAR *name, DWORD v)
{
    return RegSetValueExW(key, name, 0, REG_DWORD, (BYTE *)&v, sizeof(v));
}

static DWORD put_string(HKEY key, const WCHAR *name, const WCHAR *v)
{
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)v, (DWORD)(wcslen(v) + 1) * sizeof(WCHAR));
}

static BOOL get_dword(HKEY key, const WCHAR *name, DWORD *v)
{
    DWORD type, size = sizeof(*v);

    return RegQueryValueExW(key, name, NULL, &type, (BYTE *)v, &size) == ERROR_SUCCESS && type == REG_DWORD;
}

/* a REG_SZ value, up to UNITS-1 units, NUL-terminated; FALSE when it is missing or of another type or too long */
static BOOL get_string(HKEY key, const WCHAR *name, WCHAR *out, DWORD units)
{
    DWORD type, size = (units - 1) * sizeof(WCHAR);

    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &size) != ERROR_SUCCESS || type != REG_SZ) return FALSE;
    out[size / sizeof(WCHAR)] = 0;
    return TRUE;
}

static ULONGLONG version_value(const WORD v[4])
{
    return ((ULONGLONG)v[0] << 48) | ((ULONGLONG)v[1] << 32) | ((ULONGLONG)v[2] << 16) | v[3];
}

/* the part of a family name after the last '_' */
static const WCHAR *publisher_id_of(const WCHAR *family)
{
    const WCHAR *u = wcsrchr(family, L'_');

    return u ? u + 1 : L"";
}

/* Deletes the key PARENT\\SUB and everything below it, depth first (RegDeleteTreeW is not declared for this service's
 * version of the headers). Keys of the store are plain keys: no link is made or followed here. */
DWORD appx_reg_delete_tree(HKEY parent, const WCHAR *sub)
{
    HKEY key;
    WCHAR name[260];
    DWORD error, len;

    error = RegOpenKeyExW(parent, sub, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | DELETE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    for (;;)
    {
        len = _countof(name);
        error = RegEnumKeyExW(key, 0, name, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        error = appx_reg_delete_tree(key, name);
        if (error) break;
    }
    RegCloseKey(key);
    if (error) return error;
    return RegDeleteKeyW(parent, sub);
}

/* ---- packages ---- */

static DWORD put_multi_protocols(HKEY app, const struct appxrec_package *pkg, DWORD index)
{
    WCHAR *buf;
    SIZE_T units = 1, used = 0, i;
    DWORD error;

    for (i = 0; i < pkg->extension_count; i++)
        if (pkg->extensions[i].kind == APPXPKG_EXTENSION_PROTOCOL && pkg->extensions[i].application == index && pkg->extensions[i].name)
            units += wcslen(pkg->extensions[i].name) + 1;
    if (units == 1) return ERROR_SUCCESS;
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (units + 1) * sizeof(WCHAR));
    if (!buf) return ERROR_OUTOFMEMORY;
    for (i = 0; i < pkg->extension_count; i++)
        if (pkg->extensions[i].kind == APPXPKG_EXTENSION_PROTOCOL && pkg->extensions[i].application == index && pkg->extensions[i].name)
        {
            SIZE_T l = wcslen(pkg->extensions[i].name) + 1;

            memcpy(buf + used, pkg->extensions[i].name, l * sizeof(WCHAR));
            used += l;
        }
    error = RegSetValueExW(app, L"Protocols", 0, REG_MULTI_SZ, (BYTE *)buf, (DWORD)((used + 1) * sizeof(WCHAR)));
    HeapFree(GetProcessHeap(), 0, buf);
    return error;
}

/* Applications\<AppId>\Aliases (MULTI_SZ): "<alias file name>|<executable relative to the package>" for every execution alias of the
 * application that has a target (names and path already passed the rules; '|' is not a legal name character) */
static DWORD put_multi_aliases(HKEY app, const struct appxrec_package *pkg, DWORD index)
{
    WCHAR *buf;
    SIZE_T units = 1, used = 0, i;
    DWORD error;

    for (i = 0; i < pkg->extension_count; i++)
    {
        const struct appxrec_extension *e = &pkg->extensions[i];

        if (e->kind == APPXPKG_EXTENSION_ALIAS && e->application == index && e->name && e->value && e->value[0] && !wcschr(e->name, L'|'))
            units += wcslen(e->name) + 1 + wcslen(e->value) + 1;
    }
    if (units == 1) return ERROR_SUCCESS;
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (units + 1) * sizeof(WCHAR));
    if (!buf) return ERROR_OUTOFMEMORY;
    for (i = 0; i < pkg->extension_count; i++)
    {
        const struct appxrec_extension *e = &pkg->extensions[i];

        if (e->kind == APPXPKG_EXTENSION_ALIAS && e->application == index && e->name && e->value && e->value[0] && !wcschr(e->name, L'|'))
        {
            int n = _snwprintf(buf + used, units - used, L"%ls|%ls", e->name, e->value);

            if (n < 0) { HeapFree(GetProcessHeap(), 0, buf); return ERROR_INSTALL_FAILED; }
            used += n + 1;
        }
    }
    error = RegSetValueExW(app, L"Aliases", 0, REG_MULTI_SZ, (BYTE *)buf, (DWORD)((used + 1) * sizeof(WCHAR)));
    HeapFree(GetProcessHeap(), 0, buf);
    return error;
}

DWORD appx_pkg_commit(const struct appx_env *env, const struct appx_pkg_commit_info *info)
{
    WCHAR path[700];
    HKEY key = NULL, apps = NULL, app = NULL;
    DWORD error, disposition, i, state;
    const struct appxrec_package *pkg;
    FILETIME now;

    if (!env || !info || !info->package || !appx_valid_name(info->full_name) || !appx_valid_name(info->family_name) ||
        !info->digest || !info->digest_length || info->digest_length > 4096 || !info->signer_thumbprint || !info->signer_subject ||
        (info->staged_by && !appx_valid_sid(info->staged_by)))
        return ERROR_INVALID_PARAMETER;
    pkg = info->package;
    for (i = 0; i < pkg->application_count; i++)
        if (!appx_valid_name(pkg->applications[i].id)) return ERROR_INVALID_PARAMETER;
    error = appx_pkg_query(env, info->full_name, &state, NULL, NULL, 0);
    if (error == ERROR_SUCCESS) return state == APPX_PKG_REMOVING ? ERROR_PACKAGES_IN_USE : ERROR_ALREADY_EXISTS;
    if (error != ERROR_FILE_NOT_FOUND) return error;
    /* a record cut by a crash (no State) is replaced */
    error = appx_store_path(env, L"Packages", info->full_name, NULL, path, _countof(path));
    if (error) return error;
    appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &key, &disposition);
    if (error) return error;
    GetSystemTimeAsFileTime(&now);
    error = put_string(key, L"Family", info->family_name);
    if (!error) error = put_string(key, L"PublisherId", publisher_id_of(info->family_name));
    if (!error) error = put_string(key, L"Name", pkg->name ? pkg->name : L"");
    if (!error) error = put_string(key, L"Publisher", pkg->publisher ? pkg->publisher : L"");
    if (!error) error = put_string(key, L"ResourceId", pkg->resource_id ? pkg->resource_id : L"");
    if (!error)
    {
        ULONGLONG v = version_value(pkg->version);
        error = RegSetValueExW(key, L"Version", 0, REG_QWORD, (BYTE *)&v, sizeof(v));
    }
    if (!error) error = put_dword(key, L"Architecture", pkg->architecture);
    if (!error) error = put_string(key, L"Directory", info->full_name);
    if (!error) error = RegSetValueExW(key, L"SignedDigest", 0, REG_BINARY, info->digest, info->digest_length);
    if (!error) error = put_string(key, L"SignerThumbprint", info->signer_thumbprint);
    if (!error) error = put_string(key, L"SignerSubject", info->signer_subject);
    if (!error) error = RegSetValueExW(key, L"StagedTime", 0, REG_QWORD, (BYTE *)&now, sizeof(now));
    if (!error && info->staged_by) error = put_string(key, L"StagedBy", info->staged_by);
    if (!error) error = RegSetValueExW(key, L"StagedBytes", 0, REG_QWORD, (const BYTE *)&info->staged_bytes, sizeof(info->staged_bytes));
    if (!error) error = RegCreateKeyExW(key, L"Applications", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &apps, &disposition);
    for (i = 0; !error && i < pkg->application_count; i++)
    {
        /* a UWP application is not launchable: no record, so no link and no protocol is ever made for it */
        if (pkg->applications[i].kind == APPXPKG_APP_UWP) continue;
        error = RegCreateKeyExW(apps, pkg->applications[i].id, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &app, &disposition);
        if (error) break;
        error = put_string(app, L"Executable", pkg->applications[i].executable ? pkg->applications[i].executable : L"");
        if (!error) error = put_string(app, L"DisplayName", pkg->applications[i].display_name ? pkg->applications[i].display_name : L"");
        if (!error && pkg->applications[i].unlisted) error = put_dword(app, L"AppListEntry", 0);
        if (!error) error = put_multi_protocols(app, pkg, i);
        if (!error) error = put_multi_aliases(app, pkg, i);
        RegCloseKey(app);
    }
    if (apps) RegCloseKey(apps);
    /* the services and firewall rules the package will get, recorded before anything is made (step 3c) */
    if (!error) error = appx_extras_record(env, key, info->full_name, info->package, info->manifest_derived);
    if (!error) error = RegFlushKey(key);
    /* the commit: State, written last */
    if (!error) error = put_dword(key, L"State", APPX_PKG_STAGED);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    if (error) appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
    return error;
}

DWORD appx_pkg_query(const struct appx_env *env, const WCHAR *full_name, DWORD *state, ULONGLONG *version, WCHAR *family,
                     DWORD family_units)
{
    HKEY key;
    DWORD error, s, type, size;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Packages", full_name, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    if (!get_dword(key, L"State", &s) || (s != APPX_PKG_STAGED && s != APPX_PKG_REMOVING))
    {
        RegCloseKey(key);
        return ERROR_FILE_NOT_FOUND;
    }
    if (state) *state = s;
    if (version)
    {
        size = sizeof(*version);
        if (RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)version, &size) != ERROR_SUCCESS || type != REG_QWORD) *version = 0;
    }
    if (family && family_units)
    {
        if (!get_string(key, L"Family", family, family_units)) family[0] = 0;
    }
    RegCloseKey(key);
    return ERROR_SUCCESS;
}

DWORD appx_pkg_same_digest(const struct appx_env *env, const WCHAR *full_name, const BYTE *digest, DWORD length, BOOL *same)
{
    HKEY key;
    BYTE buf[4096];
    DWORD error, type, size = sizeof(buf);

    *same = FALSE;
    if (!appx_valid_name(full_name) || !digest || !length) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Packages", full_name, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    error = RegQueryValueExW(key, L"SignedDigest", NULL, &type, buf, &size);
    RegCloseKey(key);
    if (error == ERROR_MORE_DATA || (error == ERROR_SUCCESS && type != REG_BINARY)) return ERROR_SUCCESS;
    if (error) return error;
    *same = size == length && !memcmp(buf, digest, length);
    return ERROR_SUCCESS;
}

DWORD appx_pkg_check_family(const struct appx_env *env, const WCHAR *family, ULONGLONG version, const WCHAR *full_name)
{
    HKEY packages, key;
    WCHAR name[260], fam[260];
    DWORD index = 0, error, len, st;
    ULONGLONG v;
    DWORD result = ERROR_SUCCESS;

    if (!appx_valid_name(family) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Packages", NULL, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &packages);
    if (error) return error;
    for (;;)
    {
        len = _countof(name);
        error = RegEnumKeyExW(packages, index++, name, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!_wcsicmp(name, full_name) || !appx_valid_name(name)) continue;
        if (RegOpenKeyExW(packages, name, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) continue;
        v = 0;
        fam[0] = 0;
        if (get_dword(key, L"State", &st) && get_string(key, L"Family", fam, _countof(fam)) && !_wcsicmp(fam, family))
        {
            DWORD type, size = sizeof(v);

            if (RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&v, &size) != ERROR_SUCCESS || type != REG_QWORD) v = 0;
            if (v > version) result = ERROR_INSTALL_PACKAGE_DOWNGRADE;
            else if (result == ERROR_SUCCESS) result = ERROR_PACKAGE_ALREADY_EXISTS;
        }
        RegCloseKey(key);
        if (result == ERROR_INSTALL_PACKAGE_DOWNGRADE) break;
    }
    RegCloseKey(packages);
    return error ? error : result;
}

DWORD appx_pkg_set_state(const struct appx_env *env, const WCHAR *full_name, DWORD state)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(full_name) || (state != APPX_PKG_STAGED && state != APPX_PKG_REMOVING)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Packages", full_name, NULL, KEY_SET_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    error = put_dword(key, L"State", state);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

DWORD appx_pkg_delete(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR path[700];
    DWORD error;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_store_path(env, L"Packages", full_name, NULL, path, _countof(path));
    if (error) return error;
    error = appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
    return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
}

/* ---- users ---- */

/* the per-user key Users\<SID>: SYSTEM full, administrators and that user read (DESIGN 2.4) */
static DWORD user_key(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, BOOL create, REGSAM access, HKEY *out)
{
    WCHAR path[700], sddl[300];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HKEY key;
    DWORD error, disposition;

    if (!appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    if (!create) return open_key(env, L"Users", sid, full_name, access, out);
    /* Users\<SID> with its own security, made before the package key below it */
    error = appx_store_path(env, L"Users", sid, NULL, path, _countof(path));
    if (error) return error;
    /* no ACE for the user (REVIEW-MSIX-DECISION-E E2): who has what is private; the service answers "my keys" for the caller */
    _snwprintf(sddl, _countof(sddl), env->test_administrators ? L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)" :
                                                              L"D:P(A;OICI;KA;;;SY)(A;OICI;KR;;;BA)");
    sddl[_countof(sddl) - 1] = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) return GetLastError();
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, &sa, &key, &disposition);
    LocalFree(sa.lpSecurityDescriptor);
    if (error) return error;
    RegCloseKey(key);
    error = appx_store_path(env, L"Users", sid, full_name, path, _countof(path));
    if (error) return error;
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, access, NULL, out, &disposition);
}

/* ---- the "registered" records: Registered\<SID>\<FullName>, an empty key, there while Users\<SID>\<FullName> has State 1 ----
 * What the user's own process start reads to learn "this package is registered for me" (the execution alias check in
 * kernel32). Registered itself is the service's (SYSTEM full, administrators read); Registered\<SID> adds READ for that
 * one user and is made by the service before the record below it, which inherits; the record holds no value. */
static DWORD registered_put(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, BOOL on)
{
    WCHAR path[700], sddl[300];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HKEY key;
    DWORD error, disposition;

    if (!appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_store_path(env, L"Registered", sid, full_name, path, _countof(path));
    if (error) return error;
    if (!on)
    {
        error = appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : error;
    }
    error = appx_store_path(env, L"Registered", sid, NULL, path, _countof(path));
    if (error) return error;
    _snwprintf(sddl, _countof(sddl), env->test_administrators ? L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KR;;;%ls)" :
                                                              L"D:P(A;OICI;KA;;;SY)(A;OICI;KR;;;BA)(A;OICI;KR;;;%ls)", sid);
    sddl[_countof(sddl) - 1] = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) return GetLastError();
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS | WRITE_DAC, &sa, &key, &disposition);
    if (!error)
    {
        /* a key that was there (made by anything else) is brought to the rule */
        if (disposition == REG_OPENED_EXISTING_KEY)
            error = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sa.lpSecurityDescriptor);
        RegCloseKey(key);
    }
    LocalFree(sa.lpSecurityDescriptor);
    if (error) return error;
    error = appx_store_path(env, L"Registered", sid, full_name, path, _countof(path));
    if (error) return error;
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ, NULL, &key, &disposition);
    if (!error) { RegFlushKey(key); RegCloseKey(key); }
    return error;
}

/* the records of every Users key with State 1, and no other (at the service's start: also for registrations made before
 * the records existed) */
DWORD appx_registered_sync(const struct appx_env *env)
{
    HKEY users, user;
    WCHAR sid[260], name[260];
    DWORD index = 0, error, len, state, i, k;
    BOOL reported = FALSE;

    error = open_key(env, L"Users", NULL, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &users);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    for (;;)
    {
        len = _countof(sid);
        error = RegEnumKeyExW(users, index++, sid, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_sid(sid) || RegOpenKeyExW(users, sid, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &user) != ERROR_SUCCESS) continue;
        for (k = 0;; k++)
        {
            HKEY pk;

            len = _countof(name);
            if (RegEnumKeyExW(user, k, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            if (!appx_valid_name(name) || RegOpenKeyExW(user, name, 0, KEY_QUERY_VALUE, &pk) != ERROR_SUCCESS) continue;
            if (!get_dword(pk, L"State", &state)) state = 0;
            RegCloseKey(pk);
            if (state == APPX_USER_REGISTERED) registered_put(env, sid, name, TRUE);
        }
        RegCloseKey(user);
    }
    RegCloseKey(users);
    if (error) return error;
    /* records with no registered key behind them go */
    error = open_key(env, L"Registered", NULL, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &users);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    for (index = 0;; index++)
    {
        len = _countof(sid);
        if (RegEnumKeyExW(users, index, sid, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (!appx_valid_sid(sid) || RegOpenKeyExW(users, sid, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &user) != ERROR_SUCCESS) continue;
        for (i = 0; i < 4096; i++)
        {
            WCHAR upath[700];
            HKEY pk;

            len = _countof(name);
            if (RegEnumKeyExW(user, i, name, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            if (!appx_valid_name(name)) continue;
            if (appx_store_path(env, L"Users", sid, name, upath, _countof(upath))) continue;
            state = 0;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, upath, 0, KEY_QUERY_VALUE, &pk) == ERROR_SUCCESS)
            {
                if (!get_dword(pk, L"State", &state)) state = 0;
                RegCloseKey(pk);
            }
            if (state != APPX_USER_REGISTERED)
            {
                if (registered_put(env, sid, name, FALSE) == ERROR_SUCCESS)
                    i--;        /* the enumeration moved up */
                else if (!reported)
                {
                    /* a record that cannot be deleted stays, and is stepped over: the start must not wait on it */
                    reported = TRUE;
                    OutputDebugStringW(L"appxsvc: a registered record with no registration behind it could not be deleted\n");
                }
            }
        }
        RegCloseKey(user);
    }
    RegCloseKey(users);
    return ERROR_SUCCESS;
}

DWORD appx_user_set(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD state, const WCHAR *artifacts,
                    DWORD artifact_bytes)
{
    HKEY key;
    DWORD error;
    FILETIME now;
    static const WCHAR none[2] = { 0, 0 };

    if (state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_UNREG && state != APPX_USER_REGISTERING &&
        state != APPX_USER_PENDING_REG)
        return ERROR_INVALID_PARAMETER;
    error = user_key(env, sid, full_name, TRUE, KEY_SET_VALUE, &key);
    if (error) return error;
    if (artifacts)
        error = RegSetValueExW(key, L"Artifacts", 0, REG_MULTI_SZ, artifact_bytes ? (const BYTE *)artifacts : (const BYTE *)none,
                               artifact_bytes ? artifact_bytes : sizeof(none));
    GetSystemTimeAsFileTime(&now);
    if (!error && (state == APPX_USER_REGISTERED || state == APPX_USER_PENDING_REG)) error = RegSetValueExW(key, L"RegisteredTime", 0, REG_QWORD, (BYTE *)&now, sizeof(now));
    if (!error) error = put_dword(key, L"State", state);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    if (!error) error = registered_put(env, sid, full_name, state == APPX_USER_REGISTERED);
    return error;
}

DWORD appx_user_get(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD *state, WCHAR **artifacts,
                    DWORD *artifact_bytes)
{
    HKEY key;
    DWORD error, type, size = 0, s;

    if (artifacts) *artifacts = NULL;
    if (artifact_bytes) *artifact_bytes = 0;
    error = user_key(env, sid, full_name, FALSE, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    if (!get_dword(key, L"State", &s)) s = 0;
    if (state) *state = s;
    if (artifacts && RegQueryValueExW(key, L"Artifacts", NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ &&
        size && size <= 64 * 1024)
    {
        WCHAR *buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
        DWORD got = size;

        if (!buf) { RegCloseKey(key); return ERROR_OUTOFMEMORY; }
        if (RegQueryValueExW(key, L"Artifacts", NULL, &type, (BYTE *)buf, &got) == ERROR_SUCCESS && type == REG_MULTI_SZ && got <= size)
        {
            /* whole strings only: the list ends with two NULs whatever the value did */
            buf[got / sizeof(WCHAR)] = 0;
            buf[got / sizeof(WCHAR) + 1] = 0;
            *artifacts = buf;
            if (artifact_bytes) *artifact_bytes = got;
        }
        else
            HeapFree(GetProcessHeap(), 0, buf);
    }
    RegCloseKey(key);
    return ERROR_SUCCESS;
}

DWORD appx_user_delete(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name)
{
    WCHAR path[700];
    DWORD error;

    if (!appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_store_path(env, L"Users", sid, full_name, path, _countof(path));
    if (error) return error;
    error = appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
    if (error != ERROR_FILE_NOT_FOUND && error) return error;
    return registered_put(env, sid, full_name, FALSE);
}

static DWORD pkg_users(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context, BOOL fail_closed)
{
    HKEY users, key;
    WCHAR sid[200];
    DWORD index = 0, error, len, state;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Users", NULL, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &users);
    if (error) return error;
    for (;;)
    {
        len = _countof(sid);
        error = RegEnumKeyExW(users, index++, sid, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_sid(sid)) continue;
        error = RegOpenKeyExW(users, sid, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &key);
        if (error != ERROR_SUCCESS)
        {
            /* a key that cannot be opened is skipped, except for a caller that must not miss a holder: it is told the user holds the package */
            if (fail_closed && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND && !callback(context, sid, APPX_USER_REGISTERED)) { error = ERROR_SUCCESS; break; }
            error = ERROR_SUCCESS;
            continue;
        }
        {
            HKEY pk;
            LONG open = RegOpenKeyExW(key, full_name, 0, KEY_QUERY_VALUE, &pk);

            if (open == ERROR_SUCCESS)
            {
                if (!get_dword(pk, L"State", &state)) state = 0;
                RegCloseKey(pk);
                if (!callback(context, sid, state)) { RegCloseKey(key); break; }
            }
            else if (fail_closed && open != ERROR_FILE_NOT_FOUND && open != ERROR_PATH_NOT_FOUND)
            {
                if (!callback(context, sid, APPX_USER_REGISTERED)) { RegCloseKey(key); break; }
            }
        }
        RegCloseKey(key);
    }
    RegCloseKey(users);
    return error;
}

DWORD appx_pkg_users(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context)
{
    return pkg_users(env, full_name, callback, context, FALSE);
}

DWORD appx_pkg_users_closed(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context)
{
    return pkg_users(env, full_name, callback, context, TRUE);
}

DWORD appx_user_keys(const struct appx_env *env, const WCHAR *sid, appx_pending_callback callback, void *context)
{
    HKEY user, key;
    WCHAR name[260];
    DWORD index = 0, error, len, state;

    if (!appx_valid_sid(sid)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Users", sid, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &user);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    for (;;)
    {
        len = _countof(name);
        error = RegEnumKeyExW(user, index++, name, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_name(name)) continue;
        if (RegOpenKeyExW(user, name, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) continue;
        if (!get_dword(key, L"State", &state)) state = APPX_USER_REGISTERING;      /* cut by a crash: not a holder, cleaned as a removal */
        RegCloseKey(key);
        if (!callback(context, name, state)) break;
    }
    RegCloseKey(user);
    return error;
}

DWORD appx_provisioned_set(const struct appx_env *env, const WCHAR *family, const WCHAR *full_name)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(family) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Provisioned", NULL, NULL, KEY_SET_VALUE, &key);
    if (error) return error;
    error = put_string(key, family, full_name);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

static BOOL found_cb(void *context, const WCHAR *sid, DWORD state)
{
    (void)sid;
    if (state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_REG) return TRUE;   /* a removal-pending key does not keep the files */
    *(BOOL *)context = TRUE;
    return FALSE;
}

/* *PROVISIONED: Provisioned\<Family> = FullName. The one test of "the provisioning keeps this package", shared by appx_pkg_in_use (so the
 * file phase) and by the removal's decision of who may ask for it: both read it in the same queue step. */
DWORD appx_pkg_provisioned(const struct appx_env *env, const WCHAR *full_name, const WCHAR *family, BOOL *provisioned)
{
    HKEY key;
    WCHAR value[260];
    DWORD error;

    *provisioned = FALSE;
    if (!appx_valid_name(full_name) || (family && family[0] && !appx_valid_name(family))) return ERROR_INVALID_PARAMETER;
    if (family && family[0])
    {
        error = open_key(env, L"Provisioned", NULL, NULL, KEY_QUERY_VALUE, &key);
        if (error == ERROR_SUCCESS)
        {
            if (get_string(key, family, value, _countof(value)) && !_wcsicmp(value, full_name)) *provisioned = TRUE;
            RegCloseKey(key);
        }
    }
    return ERROR_SUCCESS;
}

DWORD appx_pkg_in_use(const struct appx_env *env, const WCHAR *full_name, const WCHAR *family, BOOL *in_use)
{
    DWORD error;

    *in_use = FALSE;
    if (!appx_valid_name(full_name) || (family && family[0] && !appx_valid_name(family))) return ERROR_INVALID_PARAMETER;
    {
        BOOL found = FALSE;

        error = appx_pkg_users_closed(env, full_name, found_cb, &found);
        if (error && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return error;
        if (found) { *in_use = TRUE; return ERROR_SUCCESS; }
    }
    return appx_pkg_provisioned(env, full_name, family, in_use);
}

/* ---- enumeration, provisioned / deprovisioned families, removed markers (step 3) ---- */

DWORD appx_pkg_enum(const struct appx_env *env, appx_pkg_enum_callback callback, void *context)
{
    HKEY packages;
    WCHAR (*names)[260];
    DWORD error, count = 0, len, i, index = 0;

    names = HeapAlloc(GetProcessHeap(), 0, APPX_ENUM_MAX * sizeof(*names));
    if (!names) return ERROR_OUTOFMEMORY;
    error = open_key(env, L"Packages", NULL, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &packages);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) error = ERROR_SUCCESS;
    else if (!error)
    {
        /* the names first, so that the callback may change the store */
        for (;;)
        {
            len = 260;
            error = RegEnumKeyExW(packages, index++, names[count], &len, NULL, NULL, NULL, NULL);
            if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
            if (error) break;
            if (appx_valid_name(names[count]) && ++count == APPX_ENUM_MAX) break;
        }
        RegCloseKey(packages);
    }
    for (i = 0; !error && i < count; i++)
    {
        struct appx_pkg_info info;

        memset(&info, 0, sizeof(info));
        if (appx_pkg_query(env, names[i], &info.state, &info.version, info.family, _countof(info.family)) != ERROR_SUCCESS) continue;
        wcscpy(info.full_name, names[i]);
        if (!callback(context, &info)) break;
    }
    HeapFree(GetProcessHeap(), 0, names);
    return error;
}

DWORD appx_provisioned_get(const struct appx_env *env, const WCHAR *family, WCHAR *full_name, DWORD units)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Provisioned", NULL, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    error = get_string(key, family, full_name, units) && appx_valid_name(full_name) ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
    RegCloseKey(key);
    return error;
}

DWORD appx_provisioned_delete(const struct appx_env *env, const WCHAR *family)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Provisioned", NULL, NULL, KEY_SET_VALUE, &key);
    if (error) return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
    error = RegDeleteValueW(key, family);
    if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

DWORD appx_provisioned_enum(const struct appx_env *env, appx_provisioned_callback callback, void *context)
{
    HKEY key;
    struct { WCHAR family[260], full[260]; } *list;
    DWORD error, count = 0, i, index = 0, nlen, type, size;

    list = HeapAlloc(GetProcessHeap(), 0, APPX_ENUM_MAX * sizeof(*list));
    if (!list) return ERROR_OUTOFMEMORY;
    error = open_key(env, L"Provisioned", NULL, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) error = ERROR_SUCCESS;
    else if (!error)
    {
        for (;;)
        {
            nlen = 260;
            size = sizeof(list[count].full) - sizeof(WCHAR);
            error = RegEnumValueW(key, index++, list[count].family, &nlen, NULL, &type, (BYTE *)list[count].full, &size);
            if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
            if (error == ERROR_MORE_DATA) { error = ERROR_SUCCESS; continue; }
            if (error) break;
            list[count].full[size / sizeof(WCHAR)] = 0;
            if (type == REG_SZ && appx_valid_name(list[count].family) && appx_valid_name(list[count].full) &&
                ++count == APPX_ENUM_MAX)
                break;
        }
        RegCloseKey(key);
    }
    for (i = 0; !error && i < count; i++)
        if (!callback(context, list[i].family, list[i].full)) break;
    HeapFree(GetProcessHeap(), 0, list);
    return error;
}

static DWORD put_time(HKEY key, const WCHAR *name)
{
    FILETIME now;

    GetSystemTimeAsFileTime(&now);
    return RegSetValueExW(key, name, 0, REG_QWORD, (BYTE *)&now, sizeof(now));
}

DWORD appx_deprovisioned_set(const struct appx_env *env, const WCHAR *family)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Deprovisioned", NULL, NULL, KEY_SET_VALUE, &key);
    if (error) return error;
    error = put_time(key, family);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

DWORD appx_deprovisioned_get(const struct appx_env *env, const WCHAR *family, BOOL *present)
{
    HKEY key;
    DWORD error, type;

    *present = FALSE;
    if (!appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Deprovisioned", NULL, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    *present = RegQueryValueExW(key, family, NULL, &type, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ERROR_SUCCESS;
}

DWORD appx_deprovisioned_delete(const struct appx_env *env, const WCHAR *family)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Deprovisioned", NULL, NULL, KEY_SET_VALUE, &key);
    if (error) return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
    error = RegDeleteValueW(key, family);
    if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

/* Removed\<SID> has one value per family the user removed from the provisioned set */
DWORD appx_removed_set(const struct appx_env *env, const WCHAR *sid, const WCHAR *family)
{
    WCHAR path[700];
    HKEY key;
    DWORD error, disposition;

    if (!appx_valid_sid(sid) || !appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = appx_store_path(env, L"Removed", sid, NULL, path, _countof(path));
    if (error) return error;
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &key, &disposition);
    if (error) return error;
    error = put_time(key, family);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

DWORD appx_removed_get(const struct appx_env *env, const WCHAR *sid, const WCHAR *family, BOOL *present)
{
    HKEY key;
    DWORD error, type;

    *present = FALSE;
    if (!appx_valid_sid(sid) || !appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Removed", sid, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    *present = RegQueryValueExW(key, family, NULL, &type, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ERROR_SUCCESS;
}

DWORD appx_removed_delete(const struct appx_env *env, const WCHAR *sid, const WCHAR *family)
{
    HKEY key;
    DWORD error;

    if (!appx_valid_sid(sid) || !appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    error = open_key(env, L"Removed", sid, NULL, KEY_SET_VALUE, &key);
    if (error) return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? ERROR_SUCCESS : error;
    error = RegDeleteValueW(key, family);
    if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

/* ---- what a query returns about one package, and one user's packages (step 3b) ---- */

DWORD appx_pkg_details(const struct appx_env *env, const WCHAR *full_name, struct appx_pkg_details *d)
{
    HKEY key;
    DWORD error, type, size;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    memset(d, 0, sizeof(*d));
    error = open_key(env, L"Packages", full_name, NULL, KEY_QUERY_VALUE, &key);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    if (!get_dword(key, L"State", &d->state) || (d->state != APPX_PKG_STAGED && d->state != APPX_PKG_REMOVING))
    {
        RegCloseKey(key);
        return ERROR_FILE_NOT_FOUND;
    }
    wcscpy(d->full_name, full_name);
    get_string(key, L"Family", d->family, _countof(d->family));
    get_string(key, L"Name", d->name, _countof(d->name));
    get_string(key, L"Publisher", d->publisher, _countof(d->publisher));
    get_string(key, L"PublisherId", d->publisher_id, _countof(d->publisher_id));
    get_string(key, L"ResourceId", d->resource_id, _countof(d->resource_id));
    size = sizeof(d->version);
    if (RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&d->version, &size) != ERROR_SUCCESS || type != REG_QWORD) d->version = 0;
    if (!get_dword(key, L"Architecture", &d->architecture)) d->architecture = 0;
    size = sizeof(d->staged_time);
    if (RegQueryValueExW(key, L"StagedTime", NULL, &type, (BYTE *)&d->staged_time, &size) != ERROR_SUCCESS || type != REG_QWORD) d->staged_time = 0;
    RegCloseKey(key);
    return ERROR_SUCCESS;
}

DWORD appx_user_packages(const struct appx_env *env, const WCHAR *sid, appx_pending_callback callback, void *context)
{
    HKEY user, key;
    WCHAR (*names)[260];
    DWORD (*states);
    DWORD error, count = 0, index = 0, len, i;

    if (!appx_valid_sid(sid)) return ERROR_INVALID_PARAMETER;
    names = HeapAlloc(GetProcessHeap(), 0, APPX_ENUM_MAX * sizeof(*names));
    states = HeapAlloc(GetProcessHeap(), 0, APPX_ENUM_MAX * sizeof(*states));
    if (!names || !states) { HeapFree(GetProcessHeap(), 0, names); HeapFree(GetProcessHeap(), 0, states); return ERROR_OUTOFMEMORY; }
    error = open_key(env, L"Users", sid, NULL, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &user);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) error = ERROR_SUCCESS;
    else if (!error)
    {
        for (;;)
        {
            DWORD state;

            len = 260;
            error = RegEnumKeyExW(user, index++, names[count], &len, NULL, NULL, NULL, NULL);
            if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
            if (error) break;
            if (!appx_valid_name(names[count]) || RegOpenKeyExW(user, names[count], 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) continue;
            if (!get_dword(key, L"State", &state)) state = APPX_USER_REGISTERING;
            RegCloseKey(key);
            states[count] = state;
            if (++count == APPX_ENUM_MAX) break;
        }
        RegCloseKey(user);
    }
    for (i = 0; !error && i < count; i++)
        if (!callback(context, names[i], states[i])) break;
    HeapFree(GetProcessHeap(), 0, names);
    HeapFree(GetProcessHeap(), 0, states);
    return error;
}
