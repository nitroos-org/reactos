/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a standard user may keep staged, and the removal of packages that nobody registered
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Nothing is counted in the store: the charge of a user is worked out from the package records each time it is needed, under the lock
 * every operation runs under, so it cannot differ from the store after a crash and needs no journal of its own. A package is charged to
 * the user who staged it (StagedBy) while it is staged and no user has registered it and no provisioning names it.
 */

#include <windows.h>
#include <winerror.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"

static ULONGLONG file_time_value(const FILETIME *t)
{
    return ((ULONGLONG)t->dwHighDateTime << 32) | t->dwLowDateTime;
}

/* what the sweep and the charge read of a package record */
struct meta
{
    DWORD state;
    WCHAR family[260];
    WCHAR staged_by[200];
    BOOL has_by;
    ULONGLONG bytes;
    ULONGLONG staged_time;
    BOOL has_time;
};

static BOOL read_meta(const struct appx_env *env, HKEY packages, const WCHAR *name, struct meta *m)
{
    HKEY key;
    DWORD type, size;
    BOOL ok = FALSE;

    memset(m, 0, sizeof(*m));
    if (RegOpenKeyExW(packages, name, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return FALSE;
    size = sizeof(m->state);
    if (RegQueryValueExW(key, L"State", NULL, &type, (BYTE *)&m->state, &size) == ERROR_SUCCESS && type == REG_DWORD)
    {
        ok = TRUE;
        size = sizeof(m->family) - sizeof(WCHAR);
        if (RegQueryValueExW(key, L"Family", NULL, &type, (BYTE *)m->family, &size) != ERROR_SUCCESS || type != REG_SZ) m->family[0] = 0;
        size = sizeof(m->staged_by) - sizeof(WCHAR);
        m->has_by = RegQueryValueExW(key, L"StagedBy", NULL, &type, (BYTE *)m->staged_by, &size) == ERROR_SUCCESS && type == REG_SZ;
        if (!m->has_by) m->staged_by[0] = 0;
        size = sizeof(m->bytes);
        if (RegQueryValueExW(key, L"StagedBytes", NULL, &type, (BYTE *)&m->bytes, &size) != ERROR_SUCCESS || type != REG_QWORD) m->bytes = 0;
        size = sizeof(m->staged_time);
        m->has_time = RegQueryValueExW(key, L"StagedTime", NULL, &type, (BYTE *)&m->staged_time, &size) == ERROR_SUCCESS && type == REG_QWORD;
    }
    RegCloseKey(key);
    return ok;
}

static DWORD open_packages(const struct appx_env *env, HKEY *packages)
{
    WCHAR path[700];
    DWORD error = appx_store_path(env, L"Packages", NULL, NULL, path, _countof(path));

    return error ? error : RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, packages);
}

DWORD appx_pkg_charge(const struct appx_env *env, const WCHAR *sid, DWORD *count, ULONGLONG *bytes)
{
    HKEY packages;
    WCHAR name[260];
    DWORD error, index = 0, len;

    *count = 0;
    *bytes = 0;
    if (!appx_valid_sid(sid)) return ERROR_INVALID_PARAMETER;
    error = open_packages(env, &packages);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    /* every record, with no cap: a count that left some out would let a user over the limit */
    for (;;)
    {
        struct meta m;
        BOOL in_use;

        len = _countof(name);
        error = RegEnumKeyExW(packages, index++, name, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_name(name) || !read_meta(env, packages, name, &m)) continue;
        if (m.state != APPX_PKG_STAGED || !m.has_by || _wcsicmp(m.staged_by, sid)) continue;
        error = appx_pkg_in_use(env, name, m.family[0] ? m.family : NULL, &in_use);
        if (error) break;
        if (in_use) continue;
        (*count)++;
        if (*bytes > ~0ULL - m.bytes) *bytes = ~0ULL;
        else *bytes += m.bytes;
    }
    RegCloseKey(packages);
    return error;
}

ULONGLONG appx_quota_limit_bytes(const struct appx_env *env)
{
    ULARGE_INTEGER free_to_caller, total, free_total;
    ULONGLONG limit = APPX_QUOTA_BYTES_MAX;

    /* a volume that cannot be asked is not a volume without a limit */
    if (env && env->staging && GetDiskFreeSpaceExW(env->staging, &free_to_caller, &total, &free_total) && total.QuadPart / APPX_QUOTA_VOLUME_DIVISOR < limit)
        limit = total.QuadPart / APPX_QUOTA_VOLUME_DIVISOR;
    return limit;
}

static BOOL over_limit(DWORD count, ULONGLONG bytes, ULONGLONG new_bytes, ULONGLONG limit)
{
    return count + 1 > APPX_QUOTA_PACKAGES || bytes > limit || new_bytes > limit - bytes;
}

DWORD appx_quota_check(const struct appx_env *env, const WCHAR *sid, ULONGLONG new_bytes)
{
    ULONGLONG bytes, limit = appx_quota_limit_bytes(env);
    DWORD count, removed, error;

    error = appx_pkg_charge(env, sid, &count, &bytes);
    if (error) return error;
    if (!over_limit(count, bytes, new_bytes, limit)) return ERROR_SUCCESS;
    /* what this user staged and nobody took in a week goes first (never another user's package: a Stage of one user does not remove the
     * packages of another); a package that is larger than the limit by itself is refused without touching anything */
    if (new_bytes > limit) return ERROR_INSTALL_OUT_OF_DISK_SPACE;
    error = appx_sweep(env, sid, APPX_SWEEP_BATCH, NULL, &removed);
    if (error) return error;
    error = appx_pkg_charge(env, sid, &count, &bytes);
    if (error) return error;
    return over_limit(count, bytes, new_bytes, limit) ? ERROR_INSTALL_OUT_OF_DISK_SPACE : ERROR_SUCCESS;
}

/* ---- the sweep ---- */

static BOOL user_pending_cb(void *context, const WCHAR *sid, DWORD state)
{
    (void)sid;
    if (state == APPX_USER_REGISTERED || state == APPX_USER_PENDING_UNREG || state == APPX_USER_PENDING_REG) *(BOOL *)context = TRUE;
    return !*(BOOL *)context;
}

/* a journal entry that names the package: an operation is on it (none can be while the lock is held; the guard is for an operation that one day
 * writes its entry outside the lock) */
static BOOL journal_names(const struct appx_env *env, const WCHAR *full_name)
{
    HKEY journal, entry;
    WCHAR path[700], id[80], target[300];
    DWORD index = 0, len, type, size;
    BOOL found = FALSE;

    if (appx_store_path(env, L"Journal", NULL, NULL, path, _countof(path)) != ERROR_SUCCESS) return TRUE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &journal) != ERROR_SUCCESS) return FALSE;
    for (;;)
    {
        len = _countof(id);
        if (RegEnumKeyExW(journal, index++, id, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (RegOpenKeyExW(journal, id, 0, KEY_QUERY_VALUE, &entry) != ERROR_SUCCESS) continue;
        size = sizeof(target) - sizeof(WCHAR);
        if (RegQueryValueExW(entry, L"Target", NULL, &type, (BYTE *)target, &size) == ERROR_SUCCESS && type == REG_SZ)
        {
            target[size / sizeof(WCHAR)] = 0;
            if (!_wcsicmp(target, full_name)) found = TRUE;
        }
        RegCloseKey(entry);
        if (found) break;
    }
    RegCloseKey(journal);
    return found;
}

/* all of the conditions, read now */
static BOOL sweepable(const struct appx_env *env, HKEY packages, const WCHAR *name, const WCHAR *only_sid, ULONGLONG now)
{
    struct meta m;
    BOOL pending = FALSE, in_use = FALSE;

    if (!read_meta(env, packages, name, &m) || m.state != APPX_PKG_STAGED) return FALSE;
    if (only_sid && (!m.has_by || _wcsicmp(m.staged_by, only_sid))) return FALSE;
    /* a record without a time is older than any limit; a time in the future (the clock was set back) is no age at all */
    if (m.has_time && (m.staged_time > now || now - m.staged_time < APPX_SWEEP_AGE)) return FALSE;
    if (appx_pkg_users(env, name, user_pending_cb, &pending) != ERROR_SUCCESS || pending) return FALSE;
    if (appx_pkg_in_use(env, name, m.family[0] ? m.family : NULL, &in_use) != ERROR_SUCCESS || in_use) return FALSE;
    return !journal_names(env, name);
}

DWORD appx_sweep(const struct appx_env *env, const WCHAR *only_sid, DWORD max, HANDLE stop, DWORD *removed)
{
    HKEY packages;
    WCHAR (*names)[260];
    DWORD error, index = 0, len, count = 0, i;
    FILETIME ft;
    ULONGLONG now;

    *removed = 0;
    if (only_sid && !appx_valid_sid(only_sid)) return ERROR_INVALID_PARAMETER;
    if (!max) return ERROR_SUCCESS;
    names = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)max * sizeof(*names));
    if (!names) return ERROR_OUTOFMEMORY;
    GetSystemTimeAsFileTime(&ft);
    now = file_time_value(&ft);
    error = open_packages(env, &packages);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) { HeapFree(GetProcessHeap(), 0, names); return ERROR_SUCCESS; }
    if (error) { HeapFree(GetProcessHeap(), 0, names); return error; }
    /* the candidates first: the removals change the keys that are being listed; the rest are for the next pass */
    while (count < max)
    {
        len = 260;
        error = RegEnumKeyExW(packages, index++, names[count], &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (appx_valid_name(names[count]) && sweepable(env, packages, names[count], only_sid, now)) count++;
    }
    if (!error && count) error = appx_hook(env, "sweep-begun");
    for (i = 0; !error && i < count; i++)
    {
        DWORD r;

        if (stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) break;
        /* read again, now: nothing is taken from the list that was made before */
        if (!sweepable(env, packages, names[i], only_sid, now)) continue;
        r = appx_pkg_remove_files(env, names[i]);
        if (r == ERROR_PROCESS_ABORTED) { error = r; break; }
        if (r == ERROR_SUCCESS)
        {
            (*removed)++;
            error = appx_hook(env, "sweep-removed");
        }
    }
    if (!error && count) error = appx_hook(env, "sweep-done");
    RegCloseKey(packages);
    HeapFree(GetProcessHeap(), 0, names);
    return error;
}
