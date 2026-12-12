/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The RPC interface of the service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <winerror.h>
#include <sddl.h>
#include "appxcore.h"
#include "appxdeploy.h"
#include "appxsvc_s.h"

#define MAX_WAIT_MS     60000

extern volatile LONG g_appx_activity;      /* GetTickCount of the last call, for the idle timer */

void * __RPC_USER MIDL_user_allocate(SIZE_T size)
{
    return HeapAlloc(GetProcessHeap(), 0, size);
}

void __RPC_USER MIDL_user_free(void *p)
{
    HeapFree(GetProcessHeap(), 0, p);
}

DWORD __stdcall AppxBegin(handle_t hBinding, APPXSVC_REQUEST *pRequest, GUID *pOperation, DWORD *pExtended)
{
    struct appx_caller caller;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    *pExtended = 0;
    memset(pOperation, 0, sizeof(*pOperation));
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_begin(&caller, pRequest->Kind, pRequest->Options, pRequest->Target, pOperation, pExtended);
    appx_caller_free(&caller);
    return error;
}

DWORD __stdcall AppxWait(handle_t hBinding, GUID *pOperation, DWORD dwTimeout, APPXSVC_STATUS *pStatus)
{
    struct appx_caller caller;
    struct appx_status status;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    memset(pStatus, 0, sizeof(*pStatus));
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_wait(&caller, pOperation, min(dwTimeout, MAX_WAIT_MS), &status);
    appx_caller_free(&caller);
    if (error == ERROR_SUCCESS)
    {
        pStatus->State = status.state;
        pStatus->Percent = status.percent;
        pStatus->ErrorCode = status.error;
        pStatus->ExtendedCode = status.extended;
    }
    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    return error;
}

DWORD __stdcall AppxCancel(handle_t hBinding, GUID *pOperation)
{
    struct appx_caller caller;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_cancel(&caller, pOperation);
    appx_caller_free(&caller);
    return error;
}

/* the service's env (appxsvc.c) */
extern struct appx_env g_appx_env;
extern BOOL g_appx_read_only;

/* the most entries one caller can step through with AppxKey or AppxFind (msix-9 L2) */
#define APPX_MAX_QUERY_INDEX 4096

struct key_find { DWORD wanted, seen; APPXSVC_KEY *key; BOOL found; };

static BOOL key_callback(void *context, const WCHAR *full_name, DWORD state)
{
    struct key_find *find = context;

    if (find->seen++ != find->wanted) return TRUE;
    find->found = TRUE;
    find->key->State = state;
    lstrcpynW(find->key->FullName, full_name, _countof(find->key->FullName));
    return FALSE;
}

DWORD __stdcall AppxKey(handle_t hBinding, DWORD dwIndex, APPXSVC_KEY *pKey)
{
    struct appx_caller caller;
    struct key_find find;
    WCHAR *sid = NULL;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    memset(pKey, 0, sizeof(*pKey));
    if (g_appx_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    if (dwIndex >= APPX_MAX_QUERY_INDEX) return ERROR_NO_MORE_ITEMS;       /* a client loop cannot make the service enumerate without end */
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    if (!ConvertSidToStringSidW(caller.user, &sid)) { appx_caller_free(&caller); return GetLastError(); }
    find.wanted = dwIndex; find.seen = 0; find.key = pKey; find.found = FALSE;
    error = appx_user_keys(&g_appx_env, sid, key_callback, &find);
    if (!error && !find.found) error = ERROR_NO_MORE_ITEMS;
    LocalFree(sid);
    appx_caller_free(&caller);
    return error;
}

/* the machine parts that are not queued operations run under the queue's operation lock (appx_queue_exclusive) */
struct machine_call { const WCHAR *sid, *full_name; DWORD outcome; };

static DWORD run_report(void *context)
{
    struct machine_call *c = context;

    return appx_machine_report(&g_appx_env, c->sid, c->full_name, c->outcome);
}

static DWORD run_logon(void *context)
{
    struct machine_call *c = context;

    return appx_machine_logon(&g_appx_env, c->sid);
}

DWORD __stdcall AppxReport(handle_t hBinding, WCHAR *pwszFullName, DWORD dwOutcome)
{
    struct appx_caller caller;
    struct machine_call call;
    WCHAR *sid = NULL;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    if (g_appx_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    if (!appx_valid_name(pwszFullName) || (dwOutcome != APPX_REPORT_REGISTERED && dwOutcome != APPX_REPORT_REMOVED)) return ERROR_INVALID_PARAMETER;
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    if (!ConvertSidToStringSidW(caller.user, &sid)) { appx_caller_free(&caller); return GetLastError(); }
    /* only the caller's own key; nothing else the user side says is taken */
    call.sid = sid; call.full_name = pwszFullName; call.outcome = dwOutcome;
    error = appx_queue_exclusive(run_report, &call);
    LocalFree(sid);
    appx_caller_free(&caller);
    return error;
}

struct find_state { DWORD wanted, seen; APPXSVC_PACKAGE *out; BOOL found; };

static BOOL find_callback(void *context, const struct appx_found *found)
{
    struct find_state *f = context;
    const struct appx_pkg_details *d = &found->details;

    if (f->seen++ != f->wanted) return TRUE;
    f->found = TRUE;
    lstrcpynW(f->out->FullName, d->full_name, _countof(f->out->FullName));
    lstrcpynW(f->out->Family, d->family, _countof(f->out->Family));
    lstrcpynW(f->out->Name, d->name, _countof(f->out->Name));
    lstrcpynW(f->out->Publisher, d->publisher, _countof(f->out->Publisher));
    lstrcpynW(f->out->PublisherId, d->publisher_id, _countof(f->out->PublisherId));
    lstrcpynW(f->out->ResourceId, d->resource_id, _countof(f->out->ResourceId));
    f->out->State = d->state;
    f->out->Architecture = d->architecture;
    f->out->VersionHigh = (DWORD)(d->version >> 32);
    f->out->VersionLow = (DWORD)d->version;
    return FALSE;
}

DWORD __stdcall AppxFind(handle_t hBinding, DWORD dwKind, WCHAR *pwszValue, DWORD dwIndex, APPXSVC_PACKAGE *pPackage)
{
    struct appx_caller caller;
    struct appx_find_query query;
    struct find_state state;
    WCHAR *sid = NULL;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    memset(pPackage, 0, sizeof(*pPackage));
    if (g_appx_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    if (dwIndex >= APPX_MAX_QUERY_INDEX) return ERROR_NO_MORE_ITEMS;
    if (dwKind < APPXSVC_FIND_ALL || dwKind > APPXSVC_FIND_FULL_NAME) return ERROR_INVALID_PARAMETER;
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    if (!ConvertSidToStringSidW(caller.user, &sid)) { appx_caller_free(&caller); return GetLastError(); }
    memset(&query, 0, sizeof(query));
    query.kind = dwKind;
    query.value = pwszValue && *pwszValue ? pwszValue : (dwKind == APPXSVC_FIND_USER ? sid : L"");
    query.caller_sid = sid;
    query.caller_administrator = caller.administrator;
    state.wanted = dwIndex; state.seen = 0; state.out = pPackage; state.found = FALSE;
    error = appx_find(&g_appx_env, &query, find_callback, &state);
    if (!error && !state.found) error = ERROR_NO_MORE_ITEMS;
    LocalFree(sid);
    appx_caller_free(&caller);
    return error;
}

DWORD __stdcall AppxLogon(handle_t hBinding)
{
    struct appx_caller caller;
    struct machine_call call;
    WCHAR *sid = NULL;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    if (g_appx_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    if (!ConvertSidToStringSidW(caller.user, &sid)) { appx_caller_free(&caller); return GetLastError(); }
    call.sid = sid; call.full_name = NULL; call.outcome = 0;
    error = appx_queue_exclusive(run_logon, &call);
    LocalFree(sid);
    appx_caller_free(&caller);
    return error;
}
