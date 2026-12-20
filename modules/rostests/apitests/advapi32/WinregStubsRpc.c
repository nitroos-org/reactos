/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the winreg interface served on \pipe\winreg, for WinregStubs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The allocation functions are in NotifyServiceScmRpc.c (same program).
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>

#include "winreg_c.h"

#include "WinregStubsRpc.h"

handle_t __RPC_USER
PREGISTRY_SERVER_NAME_bind(PREGISTRY_SERVER_NAME pszServerName)
{
    handle_t hBinding = NULL;
    RPC_WSTR pszStringBinding;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncacn_np", (RPC_WSTR)pszServerName,
                                 (RPC_WSTR)L"\\pipe\\winreg", NULL, &pszStringBinding) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(pszStringBinding, &hBinding) != RPC_S_OK)
        hBinding = NULL;
    RpcStringFreeW(&pszStringBinding);
    return hBinding;
}

void __RPC_USER
PREGISTRY_SERVER_NAME_unbind(PREGISTRY_SERVER_NAME pszServerName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

LONG
WrOpenLocalMachine(PVOID *Handle)
{
    LONG Status;

    *Handle = NULL;
    RpcTryExcept
    {
        Status = OpenLocalMachine(NULL, KEY_READ, (PRPC_HKEY)Handle);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = WR_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return Status;
}

LONG
WrOpenSubKey(PVOID *Handle)
{
    LONG Status;
    RPC_UNICODE_STRING Name;
    RPC_HKEY Key = NULL;

    *Handle = NULL;
    Name.Length = 0;
    Name.MaximumLength = 0;
    Name.Buffer = NULL;
    RpcTryExcept
    {
        Status = BaseRegOpenKey(NULL, &Name, 0, KEY_READ, &Key);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = WR_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    *Handle = Key;
    return Status;
}
