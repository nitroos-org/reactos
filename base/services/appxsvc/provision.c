/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Provisioning for all users and the registration at a user's logon (DESIGN 2.6, 2.9)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Provision: Provisioned\<Family> = <FullName> (one package per family), Deprovisioned\<Family> deleted, and the caller
 * is registered at once (measured: the provisioning administrator has the package registered when the call returns,
 * other existing users do not get it at that point). Deprovision: Deprovisioned\<Family> written, then Provisioned\<Family>
 * deleted; users who have the package keep it, the files stay while a user is registered. Both are for an elevated
 * administrator only; CALLER_ADMINISTRATOR is the queue's flag, never anything of the package.
 *
 * The logon function registers, for the one user whose token it gets, what is provisioned and not yet theirs, and cleans
 * what other removals left for that user. It is the function the per-logon child calls.
 */

#include <windows.h>
#include <winerror.h>
#include <rpc.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"
#include "appxsvc_s.h"

static DWORD begin(const struct appx_env *env, const GUID *op, DWORD kind, const WCHAR *target, const WCHAR *sid)
{
    DWORD error = appx_journal_begin(env->store, op, kind, target, sid);

    return error ? error : appx_hook(env, "journal-begun");
}

struct find
{
    const WCHAR *family;
    WCHAR best[260];
    ULONGLONG version;
    BOOL found;
};

static BOOL find_staged(void *context, const struct appx_pkg_info *info)
{
    struct find *f = context;

    if (info->state != APPX_PKG_STAGED || _wcsicmp(info->family, f->family)) return TRUE;
    if (!f->found || info->version > f->version)
    {
        wcscpy(f->best, info->full_name);
        f->version = info->version;
        f->found = TRUE;
    }
    return TRUE;
}

DWORD appx_op_provision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, const WCHAR *sid,
                        const WCHAR *family)
{
    struct find f;
    WCHAR before[260];
    BOOL had_before;
    DWORD error;

    if (!env || !op || !appx_valid_sid(sid) || !appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    if (!caller_administrator) return ERROR_ACCESS_DENIED;              /* measured P12: 0x80070005 */
    memset(&f, 0, sizeof(f));
    f.family = family;
    error = appx_pkg_enum(env, find_staged, &f);
    if (error) return error;
    if (!f.found) return APPX_E_PACKAGE_NOT_FOUND;  /* a family that is not staged: 0x80073CF1 (measured W37-06, admin) */
    had_before = appx_provisioned_get(env, family, before, _countof(before)) == ERROR_SUCCESS;
    error = begin(env, op, APPXSVC_OP_PROVISION, family, sid);
    if (error) return error;
    /* the entry is the commit: from here the family is provisioned (recovery keeps it) */
    error = appx_provisioned_set(env, family, f.best);
    if (!error) error = appx_hook(env, "provision-recorded");
    if (error) goto done;
    error = appx_journal_step(env->store, op, 2);
    if (!error) error = appx_hook(env, "provision-stepped");
    if (!error) error = appx_deprovisioned_delete(env, family);
    if (!error) error = appx_hook(env, "deprovisioned-cleared");
    if (!error)
    {
        /* the caller has the package at once (the key; its user part follows); their marker of an earlier removal goes with it */
        DWORD user_state;

        error = appx_user_get(env, sid, f.best, &user_state, NULL, NULL);
        if (error == ERROR_FILE_NOT_FOUND || (!error && user_state != APPX_USER_REGISTERED && user_state != APPX_USER_PENDING_REG))
            error = appx_user_set(env, sid, f.best, APPX_USER_PENDING_REG, NULL, 0);
        if (!error) appx_removed_delete(env, sid, family);
    }
    if (error && error != ERROR_PROCESS_ABORTED)
    {
        /* undo: the provisioning is given back as it was */
        if (had_before) appx_provisioned_set(env, family, before);
        else appx_provisioned_delete(env, family);
    }
done:
    if (error == ERROR_PROCESS_ABORTED) return error;
    appx_journal_end(env->store, op);
    if (!error) appx_extras_start(env, f.best);
    return error;
}

DWORD appx_op_deprovision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, const WCHAR *sid,
                          const WCHAR *family)
{
    WCHAR cur[260];
    DWORD error;

    if (!env || !op || !appx_valid_sid(sid) || !appx_valid_name(family)) return ERROR_INVALID_PARAMETER;
    /* a family that is not provisioned: 0x80073CF1 for an administrator AND for a standard user, the standard user does not
     * get 0x80073D19 first (measured W37-06 on Windows 10, both callers) */
    if (appx_provisioned_get(env, family, cur, _countof(cur)) == ERROR_FILE_NOT_FOUND) return APPX_E_PACKAGE_NOT_FOUND;
    if (!caller_administrator) return APPX_E_ELEVATION_REQUIRED;        /* measured P12: 0x80073D19 (provisioned family) */
    error = begin(env, op, APPXSVC_OP_DEPROVISION, family, sid);
    if (error) return error;
    error = appx_deprovisioned_set(env, family);
    if (!error) error = appx_hook(env, "deprovision-marked");
    if (!error) error = appx_provisioned_delete(env, family);
    if (!error) error = appx_hook(env, "deprovision-deleted");
    if (error == ERROR_PROCESS_ABORTED) return error;
    appx_journal_end(env->store, op);
    return error;
}

/* ---- the logon function ---- */

struct logon
{
    WCHAR family[APPX_LOGON_MAX][260], full[APPX_LOGON_MAX][260];
    DWORD count;
};

static BOOL collect(void *context, const WCHAR *family, const WCHAR *full)
{
    struct logon *l = context;

    if (l->count == APPX_LOGON_MAX) return FALSE;
    wcscpy(l->family[l->count], family);
    wcscpy(l->full[l->count], full);
    l->count++;
    return TRUE;
}

DWORD appx_machine_logon(const struct appx_env *env, const WCHAR *sid)
{
    struct logon *l;
    DWORD error, i, result = ERROR_SUCCESS;

    if (!env || !appx_valid_sid(sid)) return ERROR_INVALID_PARAMETER;
    l = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*l));
    if (!l) return ERROR_OUTOFMEMORY;
    error = appx_provisioned_enum(env, collect, l);
    for (i = 0; !error && i < l->count; i++)
    {
        WCHAR family[260];
        DWORD state, user_state;
        BOOL removed, deprovisioned;
        GUID op;
        DWORD e;

        /* the package must be staged and of the family the entry says (a damaged store registers nothing) */
        if (appx_pkg_query(env, l->full[i], &state, NULL, family, _countof(family)) != ERROR_SUCCESS ||
            state != APPX_PKG_STAGED || _wcsicmp(family, l->family[i]))
            continue;
        if (appx_removed_get(env, sid, l->family[i], &removed) != ERROR_SUCCESS || removed) continue;
        if (appx_deprovisioned_get(env, l->family[i], &deprovisioned) != ERROR_SUCCESS || deprovisioned) continue;
        e = appx_user_get(env, sid, l->full[i], &user_state, NULL, NULL);
        if (e == ERROR_SUCCESS) continue;                   /* a key in any state: the user's own part (appx_user_sync) handles it */
        if (e != ERROR_FILE_NOT_FOUND) { result = e; continue; }
        if (UuidCreate(&op) != RPC_S_OK && UuidCreate(&op) != RPC_S_UUID_LOCAL_ONLY) { result = ERROR_GEN_FAILURE; continue; }
        e = appx_op_register(env, &op, sid, l->full[i], TRUE);   /* the administrator authorized it at Provision */
        if (e == ERROR_PROCESS_ABORTED) { result = e; break; }
        if (e) result = e;
    }
    HeapFree(GetProcessHeap(), 0, l);
    return error ? error : result;
}
