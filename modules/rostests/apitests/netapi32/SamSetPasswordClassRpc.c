/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A raw request to the account database's RPC interface for SamSetPasswordClass
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * samlib never sends the set-password information class to the server as it is (it sends the hashes); this wrapper
 * sends the class through the generated client stub, with the context handle of a user opened through samlib.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>
#include <ndk/rtlfuncs.h>
#include <ntsam.h>
#include <sam_c.h>

#include "SamSetPasswordClassRpc.h"

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}

void __RPC_USER midl_user_free(void __RPC_FAR *ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

/* for the calls that are not made on a handle of samlib: SamrConnect5 */
handle_t __RPC_USER PSAMPR_SERVER_NAME_bind(PSAMPR_SERVER_NAME pszSystemName)
{
    handle_t hBinding = NULL;
    WCHAR *pszBinding;

    if (RpcStringBindingComposeW(NULL, L"ncacn_np", pszSystemName, L"\\pipe\\samr", NULL, &pszBinding) == RPC_S_OK)
    {
        RpcBindingFromStringBindingW(pszBinding, &hBinding);
        RpcStringFreeW(&pszBinding);
    }
    return hBinding;
}

void __RPC_USER PSAMPR_SERVER_NAME_unbind(PSAMPR_SERVER_NAME pszSystemName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

/* the status of the call; an exception of the RPC runtime is returned as SSPC_RPC_EXCEPTION plus its code */
LONG SspcRawSetPasswordClass(HANDLE hUser, PWSTR pwszPassword, BOOLEAN bExpired)
{
    SAMPR_USER_INFO_BUFFER Buffer;
    LONG Status;

    RtlZeroMemory(&Buffer, sizeof(Buffer));
    Buffer.SetPassword.Password.Length = (USHORT)(wcslen(pwszPassword) * sizeof(WCHAR));
    Buffer.SetPassword.Password.MaximumLength = Buffer.SetPassword.Password.Length;
    Buffer.SetPassword.Password.Buffer = pwszPassword;
    Buffer.SetPassword.PasswordExpired = bExpired;

    RpcTryExcept
    {
        Status = SamrSetInformationUser((SAMPR_HANDLE)hUser, UserSetPasswordInformation, &Buffer);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = SSPC_RPC_EXCEPTION + RpcExceptionCode();
    }
    RpcEndExcept;
    return Status;
}
