/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls to the service control manager's RPC interface for ServiceRequestChecks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * advapi32 builds its requests itself (it never sends a missing string or a list that is not inside its size); these
 * wrappers send the request as given, through the generated client stub. The binding comes from the context handle.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <rpc.h>
#include <rpcndr.h>

#include "svcctl_c.h"

#include "ServiceRequestChecksRpc.h"

DWORD SrcRawStartW(HANDLE hService, DWORD argc, LPWSTR *pStrings)
{
    STRING_PTRSW Vector[8];
    DWORD i, dwError;

    if (argc > 8)
        return ERROR_INVALID_PARAMETER;
    for (i = 0; i < argc; i++)
        Vector[i].StringPtr = pStrings[i];

    RpcTryExcept
    {
        dwError = RStartServiceW((SC_RPC_HANDLE)hService, argc, Vector);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawStartA(HANDLE hService, DWORD argc, LPSTR *pStrings)
{
    STRING_PTRSA Vector[8];
    DWORD i, dwError;

    if (argc > 8)
        return ERROR_INVALID_PARAMETER;
    for (i = 0; i < argc; i++)
        Vector[i].StringPtr = pStrings[i];

    RpcTryExcept
    {
        dwError = RStartServiceA((SC_RPC_HANDLE)hService, argc, Vector);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawStartANoVector(HANDLE hService, DWORD argc)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RStartServiceA((SC_RPC_HANDLE)hService, argc, NULL);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawChangeDependencies(HANDLE hService, const void *pDeps, DWORD cbDeps)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RChangeServiceConfigW((SC_RPC_HANDLE)hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE,
                                        SERVICE_NO_CHANGE, NULL, NULL, NULL, (LPBYTE)pDeps, cbDeps,
                                        NULL, NULL, 0, NULL);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawCreate(HANDLE hScm, LPCWSTR lpName, LPCWSTR lpPath, const void *pDeps, DWORD cbDeps, PVOID *phService)
{
    SC_RPC_HANDLE hNew = NULL;
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RCreateServiceW((SC_RPC_HANDLE)hScm, lpName, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                  SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, lpPath, NULL, NULL,
                                  (LPBYTE)pDeps, cbDeps, NULL, NULL, 0, &hNew);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
        hNew = NULL;
    }
    RpcEndExcept;
    *phService = hNew;
    return dwError;
}

DWORD SrcRawStartWNoVector(HANDLE hService, DWORD argc)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RStartServiceW((SC_RPC_HANDLE)hService, argc, NULL);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawChangeDependenciesA(HANDLE hService, const void *pDeps, DWORD cbDeps)
{
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RChangeServiceConfigA((SC_RPC_HANDLE)hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE,
                                        SERVICE_NO_CHANGE, NULL, NULL, NULL, (LPBYTE)pDeps, cbDeps,
                                        NULL, NULL, 0, NULL);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return dwError;
}

DWORD SrcRawCreateA(HANDLE hScm, LPSTR lpName, LPSTR lpPath, const void *pDeps, DWORD cbDeps, PVOID *phService)
{
    SC_RPC_HANDLE hNew = NULL;
    DWORD dwError;

    RpcTryExcept
    {
        dwError = RCreateServiceA((SC_RPC_HANDLE)hScm, lpName, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                  SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, lpPath, NULL, NULL,
                                  (LPBYTE)pDeps, cbDeps, NULL, NULL, 0, &hNew);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = SRC_RPC_EXCEPTION + RpcExceptionCode();
        hNew = NULL;
    }
    RpcEndExcept;
    *phService = hNew;
    return dwError;
}
