/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service's registry store and its journal
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 *   HKLM\SOFTWARE\ReactOS\Nitro\Appx
 *     Version                   DWORD 1
 *     Packages, Users, Registered, Provisioned, Deprovisioned, Removed, Journal
 *   Registered\<SID>\<FullName>: an empty key that exists while the user has the package registered (State 1 in Users); the
 *   process start of that user reads it (the execution alias check). Registered\<SID> gives that user read.
 * Only the service (SYSTEM) writes it; administrators read it; users read Packages and Provisioned.
 */

#include <windows.h>
#include <sddl.h>
#include <winerror.h>
#include <stdio.h>
#include <string.h>
#include "appxcore.h"

/* SYSTEM everything, administrators read; users read on the two keys applications look at */
#define SDDL_PRIVATE    L"D:P(A;OICI;KA;;;SY)(A;OICI;KR;;;BA)"
#define SDDL_PUBLIC     L"D:P(A;OICI;KA;;;SY)(A;OICI;KR;;;BA)(A;OICI;KR;;;BU)"

/* A store made for a test (a ROOT other than the service's) gives the administrators full access, so that a program
 * that runs as an administrator and not as SYSTEM can build and delete one. The service's store is the one above. */
#define SDDL_PRIVATE_TEST   L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)"
#define SDDL_PUBLIC_TEST    L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KR;;;BU)"

static const struct { PCWSTR name; BOOL users_read; } g_subkeys[] =
{
    { L"Packages", TRUE },
    { L"Users", FALSE },
    { L"Registered", FALSE },
    { L"Provisioned", TRUE },
    { L"Deprovisioned", FALSE },
    { L"Removed", FALSE },
    { L"Journal", FALSE },
};

static PCWSTR sddl_for(BOOL test, BOOL users_read)
{
    if (test) return users_read ? SDDL_PUBLIC_TEST : SDDL_PRIVATE_TEST;
    return users_read ? SDDL_PUBLIC : SDDL_PRIVATE;
}

static DWORD build_path(const WCHAR *root, const WCHAR *sub, WCHAR *out, DWORD count)
{
    int n = _snwprintf(out, count, L"%ls%ls%ls", root ? root : APPX_STORE_ROOT, sub ? L"\\" : L"", sub ? sub : L"");

    if (n < 0 || (DWORD)n >= count) return ERROR_FILENAME_EXCED_RANGE;
    return ERROR_SUCCESS;
}

/* The keys above the store's own (SOFTWARE\ReactOS\Nitro, that other parts of the system use as well) are made, when missing,
 * with the security they inherit, as any other program would make them: RegCreateKeyEx gives every key it creates on the way the
 * descriptor it is passed, so the store's own descriptor is given only to the last key, made here when its parent is there. */
static DWORD make_parent(const WCHAR *path)
{
    WCHAR parent[512];
    const WCHAR *last = wcsrchr(path, L'\\');
    DWORD disposition, error;
    HKEY key;

    if (!last) return ERROR_SUCCESS;
    if ((size_t)(last - path) >= _countof(parent)) return ERROR_FILENAME_EXCED_RANGE;
    memcpy(parent, path, (last - path) * sizeof(WCHAR));
    parent[last - path] = 0;
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, parent, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_QUERY_VALUE, NULL, &key, &disposition);
    if (error == ERROR_SUCCESS) RegCloseKey(key);
    return error;
}

/* creates (or opens) the key and sets its DACL, protected; the keys above it keep (or get) the security they inherit */
static DWORD make_key(const WCHAR *path, const WCHAR *sddl, HKEY *key, BOOL *created)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    DWORD disposition, error;

    error = make_parent(path);
    if (error) return error;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return GetLastError();
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS | WRITE_DAC, &sa, key,
                            &disposition);
    if (error == ERROR_SUCCESS)
    {
        *created = disposition == REG_CREATED_NEW_KEY;
        /* a key that was there is brought to the rule as well */
        error = RegSetKeySecurity(*key, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sa.lpSecurityDescriptor);
        if (error != ERROR_SUCCESS) RegCloseKey(*key);
    }
    LocalFree(sa.lpSecurityDescriptor);
    return error;
}

DWORD appx_store_open(const WCHAR *root)
{
    WCHAR path[512];
    HKEY key;
    BOOL created;
    DWORD error, version, size, type, i;

    error = build_path(root, NULL, path, _countof(path));
    if (error) return error;
    /* a store of a version we do not know is left alone */
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key);
    if (error == ERROR_SUCCESS)
    {
        size = sizeof(version);
        if (RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&version, &size) == ERROR_SUCCESS)
        {
            RegCloseKey(key);
            if (type != REG_DWORD || version != APPX_STORE_VERSION) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
        }
        else
            RegCloseKey(key);
    }
    error = make_key(path, sddl_for(root != NULL, FALSE), &key, &created);
    if (error) return error;
    size = sizeof(version);
    if (RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&version, &size) != ERROR_SUCCESS)
    {
        version = APPX_STORE_VERSION;
        error = RegSetValueExW(key, L"Version", 0, REG_DWORD, (BYTE *)&version, sizeof(version));
    }
    RegCloseKey(key);
    if (error) return error;
    for (i = 0; i < _countof(g_subkeys); i++)
    {
        error = build_path(root, g_subkeys[i].name, path, _countof(path));
        if (error) return error;
        error = make_key(path, sddl_for(root != NULL, g_subkeys[i].users_read), &key, &created);
        if (error) return error;
        RegCloseKey(key);
    }
    return ERROR_SUCCESS;
}

/* ---- the journal ---- */

static void guid_name(const GUID *id, WCHAR *name)
{
    _snwprintf(name, 40, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", id->Data1, id->Data2, id->Data3, id->Data4[0],
               id->Data4[1], id->Data4[2], id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
    name[39] = 0;
}

static DWORD journal_path(const WCHAR *root, const GUID *id, WCHAR *out, DWORD count)
{
    WCHAR name[40], sub[64];

    guid_name(id, name);
    _snwprintf(sub, _countof(sub), L"Journal\\%ls", name);
    sub[_countof(sub) - 1] = 0;
    return build_path(root, sub, out, count);
}

static DWORD set_dword(HKEY key, PCWSTR name, DWORD value)
{
    return RegSetValueExW(key, name, 0, REG_DWORD, (BYTE *)&value, sizeof(value));
}

static DWORD set_string(HKEY key, PCWSTR name, PCWSTR value)
{
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (DWORD)(wcslen(value) + 1) * sizeof(WCHAR));
}

DWORD appx_journal_begin(const WCHAR *root, const GUID *id, DWORD kind, const WCHAR *target, const WCHAR *user_sid)
{
    WCHAR path[600];
    HKEY key;
    DWORD error, disposition;
    FILETIME now;

    error = journal_path(root, id, path, _countof(path));
    if (error) return error;
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &key, &disposition);
    if (error) return error;
    if (disposition != REG_CREATED_NEW_KEY)
    {
        RegCloseKey(key);
        return ERROR_ALREADY_EXISTS;
    }
    GetSystemTimeAsFileTime(&now);
    error = set_dword(key, L"Kind", kind);
    if (!error) error = set_dword(key, L"Step", 0);
    if (!error) error = set_string(key, L"Target", target);
    if (!error) error = set_string(key, L"User", user_sid);
    if (!error) error = RegSetValueExW(key, L"Started", 0, REG_QWORD, (BYTE *)&now, sizeof(now));
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    if (error) appx_journal_end(root, id);
    return error;
}

DWORD appx_journal_step(const WCHAR *root, const GUID *id, DWORD step)
{
    WCHAR path[600];
    HKEY key;
    DWORD error;

    error = journal_path(root, id, path, _countof(path));
    if (error) return error;
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &key);
    if (error) return error;
    error = set_dword(key, L"Step", step);
    if (!error) error = RegFlushKey(key);
    RegCloseKey(key);
    return error;
}

DWORD appx_journal_end(const WCHAR *root, const GUID *id)
{
    WCHAR path[600];
    DWORD error;

    error = journal_path(root, id, path, _countof(path));
    if (error) return error;
    return RegDeleteKeyW(HKEY_LOCAL_MACHINE, path);
}

/* reads COUNT hexadecimal digits at *P (upper or lower case) */
static BOOL hex(const WCHAR **p, DWORD count, DWORD *value)
{
    DWORD v = 0;

    while (count--)
    {
        WCHAR c = *(*p)++;

        v <<= 4;
        if (c >= L'0' && c <= L'9') v |= c - L'0';
        else if (c >= L'a' && c <= L'f') v |= c - L'a' + 10;
        else if (c >= L'A' && c <= L'F') v |= c - L'A' + 10;
        else return FALSE;
    }
    *value = v;
    return TRUE;
}

static BOOL parse_guid(const WCHAR *name, GUID *id)
{
    static const BYTE dashes[] = { 9, 14, 19, 24 };
    const WCHAR *p = name + 1;
    DWORD d1, d2, d3, b[8], i;

    if (wcslen(name) != 38 || name[0] != L'{' || name[37] != L'}') return FALSE;
    for (i = 0; i < 4; i++)
        if (name[dashes[i]] != L'-') return FALSE;
    if (!hex(&p, 8, &d1) || *p++ != L'-' || !hex(&p, 4, &d2) || *p++ != L'-' || !hex(&p, 4, &d3) || *p++ != L'-' ||
        !hex(&p, 2, &b[0]) || !hex(&p, 2, &b[1]) || *p++ != L'-')
        return FALSE;
    for (i = 2; i < 8; i++)
        if (!hex(&p, 2, &b[i])) return FALSE;
    id->Data1 = d1;
    id->Data2 = (WORD)d2;
    id->Data3 = (WORD)d3;
    for (i = 0; i < 8; i++) id->Data4[i] = (BYTE)b[i];
    return TRUE;
}

/* a REG_SZ value of a journal entry, whole (a target may have 32767 units), NUL-terminated; "" when it is missing, of
 * another type or too long; NULL only when there is no memory */
static WCHAR *read_string(HKEY key, PCWSTR name)
{
    DWORD size = 0, type, got;
    WCHAR *s;

    if (RegQueryValueExW(key, name, NULL, &type, NULL, &size) != ERROR_SUCCESS || type != REG_SZ ||
        size > (32768 + 1) * sizeof(WCHAR))
        size = 0;
    s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + sizeof(WCHAR));
    if (!s || !size) return s;
    got = size;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)s, &got) != ERROR_SUCCESS || type != REG_SZ || got > size)
        got = 0;
    s[got / sizeof(WCHAR)] = 0;
    return s;
}

DWORD appx_journal_recover(const WCHAR *root, appx_journal_handler handler, void *context)
{
    WCHAR path[512], name[64], *target, *user;
    HKEY journal, entry;
    DWORD error, index = 0, length;

    error = build_path(root, L"Journal", path, _countof(path));
    if (error) return error;
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | DELETE, &journal);
    if (error) return error;
    for (;;)
    {
        GUID id;
        DWORD kind = 0, step = 0, size, type;

        length = _countof(name);
        error = RegEnumKeyExW(journal, index, name, &length, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        /* only names the service made are looked at; anything else stays where it is */
        if (!parse_guid(name, &id)) { index++; continue; }
        if (RegOpenKeyExW(journal, name, 0, KEY_QUERY_VALUE, &entry) != ERROR_SUCCESS) { index++; continue; }
        /* an entry cut by a crash between its creation and its flush has some values only: kind 0 then (nothing of
         * the operation was done, the entry is flushed before the first effect) */
        size = sizeof(kind);
        if (RegQueryValueExW(entry, L"Kind", NULL, &type, (BYTE *)&kind, &size) != ERROR_SUCCESS || type != REG_DWORD) kind = 0;
        size = sizeof(step);
        if (RegQueryValueExW(entry, L"Step", NULL, &type, (BYTE *)&step, &size) != ERROR_SUCCESS || type != REG_DWORD) step = 0;
        target = read_string(entry, L"Target");
        user = read_string(entry, L"User");
        RegCloseKey(entry);
        if (!target || !user)
        {
            HeapFree(GetProcessHeap(), 0, target);
            HeapFree(GetProcessHeap(), 0, user);
            error = ERROR_OUTOFMEMORY;
            break;
        }
        if (!target[0] || !user[0]) kind = 0;
        if (handler(context, &id, kind, step, target, user))
            RegDeleteKeyW(journal, name);
        else
            index++;
        HeapFree(GetProcessHeap(), 0, target);
        HeapFree(GetProcessHeap(), 0, user);
    }
    RegCloseKey(journal);
    return error;
}
