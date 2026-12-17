/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a user gets of a package: the Start menu link and the protocol keys (DESIGN 2.6)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This is the USER part (EARLY-R37-IFACE4): it runs in the user's own process with the user's own token and does no
 * impersonation. It reads the machine's records read-only (the package's applications, from Packages\<FullName>) and
 * writes only below the user's hive and profile, so a junction or a registry link the user planted lands where the user
 * could write anyway. What is to be written is recorded first, in the user's own hive (HKCU\Software\Nitro\Appx\
 * Registrations), and what is recorded is only deleted if it is still what this code wrote: the link by the hash of its
 * bytes, the protocol key by its command line. Nothing here is trusted by the service: it only reads its own records. No shell link of the user's is ever parsed here (a user could plant one),
 * the link this code writes is read back as bytes only.
 *
 * Strings of the package that are used: the application id (a key name, checked), the executable (the path rules
 * again, then a path below the package directory), the display name (a file name only if it passes the path rules as
 * one component, else the application id; never a key name), the protocol names (the scheme rule again). Nothing of an
 * extension's own Executable, Parameters, a trigger or any other attribute is read.
 */

#define COBJMACROS
#include <windows.h>
#include <winerror.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <wincrypt.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxpkg.h"

/* System.AppUserModel.ID (propkey.h declares it extern only) */
static const PROPERTYKEY pkey_aumid = { { 0x9f4c2855, 0x9f79, 0x4B39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };

/* ---- the user's places ---- */

DWORD appx_user_target_open(struct appx_user_target *target)
{
    HKEY hkcu = NULL;
    DWORD error;
    HRESULT hr;

    memset(target, 0, sizeof(*target));
    error = RegOpenCurrentUser(KEY_ALL_ACCESS, &hkcu);
    if (error == ERROR_SUCCESS)
    {
        DWORD disposition;

        error = RegCreateKeyExW(hkcu, L"Software\\Classes", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &target->classes,
                                &disposition);
        if (!error)
            error = RegCreateKeyExW(hkcu, L"Software\\Nitro\\Appx\\Registrations", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                                    NULL, &target->records, &disposition);
        RegCloseKey(hkcu);
    }
    if (error == ERROR_SUCCESS)
    {
        /* the Start menu of the SAME user as HKCU: HKCU follows the thread token, so the folder is asked with it too
         * (review split L1); without an impersonation the process token is used */
        HANDLE token = NULL;

        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, TRUE, &token)) token = NULL;
        hr = SHGetFolderPathW(NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, token, SHGFP_TYPE_CURRENT, target->programs);
        if (token) CloseHandle(token);
        if (FAILED(hr)) error = HRESULT_CODE(hr) ? HRESULT_CODE(hr) : ERROR_PATH_NOT_FOUND;
        /* where the execution aliases go (same user, same token as above); when it cannot be told there are no aliases */
        if (!error)
        {
            WCHAR local[MAX_PATH];

            if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, TRUE, &token)) token = NULL;
            if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, token, SHGFP_TYPE_CURRENT, local)) &&
                _snwprintf(target->apps, _countof(target->apps), L"%ls\\Microsoft\\WindowsApps", local) < 0)
                target->apps[0] = 0;
            target->apps[_countof(target->apps) - 1] = 0;
            if (token) CloseHandle(token);
        }
    }
    if (error) appx_user_target_close(target);
    return error;
}

void appx_user_target_close(struct appx_user_target *target)
{
    if (target->classes) RegCloseKey(target->classes);
    if (target->records) RegCloseKey(target->records);
    memset(target, 0, sizeof(*target));
}

/* ---- the package's applications, from the store ---- */

struct app
{
    WCHAR id[80];
    WCHAR executable[MAX_PATH];
    WCHAR display[300];
    WCHAR *protocols;               /* MULTI_SZ, heap, or NULL */
    DWORD protocol_bytes;
    WCHAR *aliases;                 /* MULTI_SZ "<alias>|<executable>", heap, or NULL */
    DWORD alias_bytes;
    BOOL unlisted;                  /* AppListEntry 0: the manifest says "none" (absent in the record: listed) */
};

static void free_apps(struct app *apps, DWORD count)
{
    DWORD i;

    if (!apps) return;
    for (i = 0; i < count; i++)
    {
        HeapFree(GetProcessHeap(), 0, apps[i].protocols);
        HeapFree(GetProcessHeap(), 0, apps[i].aliases);
    }
    HeapFree(GetProcessHeap(), 0, apps);
}

/* the scheme rule of the manifest model again: lower-case letter, then lower-case letters, digits, '+', '-', '.'; 2 to 39 */
static BOOL valid_scheme(const WCHAR *s)
{
    size_t len = wcslen(s), i;

    if (len < 2 || len > 39 || s[0] < L'a' || s[0] > L'z') return FALSE;
    for (i = 1; i < len; i++)
        if (!((s[i] >= L'a' && s[i] <= L'z') || (s[i] >= L'0' && s[i] <= L'9') || s[i] == L'+' || s[i] == L'-' || s[i] == L'.'))
            return FALSE;
    return TRUE;
}

static DWORD load_apps(const struct appx_env *env, const WCHAR *full_name, struct app **out, DWORD *count, WCHAR *family, DWORD family_units)
{
    WCHAR path[700];
    HKEY apps = NULL, key;
    struct app *list = NULL;
    DWORD error, n = 0, index = 0, len, type, size, state;
    WCHAR name[100];

    *out = NULL;
    *count = 0;
    error = appx_pkg_query(env, full_name, &state, NULL, family, family_units);
    if (error) return error;
    if (state != APPX_PKG_STAGED) return ERROR_PACKAGES_IN_USE;
    error = appx_store_path(env, L"Packages", full_name, L"Applications", path, _countof(path));
    if (error) return error;
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | KEY_WOW64_64KEY, &apps);
    if (error == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;       /* a package without applications */
    if (error) return error;
    for (;;)
    {
        len = _countof(name);
        error = RegEnumKeyExW(apps, index++, name, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_name(name) || wcslen(name) > 64) continue;
        if (n == 64) break;                                        /* the manifest model has far fewer */
        {
            struct app *grown = HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, list, (n + 1) * sizeof(*list));
            struct app *a;

            if (!list) grown = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*list));
            if (!grown) { error = ERROR_OUTOFMEMORY; break; }
            list = grown;
            a = &list[n];
            memset(a, 0, sizeof(*a));
            wcscpy(a->id, name);
            n++;
            if (RegOpenKeyExW(apps, name, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) { a->executable[0] = 0; continue; }
            size = sizeof(a->executable) - sizeof(WCHAR);
            if (RegQueryValueExW(key, L"Executable", NULL, &type, (BYTE *)a->executable, &size) != ERROR_SUCCESS || type != REG_SZ)
                a->executable[0] = 0;
            else
                a->executable[size / sizeof(WCHAR)] = 0;
            size = sizeof(a->display) - sizeof(WCHAR);
            if (RegQueryValueExW(key, L"DisplayName", NULL, &type, (BYTE *)a->display, &size) != ERROR_SUCCESS || type != REG_SZ)
                a->display[0] = 0;
            else
                a->display[size / sizeof(WCHAR)] = 0;
            size = sizeof(state);
            if (RegQueryValueExW(key, L"AppListEntry", NULL, &type, (BYTE *)&state, &size) == ERROR_SUCCESS && type == REG_DWORD && !state)
                a->unlisted = TRUE;
            size = 0;
            if (RegQueryValueExW(key, L"Protocols", NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ && size && size <= 8192)
            {
                a->protocols = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
                if (a->protocols)
                {
                    DWORD got = size;

                    if (RegQueryValueExW(key, L"Protocols", NULL, &type, (BYTE *)a->protocols, &got) == ERROR_SUCCESS && got <= size)
                        a->protocol_bytes = got;
                    else
                    {
                        HeapFree(GetProcessHeap(), 0, a->protocols);
                        a->protocols = NULL;
                    }
                }
            }
            size = 0;
            if (RegQueryValueExW(key, L"Aliases", NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ && size && size <= 16384)
            {
                a->aliases = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
                if (a->aliases)
                {
                    DWORD got = size;

                    if (RegQueryValueExW(key, L"Aliases", NULL, &type, (BYTE *)a->aliases, &got) == ERROR_SUCCESS && got <= size)
                        a->alias_bytes = got;
                    else
                    {
                        HeapFree(GetProcessHeap(), 0, a->aliases);
                        a->aliases = NULL;
                    }
                }
            }
            RegCloseKey(key);
        }
    }
    RegCloseKey(apps);
    if (error) { free_apps(list, n); return error; }
    *out = list;
    *count = n;
    return ERROR_SUCCESS;
}

/* ---- names of what is written ---- */

/* the link's file name for APP: the display name if it is one file name that passes the path rules, else the application
 * id (or "App-<id>" when the id is a device name); SUFFIX 0: no suffix, else " (SUFFIX + 1)" */
static BOOL link_name(const struct app *a, DWORD suffix, WCHAR *out, DWORD units)
{
    const WCHAR *base = NULL;
    WCHAR alt[100];
    size_t len;

    len = wcslen(a->display);
    if (len > 0 && len <= 100 && wcsncmp(a->display, L"ms-resource:", 12) && !wcschr(a->display, L'\\') && !wcschr(a->display, L'/') &&
        !appxpkg_check_path(a->display, (DWORD)len))
        base = a->display;
    if (!base)
    {
        len = wcslen(a->id);
        if (len && !appxpkg_check_path(a->id, (DWORD)len)) base = a->id;
        else
        {
            _snwprintf(alt, _countof(alt), L"App-%ls", a->id);
            alt[_countof(alt) - 1] = 0;
            base = alt;
        }
    }
    if (suffix) _snwprintf(out, units, L"%ls (%lu).lnk", base, suffix + 1);
    else _snwprintf(out, units, L"%ls.lnk", base);
    out[units - 1] = 0;
    return wcslen(out) < units - 1;
}

/* ---- the artifacts list (a MULTI_SZ kept in memory) ---- */

struct list
{
    WCHAR *data;
    DWORD units;            /* including the final extra NUL */
};

static DWORD list_add(struct list *l, const WCHAR *entry)
{
    SIZE_T add = wcslen(entry) + 1;
    WCHAR *p;

    if (l->units + add > 16384) return ERROR_NOT_ENOUGH_MEMORY;
    p = l->data ? HeapReAlloc(GetProcessHeap(), 0, l->data, (l->units ? l->units : 1) * sizeof(WCHAR) + add * sizeof(WCHAR))
                : HeapAlloc(GetProcessHeap(), 0, (1 + add) * sizeof(WCHAR));
    if (!p) return ERROR_OUTOFMEMORY;
    l->data = p;
    if (!l->units) l->units = 1;
    memcpy(l->data + l->units - 1, entry, add * sizeof(WCHAR));
    l->units += (DWORD)add;
    l->data[l->units - 1] = 0;
    return ERROR_SUCCESS;
}

/* the user's own record of what this code wrote for FULL_NAME (a MULTI_SZ value of the Registrations key) */
static DWORD rec_save(const struct appx_user_target *target, const WCHAR *full_name, const struct list *l)
{
    static const WCHAR none[2] = { 0, 0 };

    return RegSetValueExW(target->records, full_name, 0, REG_MULTI_SZ, l->data ? (const BYTE *)l->data : (const BYTE *)none,
                          l->data ? l->units * sizeof(WCHAR) : sizeof(none));
}

/* ERROR_FILE_NOT_FOUND: there is no record; *OUT a heap copy (whole strings, two NULs at the end) */
static DWORD rec_load(const struct appx_user_target *target, const WCHAR *full_name, WCHAR **out)
{
    DWORD type, size = 0, got, error;
    WCHAR *buf;

    *out = NULL;
    error = RegQueryValueExW(target->records, full_name, NULL, &type, NULL, &size);
    if (error == ERROR_FILE_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error) return error;
    if (type != REG_MULTI_SZ || size > 64 * 1024) return ERROR_SUCCESS;       /* a record that is not one: nothing in it is trusted */
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2 * sizeof(WCHAR));
    if (!buf) return ERROR_OUTOFMEMORY;
    got = size;
    if (RegQueryValueExW(target->records, full_name, NULL, &type, (BYTE *)buf, &got) != ERROR_SUCCESS || type != REG_MULTI_SZ || got > size)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        return ERROR_SUCCESS;
    }
    buf[got / sizeof(WCHAR)] = 0;
    buf[got / sizeof(WCHAR) + 1] = 0;
    *out = buf;
    return ERROR_SUCCESS;
}

/* ---- the hash of a file's bytes, read as the user ---- */

static BOOL hex_hash_file(const WCHAR *path, WCHAR out[65])
{
    HANDLE f;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    BYTE buf[4096], digest[32];
    DWORD got, size = sizeof(digest), i;
    ULONGLONG total = 0;
    BOOL ok = FALSE;

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    if (!CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) goto done;
    if (!CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) goto done;
    while (ReadFile(f, buf, sizeof(buf), &got, NULL) && got)
    {
        total += got;
        if (total > 1024 * 1024 || !CryptHashData(hash, buf, got, 0)) goto done;
    }
    if (!CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) || size != 32) goto done;
    for (i = 0; i < 32; i++) _snwprintf(out + 2 * i, 3, L"%02x", digest[i]);
    out[64] = 0;
    ok = TRUE;
done:
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    CloseHandle(f);
    return ok;
}

/* the hash of the REPARSE DATA of FILE (an execution alias has no bytes of its own); FALSE when it is not a reparse point */
static BOOL hex_hash_reparse(const WCHAR *path, WCHAR out[65])
{
    HANDLE f;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    BYTE *buf, digest[32];
    DWORD got = 0, size = sizeof(digest), i;
    BOOL ok = FALSE;

    buf = HeapAlloc(GetProcessHeap(), 0, MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    if (!buf) return FALSE;
    f = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) { HeapFree(GetProcessHeap(), 0, buf); return FALSE; }
    if (!DeviceIoControl(f, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, NULL)) goto done;
    if (!CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) goto done;
    if (!CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) goto done;
    if (!CryptHashData(hash, buf, got, 0)) goto done;
    if (!CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) || size != 32) goto done;
    for (i = 0; i < 32; i++) _snwprintf(out + 2 * i, 3, L"%02x", digest[i]);
    out[64] = 0;
    ok = TRUE;
done:
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    CloseHandle(f);
    HeapFree(GetProcessHeap(), 0, buf);
    return ok;
}

/* ---- the execution aliases ---- */

#define APPX_APPEXECLINK_TAG    0x8000001B

/* the file name of an alias or "<family>\<name>" below the user's alias folder: no drive, no dots-only part, no '/' */
static BOOL alias_rel_ok(const WCHAR *rel)
{
    size_t len = wcslen(rel);

    return len && len < 260 && !wcschr(rel, L'/') && !wcschr(rel, L':') && !appxpkg_check_path(rel, (DWORD)len);
}

/* Creates FILE as an execution alias: a new file that becomes a reparse point of the tag 0x8000001B with the data Windows
 * 10 writes (measured, R69 H16): ULONG 3, then the family name, the AUMID, the target and the application type "0", each
 * NUL-terminated UTF-16. An empty claim that cannot take the data is deleted again. */
static DWORD write_alias_file(const WCHAR *file, const WCHAR *family, const WCHAR *aumid, const WCHAR *target)
{
    BYTE *buf;
    DWORD units, used = 0, got, total, error = ERROR_SUCCESS;
    const WCHAR *parts[4];
    HANDLE h;
    int i;

    parts[0] = family; parts[1] = aumid; parts[2] = target; parts[3] = L"0";
    units = 0;
    for (i = 0; i < 4; i++) units += (DWORD)wcslen(parts[i]) + 1;
    total = 8 + 4 + units * sizeof(WCHAR);                  /* tag, data length, reserved; version; the strings */
    if (total > MAXIMUM_REPARSE_DATA_BUFFER_SIZE) return ERROR_FILENAME_EXCED_RANGE;
    buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!buf) return ERROR_OUTOFMEMORY;
    *(DWORD *)buf = APPX_APPEXECLINK_TAG;
    *(WORD *)(buf + 4) = (WORD)(total - 8);
    *(DWORD *)(buf + 8) = 3;
    for (i = 0; i < 4; i++)
    {
        SIZE_T n = (wcslen(parts[i]) + 1) * sizeof(WCHAR);

        memcpy(buf + 12 + used, parts[i], n);
        used += (DWORD)n;
    }
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) { error = GetLastError(); HeapFree(GetProcessHeap(), 0, buf); return error; }
    if (!DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf, total, NULL, 0, &got, NULL))
        error = GetLastError();
    CloseHandle(h);
    if (error) DeleteFileW(file);                           /* the empty claim of this call */
    HeapFree(GetProcessHeap(), 0, buf);
    return error;
}

/* the alias folder of the user and, below it, the package family's folder: both made if they are not there */
static void ensure_alias_dirs(const struct appx_user_target *target, const WCHAR *family)
{
    WCHAR dir[MAX_PATH * 2], *slash;

    wcscpy(dir, target->apps);
    for (slash = dir + 3; *slash; slash++)
    {
        if (*slash != L'\\') continue;
        *slash = 0;
        CreateDirectoryW(dir, NULL);
        *slash = L'\\';
    }
    CreateDirectoryW(dir, NULL);
    if (_snwprintf(dir, _countof(dir), L"%ls\\%ls", target->apps, family) >= 0) CreateDirectoryW(dir, NULL);
}

/* one alias of an application: the alias in the user's folder and its twin in the family folder (what Windows makes), each
 * claimed, recorded, written and recorded with the hash of its reparse data. A name that is already there is not touched
 * (the alias is then not made: another package's alias, or the user's file). A volume that takes no reparse points, or a
 * failure of the user's own folder, leaves the alias out: the package is still registered. */
static DWORD register_aliases(const struct appx_env *env, const struct appx_user_target *target, const WCHAR *full_name,
                              const WCHAR *family, const WCHAR *aumid, const struct app *a, struct list *artifacts)
{
    const WCHAR *p;
    BOOL dir_recorded = FALSE;

    if (!target->apps[0]) return ERROR_SUCCESS;
    for (p = a->aliases; p && p < a->aliases + a->alias_bytes / sizeof(WCHAR) && *p; p += wcslen(p) + 1)
    {
        WCHAR name[100], exe[MAX_PATH], image[MAX_PATH * 2], rel[300], file[MAX_PATH * 2], hash[65], entry[700];
        const WCHAR *bar = wcschr(p, L'|');
        size_t nl, k;
        DWORD error;

        if (!bar) continue;
        nl = bar - p;
        if (!nl || nl >= _countof(name) || wcslen(bar + 1) >= _countof(exe)) continue;
        memcpy(name, p, nl * sizeof(WCHAR));
        name[nl] = 0;
        wcscpy(exe, bar + 1);
        /* the names again, whatever the store says: one file name, ending in .exe, and a path below the package */
        if (wcschr(name, L'\\') || !alias_rel_ok(name) || nl < 5 || _wcsicmp(name + nl - 4, L".exe")) continue;
        if (!exe[0] || appxpkg_check_path(exe, (DWORD)wcslen(exe))) continue;
        if (_snwprintf(image, _countof(image), L"%ls\\%ls\\%ls", env->root, full_name, exe) < 0 || wcslen(image) >= MAX_PATH) continue;
        ensure_alias_dirs(target, family);
        if (!dir_recorded)
        {
            _snwprintf(entry, _countof(entry), L"adir:%ls", family);
            entry[_countof(entry) - 1] = 0;
            error = list_add(artifacts, entry);
            if (!error) error = rec_save(target, full_name, artifacts);
            if (error) return error;
            dir_recorded = TRUE;
        }
        for (k = 0; k < 2; k++)
        {
            /* the claim is recorded first, with no hash: an empty file at that name is deleted by anyone who finds it recorded */
            if (k == 0) _snwprintf(rel, _countof(rel), L"%ls", name);
            else _snwprintf(rel, _countof(rel), L"%ls\\%ls", family, name);
            rel[_countof(rel) - 1] = 0;
            if (!alias_rel_ok(rel) || _snwprintf(file, _countof(file), L"%ls\\%ls", target->apps, rel) < 0) continue;
            file[_countof(file) - 1] = 0;
            /* a name that is there (whoever made it) is not touched: probed first, so only a name this code creates is recorded */
            if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) continue;
            _snwprintf(entry, _countof(entry), L"alias:%ls|", rel);
            entry[_countof(entry) - 1] = 0;
            error = list_add(artifacts, entry);
            if (!error) error = rec_save(target, full_name, artifacts);
            if (error) return error;
            APPX_STEP(env, "alias-claimed");
            if (write_alias_file(file, family, aumid, image) != ERROR_SUCCESS || !hex_hash_reparse(file, hash))
                continue;                                      /* what is recorded without a hash is only deleted while an empty file */
            artifacts->units -= (DWORD)wcslen(entry) + 1;
            artifacts->data[artifacts->units - 1] = 0;
            _snwprintf(entry, _countof(entry), L"alias:%ls|%ls", rel, hash);
            entry[_countof(entry) - 1] = 0;
            error = list_add(artifacts, entry);
            if (!error) error = rec_save(target, full_name, artifacts);
            if (error) return error;
            APPX_STEP(env, "alias-written");
        }
    }
    return ERROR_SUCCESS;
}

/* ---- the link ---- */

static HRESULT write_link(const WCHAR *file, const WCHAR *image, const WCHAR *directory, const WCHAR *aumid)
{
    IShellLinkW *link = NULL;
    IPropertyStore *props = NULL;
    IPersistFile *pf = NULL;
    PROPVARIANT pv;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BOOL uninit = SUCCEEDED(hr);

    if (hr == RPC_E_CHANGED_MODE) { hr = S_OK; uninit = FALSE; }
    if (FAILED(hr)) return hr;
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetPath(link, image);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetWorkingDirectory(link, directory);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetIconLocation(link, image, 0);
    if (SUCCEEDED(hr)) hr = IShellLinkW_QueryInterface(link, &IID_IPropertyStore, (void **)&props);
    if (SUCCEEDED(hr))
    {
        SIZE_T bytes = (wcslen(aumid) + 1) * sizeof(WCHAR);

        memset(&pv, 0, sizeof(pv));
        pv.vt = VT_LPWSTR;
        pv.pwszVal = CoTaskMemAlloc(bytes);
        if (!pv.pwszVal) hr = E_OUTOFMEMORY;
        else
        {
            memcpy(pv.pwszVal, aumid, bytes);
            hr = IPropertyStore_SetValue(props, &pkey_aumid, &pv);
            CoTaskMemFree(pv.pwszVal);
        }
    }
    if (SUCCEEDED(hr)) hr = IPropertyStore_Commit(props);
    if (SUCCEEDED(hr)) hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    if (SUCCEEDED(hr)) hr = IPersistFile_Save(pf, file, TRUE);
    if (pf) IPersistFile_Release(pf);
    if (props) IPropertyStore_Release(props);
    if (link) IShellLinkW_Release(link);
    if (uninit) CoUninitialize();
    return hr;
}

/* a scheme that the machine's classes already define (HKLM\\SOFTWARE\\Classes\\<scheme>): until Windows is measured (W37-09) a package does
 * not take over a handler that an installed program owns */
static BOOL machine_scheme_exists(const WCHAR *scheme)
{
    WCHAR path[128];
    HKEY k;

    if (_snwprintf(path, _countof(path), L"SOFTWARE\\Classes\\%ls", scheme) < 0) return TRUE;
    path[_countof(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return FALSE;
    RegCloseKey(k);
    return TRUE;
}

/* the artifact entries: "lnk:<name>|<hash>" and "proto:<scheme>|<command>" */
static BOOL entry_is(const WCHAR *e, const WCHAR *prefix, const WCHAR **rest)
{
    size_t n = wcslen(prefix);

    if (wcsncmp(e, prefix, n)) return FALSE;
    *rest = e + n;
    return TRUE;
}

/* ---- registration ---- */

static DWORD register_app(const struct appx_env *env, const struct appx_user_target *target,
                          const WCHAR *full_name, const WCHAR *family, const struct app *a, struct list *artifacts)
{
    WCHAR image[MAX_PATH * 2], dir[MAX_PATH * 2], file[MAX_PATH * 2], name[160], aumid[400], hash[65], entry[600], cmd[MAX_PATH * 2 + 16];
    DWORD error, n;
    HANDLE claim;
    HRESULT hr;
    const WCHAR *p;
    SIZE_T len;

    /* the executable: the path rules once more, then a path below the package directory */
    len = wcslen(a->executable);
    if (!len || appxpkg_check_path(a->executable, (DWORD)len)) return ERROR_INSTALL_INVALID_PACKAGE;
    if (_snwprintf(dir, _countof(dir), L"%ls\\%ls", env->root, full_name) < 0 ||
        _snwprintf(image, _countof(image), L"%ls\\%ls", dir, a->executable) < 0)
        return ERROR_FILENAME_EXCED_RANGE;
    dir[_countof(dir) - 1] = 0;
    image[_countof(image) - 1] = 0;
    if (_snwprintf(aumid, _countof(aumid), L"%ls!%ls", family, a->id) < 0) return ERROR_FILENAME_EXCED_RANGE;
    aumid[_countof(aumid) - 1] = 0;

    /* the Start menu link (none for an application the manifest keeps out of the app list): claim a name (a new, empty file), record it, write the link into the claimed name, record its hash */
    if (!a->unlisted)
    {
        for (n = 0; n < 10; n++)
        {
            if (!link_name(a, n, name, _countof(name))) return ERROR_FILENAME_EXCED_RANGE;
            if (_snwprintf(file, _countof(file), L"%ls\\%ls", target->programs, name) < 0) return ERROR_FILENAME_EXCED_RANGE;
            file[_countof(file) - 1] = 0;
            claim = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            error = claim == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
            if (claim != INVALID_HANDLE_VALUE) CloseHandle(claim);
            if (error == ERROR_SUCCESS) break;
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) return error;
        }
        if (n == 10) return ERROR_ALREADY_EXISTS;
        /* the name is in the record before the link is: an empty claim is deleted by anyone who finds it recorded */
        _snwprintf(entry, _countof(entry), L"lnk:%ls|", name);
        entry[_countof(entry) - 1] = 0;
        error = list_add(artifacts, entry);
        if (!error) error = rec_save(target, full_name, artifacts);
        if (error) { DeleteFileW(file); return error; }
        APPX_STEP(env, "link-claimed");
        hr = write_link(file, image, dir, aumid);
        hash[0] = 0;
        if (SUCCEEDED(hr) && !hex_hash_file(file, hash)) hr = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
        if (FAILED(hr)) return HRESULT_CODE(hr) ? HRESULT_CODE(hr) : ERROR_INSTALL_FAILED;
        /* the entry just added gets its hash */
        {
            SIZE_T tail = wcslen(entry) + 1;

            artifacts->units -= (DWORD)tail;
            artifacts->data[artifacts->units - 1] = 0;
            _snwprintf(entry, _countof(entry), L"lnk:%ls|%ls", name, hash);
            entry[_countof(entry) - 1] = 0;
            error = list_add(artifacts, entry);
            if (!error) error = rec_save(target, full_name, artifacts);
            if (error) return error;
        }
        APPX_STEP(env, "link-written");
    }

    /* the protocols */
    if (_snwprintf(cmd, _countof(cmd), L"\"%ls\" \"%%1\"", image) < 0) return ERROR_FILENAME_EXCED_RANGE;
    cmd[_countof(cmd) - 1] = 0;
    for (p = a->protocols; p && p < a->protocols + a->protocol_bytes / sizeof(WCHAR) && *p; p += wcslen(p) + 1)
    {
        HKEY k = NULL, sub;
        DWORD disposition;
        WCHAR def[64];

        if (!valid_scheme(p) || appxpkg_scheme_reserved(p)) continue;     /* the model's reserved list again (review M3) */
        if (machine_scheme_exists(p)) continue;                            /* the machine's handler is not replaced for the user (M3) */
        /* a key that is there, whoever made it, is not touched */
        if (RegOpenKeyExW(target->classes, p, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS)
        {
            RegCloseKey(k);
            continue;
        }
        _snwprintf(entry, _countof(entry), L"proto:%ls|%ls", p, cmd);
        entry[_countof(entry) - 1] = 0;
        error = list_add(artifacts, entry);
        if (!error) error = rec_save(target, full_name, artifacts);
        if (error) return error;
        APPX_STEP(env, "proto-recorded");
        error = RegCreateKeyExW(target->classes, p, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &k, &disposition);
        if (error == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY)
        {
            _snwprintf(def, _countof(def), L"URL:%ls", p);
            def[_countof(def) - 1] = 0;
            error = RegSetValueExW(k, NULL, 0, REG_SZ, (BYTE *)def, (DWORD)(wcslen(def) + 1) * sizeof(WCHAR));
            if (!error) error = RegSetValueExW(k, L"URL Protocol", 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
            if (!error) error = RegCreateKeyExW(k, L"shell\\open\\command", 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &sub, &disposition);
            if (!error)
            {
                error = RegSetValueExW(sub, NULL, 0, REG_SZ, (BYTE *)cmd, (DWORD)(wcslen(cmd) + 1) * sizeof(WCHAR));
                RegCloseKey(sub);
            }
        }
        if (k) RegCloseKey(k);
        /* a failure of the user's own keys (a link planted there, a key made meanwhile) leaves that protocol out; what was
         * recorded is only deleted if it is this command line */
    }
    return register_aliases(env, target, full_name, family, aumid, a, artifacts);
}

/* Does the program that COMMAND starts live in the directory of package FULL_NAME under the package root ROOT (the directory register_app
 * takes the image from: "<root>\<full name>\")? A protocol key this code made may be rewritten later by the package's own application
 * (a command line with its own switches); that key still belongs to the package: the program it starts goes with it. A command that
 * starts a program elsewhere (a directory of the same name outside the root included) is not ours; a quoted command without its closing
 * quote is not read. */
static BOOL command_in_package(const struct appx_env *env, const WCHAR *command, const WCHAR *full_name)
{
    WCHAR program[MAX_PATH * 2 + 16], prefix[MAX_PATH * 2];
    const WCHAR *end;
    size_t len, plen;

    if (!env || !env->root) return FALSE;
    if (_snwprintf(prefix, _countof(prefix), L"%ls\\%ls\\", env->root, full_name) < 0) return FALSE;
    prefix[_countof(prefix) - 1] = 0;
    plen = wcslen(prefix);
    while (*command == L' ') command++;
    if (*command == L'"')
    {
        command++;
        end = wcschr(command, L'"');
        if (!end) return FALSE;
    }
    else
        end = wcschr(command, L' ');
    len = end ? (size_t)(end - command) : wcslen(command);
    if (len <= plen || len >= _countof(program)) return FALSE;
    memcpy(program, command, len * sizeof(WCHAR));
    program[len] = 0;
    return !_wcsnicmp(program, prefix, plen);
}

/* removes what the artifacts name, as the user; what is not what was written stays (a protocol key whose command was rewritten
 * stays unless the program it starts is inside the package that goes) */
static void remove_artifacts(const struct appx_env *env, const struct appx_user_target *target, const WCHAR *artifacts, const WCHAR *full_name)
{
    const WCHAR *e, *rest;

    for (e = artifacts; e && *e; e += wcslen(e) + 1)
    {
        if (entry_is(e, L"lnk:", &rest))
        {
            WCHAR name[160], hash[80], now[65], file[MAX_PATH * 2];
            const WCHAR *bar = wcschr(rest, L'|');
            size_t nl;

            if (!bar) continue;
            nl = bar - rest;
            if (!nl || nl >= _countof(name)) continue;
            memcpy(name, rest, nl * sizeof(WCHAR));
            name[nl] = 0;
            wcsncpy(hash, bar + 1, _countof(hash) - 1);
            hash[_countof(hash) - 1] = 0;
            /* the name is one file name again, whatever the record says */
            if (wcschr(name, L'\\') || wcschr(name, L'/') || appxpkg_check_path(name, (DWORD)nl)) continue;
            if (_snwprintf(file, _countof(file), L"%ls\\%ls", target->programs, name) < 0) continue;
            file[_countof(file) - 1] = 0;
            if (hash[0])
            {
                if (hex_hash_file(file, now) && !wcscmp(now, hash)) DeleteFileW(file);
            }
            else
            {
                /* the claim never got its link: ours only while it is still empty */
                WIN32_FILE_ATTRIBUTE_DATA data;

                if (GetFileAttributesExW(file, GetFileExInfoStandard, &data) && !data.nFileSizeHigh && !data.nFileSizeLow &&
                    !(data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                    DeleteFileW(file);
            }
        }
        else if (entry_is(e, L"alias:", &rest))
        {
            WCHAR rel[300], hash[80], now[65], file[MAX_PATH * 2];
            const WCHAR *bar = wcschr(rest, L'|');
            size_t nl;

            if (!bar || !target->apps[0]) continue;
            nl = bar - rest;
            if (!nl || nl >= _countof(rel)) continue;
            memcpy(rel, rest, nl * sizeof(WCHAR));
            rel[nl] = 0;
            wcsncpy(hash, bar + 1, _countof(hash) - 1);
            hash[_countof(hash) - 1] = 0;
            if (!alias_rel_ok(rel) || _snwprintf(file, _countof(file), L"%ls\\%ls", target->apps, rel) < 0) continue;
            file[_countof(file) - 1] = 0;
            if (hash[0])
            {
                /* only the reparse point this code wrote (same data) goes */
                if (hex_hash_reparse(file, now) && !wcscmp(now, hash)) DeleteFileW(file);
            }
            else
            {
                WIN32_FILE_ATTRIBUTE_DATA data;

                if (GetFileAttributesExW(file, GetFileExInfoStandard, &data) && !data.nFileSizeHigh && !data.nFileSizeLow &&
                    !(data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                    DeleteFileW(file);
            }
        }
        else if (entry_is(e, L"proto:", &rest))
        {
            WCHAR scheme[64], cmd[MAX_PATH * 2 + 16], have[MAX_PATH * 2 + 16], path[200];
            const WCHAR *bar = wcschr(rest, L'|');
            size_t sl;
            HKEY k;
            DWORD type, size;

            if (!bar) continue;
            sl = bar - rest;
            if (sl >= _countof(scheme)) continue;
            memcpy(scheme, rest, sl * sizeof(WCHAR));
            scheme[sl] = 0;
            if (!valid_scheme(scheme)) continue;
            wcsncpy(cmd, bar + 1, _countof(cmd) - 1);
            cmd[_countof(cmd) - 1] = 0;
            _snwprintf(path, _countof(path), L"%ls\\shell\\open\\command", scheme);
            path[_countof(path) - 1] = 0;
            if (RegOpenKeyExW(target->classes, path, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS)
            {
                size = sizeof(have) - sizeof(WCHAR);
                if (RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)have, &size) == ERROR_SUCCESS && type == REG_SZ)
                {
                    have[size / sizeof(WCHAR)] = 0;
                    RegCloseKey(k);
                    if (!wcscmp(have, cmd) || command_in_package(env, have, full_name))
                    {
                        /* bottom up, each only if empty (RegDeleteKey refuses a key with subkeys) */
                        _snwprintf(path, _countof(path), L"%ls\\shell\\open\\command", scheme);
                        RegDeleteKeyW(target->classes, path);
                        _snwprintf(path, _countof(path), L"%ls\\shell\\open", scheme);
                        RegDeleteKeyW(target->classes, path);
                        _snwprintf(path, _countof(path), L"%ls\\shell", scheme);
                        RegDeleteKeyW(target->classes, path);
                        RegDeleteKeyW(target->classes, scheme);
                    }
                }
                else
                    RegCloseKey(k);
            }
        }
    }
}

/* the family folders of the aliases, after their files: only an empty folder goes (RemoveDirectory refuses any other) */
static void remove_alias_dirs(const struct appx_user_target *target, const WCHAR *artifacts)
{
    const WCHAR *e, *rest;

    for (e = artifacts; e && *e && target->apps[0]; e += wcslen(e) + 1)
        if (entry_is(e, L"adir:", &rest))
        {
            WCHAR dir[MAX_PATH * 2];

            if (!alias_rel_ok(rest) || wcschr(rest, L'\\')) continue;
            if (_snwprintf(dir, _countof(dir), L"%ls\\%ls", target->apps, rest) < 0) continue;
            dir[_countof(dir) - 1] = 0;
            RemoveDirectoryW(dir);
        }
}

/* what the user's own record says this code wrote for FULL_NAME is taken away, then the record */
static DWORD user_remove(const struct appx_env *env, const struct appx_user_target *target, const WCHAR *full_name)
{
    WCHAR *artifacts = NULL;
    DWORD error;

    error = rec_load(target, full_name, &artifacts);
    if (error && error != ERROR_FILE_NOT_FOUND) return error;
    error = appx_hook(env, "unregister-marked");
    if (error) { HeapFree(GetProcessHeap(), 0, artifacts); return error; }
    if (artifacts) { remove_artifacts(env, target, artifacts, full_name); remove_alias_dirs(target, artifacts); }
    HeapFree(GetProcessHeap(), 0, artifacts);
    error = appx_hook(env, "artifacts-removed");
    if (error) return error;
    error = RegDeleteValueW(target->records, full_name);
    return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
}

/* the links a record holds against the applications the package now lists: a record from before the machine record said "none"
 * (or after it changed) does not match and is made again */
static DWORD link_count(const WCHAR *artifacts)
{
    const WCHAR *e, *rest;
    DWORD n = 0;

    for (e = artifacts; e && *e; e += wcslen(e) + 1)
        if (entry_is(e, L"lnk:", &rest)) n++;
    return n;
}

static DWORD listed_count(const struct app *apps, DWORD count)
{
    DWORD i, n = 0;

    for (i = 0; i < count; i++)
        if (!apps[i].unlisted) n++;
    return n;
}

/* is everything the record names still there as it was written? (the link by its hash, the protocol by its command line) */
static BOOL record_intact(const struct appx_user_target *target, const WCHAR *artifacts)
{
    const WCHAR *e, *rest;
    BOOL done = FALSE;

    for (e = artifacts; e && *e; e += wcslen(e) + 1)
    {
        const WCHAR *bar;

        if (!wcscmp(e, L"done:")) done = TRUE;
        else if (entry_is(e, L"lnk:", &rest))
        {
            WCHAR name[160], now[65], file[MAX_PATH * 2];
            size_t nl;

            bar = wcschr(rest, L'|');
            if (!bar || !bar[1]) return FALSE;                  /* a claim without its link */
            nl = bar - rest;
            if (!nl || nl >= _countof(name)) return FALSE;
            memcpy(name, rest, nl * sizeof(WCHAR));
            name[nl] = 0;
            if (wcschr(name, L'\\') || wcschr(name, L'/') || appxpkg_check_path(name, (DWORD)nl)) return FALSE;
            if (_snwprintf(file, _countof(file), L"%ls\\%ls", target->programs, name) < 0) return FALSE;
            file[_countof(file) - 1] = 0;
            if (!hex_hash_file(file, now) || wcscmp(now, bar + 1)) return FALSE;
        }
        else if (entry_is(e, L"alias:", &rest))
        {
            WCHAR rel[300], now[65], file[MAX_PATH * 2];
            size_t nl;

            bar = wcschr(rest, L'|');
            if (!bar) return FALSE;
            nl = bar - rest;
            if (!nl || nl >= _countof(rel)) return FALSE;
            memcpy(rel, rest, nl * sizeof(WCHAR));
            rel[nl] = 0;
            if (!bar[1]) continue;              /* a name that was there or could not be written: not an alias of ours */
            if (!target->apps[0] || !alias_rel_ok(rel) || _snwprintf(file, _countof(file), L"%ls\\%ls", target->apps, rel) < 0) return FALSE;
            file[_countof(file) - 1] = 0;
            if (!hex_hash_reparse(file, now) || wcscmp(now, bar + 1)) return FALSE;
        }
        else if (entry_is(e, L"proto:", &rest))
        {
            WCHAR scheme[64], have[MAX_PATH * 2 + 16], path[200];
            HKEY k;
            DWORD type, size;
            size_t sl;

            bar = wcschr(rest, L'|');
            if (!bar) return FALSE;
            sl = bar - rest;
            if (sl >= _countof(scheme)) return FALSE;
            memcpy(scheme, rest, sl * sizeof(WCHAR));
            scheme[sl] = 0;
            if (!valid_scheme(scheme)) return FALSE;
            _snwprintf(path, _countof(path), L"%ls\\shell\\open\\command", scheme);
            path[_countof(path) - 1] = 0;
            if (RegOpenKeyExW(target->classes, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return FALSE;
            size = sizeof(have) - sizeof(WCHAR);
            if (RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)have, &size) != ERROR_SUCCESS || type != REG_SZ) { RegCloseKey(k); return FALSE; }
            RegCloseKey(k);
            have[size / sizeof(WCHAR)] = 0;
            if (wcscmp(have, bar + 1)) return FALSE;
        }
    }
    return done;                /* a record without its end mark is a registration cut by a crash */
}

/* registers FULL_NAME for the caller: its applications from the machine's record, the link and the protocols, each recorded
 * first in the user's own hive. A registration that is there as recorded is left alone (VERIFY_ONLY or not: this is idempotent). */
static DWORD user_register(const struct appx_env *env, const struct appx_user_target *target, const WCHAR *full_name)
{
    struct app *apps = NULL;
    DWORD count = 0, error, i;
    WCHAR family[260], *old = NULL;
    struct list artifacts = { NULL, 0 };

    if (!appx_valid_name(full_name) || !target || !target->classes || !target->records || !target->programs[0])
        return ERROR_INVALID_PARAMETER;
    error = load_apps(env, full_name, &apps, &count, family, _countof(family));
    if (error) return error;
    if (!appx_valid_name(family)) { free_apps(apps, count); return ERROR_PACKAGE_REPOSITORY_CORRUPTED; }
    error = rec_load(target, full_name, &old);
    if (error == ERROR_SUCCESS)
    {
        BOOL intact = old && record_intact(target, old) && link_count(old) == listed_count(apps, count);

        HeapFree(GetProcessHeap(), 0, old);
        if (intact) { free_apps(apps, count); return ERROR_SUCCESS; }
        /* what an earlier try, a removal or the user left is cleaned first */
        error = user_remove(env, target, full_name);
        if (error) { free_apps(apps, count); return error; }
    }
    else if (error != ERROR_FILE_NOT_FOUND) { free_apps(apps, count); return error; }
    error = rec_save(target, full_name, &artifacts);
    if (!error) error = appx_hook(env, "user-registering");
    for (i = 0; !error && i < count; i++)
        error = register_app(env, target, full_name, family, &apps[i], &artifacts);
    if (!error) error = appx_hook(env, "artifacts-written");
    if (!error) error = list_add(&artifacts, L"done:");
    if (!error) error = rec_save(target, full_name, &artifacts);
    free_apps(apps, count);
    HeapFree(GetProcessHeap(), 0, artifacts.data);
    if (error == ERROR_PROCESS_ABORTED) return error;          /* a "crash": nothing is cleaned */
    if (error) user_remove(env, target, full_name);            /* undo as far as it goes; the key stays pending */
    return error;
}

/* ---- the sync ---- */

struct keyset
{
    WCHAR names[APPX_LOGON_MAX][200];
    DWORD states[APPX_LOGON_MAX];
    DWORD count;
};

static BOOL collect_key(void *context, const WCHAR *full_name, DWORD state)
{
    struct keyset *k = context;

    if (k->count < APPX_LOGON_MAX && wcslen(full_name) < 200)
    {
        wcscpy(k->names[k->count], full_name);
        k->states[k->count++] = state;
    }
    return TRUE;
}

DWORD appx_user_sync(const struct appx_env *env, const WCHAR *sid, const struct appx_user_target *target,
                     const struct appx_user_channel *channel)
{
    struct keyset *k;
    DWORD error, i, result = ERROR_SUCCESS;

    if (!env || !appx_valid_sid(sid) || !target || !channel || !channel->list || !channel->report) return ERROR_INVALID_PARAMETER;
    k = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*k));
    if (!k) return ERROR_OUTOFMEMORY;
    error = channel->list(channel->context, collect_key, k);
    for (i = 0; !error && i < k->count; i++)
    {
        DWORD e;

        if (k->states[i] == APPX_USER_REGISTERED || k->states[i] == APPX_USER_PENDING_REG)
        {
            e = user_register(env, target, k->names[i]);
            if (e == ERROR_PROCESS_ABORTED) { result = e; break; }
            /* a package the machine does not hold as staged any more has nothing to register: the machine part cleans its key */
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PACKAGES_IN_USE) continue;
            if (e) { result = e; continue; }
            if (k->states[i] == APPX_USER_PENDING_REG) e = channel->report(channel->context, k->names[i], APPX_REPORT_REGISTERED);
        }
        else
        {
            e = user_remove(env, target, k->names[i]);
            if (e == ERROR_PROCESS_ABORTED) { result = e; break; }
            if (!e) e = channel->report(channel->context, k->names[i], APPX_REPORT_REMOVED);
        }
        if (e == ERROR_PROCESS_ABORTED) { result = e; break; }
        if (e) result = e;
    }
    HeapFree(GetProcessHeap(), 0, k);
    return error ? error : result;
}
