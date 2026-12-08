/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of every service control manager function that takes a context handle, for
 *              ScmContextHandleKinds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The context handles of the interface are not typed (SC_RPC_HANDLE is the type of the manager and the service
 * handle, SC_RPC_LOCK and SC_NOTIFY_RPC_HANDLE are plain context handles too). advapi32 never passes a handle where
 * another kind is expected; these wrappers do, through the generated client stub, with the arguments of an ordinary
 * call, so that a refusal is the refusal of the handle and not of an argument. The bind and allocation functions are
 * in NotifyServiceScmRpc.c (same program).
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <rpc.h>
#include <rpcndr.h>

#include "svcctl_c.h"

#include "ScmContextHandleKindsRpc.h"

#define RAW_RPC_EXCEPTION 0x40000000

#define RAW_CALL(expr) \
    do { \
        RpcTryExcept { dwError = (expr); } \
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { dwError = RAW_RPC_EXCEPTION + RpcExceptionCode(); } \
        RpcEndExcept; \
    } while (0)

typedef DWORD (*CASEFN)(PVOID *phHandle);

static DWORD CaseClose(PVOID *ph)
{
    DWORD dwError;
    RAW_CALL(RCloseServiceHandle((SC_RPC_HANDLE *)ph));
    return dwError;
}

static DWORD CaseControl(PVOID *ph)
{
    SERVICE_STATUS Status;
    DWORD dwError;
    RAW_CALL(RControlService((SC_RPC_HANDLE)*ph, SERVICE_CONTROL_INTERROGATE, &Status));
    return dwError;
}

static DWORD CaseDelete(PVOID *ph)
{
    DWORD dwError;
    RAW_CALL(RDeleteService((SC_RPC_HANDLE)*ph));
    return dwError;
}

static DWORD CaseLock(PVOID *ph)
{
    SC_RPC_LOCK Lock = NULL;
    DWORD dwError;
    RAW_CALL(RLockServiceDatabase((SC_RPC_HANDLE)*ph, &Lock));
    if (dwError == ERROR_SUCCESS && Lock)
    {
        /* a manager handle: the lock is taken, give it back */
        RpcTryExcept { RUnlockServiceDatabase(&Lock); }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { }
        RpcEndExcept;
    }
    return dwError;
}

static DWORD CaseQuerySecurity(PVOID *ph)
{
    BYTE Buffer[512];
    DWORD dwNeeded = 0, dwError;
    RAW_CALL(RQueryServiceObjectSecurity((SC_RPC_HANDLE)*ph, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer),
                                         &dwNeeded));
    return dwError;
}

static DWORD CaseSetSecurity(PVOID *ph)
{
    BYTE Descriptor[32] = {0};
    DWORD dwError;
    RAW_CALL(RSetServiceObjectSecurity((SC_RPC_HANDLE)*ph, DACL_SECURITY_INFORMATION, Descriptor, sizeof(Descriptor)));
    return dwError;
}

static DWORD CaseQueryStatus(PVOID *ph)
{
    SERVICE_STATUS Status;
    DWORD dwError;
    RAW_CALL(RQueryServiceStatus((SC_RPC_HANDLE)*ph, &Status));
    return dwError;
}

static DWORD CaseUnlock(PVOID *ph)
{
    DWORD dwError;
    RAW_CALL(RUnlockServiceDatabase((SC_RPC_LOCK *)ph));
    return dwError;
}

static DWORD CaseChangeConfig(PVOID *ph)
{
    DWORD dwError;
    RAW_CALL(RChangeServiceConfigW((SC_RPC_HANDLE)*ph, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE,
                                   NULL, NULL, NULL, NULL, 0, NULL, NULL, 0, NULL));
    return dwError;
}

static DWORD CaseCreateService(PVOID *ph)
{
    SC_RPC_HANDLE hNew = NULL;
    DWORD dwError;
    RAW_CALL(RCreateServiceW((SC_RPC_HANDLE)*ph, L"RosKindsNoSuchNew", NULL, SERVICE_QUERY_STATUS | DELETE,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL,
                             L"C:\\RosKindsNoSuchNew.exe", NULL, NULL, NULL, 0, NULL, NULL, 0, &hNew));
    if (dwError == ERROR_SUCCESS && hNew)
    {
        RpcTryExcept
        {
            RDeleteService(hNew);
            RCloseServiceHandle(&hNew);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { }
        RpcEndExcept;
    }
    return dwError;
}

static DWORD CaseEnumDependents(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwReturned = 0, dwError;
    RAW_CALL(REnumDependentServicesW((SC_RPC_HANDLE)*ph, SERVICE_STATE_ALL, Buffer, sizeof(Buffer), &dwNeeded,
                                     &dwReturned));
    return dwError;
}

static DWORD CaseEnumServices(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwReturned = 0, dwError;
    RAW_CALL(REnumServicesStatusW((SC_RPC_HANDLE)*ph, SERVICE_WIN32, SERVICE_STATE_ALL, Buffer, sizeof(Buffer),
                                  &dwNeeded, &dwReturned, NULL));
    return dwError;
}

static DWORD CaseOpenService(PVOID *ph)
{
    SC_RPC_HANDLE hNew = NULL;
    DWORD dwError;
    RAW_CALL(ROpenServiceW((SC_RPC_HANDLE)*ph, L"RosKindsNoSuchService", SERVICE_QUERY_STATUS, &hNew));
    if (dwError == ERROR_SUCCESS && hNew)
    {
        RpcTryExcept { RCloseServiceHandle(&hNew); }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { }
        RpcEndExcept;
    }
    return dwError;
}

static DWORD CaseQueryConfig(PVOID *ph)
{
    BYTE Buffer[2048];
    DWORD dwNeeded = 0, dwError;
    RAW_CALL(RQueryServiceConfigW((SC_RPC_HANDLE)*ph, Buffer, sizeof(Buffer), &dwNeeded));
    return dwError;
}

static DWORD CaseQueryLockStatus(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwError;
    RAW_CALL(RQueryServiceLockStatusW((SC_RPC_HANDLE)*ph, Buffer, sizeof(Buffer), &dwNeeded));
    return dwError;
}

static DWORD CaseStart(PVOID *ph)
{
    DWORD dwError;
    RAW_CALL(RStartServiceW((SC_RPC_HANDLE)*ph, 0, NULL));
    return dwError;
}

static DWORD CaseDisplayName(PVOID *ph)
{
    WCHAR Buffer[80];
    DWORD dwChars = 64, dwError;
    RAW_CALL(RGetServiceDisplayNameW((SC_RPC_HANDLE)*ph, L"RosKindsNoSuchService", Buffer, &dwChars));
    return dwError;
}

static DWORD CaseKeyName(PVOID *ph)
{
    WCHAR Buffer[80];
    DWORD dwChars = 64, dwError;
    RAW_CALL(RGetServiceKeyNameW((SC_RPC_HANDLE)*ph, L"RosKindsNoSuchDisplayName", Buffer, &dwChars));
    return dwError;
}

static DWORD CaseGroupState(PVOID *ph)
{
    DWORD dwState = 0, dwError;
    RAW_CALL(RI_ScGetCurrentGroupStateW((SC_RPC_HANDLE)*ph, NULL, &dwState));
    return dwError;
}

static DWORD CaseEnumGroup(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwReturned = 0, dwError;
    RAW_CALL(REnumServiceGroupW((SC_RPC_HANDLE)*ph, SERVICE_WIN32, SERVICE_STATE_ALL, Buffer, sizeof(Buffer),
                                &dwNeeded, &dwReturned, NULL, NULL));
    return dwError;
}

static DWORD CaseChangeConfig2(PVOID *ph)
{
    SC_RPC_CONFIG_INFOW Info;
    DWORD dwError;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwInfoLevel = SERVICE_CONFIG_DESCRIPTION;
    RAW_CALL(RChangeServiceConfig2W((SC_RPC_HANDLE)*ph, Info));
    return dwError;
}

static DWORD CaseQueryConfig2(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwError;
    RAW_CALL(RQueryServiceConfig2W((SC_RPC_HANDLE)*ph, SERVICE_CONFIG_DESCRIPTION, Buffer, sizeof(Buffer), &dwNeeded));
    return dwError;
}

static DWORD CaseQueryStatusEx(PVOID *ph)
{
    BYTE Buffer[64];
    DWORD dwNeeded = 0, dwError;
    RAW_CALL(RQueryServiceStatusEx((SC_RPC_HANDLE)*ph, SC_STATUS_PROCESS_INFO, Buffer, sizeof(SERVICE_STATUS_PROCESS),
                                   &dwNeeded));
    return dwError;
}

static DWORD CaseEnumServicesEx(PVOID *ph)
{
    BYTE Buffer[1024];
    DWORD dwNeeded = 0, dwReturned = 0, dwError;
    RAW_CALL(REnumServicesStatusExW((SC_RPC_HANDLE)*ph, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                    Buffer, sizeof(Buffer), &dwNeeded, &dwReturned, NULL, NULL));
    return dwError;
}

static DWORD CaseTagInfo(PVOID *ph)
{
    TAG_INFO_NAME_FROM_TAG_IN_PARAMS In;
    PTAG_INFO_NAME_FROM_TAG_IN_PARAMS pIn = &In;
    PTAG_INFO_NAME_FROM_TAG_OUT_PARAMS pOut = NULL;
    DWORD dwError;

    In.dwPid = GetCurrentProcessId();
    In.dwTag = 1;
    RAW_CALL(RI_ScQueryServiceTagInfo((SC_RPC_HANDLE)*ph, TagInfoLevelNameFromTag, &pIn, &pOut));
    return dwError;
}

static DWORD CaseNotify(PVOID *ph)
{
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    SC_RPC_NOTIFY_PARAMS RpcParams;
    GUID ClientGuid, ScmGuid;
    SC_NOTIFY_RPC_HANDLE hNotify = NULL;
    BOOL bQueue = FALSE;
    DWORD dwError;

    ZeroMemory(&Params, sizeof(Params));
    ZeroMemory(&ClientGuid, sizeof(ClientGuid));
    ZeroMemory(&ScmGuid, sizeof(ScmGuid));
    Params.dwNotifyMask = SERVICE_NOTIFY_STOPPED;
    RpcParams.dwInfoLevel = 2;
    RpcParams.pStatusChangeParam2 = &Params;
    RAW_CALL(RNotifyServiceStatusChange((SC_RPC_HANDLE)*ph, RpcParams, &ClientGuid, &ScmGuid, &bQueue, &hNotify));
    if (dwError == ERROR_SUCCESS && hNotify)
    {
        BOOL bApc = FALSE;
        RpcTryExcept { RCloseNotifyHandle(&hNotify, &bApc); }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { }
        RpcEndExcept;
    }
    return dwError;
}

static DWORD CaseValidatePnp(PVOID *ph)
{
    RPC_SERVICE_STATUS_HANDLE hStatus = 0;
    DWORD dwError;
    RAW_CALL(RI_ScValidatePnPService((SC_RPC_HANDLE)*ph, L"RosKindsNoSuchService", &hStatus));
    return dwError;
}

static DWORD CaseGetResults(PVOID *ph)
{
    PSC_RPC_NOTIFY_PARAMS_LIST List = NULL;
    DWORD dwError;
    RAW_CALL(RGetNotifyResults((SC_NOTIFY_RPC_HANDLE)*ph, &List));
    return dwError;
}

static DWORD CaseCloseNotify(PVOID *ph)
{
    BOOL bApc = FALSE;
    DWORD dwError;
    RAW_CALL(RCloseNotifyHandle((SC_NOTIFY_RPC_HANDLE *)ph, &bApc));
    return dwError;
}

static const struct
{
    const char *Name;
    UINT Accepts;
    DWORD Expected;
    CASEFN Function;
} Cases[] =
{
    { "RCloseServiceHandle",              KIND_MANAGER | KIND_SERVICE, ERROR_INVALID_HANDLE, CaseClose },
    { "RControlService",                  KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseControl },
    { "RDeleteService",                   KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseDelete },
    { "RLockServiceDatabase",             KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseLock },
    { "RQueryServiceObjectSecurity",      KIND_MANAGER | KIND_SERVICE, ERROR_INVALID_HANDLE, CaseQuerySecurity },
    { "RSetServiceObjectSecurity",        KIND_MANAGER | KIND_SERVICE, ERROR_INVALID_HANDLE, CaseSetSecurity },
    { "RQueryServiceStatus",              KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseQueryStatus },
    { "RUnlockServiceDatabase",           KIND_LOCK,                   ERROR_INVALID_SERVICE_LOCK, CaseUnlock },
    { "RChangeServiceConfigW",            KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseChangeConfig },
    { "RCreateServiceW",                  KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseCreateService },
    { "REnumDependentServicesW",          KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseEnumDependents },
    { "REnumServicesStatusW",             KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseEnumServices },
    { "ROpenServiceW",                    KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseOpenService },
    { "RQueryServiceConfigW",             KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseQueryConfig },
    { "RQueryServiceLockStatusW",         KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseQueryLockStatus },
    { "RStartServiceW",                   KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseStart },
    { "RGetServiceDisplayNameW",          KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseDisplayName },
    { "RGetServiceKeyNameW",              KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseKeyName },
    { "RI_ScGetCurrentGroupStateW",       KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseGroupState },
    { "REnumServiceGroupW",               KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseEnumGroup },
    { "RChangeServiceConfig2W",           KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseChangeConfig2 },
    { "RQueryServiceConfig2W",            KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseQueryConfig2 },
    { "RQueryServiceStatusEx",            KIND_SERVICE,                ERROR_INVALID_HANDLE, CaseQueryStatusEx },
    { "REnumServicesStatusExW",           KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseEnumServicesEx },
    { "RI_ScQueryServiceTagInfo",         KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseTagInfo },
    { "RNotifyServiceStatusChange",       KIND_MANAGER | KIND_SERVICE, ERROR_INVALID_HANDLE, CaseNotify },
    { "RGetNotifyResults",                KIND_NOTIFY,                 ERROR_INVALID_HANDLE, CaseGetResults },
    { "RCloseNotifyHandle",               KIND_NOTIFY,                 ERROR_INVALID_HANDLE, CaseCloseNotify },
    { "RI_ScValidatePnPService",          KIND_MANAGER,                ERROR_INVALID_HANDLE, CaseValidatePnp },
};

UINT ScmKindCaseCount(VOID)
{
    return sizeof(Cases) / sizeof(Cases[0]);
}

const char *ScmKindCaseName(UINT Case)
{
    return Cases[Case].Name;
}

UINT ScmKindCaseAccepts(UINT Case)
{
    return Cases[Case].Accepts;
}

DWORD ScmKindCaseExpected(UINT Case)
{
    return Cases[Case].Expected;
}

DWORD ScmKindCall(UINT Case, PVOID *phHandle)
{
    return Cases[Case].Function(phHandle);
}
