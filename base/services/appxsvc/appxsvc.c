/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service: start, stop, recovery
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

/* Once started (on demand: the first call, or a user's logon), the service runs until it is stopped: it does not stop when idle.
 * Its local endpoint is a named pipe, and a pipe name belongs to whoever makes it first: while the service is stopped any user
 * could make it and so keep the service from running (it does not run on a name it does not hold). Kept from the first start on,
 * the name is not given up again while the system runs, unless an administrator stops the service. */
#define IDLE_POLL_MS        30000

static SERVICE_STATUS_HANDLE g_status_handle;
static SERVICE_STATUS g_status;
static WCHAR g_service_name[] = L"AppXSvc";
static HANDLE g_stop_event;
BOOL g_appx_read_only;                  /* the store has a version this service does not know: queries only */
static BOOL g_root_pending;             /* the package root could not be prepared at the start: read-only until it can */

static void report(DWORD state, DWORD exit_code, DWORD checkpoint)
{
    g_status.dwCurrentState = state;
    g_status.dwWin32ExitCode = exit_code;
    g_status.dwCheckPoint = checkpoint;
    SetServiceStatus(g_status_handle, &g_status);
}

/* ---- what an operation does ---- */

static WCHAR g_root[MAX_PATH], g_staging[MAX_PATH];
struct appx_env g_appx_env;

static DWORD run_operation(struct appx_operation *operation, DWORD *extended)
{
    const struct appx_caller *caller = appx_operation_caller(operation);
    DWORD kind = appx_operation_kind(operation);
    const WCHAR *target = appx_operation_target(operation);
    WCHAR *sid_text = NULL;
    DWORD error;

    *extended = 0;
    if (g_appx_read_only) return ERROR_PACKAGE_REPOSITORY_CORRUPTED;
    appx_operation_progress(operation, 0);
    if (appx_operation_canceled(operation)) return ERROR_INSTALL_CANCEL;
    /* Add and Stage are journaled by the library itself (its own entry from the table to the commit) */
    if (kind == APPXSVC_OP_ADD || kind == APPXSVC_OP_STAGE) return appx_stage_run(operation, extended);

    /* The rest is the MACHINE part only (decision E): the service never impersonates and never touches a user's hive; the user's own
     * side is the client's (appx_user_sync in the caller's process), reported back through AppxReport. The library journals each. */
    if (!target || !*target) { *extended = HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER); return ERROR_INVALID_PARAMETER; }
    if (!ConvertSidToStringSidW(caller->user, &sid_text)) return ERROR_INSTALL_FAILED;
    switch (kind)
    {
    case APPXSVC_OP_REGISTER:
        if (!appx_valid_name(target)) error = ERROR_INVALID_PARAMETER;
        else error = appx_op_register(&g_appx_env, appx_operation_id(operation), sid_text, target, caller->administrator);
        break;
    case APPXSVC_OP_REMOVE:
    case APPXSVC_OP_REMOVE_ALL_USERS:
        /* a caller without a key of its own for the package finds nothing (ERROR_FILE_NOT_FOUND, no state change); only an
         * elevated administrator removes for all users (the queue's gate) */
        if (!appx_valid_name(target)) error = ERROR_INVALID_PARAMETER;
        else if (kind == APPXSVC_OP_REMOVE && (appx_operation_options(operation) & APPXSVC_REMOVE_AS_UNINSTALL))
            error = appx_op_uninstall(&g_appx_env, appx_operation_id(operation), sid_text, target, caller->administrator);
        else error = appx_op_remove(&g_appx_env, appx_operation_id(operation), sid_text, target, kind == APPXSVC_OP_REMOVE_ALL_USERS, caller->administrator);
        break;
    case APPXSVC_OP_PROVISION:
        error = appx_op_provision(&g_appx_env, appx_operation_id(operation), caller->administrator, sid_text, target);
        break;
    case APPXSVC_OP_DEPROVISION:
        error = appx_op_deprovision(&g_appx_env, appx_operation_id(operation), caller->administrator, sid_text, target);
        break;
    default:
        *extended = (DWORD)E_NOTIMPL;
        LocalFree(sid_text);
        return ERROR_INSTALL_FAILED;
    }
    LocalFree(sid_text);
    if (!error) return ERROR_SUCCESS;
    *extended = HRESULT_FROM_WIN32(error);
    return error == ERROR_PACKAGES_IN_USE || error == ERROR_ACCESS_DENIED || error == APPX_E_ELEVATION_REQUIRED ? error : ERROR_INSTALL_FAILED;
}

/* ---- the service ---- */

#define APPX_ENDPOINT_PIPE                  L"\\\\.\\pipe\\lrpc\\appxsvc"
#define APPX_FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE 0x110030      /* CTL_CODE(FILE_DEVICE_NAMED_PIPE, 12, METHOD_BUFFERED, FILE_ANY_ACCESS) */
LONG NTAPI NtFsControlFile(HANDLE File, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PVOID IoStatus, ULONG Code,
                           PVOID Input, ULONG InputLength, PVOID Output, ULONG OutputLength);

/* The process that made the server end of the endpoint, as the pipe file system recorded it (nothing the server says); 0 when
 * there is none. The open is anonymous: a server that is not ours learns nothing about this process. */
static DWORD endpoint_server_process(void)
{
    struct { LONG Status; ULONG_PTR Information; } iosb;
    ULONG pid = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    DWORD i;

    for (i = 0; i < 5 && pipe == INVALID_HANDLE_VALUE; i++)
    {
        pipe = CreateFileW(APPX_ENDPOINT_PIPE, GENERIC_READ, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);
        if (pipe == INVALID_HANDLE_VALUE && (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(APPX_ENDPOINT_PIPE, 2000))) break;
    }
    if (pipe == INVALID_HANDLE_VALUE) return 0;
    if (NtFsControlFile(pipe, NULL, NULL, NULL, &iosb, APPX_FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE, (PVOID)"ServerProcessId",
                        sizeof("ServerProcessId"), &pid, sizeof(pid)) < 0)
        pid = 0;
    CloseHandle(pipe);
    return pid;
}

/* the sweep of packages that nobody registered (quota.c), under the lock the operations run under; it never counts as activity */
static DWORD sweep_locked(void *unused)
{
    DWORD removed;

    return appx_sweep(&g_appx_env, NULL, APPX_SWEEP_BATCH, g_stop_event, &removed);
}

/* the package root, again (the service no longer stops and starts again, so a root that could not be prepared at the start is
 * tried again here); under the same lock */
static DWORD prepare_locked(void *unused)
{
    if (!g_root_pending || !appx_service_env(&g_appx_env, g_root, _countof(g_root), g_staging, _countof(g_staging))) return ERROR_SUCCESS;
    appx_recover(&g_appx_env);
    g_root_pending = FALSE;
    g_appx_read_only = FALSE;
    return ERROR_SUCCESS;
}

static DWORD WINAPI idle_watch(PVOID unused)
{
    DWORD last_sweep = 0;
    BOOL swept = FALSE;

    for (;;)
    {
        /* 2 s only until the first sweep of a writable store; read-only (the root not prepared yet, or a store version this
         * service does not know) waits IDLE_POLL_MS: the root is tried again every 30 s, and nothing else is done meanwhile */
        if (WaitForSingleObject(g_stop_event, (swept || g_appx_read_only) ? IDLE_POLL_MS : 2000) == WAIT_OBJECT_0) return 0;
        if (g_root_pending) appx_queue_exclusive(prepare_locked, NULL);
        /* once after the service runs (not before: removing packages must not hold up the start), then every APPX_SWEEP_PERIOD_MS */
        if (!g_appx_read_only && (!swept || GetTickCount() - last_sweep >= APPX_SWEEP_PERIOD_MS))
        {
            swept = TRUE;
            last_sweep = GetTickCount();
            appx_queue_exclusive(sweep_locked, NULL);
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

    error = appx_store_open(NULL);
    if (error == ERROR_PACKAGE_REPOSITORY_CORRUPTED)
        g_appx_read_only = TRUE;
    else if (error)
        goto fail;
    if (!g_appx_read_only)
    {
        /* the library's recovery: the journal's entries (an Add or Stage that did not end), the staging directory, retired directories */
        if (appx_service_env(&g_appx_env, g_root, _countof(g_root), g_staging, _countof(g_staging))) appx_recover(&g_appx_env);
        else g_appx_read_only = g_root_pending = TRUE;
    }

    error = appx_queue_start(run_operation);
    if (error) goto fail;
    queue = TRUE;
    /* local callers only; who may do what is decided from the caller's token at every call */
    /* the port descriptor (DESIGN-MSIX-CLIENT-TRUST option O5): SYSTEM and administrators everything, authenticated users read and
     * write WITHOUT FILE_CREATE_PIPE_INSTANCE (= FILE_APPEND_DATA, part of GENERIC_WRITE: with it any user could add a server instance
     * of this endpoint and answer clients in the service's place; the runtime's own default descriptor leaves it out for the same
     * reason), and a mandatory label of Medium that keeps a process of a lower level from connecting at all (the service refuses
     * it at the first call as well). It restricts who CONNECTS; a squatter that created the name first while the service was
     * stopped is dealt with below (the service does not run on a name it does not hold) and by the client, which checks that the
     * server end of the pipe belongs to the process the service control manager started. */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;AU)S:(ML;;NW;;;ME)", SDDL_REVISION_1, &port_sd, NULL))
    { error = GetLastError(); goto fail; }
    rpc = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)L"appxsvc", port_sd);
    if (rpc != RPC_S_OK && rpc != RPC_S_DUPLICATE_ENDPOINT) { error = rpc; goto fail; }
    rpc = RpcServerRegisterIf(IAppxSvc_v1_0_s_ifspec, NULL, NULL);
    if (rpc != RPC_S_OK) { error = rpc; goto fail; }
    registered = TRUE;
    rpc = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (rpc != RPC_S_OK && rpc != RPC_S_ALREADY_LISTENING) { error = rpc; goto fail; }
    listening = TRUE;
    /* RPC_S_DUPLICATE_ENDPOINT above is also what a name that another process made first gives. The service runs only when the
     * server end of its endpoint is its own: otherwise it stops with that error, and a client that waits for RUNNING never binds to
     * the other process (the client checks the process as well). */
    if (endpoint_server_process() != GetCurrentProcessId()) { error = RPC_S_DUPLICATE_ENDPOINT; goto fail; }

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
    /* the idle thread ends before the queue's locks go: it may be inside appx_queue_exclusive (the root or the sweep), which
     * returns once the operation that runs has ended; then it sees the stop event */
    if (idle) { WaitForSingleObject(idle, INFINITE); CloseHandle(idle); }
    if (queue) appx_queue_stop();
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
