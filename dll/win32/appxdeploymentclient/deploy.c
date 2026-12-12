/*
 * PROJECT:     ReactOS AppXDeploymentClient
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The calls to the deployment service (AppXSvc) for the PackageManager operations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The service only ever IDENTIFIES this process (RPC_C_IMP_LEVEL_IDENTIFY): it can see who the caller is and never acts as
 * the caller (DESIGN-MSIX-CLIENT-TRUST section 4). The service is started through the service control manager when it is not
 * running, and the call waits for RUNNING.
 */

#include <stdarg.h>
#include <windows.h>
#include <winsvc.h>
#include <winerror.h>
#include <rpc.h>
#include <rpcndr.h>
#include "appxsvc_c.h"
#include <sddl.h>
#include "appxdeploy.h"
#include "deploy.h"

#define SERVICE_START_WAIT_MS 30000

/* the service is running (started here when it is not); a Win32 error otherwise */
static DWORD ensure_service(void)
{
    SC_HANDLE manager, service;
    SERVICE_STATUS_PROCESS status;
    DWORD needed, error = ERROR_SUCCESS, start = GetTickCount();
    BOOL started = FALSE;

    manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!manager) return GetLastError();
    service = OpenServiceW(manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS);
    if (!service) { error = GetLastError(); CloseServiceHandle(manager); return error; }
    for (;;)
    {
        if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &needed)) { error = GetLastError(); break; }
        if (status.dwCurrentState == SERVICE_RUNNING) break;
        if (status.dwCurrentState == SERVICE_STOPPED)
        {
            if (started) { error = status.dwWin32ExitCode ? status.dwWin32ExitCode : ERROR_SERVICE_NOT_ACTIVE; break; }
            if (!StartServiceW(service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) { error = GetLastError(); break; }
            started = TRUE;
        }
        if (GetTickCount() - start > SERVICE_START_WAIT_MS) { error = ERROR_SERVICE_REQUEST_TIMEOUT; break; }
        Sleep(100);
    }
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return error;
}

/* ---- who answers ----
 * ncalrpc is a named pipe here, and a pipe name belongs to whoever makes it first: a user's process can make \pipe\lrpc\appxsvc while
 * the service is stopped. Before a binding is used, the server end of the pipe must belong to the process the service control manager
 * runs the service in, and after the calls the service must still be running in that process; a result from anything else is not
 * taken. The process of the server end comes from the pipe file system, not from anything the server says. */

#define APPX_ENDPOINT_PIPE                  L"\\\\.\\pipe\\lrpc\\appxsvc"
#define APPX_FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE 0x110030      /* CTL_CODE(FILE_DEVICE_NAMED_PIPE, 12, METHOD_BUFFERED, FILE_ANY_ACCESS) */
LONG NTAPI NtFsControlFile(HANDLE File, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PVOID IoStatus, ULONG Code,
                           PVOID Input, ULONG InputLength, PVOID Output, ULONG OutputLength);

/* the process the service runs in (RUNNING only); 0 otherwise */
static DWORD service_process(void)
{
    SC_HANDLE manager, service;
    SERVICE_STATUS_PROCESS status;
    DWORD needed, pid = 0;

    manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!manager) return 0;
    service = OpenServiceW(manager, L"AppXSvc", SERVICE_QUERY_STATUS);
    if (service)
    {
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &needed) &&
            status.dwCurrentState == SERVICE_RUNNING)
            pid = status.dwProcessId;
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return pid;
}

/* the process that made the server end of the endpoint, from the pipe file system; 0: none. The open is anonymous, so a server that
 * is not the service learns nothing about this process from it. */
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

/* after the calls on a binding of bind_service: the service still runs in the process it ran in before them. Only the service and
 * administrators can add a server end to its pipe, so while it runs in that process every connection reached it. */
static BOOL still_service(DWORD pid)
{
    return pid && service_process() == pid;
}

/* a binding to the service at the identification level, after the check of who answers (*PID: the service's process, for
 * still_service); NULL: none */
static handle_t bind_service(DWORD *pid)
{
    RPC_WSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_SECURITY_QOS qos;

    *pid = service_process();
    if (!*pid || endpoint_server_process() != *pid) return NULL;
    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"appxsvc", NULL, &string) != RPC_S_OK) return NULL;
    if (RpcBindingFromStringBindingW(string, &binding) != RPC_S_OK) binding = NULL;
    RpcStringFreeW(&string);
    if (!binding) return NULL;
    memset(&qos, 0, sizeof(qos));
    qos.Version = RPC_C_SECURITY_QOS_VERSION;
    qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    qos.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
    if (RpcBindingSetAuthInfoExW(binding, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_AUTHN_WINNT, NULL, 0, &qos) != RPC_S_OK)
    {
        RpcBindingFree(&binding);
        return NULL;
    }
    return binding;
}

DWORD deploy_begin(DWORD kind, DWORD options, const WCHAR *target, GUID *id, DWORD *extended)
{
    APPXSVC_REQUEST request = { kind, options, (WCHAR *)target };
    handle_t binding;
    DWORD error = ensure_service(), pid;

    *extended = 0;
    memset(id, 0, sizeof(*id));
    if (error) { *extended = HRESULT_FROM_WIN32(error); return error; }
    binding = bind_service(&pid);
    if (!binding) { *extended = HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED); return ERROR_NOT_CONNECTED; }
    RpcTryExcept
    {
        error = AppxBegin(binding, &request, id, extended);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        error = RpcExceptionCode();
        *extended = HRESULT_FROM_WIN32(error);
    }
    RpcEndExcept
    RpcBindingFree(&binding);
    if (!still_service(pid))
    {
        memset(id, 0, sizeof(*id));
        *extended = HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
        return ERROR_NOT_CONNECTED;
    }
    return error;
}

DWORD deploy_wait(const GUID *id, DWORD timeout, APPXSVC_STATUS *status)
{
    DWORD error, pid;
    handle_t binding = bind_service(&pid);
    GUID copy = *id;

    if (!binding) return ERROR_NOT_CONNECTED;
    RpcTryExcept
    {
        error = AppxWait(binding, &copy, timeout, status);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&binding);
    if (!still_service(pid)) { memset(status, 0, sizeof(*status)); return ERROR_NOT_CONNECTED; }
    return error;
}

DWORD deploy_cancel(const GUID *id)
{
    DWORD error, pid;
    handle_t binding = bind_service(&pid);
    GUID copy = *id;

    if (!binding) return ERROR_NOT_CONNECTED;
    RpcTryExcept
    {
        error = AppxCancel(binding, &copy);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&binding);
    if (!still_service(pid)) return ERROR_NOT_CONNECTED;
    return error;
}

void *__RPC_USER MIDL_user_allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), 0, size); }
void __RPC_USER MIDL_user_free(void *ptr) { HeapFree(GetProcessHeap(), 0, ptr); }

/* ---- the user part ---- */

/* one binding for the whole list; the keys are only collected here (appx_user_sync acts after the list returned), so a list that
 * did not come from the service throughout is refused before anything is done with it */
static DWORD key_list(void *context, appx_pending_callback callback, void *callback_context)
{
    DWORD index, error = ERROR_SUCCESS, pid;
    handle_t binding = bind_service(&pid);

    if (!binding) return ERROR_NOT_CONNECTED;
    for (index = 0;; index++)
    {
        APPXSVC_KEY key;

        RpcTryExcept
        {
            error = AppxKey(binding, index, &key);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            error = RpcExceptionCode();
        }
        RpcEndExcept
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        key.FullName[_countof(key.FullName) - 1] = 0;
        if (!callback(callback_context, key.FullName, key.State)) break;
    }
    RpcBindingFree(&binding);
    if (!still_service(pid)) return ERROR_NOT_CONNECTED;
    return error;
}

/* ---- is a package registered for the caller: the service's own record of the caller ---- */

struct registered_query
{
    const WCHAR *full_name;
    BOOL registered;
};

static BOOL registered_callback(void *context, const WCHAR *full_name, DWORD state)
{
    struct registered_query *query = context;

    if (_wcsicmp(full_name, query->full_name) || state != APPX_USER_REGISTERED) return TRUE;
    query->registered = TRUE;
    return FALSE;
}

/* ERROR_SUCCESS and *REGISTERED: the service's key for the calling user holds FULL_NAME in the registered state (the service answers
 * from the caller's identity; a state the user wrote itself plays no part). The service starts when needed. */
DWORD deploy_user_registered(const WCHAR *full_name, BOOL *registered)
{
    struct registered_query query;
    DWORD error = ensure_service();

    *registered = FALSE;
    if (error) return error;
    query.full_name = full_name;
    query.registered = FALSE;
    error = key_list(NULL, registered_callback, &query);
    if (!error) *registered = query.registered;
    return error;
}

static DWORD key_report(void *context, const WCHAR *full_name, DWORD outcome)
{
    DWORD error, pid;
    handle_t binding = bind_service(&pid);
    WCHAR name[260];

    if (!binding) return ERROR_NOT_CONNECTED;
    lstrcpynW(name, full_name, _countof(name));
    RpcTryExcept
    {
        error = AppxReport(binding, name, outcome);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&binding);
    if (!still_service(pid)) return ERROR_NOT_CONNECTED;
    return error;
}

/* the token this thread acts with: its own (impersonation) token, else the process's */
static HANDLE own_token(void)
{
    HANDLE token = NULL;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return NULL;
    return token;
}

/* The package root's parent is the machine's own 64-bit Program Files, from the machine's registry: not the caller's %ProgramFiles%
 * (a 32-bit caller has "Program Files (x86)" there, and any caller can set its own environment) */
static void machine_program_files(WCHAR *out, DWORD units)
{
    static const WCHAR fallback[] = L"C:\\Program Files";
    HKEY key;
    DWORD type, size = (units - 1) * sizeof(WCHAR);

    lstrcpyW(out, fallback);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key))
        return;
    if (RegQueryValueExW(key, L"ProgramFilesDir", NULL, &type, (BYTE *)out, &size) || type != REG_SZ ||
        size < sizeof(WCHAR) || size >= units * sizeof(WCHAR))
        lstrcpyW(out, fallback);
    else
        out[size / sizeof(WCHAR)] = 0;
    RegCloseKey(key);
}

DWORD deploy_user_part(void)
{
    struct appx_env env;
    struct appx_user_target target;
    struct appx_user_channel channel;
    WCHAR root[MAX_PATH], staging[MAX_PATH], *sid = NULL;
    HANDLE token = own_token();
    TOKEN_MANDATORY_LABEL *label = NULL;
    TOKEN_USER *user = NULL;
    DWORD size = 0, error = ERROR_SUCCESS;

    if (!token) return GetLastError();
    /* below Medium (Low, an app container) the user hive is not writable anyway: refuse cleanly (the service refused it too) */
    GetTokenInformation(token, TokenIntegrityLevel, NULL, 0, &size);
    label = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    if (label && GetTokenInformation(token, TokenIntegrityLevel, label, size, &size))
    {
        DWORD rid = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
        if (rid < SECURITY_MANDATORY_MEDIUM_RID) error = ERROR_ACCESS_DENIED;
    }
    else error = GetLastError();
    HeapFree(GetProcessHeap(), 0, label);
    if (!error)
    {
        size = 0;
        GetTokenInformation(token, TokenUser, NULL, 0, &size);
        user = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
        if (!user || !GetTokenInformation(token, TokenUser, user, size, &size) || !ConvertSidToStringSidW(user->User.Sid, &sid))
            error = GetLastError();
    }
    CloseHandle(token);
    if (error) { HeapFree(GetProcessHeap(), 0, user); return error; }

    machine_program_files(root, MAX_PATH - 32);
    lstrcatW(root, L"\\WindowsApps");
    lstrcpyW(staging, root);
    lstrcatW(staging, L"\\.nitro-staging");
    memset(&env, 0, sizeof(env));
    env.root = root;                    /* read-only view: the user part only reads the machine records and the package root */
    env.staging = staging;
    memset(&channel, 0, sizeof(channel));
    channel.list = key_list;
    channel.report = key_report;
    error = appx_user_target_open(&target);
    if (!error)
    {
        error = appx_user_sync(&env, sid, &target, &channel);
        appx_user_target_close(&target);
    }
    LocalFree(sid);
    HeapFree(GetProcessHeap(), 0, user);
    return error;
}

DWORD deploy_find(DWORD kind, const WCHAR *value, APPXSVC_PACKAGE **items, DWORD *count)
{
    APPXSVC_PACKAGE *list = NULL;
    DWORD n = 0, cap = 0, error = ensure_service(), index, pid;
    handle_t binding;

    *items = NULL;
    *count = 0;
    if (error) return error;
    binding = bind_service(&pid);
    if (!binding) return ERROR_NOT_CONNECTED;
    for (index = 0;; index++)
    {
        APPXSVC_PACKAGE *one;

        if (n == cap)
        {
            APPXSVC_PACKAGE *bigger = list ? HeapReAlloc(GetProcessHeap(), 0, list, (cap + 8) * sizeof(*list)) : HeapAlloc(GetProcessHeap(), 0, 8 * sizeof(*list));
            if (!bigger) { error = ERROR_OUTOFMEMORY; break; }
            list = bigger;
            cap += 8;
        }
        one = &list[n];
        RpcTryExcept
        {
            error = AppxFind(binding, kind, (WCHAR *)value, index, one);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            error = RpcExceptionCode();
        }
        RpcEndExcept
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        n++;
    }
    RpcBindingFree(&binding);
    if (!error && !still_service(pid)) error = ERROR_NOT_CONNECTED;
    if (error) { HeapFree(GetProcessHeap(), 0, list); return error; }
    *items = list;
    *count = n;
    return ERROR_SUCCESS;
}

/* The per-logon function (the child that userinit starts): the machine part over RPC for this user's own SID, then the user part in this
 * process. Both are best effort: a system without the service (or one that cannot start) leaves the user part to the next operation. */
DWORD deploy_logon(void)
{
    handle_t binding;
    DWORD error = ensure_service(), pid;

    if (error) return error;
    binding = bind_service(&pid);
    if (!binding) return ERROR_NOT_CONNECTED;      /* not the service: nothing of the user part either (its list comes from there) */
    RpcTryExcept
    {
        error = AppxLogon(binding);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&binding);
    if (!still_service(pid)) return ERROR_NOT_CONNECTED;
    /* the machine part failing (the first of several keys) does not stop the user part: whatever is pending is finished */
    {
        DWORD user = deploy_user_part();
        return error ? error : user;
    }
}
