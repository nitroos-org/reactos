/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The queries of the package manager: by full name, family name, user, and all (step 3b)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Who sees what. Measured on Windows 10 (P24): FindPackagesForUser of another user's SID and FindPackages() (all users)
 * are access denied (0x80070005) for a standard user and work for an elevated administrator; FindPackagesForUser of one's
 * own SID works for both. NOT measured: FindPackage(full name) and FindPackages(family) of a package that only other
 * users have, for a standard user; ours shows a standard user only the packages that have THEIR registration (State 1
 * registered, State 2 pending removal), and an elevated administrator every staged package. VERIFY ON ORACLE (W37-07).
 * A package record in State 2 (removal in progress) is listed to nobody. A user key counts as the user's registration in
 * State 1 (registered), State 4 (the machine part is done, the user's own side is pending) and State 2 (removal pending:
 * the user side has not been cleaned yet); a key cut by a crash is none. The answer for one user lists that user only: a
 * standard user never learns who else has a package.
 *
 * These filters are API parity, not a security boundary (REVIEW-MSIX stage-3b L1): Packages and Provisioned are readable
 * by BUILTIN\Users in the store (the user part reads the package records there), so a standard user could list every staged
 * package in the registry directly. The users' keys (who has what) are private (SYSTEM and Administrators only); only the
 * service reads them for a caller. Whether Windows' own repository is readable by a standard user: VERIFY ON ORACLE (W37-09).
 * The RPC wiring must clamp user_count to the users[] array (APPX_FIND_MAX_USERS, review L2).
 */

#include <windows.h>
#include <winerror.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxint.h"

struct find
{
    const struct appx_env *env;
    const struct appx_find_query *query;
    appx_find_callback callback;
    void *context;
    BOOL stop;
};

struct users
{
    struct appx_found *found;
    const WCHAR *only;                  /* list this SID only (NULL: all) */
};

static BOOL user_cb(void *context, const WCHAR *sid, DWORD state)
{
    struct users *u = context;

    if (state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_UNREG && state != APPX_USER_PENDING_REG) return TRUE;
    if (u->only && _wcsicmp(sid, u->only)) return TRUE;
    u->found->user_count++;
    if (u->found->user_count <= APPX_FIND_MAX_USERS)
    {
        wcscpy(u->found->users[u->found->user_count - 1].sid, sid);
        u->found->users[u->found->user_count - 1].state = state;
    }
    return TRUE;
}

/* the result for one package, as far as QUERY lets the caller see it */
static BOOL emit(struct find *f, const struct appx_pkg_details *d)
{
    const struct appx_find_query *q = f->query;
    struct appx_found *found;
    struct users u;
    WCHAR cur[260];
    BOOL visible_all = q->caller_administrator && q->kind != APPX_FIND_USER;
    BOOL result = TRUE;

    if (d->state != APPX_PKG_STAGED) return TRUE;
    found = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*found));
    if (!found) { f->stop = TRUE; return FALSE; }
    found->details = *d;
    u.found = found;
    /* a user query lists the user asked for; a standard user's other queries list the caller; an administrator's, everybody */
    u.only = q->kind == APPX_FIND_USER ? q->value : (visible_all ? NULL : q->caller_sid);
    appx_pkg_users(f->env, d->full_name, user_cb, &u);
    found->provisioned = d->family[0] && appx_provisioned_get(f->env, d->family, cur, _countof(cur)) == ERROR_SUCCESS &&
                         !_wcsicmp(cur, d->full_name);
    /* a package nobody has is seen by an administrator's full-name, family and all queries only */
    if (found->user_count == 0 && !visible_all) goto skip;
    result = f->callback(f->context, found);
    if (!result) f->stop = TRUE;
skip:
    HeapFree(GetProcessHeap(), 0, found);
    return result;
}

static BOOL enum_cb(void *context, const struct appx_pkg_info *info)
{
    struct find *f = context;
    struct appx_pkg_details d;

    if (f->query->kind == APPX_FIND_FAMILY && _wcsicmp(info->family, f->query->value)) return TRUE;
    if (appx_pkg_details(f->env, info->full_name, &d) != ERROR_SUCCESS) return TRUE;
    emit(f, &d);
    return !f->stop;
}

struct userpkg
{
    struct find *f;
};

static BOOL userpkg_cb(void *context, const WCHAR *full_name, DWORD state)
{
    struct userpkg *up = context;
    struct appx_pkg_details d;

    if (state != APPX_USER_REGISTERED && state != APPX_USER_PENDING_UNREG && state != APPX_USER_PENDING_REG) return TRUE;
    if (appx_pkg_details(up->f->env, full_name, &d) != ERROR_SUCCESS) return TRUE;
    emit(up->f, &d);
    return !up->f->stop;
}

DWORD appx_find(const struct appx_env *env, const struct appx_find_query *query, appx_find_callback callback, void *context)
{
    struct find f;
    DWORD error;

    if (!env || !query || !callback || !appx_valid_sid(query->caller_sid)) return ERROR_INVALID_PARAMETER;
    f.env = env;
    f.query = query;
    f.callback = callback;
    f.context = context;
    f.stop = FALSE;
    switch (query->kind)
    {
    case APPX_FIND_ALL:
        if (!query->caller_administrator) return ERROR_ACCESS_DENIED;               /* measured P24 */
        return appx_pkg_enum(env, enum_cb, &f);
    case APPX_FIND_USER:
    {
        struct userpkg up;

        if (!appx_valid_sid(query->value)) return ERROR_INVALID_PARAMETER;
        if (!query->caller_administrator && _wcsicmp(query->value, query->caller_sid)) return ERROR_ACCESS_DENIED;   /* measured P24 */
        up.f = &f;
        return appx_user_packages(env, query->value, userpkg_cb, &up);
    }
    case APPX_FIND_FAMILY:
        if (!appx_valid_name(query->value)) return ERROR_INVALID_PARAMETER;
        return appx_pkg_enum(env, enum_cb, &f);
    case APPX_FIND_FULL_NAME:
    {
        struct appx_pkg_details d;

        if (!appx_valid_name(query->value)) return ERROR_INVALID_PARAMETER;
        error = appx_pkg_details(env, query->value, &d);
        if (error == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
        if (error) return error;
        emit(&f, &d);
        return ERROR_SUCCESS;
    }
    default:
        return ERROR_INVALID_PARAMETER;
    }
}

DWORD appx_find_provisioned(const struct appx_env *env, BOOL caller_administrator, appx_provisioned_callback callback, void *context)
{
    /* the list of what every new user gets: an administrator's (Windows' rule not measured: VERIFY ON ORACLE, W37-07) */
    if (!caller_administrator) return ERROR_ACCESS_DENIED;
    return appx_provisioned_enum(env, callback, context);
}
