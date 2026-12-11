/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service: start, stop, idle shutdown, recovery
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This step carries the frame of the service (caller identity, the queue, the store and its journal). An operation
 * that gets through ends with ERROR_INSTALL_FAILED and E_NOTIMPL: the deployment itself comes with the next steps.
 */

#include <windows.h>
#include <winsvc.h>
#include <sddl.h>
#include <winerror.h>
#include "appxcore.h"
#include "appxsvc_s.h"
#include "stage.h"
#include "appxdeploy.h"

#define IDLE_LIMIT_MS       (5 * 60 * 1000)
#define IDLE_POLL_MS        30000

static SERVICE_STATUS_HANDLE g_status_handle;
static SERVICE_STATUS g_status;
static WCHAR g_service_name[] = L"AppXSvc";
static HANDLE g_stop_event;
static BOOL g_read_only;                /* the store has a version this service does not know: queries only */
volatile LONG g_appx_activity;

static void report(DWORD state, DWORD exit_code, DWORD checkpoint)
{
    g_status.dwCurrentState = state;
    g_status.dwWin32ExitCode = exit_code;
    g_status.dwCheckPoint = checkpoint;
    SetServiceStatus(g_status_handle, &g_status);
}

/* ---- what an operation does ---- */

static WCHAR g_root[MAX_PATH], g_staging[MAX_PATH];
static struct appx_env g_env;

/* Remove, the machine side: the package files and record go when nothing registers or provisions the package. The user side of a
 * removal (keys, links) is the caller's own client's, with the key marked "removal pending" (decision of the coordinator, option e);
 * until the split of the library lands only a package without any user key can go, anything else is reported as in use. */
static DWORD remove_machine_side(struct appx_operation *operation, DWORD *extended)
{
    const WCHAR *name = appx_operation_target(operation);
    WCHAR family[260];
    DWORD state, error;
    BOOL in_use;

    if (!name || !appx_valid_name(name)) { *extended = HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER); return ERROR_INVALID_PARAMETER; }
    error = appx_pkg_query(&g_env, name, &state, NULL, family, _countof(family));
    if (!error) error = appx_pkg_in_use(&g_env, name, family, &in_use);
    if (!error) error = appx_pkg_remove_files(&g_env, name);
    if (!error) return ERROR_SUCCESS;
    *extended = HRESULT_FROM_WIN32(error);
    return error == ERROR_PACKAGES_IN_USE ? error : ERROR_INSTALL_FAILED;
}

static DWORD run_operation(struct appx_operation *operation, DWORD *extended)
{
    const struct appx_caller *caller = appx_operation_caller(operation);
    DWORD kind = appx_operation_kind(operation);
    WCHAR *sid_text = NULL;
    DWORD error;

    *extended = 0;
    if (g_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    appx_operation_progress(operation, 0);
    if (appx_operation_canceled(operation)) return ERROR_INSTALL_CANCEL;
    /* Add and Stage are journaled by the library itself (its own entry from the table to the commit) */
    if (kind == APPXSVC_OP_ADD || kind == APPXSVC_OP_STAGE) return appx_stage_run(operation, extended);

    if (!ConvertSidToStringSidW(caller->user, &sid_text)) return ERROR_INSTALL_FAILED;
    /* the journal entry stands from before the first effect to after the last */
    error = appx_journal_begin(NULL, appx_operation_id(operation), kind, appx_operation_target(operation), sid_text);
    LocalFree(sid_text);
    if (error) { *extended = HRESULT_FROM_WIN32(error); return ERROR_INSTALL_FAILED; }
    if (kind == APPXSVC_OP_REMOVE || kind == APPXSVC_OP_REMOVE_ALL_USERS) error = remove_machine_side(operation, extended);
    else
    {
        /* the rest of the deployment is not there yet */
        *extended = (DWORD)E_NOTIMPL;
        error = ERROR_INSTALL_FAILED;
    }
    appx_journal_end(NULL, appx_operation_id(operation));
    return error;
}

/* An operation that was still in the journal when the service started did not end: nothing was written yet by this
 * step, so there is nothing to undo; later steps undo or finish by the recorded step. */
static BOOL recover_entry(void *context, const GUID *id, DWORD kind, DWORD step, const WCHAR *target, const WCHAR *user_sid)
{
    return TRUE;
}

/* ---- the service ---- */

static DWORD WINAPI idle_watch(PVOID unused)
{
    for (;;)
    {
        if (WaitForSingleObject(g_stop_event, IDLE_POLL_MS) == WAIT_OBJECT_0) return 0;
        if (!appx_queue_pending() && GetTickCount() - (DWORD)g_appx_activity >= IDLE_LIMIT_MS)
        {
            SetEvent(g_stop_event);
            return 0;
        }
    }
}

static DWORD WINAPI control_handler(DWORD control, DWORD event_type, PVOID event_data, PVOID context)
{
    switch (control)
    {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report(SERVICE_STOP_PENDING, NO_ERROR, 1);
        SetEvent(g_stop_event);
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

static VOID WINAPI service_main(DWORD argc, WCHAR **argv)
{
    RPC_STATUS rpc;
    HANDLE idle = NULL;
    DWORD error;
    BOOL listening = FALSE, registered = FALSE, queue = FALSE;
    PSECURITY_DESCRIPTOR port_sd = NULL;

    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    g_status.dwWaitHint = 30000;
    g_status_handle = RegisterServiceCtrlHandlerExW(g_service_name, control_handler, NULL);
    if (!g_status_handle) return;
    report(SERVICE_START_PENDING, NO_ERROR, 1);
    g_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());

    error = appx_store_open(NULL);
    if (error == ERROR_PACKAGE_REPOSITORY_CORRUPTED)
        g_read_only = TRUE;
    else if (error)
        goto fail;
    if (!g_read_only)
    {
        /* the library's recovery: the journal's entries (an Add or Stage that did not end), the staging directory, retired directories */
        if (appx_service_env(&g_env, g_root, _countof(g_root), g_staging, _countof(g_staging))) appx_recover(&g_env);
        else g_read_only = TRUE;
    }

    error = appx_queue_start(run_operation);
    if (error) goto fail;
    queue = TRUE;
    /* local callers only; who may do what is decided from the caller's token at every call */
    /* the port descriptor (DESIGN-MSIX-CLIENT-TRUST option O5): SYSTEM and administrators everything, authenticated users read and
     * write, and a mandatory label of Medium that keeps a process of a lower level from connecting at all (the service refuses
     * it at the first call as well). It restricts who CONNECTS; it does nothing against a squatter that creates the name first,
     * which is why the service only ever identifies its callers and the client checks who answers. */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;AU)S:(ML;;NW;;;ME)", SDDL_REVISION_1, &port_sd, NULL))
    { error = GetLastError(); goto fail; }
    rpc = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)L"appxsvc", port_sd);
    if (rpc != RPC_S_OK && rpc != RPC_S_DUPLICATE_ENDPOINT) { error = rpc; goto fail; }
    rpc = RpcServerRegisterIf(IAppxSvc_v1_0_s_ifspec, NULL, NULL);
    if (rpc != RPC_S_OK) { error = rpc; goto fail; }
    registered = TRUE;
    rpc = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (rpc != RPC_S_OK && rpc != RPC_S_ALREADY_LISTENING) { error = rpc; goto fail; }
    listening = TRUE;

    idle = CreateThread(NULL, 0, idle_watch, NULL, 0, NULL);
    report(SERVICE_RUNNING, NO_ERROR, 0);
    WaitForSingleObject(g_stop_event, INFINITE);

    report(SERVICE_STOP_PENDING, NO_ERROR, 2);
    error = NO_ERROR;
fail:
    SetEvent(g_stop_event);
    if (listening) RpcMgmtStopServerListening(NULL);
    /* the calls still in the service (a Wait holds an operation for up to a minute) end before anything is freed:
     * the queue makes them return at once, then the interface goes once they have */
    if (queue) appx_queue_quiesce();
    if (registered) RpcServerUnregisterIf(NULL, NULL, TRUE);
    if (queue) appx_queue_stop();
    if (idle) { WaitForSingleObject(idle, 5000); CloseHandle(idle); }
    CloseHandle(g_stop_event);
    if (port_sd) LocalFree(port_sd);
    report(SERVICE_STOPPED, error, 0);
}

int wmain(int argc, WCHAR **argv)
{
    SERVICE_TABLE_ENTRYW table[] = { { g_service_name, service_main }, { NULL, NULL } };

    /* no error box for us or for the package worker, which inherits this: a worker that cannot start ends at once and
     * is reported, instead of waiting in a box nobody sees until the idle deadline */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    StartServiceCtrlDispatcherW(table);
    return 0;
}
