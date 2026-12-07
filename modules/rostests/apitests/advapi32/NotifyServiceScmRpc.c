/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls to the service control manager's RPC interface, for NotifyServiceScm
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The context handles of the interface are not typed (SC_RPC_HANDLE, SC_RPC_LOCK and SC_NOTIFY_RPC_HANDLE are plain
 * context handles), so a client can pass any of them where another kind is expected. advapi32 never does; these
 * wrappers do, with the handles that advapi32 gave out. Every call is made through the generated client stub; the
 * binding comes from the context handle, so the bind functions below are not used.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <rpc.h>
#include <rpcndr.h>

#include "svcctl_c.h"

#include "NotifyServiceScmRpc.h"

void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), 0, len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR *ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

handle_t __RPC_USER SVCCTL_HANDLEA_bind(SVCCTL_HANDLEA szMachineName)
{
    return NULL;
}

void __RPC_USER SVCCTL_HANDLEA_unbind(SVCCTL_HANDLEA szMachineName, handle_t hBinding)
{
}

handle_t __RPC_USER SVCCTL_HANDLEW_bind(SVCCTL_HANDLEW szMachineName)
{
    return NULL;
}

void __RPC_USER SVCCTL_HANDLEW_unbind(SVCCTL_HANDLEW szMachineName, handle_t hBinding)
{
}

handle_t __RPC_USER RPC_SERVICE_STATUS_HANDLE_bind(RPC_SERVICE_STATUS_HANDLE hServiceStatus)
{
    return NULL;
}

void __RPC_USER RPC_SERVICE_STATUS_HANDLE_unbind(RPC_SERVICE_STATUS_HANDLE hServiceStatus, handle_t hBinding)
{
}

/* An exception of the RPC runtime is returned as this base plus its code */
#define RAW_RPC_EXCEPTION 0x40000000

DWORD NscRawRegister(HANDLE hService, DWORD dwMask, PVOID *phNotify)
{
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    SC_RPC_NOTIFY_PARAMS RpcParams;
    GUID ClientGuid, ScmGuid;
    BOOL bQueue = FALSE;
    DWORD dwError;

    ZeroMemory(&Params, sizeof(Params));
    ZeroMemory(&ClientGuid, sizeof(ClientGuid));
    ZeroMemory(&ScmGuid, sizeof(ScmGuid));
    Params.dwNotifyMask = dwMask;
    RpcParams.dwInfoLevel = 2;
    RpcParams.pStatusChangeParam2 = &Params;
    *phNotify = NULL;

    RpcTryExcept
    {
        dwError = RNotifyServiceStatusChange((SC_RPC_HANDLE)hService, RpcParams, &ClientGuid, &ScmGuid, &bQueue,
                                             (SC_NOTIFY_RPC_HANDLE *)phNotify);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD NscRawGetResults(PVOID hHandle, DWORD *pdwElements)
{
    PSC_RPC_NOTIFY_PARAMS_LIST List = NULL;
    DWORD dwError, i;

    *pdwElements = 0;
    RpcTryExcept
    {
        dwError = RGetNotifyResults((SC_NOTIFY_RPC_HANDLE)hHandle, &List);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
        List = NULL;
    }
    RpcEndExcept;

    if (List != NULL)
    {
        *pdwElements = List->cElements;
        for (i = 0; i < List->cElements; i++)
        {
            if (List->NotifyParamsArray[i].dwInfoLevel == 2 && List->NotifyParamsArray[i].pStatusChangeParam2 != NULL)
            {
                MIDL_user_free(List->NotifyParamsArray[i].pStatusChangeParam2->pszServiceNames);
                MIDL_user_free(List->NotifyParamsArray[i].pStatusChangeParam2);
            }
        }
        MIDL_user_free(List);
    }
    return dwError;
}

DWORD NscRawCloseNotify(PVOID *phHandle)
{
    BOOL bApc = FALSE;
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RCloseNotifyHandle((SC_NOTIFY_RPC_HANDLE *)phHandle, &bApc);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD NscRawCloseService(PVOID *phHandle)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RCloseServiceHandle((SC_RPC_HANDLE *)phHandle);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD NscRawQueryStatus(PVOID hHandle)
{
    SERVICE_STATUS Status;
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RQueryServiceStatus((SC_RPC_HANDLE)hHandle, &Status);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD NscRawLock(HANDLE hScm, PVOID *phLock)
{
    DWORD dwError;

    *phLock = NULL;
    RpcTryExcept
    {
        dwError = RLockServiceDatabase((SC_RPC_HANDLE)hScm, (SC_RPC_LOCK *)phLock);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
        *phLock = NULL;
    }
    RpcEndExcept;
    return dwError;
}

DWORD NscRawUnlock(PVOID *phLock)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RUnlockServiceDatabase((SC_RPC_LOCK *)phLock);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}
