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
#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <winerror.h>
#include <rpc.h>
#include <rpcndr.h>
#include "appxsvc_c.h"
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
