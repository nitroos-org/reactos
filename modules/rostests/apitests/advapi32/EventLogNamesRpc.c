/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the event log functions that take a log, source or backup file name, for
 *              EventLogCountedNames
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * advapi32 always sends a name built with RtlInitUnicodeString / RtlInitAnsiString. These wrappers send the
 * counted string exactly as given (buffer, Length, MaximumLength) through the generated client stub.
 * The allocation functions are in NotifyServiceScmRpc.c (same program).
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>

#include "eventlogrpc_c.h"

#include "EventLogNamesRpc.h"

#define RAW_CALL(expr) \
    do { \
        RpcTryExcept { Status = (expr); } \
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { Status = ELN_RPC_EXCEPTION + RpcExceptionCode(); } \
        RpcEndExcept; \
    } while (0)

handle_t __RPC_USER
EVENTLOG_HANDLE_W_bind(EVENTLOG_HANDLE_W UNCServerName)
{
    handle_t hBinding = NULL;
    RPC_WSTR pszStringBinding;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncacn_np", (RPC_WSTR)UNCServerName,
                                 (RPC_WSTR)L"\\pipe\\EventLog", NULL, &pszStringBinding) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(pszStringBinding, &hBinding) != RPC_S_OK)
        hBinding = NULL;
    RpcStringFreeW(&pszStringBinding);
    return hBinding;
}

void __RPC_USER
EVENTLOG_HANDLE_W_unbind(EVENTLOG_HANDLE_W UNCServerName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

handle_t __RPC_USER
EVENTLOG_HANDLE_A_bind(EVENTLOG_HANDLE_A UNCServerName)
{
    handle_t hBinding = NULL;
    RPC_CSTR pszStringBinding;

    if (RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncacn_np", (RPC_CSTR)UNCServerName,
                                 (RPC_CSTR)"\\pipe\\EventLog", NULL, &pszStringBinding) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingA(pszStringBinding, &hBinding) != RPC_S_OK)
        hBinding = NULL;
    RpcStringFreeA(&pszStringBinding);
    return hBinding;
}

void __RPC_USER
EVENTLOG_HANDLE_A_unbind(EVENTLOG_HANDLE_A UNCServerName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

static void
InitW(PRPC_UNICODE_STRING String, PCWSTR Buffer, USHORT Length, USHORT MaximumLength)
{
    String->Length = Length;
    String->MaximumLength = MaximumLength;
    String->Buffer = (PWSTR)Buffer;
}

static void
InitA(PRPC_STRING String, PCSTR Buffer, USHORT Length, USHORT MaximumLength)
{
    String->Length = Length;
    String->MaximumLength = MaximumLength;
    String->Buffer = (PSTR)Buffer;
}

LONG
ElnOpenW(BOOL Register, PCWSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle)
{
    RPC_UNICODE_STRING Name, Empty = {0, 0, NULL};
    LONG Status;

    *Handle = NULL;
    InitW(&Name, Buffer, Length, MaximumLength);
    if (Register)
        RAW_CALL(ElfrRegisterEventSourceW(NULL, &Name, &Empty, 1, 1, (IELF_HANDLE *)Handle));
    else
        RAW_CALL(ElfrOpenELW(NULL, &Name, &Empty, 1, 1, (IELF_HANDLE *)Handle));
    return Status;
}

LONG
ElnOpenA(BOOL Register, PCSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle)
{
    RPC_STRING Name, Empty = {0, 0, NULL};
    LONG Status;

    *Handle = NULL;
    InitA(&Name, Buffer, Length, MaximumLength);
    if (Register)
        RAW_CALL(ElfrRegisterEventSourceA(NULL, &Name, &Empty, 1, 1, (IELF_HANDLE *)Handle));
    else
        RAW_CALL(ElfrOpenELA(NULL, &Name, &Empty, 1, 1, (IELF_HANDLE *)Handle));
    return Status;
}

LONG
ElnOpenBackupW(PCWSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle)
{
    RPC_UNICODE_STRING Name;
    LONG Status;

    *Handle = NULL;
    InitW(&Name, Buffer, Length, MaximumLength);
    RAW_CALL(ElfrOpenBELW(NULL, &Name, 1, 1, (IELF_HANDLE *)Handle));
    return Status;
}

LONG
ElnOpenBackupA(PCSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle)
{
    RPC_STRING Name;
    LONG Status;

    *Handle = NULL;
    InitA(&Name, Buffer, Length, MaximumLength);
    RAW_CALL(ElfrOpenBELA(NULL, &Name, 1, 1, (IELF_HANDLE *)Handle));
    return Status;
}

LONG
ElnBackupW(PVOID Handle, PCWSTR Buffer, USHORT Length, USHORT MaximumLength)
{
    RPC_UNICODE_STRING Name;
    LONG Status;

    InitW(&Name, Buffer, Length, MaximumLength);
    RAW_CALL(ElfrBackupELFW((IELF_HANDLE)Handle, &Name));
    return Status;
}

LONG
ElnBackupA(PVOID Handle, PCSTR Buffer, USHORT Length, USHORT MaximumLength)
{
    RPC_STRING Name;
    LONG Status;

    InitA(&Name, Buffer, Length, MaximumLength);
    RAW_CALL(ElfrBackupELFA((IELF_HANDLE)Handle, &Name));
    return Status;
}

LONG
ElnClearA(PVOID Handle, PCSTR Buffer, USHORT Length, USHORT MaximumLength)
{
    RPC_STRING Name;
    LONG Status;

    InitA(&Name, Buffer, Length, MaximumLength);
    RAW_CALL(ElfrClearELFA((IELF_HANDLE)Handle, &Name));
    return Status;
}

LONG
ElnRecords(PVOID Handle, PULONG Oldest, PULONG Count)
{
    LONG Status;

    *Oldest = *Count = 0;
    RAW_CALL(ElfrOldestRecord((IELF_HANDLE)Handle, Oldest));
    if (Status != 0)
        return Status;
    RAW_CALL(ElfrNumberOfRecords((IELF_HANDLE)Handle, Count));
    return Status;
}

LONG
ElnClose(BOOL Register, PVOID *Handle)
{
    LONG Status;

    if (*Handle == NULL)
        return 0;
    if (Register)
        RAW_CALL(ElfrDeregisterEventSource((IELF_HANDLE *)Handle));
    else
        RAW_CALL(ElfrCloseEL((IELF_HANDLE *)Handle));
    return Status;
}
