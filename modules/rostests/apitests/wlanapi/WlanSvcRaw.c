/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the WLAN service's RPC interface, for WlanSvcCloseHandle: wlanapi hands the handle of
 *              the close call by value, so the handle that the server leaves behind can not be seen through it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>
#include <wlansvc_c.h>

#include "WlanSvcRaw.h"

#define RAW_RPC_EXCEPTION 0x40000000

void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), 0, len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR *ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

handle_t __RPC_USER WLANSVC_HANDLE_bind(WLANSVC_HANDLE szMachineName)
{
    RPC_WSTR String = NULL;
    handle_t Binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", (RPC_WSTR)szMachineName, (RPC_WSTR)L"wlansvc", NULL,
                                 &String) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

void __RPC_USER WLANSVC_HANDLE_unbind(WLANSVC_HANDLE szMachineName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

DWORD WlsRawOpen(PVOID *phHandle)
{
    WCHAR Machine[] = L"localhost";
    DWORD dwNegotiated = 0, dwError;

    *phHandle = NULL;
    RpcTryExcept
    {
        dwError = _RpcOpenHandle(Machine, 1, &dwNegotiated, (WLANSVC_RPC_HANDLE *)phHandle);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
        *phHandle = NULL;
    }
    RpcEndExcept;
    return dwError;
}

DWORD WlsRawClose(PVOID *phHandle)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = _RpcCloseHandle((WLANSVC_RPC_HANDLE *)phHandle);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = RAW_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

VOID WlsRawDestroy(PVOID *phHandle)
{
    if (*phHandle)
        RpcSsDestroyClientContext(phHandle);
}
