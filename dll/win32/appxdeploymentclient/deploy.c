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

/* a binding to the service at the identification level; NULL: none */
static handle_t bind_service(void)
{
    RPC_WSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_SECURITY_QOS qos;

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
    DWORD error = ensure_service();

    *extended = 0;
    memset(id, 0, sizeof(*id));
    if (error) { *extended = HRESULT_FROM_WIN32(error); return error; }
    binding = bind_service();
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
    return error;
}

DWORD deploy_wait(const GUID *id, DWORD timeout, APPXSVC_STATUS *status)
{
    handle_t binding = bind_service();
    GUID copy = *id;
    DWORD error;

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
    return error;
}

DWORD deploy_cancel(const GUID *id)
{
    handle_t binding = bind_service();
    GUID copy = *id;
    DWORD error;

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
    return error;
}

void *__RPC_USER MIDL_user_allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), 0, size); }
void __RPC_USER MIDL_user_free(void *ptr) { HeapFree(GetProcessHeap(), 0, ptr); }

/* ---- the user part ---- */

static DWORD key_list(void *context, appx_pending_callback callback, void *callback_context)
{
    DWORD index;

    for (index = 0;; index++)
    {
        APPXSVC_KEY key;
        handle_t binding = bind_service();
        DWORD error;

        if (!binding) return ERROR_NOT_CONNECTED;
        RpcTryExcept
        {
            error = AppxKey(binding, index, &key);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            error = RpcExceptionCode();
        }
        RpcEndExcept
        RpcBindingFree(&binding);
        if (error == ERROR_NO_MORE_ITEMS) return ERROR_SUCCESS;
        if (error) return error;
        key.FullName[_countof(key.FullName) - 1] = 0;
        if (!callback(callback_context, key.FullName, key.State)) return ERROR_SUCCESS;
    }
}

static DWORD key_report(void *context, const WCHAR *full_name, DWORD outcome)
{
    handle_t binding = bind_service();
    WCHAR name[260];
    DWORD error;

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
    DWORD n = 0, cap = 0, error = ensure_service(), index;

    *items = NULL;
    *count = 0;
    if (error) return error;
    for (index = 0;; index++)
    {
        handle_t binding = bind_service();
        APPXSVC_PACKAGE *one;

        if (!binding) { error = ERROR_NOT_CONNECTED; break; }
        if (n == cap)
        {
            APPXSVC_PACKAGE *bigger = list ? HeapReAlloc(GetProcessHeap(), 0, list, (cap + 8) * sizeof(*list)) : HeapAlloc(GetProcessHeap(), 0, 8 * sizeof(*list));
            if (!bigger) { RpcBindingFree(&binding); error = ERROR_OUTOFMEMORY; break; }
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
        RpcBindingFree(&binding);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        n++;
    }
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
    DWORD error = ensure_service();

    if (error) return error;
    binding = bind_service();
    if (!binding) return RPC_S_SERVER_UNAVAILABLE;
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
    /* the machine part failing (the first of several keys) does not stop the user part: whatever is pending is finished */
    {
        DWORD user = deploy_user_part();
        return error ? error : user;
    }
}
