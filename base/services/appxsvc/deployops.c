/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registration and removal as journaled operations, and the start-up recovery (DESIGN 2.4, 2.9)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The order of a removal is: journal, the user's registration (the key marked, its artifacts removed as the user, the
 * key deleted), then, if nothing registers or provisions the package any more, the file phase (the package key State 2,
 * the directory renamed to <staging>\{guid}.del, deleted, the package key deleted), then the journal entry deleted. A
 * crash leaves the package registered or not, and files are never deleted while a registered user's key (State 1) or a
 * Provisioned entry points at them. What a crash leaves is finished by appx_recover at the next start.
 */

#include <windows.h>
#include <winerror.h>
#include <rpc.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxsvc_s.h"

#ifndef ERROR_PACKAGES_IN_USE
#define ERROR_PACKAGES_IN_USE 15618L
#endif

/* ---- the file phase ---- */

DWORD appx_pkg_remove_files(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR family[260], del[48];
    DWORD state, error, retired;
    BOOL in_use;
    GUID id;

    if (!appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_pkg_query(env, full_name, &state, NULL, family, _countof(family));
    if (error == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    error = appx_pkg_in_use(env, full_name, family[0] ? family : NULL, &in_use);
    if (error) return error;
    if (in_use) return ERROR_PACKAGES_IN_USE;
    /* from here the package is being removed: a key with State 2 is retried at every start */
    error = appx_pkg_set_state(env, full_name, APPX_PKG_REMOVING);
    if (error) return error;
    APPX_STEP(env, "package-removing");
    /* what the package made on the machine goes before its files (a failure leaves State 2: retried at the next start) */
    error = appx_extras_remove(env, full_name);
    if (error) return error;
    APPX_STEP(env, "extras-removed");
    if (UuidCreate(&id) != RPC_S_OK && UuidCreate(&id) != RPC_S_UUID_LOCAL_ONLY) return ERROR_GEN_FAILURE;
    retired = appx_dir_retire(env, full_name, &id, del);
    APPX_STEP(env, "dir-retired");
    if (retired == ERROR_SUCCESS)
    {
        /* the directory has a name of the service's own now; what cannot be deleted (a mapped image) stays there and is
         * deleted by the staging clean at the next start; the package is gone for everybody */
        appx_delete_tree(env->staging, del);
        APPX_STEP(env, "files-deleted");
    }
    else if (retired == ERROR_FILE_NOT_FOUND)
    {
        /* no directory (a crash cut an earlier removal after the rename) */
    }
    else
    {
        /* the file system refused the rename (something below is open): delete in place, as far as it goes; the key stays
         * State 2 until the directory is gone */
        error = appx_delete_tree(env->root, full_name);
        APPX_STEP(env, "files-deleted");
        if (error) return ERROR_SUCCESS;
    }
    error = appx_pkg_delete(env, full_name);
    APPX_STEP(env, "record-deleted");
    return error;
}

/* ---- the operations ---- */

static DWORD begin(const struct appx_env *env, const GUID *op, DWORD kind, const WCHAR *full_name, const WCHAR *sid)
{
    DWORD error = appx_journal_begin(env->store, op, kind, full_name, sid);

    if (error) return error;
    return appx_hook(env, "journal-begun");
}

/* Registers for ONE user (the caller's key, State 4); no call registers a package for another user, others get it only
 * through the provisioning at their logon (measured on Windows 10, W37-10). */
DWORD appx_op_register(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name,
                       BOOL caller_administrator)
{
    DWORD error, state, user_state;
    WCHAR family[260];

    if (!env || !op || !appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_pkg_query(env, full_name, &state, NULL, family, _countof(family));
    if (error) return error;
    if (state != APPX_PKG_STAGED) return ERROR_PACKAGES_IN_USE;
    /* a package with a service or firewall rules is an administrator's to take (review 3c M1; 0x80073D19 expected on Windows) */
    if (!caller_administrator && appx_extras_present(env, full_name)) return APPX_E_ELEVATION_REQUIRED;
    error = begin(env, op, APPXSVC_OP_REGISTER, full_name, sid);
    if (error) return error;
    error = appx_user_get(env, sid, full_name, &user_state, NULL, NULL);
    if (error == ERROR_FILE_NOT_FOUND || (!error && user_state != APPX_USER_REGISTERED && user_state != APPX_USER_PENDING_REG))
        error = appx_user_set(env, sid, full_name, APPX_USER_PENDING_REG, NULL, 0);
    /* a user who registers a package again no longer has it marked as removed from the provisioned set */
    if (!error && appx_valid_name(family)) appx_removed_delete(env, sid, family);
    if (!error) error = appx_hook(env, "register-pending");
    if (error == ERROR_PROCESS_ABORTED) return error;
    appx_journal_end(env->store, op);
    if (!error) appx_extras_start(env, full_name);
    return error;
}

/* the machine part of the report: only SID's own key (E1: the report is the user's word, it clears a pending flag and nothing else) */
DWORD appx_machine_report(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD outcome)
{
    DWORD error, state, pkg_state;

    if (!env || !appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_user_get(env, sid, full_name, &state, NULL, NULL);
    if (error == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    if (outcome == APPX_REPORT_REGISTERED)
    {
        if (state != APPX_USER_PENDING_REG) return ERROR_SUCCESS;
        if (appx_pkg_query(env, full_name, &pkg_state, NULL, NULL, 0) || pkg_state != APPX_PKG_STAGED) return ERROR_SUCCESS;
        return appx_user_set(env, sid, full_name, APPX_USER_REGISTERED, NULL, 0);
    }
    if (outcome == APPX_REPORT_REMOVED)
    {
        if (state == APPX_USER_REGISTERED || state == APPX_USER_PENDING_REG) return ERROR_SUCCESS;
        return appx_user_delete(env, sid, full_name);
    }
    return ERROR_INVALID_PARAMETER;
}

struct mark
{
    const struct appx_env *env;
    const WCHAR *full_name;
    const WCHAR *own;
    DWORD error;
};

static BOOL mark_pending(void *context, const WCHAR *sid, DWORD state)
{
    struct mark *m = context;

    if ((state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_REG) || !_wcsicmp(sid, m->own)) return TRUE;
    m->error = appx_user_set(m->env, sid, m->full_name, APPX_USER_PENDING_UNREG, NULL, 0);
    return m->error == ERROR_SUCCESS;
}

/* "for all users": every other registered user's key is marked pending, and a provisioned entry that names this package
 * goes (with the Deprovisioned marker), because a package removed for all users must not come back at the next logon */
static DWORD all_users_phase(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, BOOL op_hooks)
{
    struct mark m;
    WCHAR family[260], cur[260];
    DWORD error;

    m.env = env;
    m.full_name = full_name;
    m.own = sid;
    m.error = ERROR_SUCCESS;
    error = appx_pkg_users(env, full_name, mark_pending, &m);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) error = ERROR_SUCCESS;
    if (!error) error = m.error;
    if (!error && op_hooks) error = appx_hook(env, "others-marked");
    if (error) return error;
    if (appx_pkg_query(env, full_name, NULL, NULL, family, _countof(family)) == ERROR_SUCCESS && appx_valid_name(family) &&
        appx_provisioned_get(env, family, cur, _countof(cur)) == ERROR_SUCCESS && !_wcsicmp(cur, full_name))
    {
        error = appx_deprovisioned_set(env, family);
        if (!error) error = appx_provisioned_delete(env, family);
        if (!error && op_hooks) error = appx_hook(env, "provision-dropped");
    }
    return error;
}

/* Remove for all users also drops the family's provisioned entry; a later Stage leaves a staged package only (measured on
 * Windows 10, W37-07c). */
DWORD appx_op_remove(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name, BOOL all_users,
                     BOOL caller_administrator)
{
    DWORD error, state, user_state;
    WCHAR family[260], cur[260];

    if (!env || !op || !appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    error = appx_pkg_query(env, full_name, &state, NULL, family, _countof(family));
    if (error) return error;
    /* the last holder's removal deletes the package's service and rules: not for a standard user (review 3c M1), unless this removal
     * cannot be the one that deletes them: a removal for the caller himself (never all users) of a package the provisioning keeps
     * (Provisioned\<Family> names it, the test appx_pkg_remove_files makes too) leaves the package staged with its service and rules.
     * The test and the removal are one queue step: every writer of the Provisioned entry (provision, deprovision, the removal for all
     * users, the recovery at start) runs under the queue's operation lock, so the entry cannot change between the two. */
    if (!caller_administrator && appx_extras_present(env, full_name))
    {
        BOOL kept = FALSE;

        if (all_users || appx_pkg_provisioned(env, full_name, family, &kept) != ERROR_SUCCESS || !kept)
            return APPX_E_ELEVATION_REQUIRED;
    }
    error = appx_user_get(env, sid, full_name, &user_state, NULL, NULL);
    if (error == ERROR_FILE_NOT_FOUND && !all_users) return ERROR_FILE_NOT_FOUND;
    if (error && error != ERROR_FILE_NOT_FOUND) return error;
    error = begin(env, op, all_users ? APPXSVC_OP_REMOVE_ALL_USERS : APPXSVC_OP_REMOVE, full_name, sid);
    if (error) return error;
    /* a user who removes a provisioned package for themselves is not given it again at logon (marker first: a crash
     * after it leaves a registered user with a marker, which only matters once they are unregistered) */
    if (!all_users && appx_valid_name(family) && appx_provisioned_get(env, family, cur, _countof(cur)) == ERROR_SUCCESS)
    {
        error = appx_removed_set(env, sid, family);
        if (!error) error = appx_hook(env, "removed-marked");
        if (error) goto done;
    }
    /* the caller's own key: removal pending (its user part follows in the caller's process, or at its next logon) */
    error = appx_user_get(env, sid, full_name, &user_state, NULL, NULL);
    if (!error && user_state != APPX_USER_PENDING_UNREG) error = appx_user_set(env, sid, full_name, APPX_USER_PENDING_UNREG, NULL, 0);
    else if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    if (error) goto done;
    error = appx_journal_step(env->store, op, 2);
    if (!error) error = appx_hook(env, "caller-unregistered");
    if (!error && all_users) error = all_users_phase(env, sid, full_name, TRUE);
    if (!error) error = appx_journal_step(env->store, op, 3);
    if (!error)
    {
        error = appx_pkg_remove_files(env, full_name);
        /* the package is still used by another registered user: that is the answer of a removal for one user */
        if (error == ERROR_PACKAGES_IN_USE) error = ERROR_SUCCESS;
    }
done:
    if (error == ERROR_PROCESS_ABORTED) return error;
    appx_journal_end(env->store, op);
    return error;
}

/* ---- the uninstall: the last holder takes the package with it ---- */

struct holders
{
    const WCHAR *own;
    BOOL own_key;
    BOOL other;
};

static BOOL holders_cb(void *context, const WCHAR *sid, DWORD state)
{
    struct holders *h = context;

    if (!_wcsicmp(sid, h->own)) { h->own_key = TRUE; return TRUE; }
    if (state == APPX_USER_REGISTERED || state == APPX_USER_PENDING_REG) { h->other = TRUE; return FALSE; }   /* the test appx_pkg_in_use makes */
    return TRUE;
}

DWORD appx_op_uninstall(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name, BOOL caller_administrator)
{
    struct holders h;
    BOOL all_users = FALSE;
    DWORD error;

    if (!env || !op || !appx_valid_sid(sid) || !appx_valid_name(full_name)) return ERROR_INVALID_PARAMETER;
    if (caller_administrator)
    {
        h.own = sid;
        h.own_key = h.other = FALSE;
        error = appx_pkg_users_closed(env, full_name, holders_cb, &h);
        if (error && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return error;
        /* a caller with no key of its own for the package finds nothing, as in appx_op_remove: the all-users path is for a holder */
        all_users = h.own_key && !h.other;
    }
    return appx_op_remove(env, op, sid, full_name, all_users, caller_administrator);
}

/* ---- start-up recovery ---- */

struct recover
{
    const struct appx_env *env;
    BOOL abort;
};

static BOOL package_dir_exists(const struct appx_env *env, const WCHAR *full_name)
{
    WCHAR path[600];
    DWORD attr;

    if (_snwprintf(path, _countof(path), L"%ls\\%ls", env->root, full_name) < 0) return FALSE;
    path[_countof(path) - 1] = 0;
    attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES;
}

static BOOL replay(void *context, const GUID *id, DWORD kind, DWORD step, const WCHAR *target, const WCHAR *user_sid)
{
    struct recover *r = context;
    const struct appx_env *env = r->env;
    DWORD state, error;
    BOOL in_use;

    (void)id;
    if (kind == 0 || !appx_valid_name(target)) return TRUE;
    switch (kind)
    {
    case APPXSVC_OP_ADD:
    case APPXSVC_OP_STAGE:
        error = appx_pkg_query(env, target, &state, NULL, NULL, 0);
        if (step == APPX_JSTEP_RECONCILE)
        {
            /* a staged package's extras record was being rewritten (a re-add): the machine is made what the record says, nothing is deleted */
            if (!error) appx_extras_converge(env, target);
            break;
        }
        if (error == ERROR_FILE_NOT_FOUND)
        {
            /* before the commit: the directory, if the rename happened, has no record and is ours (step 2 and later) */
            if (step >= 2 && package_dir_exists(env, target))
                appx_delete_tree(env->root, target);
            appx_pkg_delete(env, target);           /* a record cut before its State */
        }
        else if (!error && step >= 2 && (kind == APPXSVC_OP_ADD || (step < 3 && appx_extras_present(env, target))))
        {
            /* an add is done when the user is registered; if not, and nobody else uses it, it goes. Only an operation that went
             * past step 1 made the package itself: a reuse add (step 1 only) found it staged and must not delete it (review M1).
             * A stage cut before its step 3 of a package with services or rules is undone as well: they may be half made. */
            if (appx_pkg_in_use(env, target, NULL, &in_use) == ERROR_SUCCESS && !in_use)
            {
                WCHAR family[260];

                if (appx_pkg_query(env, target, &state, NULL, family, _countof(family)) == ERROR_SUCCESS &&
                    appx_pkg_in_use(env, target, family[0] ? family : NULL, &in_use) == ERROR_SUCCESS && !in_use)
                    appx_pkg_remove_files(env, target);
            }
        }
        break;
    case APPXSVC_OP_REGISTER:
        /* one key write: the key is there (State 4) or not, both are consistent states; nothing to undo */
        break;
    case APPXSVC_OP_PROVISION:
        /* the entry is the commit: if it names a package of the family the provisioning stands, and the caller's
         * registration, if cut, is marked pending like a cut registration */
        {
            WCHAR full[260], family[260];

            if (!appx_valid_name(target) || appx_provisioned_get(env, target, full, _countof(full)) != ERROR_SUCCESS) break;
            if (appx_pkg_query(env, full, &state, NULL, family, _countof(family)) != ERROR_SUCCESS || _wcsicmp(family, target))
            {
                /* the entry names nothing of this family: a half-made provisioning is given back */
                appx_provisioned_delete(env, target);
                break;
            }
            appx_deprovisioned_delete(env, target);
            /* the caller's key, if the cut was before it, is not made: the caller's next logon function registers it */
        }
        break;
    case APPXSVC_OP_DEPROVISION:
        /* the marker comes first: with it, the entry goes */
        {
            BOOL marked;

            if (appx_deprovisioned_get(env, target, &marked) == ERROR_SUCCESS && marked) appx_provisioned_delete(env, target);
        }
        break;
    case APPXSVC_OP_REMOVE:
    case APPXSVC_OP_REMOVE_ALL_USERS:
        /* the caller's registration is going or gone (State 2, or no key); if it was still State 1 or 4 the removal had not
         * started and nothing is changed. Once nothing registers or provisions the package, the removal is finished; the
         * pending user's artifacts are removed at that user's next call, they need no package record. */
        error = appx_user_get(env, user_sid, target, &state, NULL, NULL);
        if (error == ERROR_FILE_NOT_FOUND || (!error && state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_REG))
        {
            /* "for all users" is finished forward: the others are marked, the provisioned entry goes */
            if (kind == APPXSVC_OP_REMOVE_ALL_USERS && appx_valid_sid(user_sid)) all_users_phase(env, user_sid, target, FALSE);
            appx_pkg_remove_files(env, target);
        }
        break;
    default:
        break;
    }
    return TRUE;
}

struct state2
{
    WCHAR names[64][200];
    BOOL cut[64];               /* a record without a State: deleted, not finished */
    DWORD count;
};

/* A user's State 4 key (registration pending) for a package whose record is gone: nobody can register it and it holds nothing.
 * The machine part turns it into State 2 (removal pending): the user's own part then removes whatever it half wrote and its
 * report deletes the key (review split L4). A State 2 key (the user part still has to clean) and a State 1 key are not touched.
 * Bounded per user; the next start takes the rest. */
struct orphan_keys
{
    const struct appx_env *env;
    WCHAR names[64][260];
    DWORD count;
};

static BOOL orphan_cb(void *context, const WCHAR *full_name, DWORD state)
{
    struct orphan_keys *o = context;

    DWORD pkg_state;

    if (state == APPX_USER_PENDING_REG && o->count < _countof(o->names) &&
        appx_pkg_query(o->env, full_name, &pkg_state, NULL, NULL, 0) == ERROR_FILE_NOT_FOUND)
        wcscpy(o->names[o->count++], full_name);
    return TRUE;
}

static DWORD sweep_user_keys(const struct appx_env *env)
{
    HKEY users;
    WCHAR path[700], sid[260];
    DWORD index = 0, len, error, i;
    struct orphan_keys *o;

    error = appx_store_path(env, L"Users", NULL, NULL, path, _countof(path));
    if (error) return error;
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &users);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (error) return error;
    o = HeapAlloc(GetProcessHeap(), 0, sizeof(*o));
    if (!o) { RegCloseKey(users); return ERROR_OUTOFMEMORY; }
    for (;;)
    {
        len = _countof(sid);
        error = RegEnumKeyExW(users, index++, sid, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!appx_valid_sid(sid)) continue;
        o->env = env;
        o->count = 0;
        appx_user_keys(env, sid, orphan_cb, o);
        for (i = 0; i < o->count; i++) appx_user_set(env, sid, o->names[i], APPX_USER_PENDING_UNREG, NULL, 0);
    }
    HeapFree(GetProcessHeap(), 0, o);
    RegCloseKey(users);
    return error;
}

DWORD appx_recover(const struct appx_env *env)
{
    struct recover r;
    HKEY packages;
    WCHAR path[700], name[260];
    DWORD error, index = 0, len, state, i;
    struct state2 *s2;
    WIN32_FIND_DATAW fd;
    HANDLE find;
    HKEY orphans = NULL;

    if (!env || !env->root || !env->staging) return ERROR_INVALID_PARAMETER;
    r.env = env;
    r.abort = FALSE;
    error = appx_journal_recover(env->store, replay, &r);
    if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;        /* no journal key: no store yet */
    if (error) return error;
    APPX_STEP(env, "journal-replayed");

    /* packages in State 2 are finished, records without a State (a crash cut the commit) are deleted */
    s2 = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s2));
    if (!s2) return ERROR_OUTOFMEMORY;
    error = appx_store_path(env, L"Packages", NULL, NULL, path, _countof(path));
    if (!error) error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ, &packages);
    if (error == ERROR_SUCCESS)
    {
        for (;;)
        {
            HKEY k;
            DWORD type, size = sizeof(state);

            len = _countof(name);
            error = RegEnumKeyExW(packages, index++, name, &len, NULL, NULL, NULL, NULL);
            if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
            if (error) break;
            if (!appx_valid_name(name) || RegOpenKeyExW(packages, name, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) continue;
            if (RegQueryValueExW(k, L"State", NULL, &type, (BYTE *)&state, &size) != ERROR_SUCCESS || type != REG_DWORD) state = 0;
            RegCloseKey(k);
            if (s2->count < _countof(s2->names) && wcslen(name) < 200 && (state == APPX_PKG_REMOVING || state == 0))
            {
                s2->cut[s2->count] = state == 0;
                wcscpy(s2->names[s2->count++], name);
            }
            if (s2->count == _countof(s2->names)) break;
        }
        RegCloseKey(packages);
    }
    else if (error == ERROR_FILE_NOT_FOUND) error = ERROR_SUCCESS;
    for (i = 0; !error && i < s2->count; i++)
    {
        if (s2->cut[i]) error = appx_pkg_delete(env, s2->names[i]);
        else
        {
            error = appx_pkg_remove_files(env, s2->names[i]);
            if (error == ERROR_PACKAGES_IN_USE) error = ERROR_SUCCESS;
        }
    }
    HeapFree(GetProcessHeap(), 0, s2);
    if (error) return error;
    APPX_STEP(env, "removals-finished");
    error = sweep_user_keys(env);
    if (error) return error;
    error = appx_registered_sync(env);
    if (error) return error;

    /* nothing in staging belongs to an operation that is still running (there is none at start) */
    error = appx_staging_clean(env);
    if (error) return error;
    APPX_STEP(env, "staging-clean");

    /* package directories that no record names are listed, never deleted (a repair install may have recreated the hive) */
    error = appx_store_path(env, L"Orphans", NULL, NULL, path, _countof(path));
    if (error) return error;
    appx_reg_delete_tree(HKEY_LOCAL_MACHINE, path);
    if (_snwprintf(path, _countof(path), L"%ls\\*", env->root) < 0) return ERROR_FILENAME_EXCED_RANGE;
    path[_countof(path) - 1] = 0;
    find = FindFirstFileW(path, &fd);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !appx_valid_name(fd.cFileName))
                continue;
            if (appx_pkg_query(env, fd.cFileName, &state, NULL, NULL, 0) == ERROR_SUCCESS) continue;
            if (!orphans)
            {
                DWORD disposition;
                WCHAR key[700];

                if (appx_store_path(env, L"Orphans", NULL, NULL, key, _countof(key)) ||
                    RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &orphans, &disposition))
                    break;
            }
            RegSetValueExW(orphans, fd.cFileName, 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    if (orphans) RegCloseKey(orphans);
    return ERROR_SUCCESS;
}
