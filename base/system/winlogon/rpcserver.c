/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/rpcserver.c
 * PURPOSE:         RPC server interface for the remote registry calls
 * PROGRAMMERS:     Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include "winlogon.h"

#include <rpc.h>
#include <winreg_s.h>
#include <ndk/setypes.h>

/* FUNCTIONS *****************************************************************/

/*
 * Checks that the client of the current call holds SeShutdownPrivilege enabled, or SeRemoteShutdownPrivilege
 * enabled when the transport reports the client as not local.
 * Returns ERROR_SUCCESS or ERROR_ACCESS_DENIED. The calling thread is back to its own token on return.
 */
static
ULONG
CheckShutdownPrivilege(VOID)
{
    RPC_CALL_ATTRIBUTES_V2_W Attributes;
    PRIVILEGE_SET Privileges;
    HANDLE Token = NULL;
    BOOL bLocal = TRUE, bHeld = FALSE;

    /* A client that the transport does not report as local needs the remote privilege. When the transport
       cannot answer, the client is held to the local one. */
    ZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.Version = 2;
    Attributes.Flags = RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_NO_AUTH_REQUIRED;
    if (RpcServerInqCallAttributesW(NULL, &Attributes) == RPC_S_OK)
        bLocal = (Attributes.IsClientLocal == rcclLocal);

    /* The privilege values are fixed, so the local security authority is not asked for them */
    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Attributes = SE_PRIVILEGE_ENABLED;
    Privileges.Privilege[0].Luid = RtlConvertUlongToLuid(bLocal ? SE_SHUTDOWN_PRIVILEGE : SE_REMOTE_SHUTDOWN_PRIVILEGE);

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return ERROR_ACCESS_DENIED;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        if (!PrivilegeCheck(Token, &Privileges, &bHeld))
            bHeld = FALSE;
        CloseHandle(Token);
    }

    RpcRevertToSelf();

    return bHeld ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}


BOOL
StartRpcServer(VOID)
{
    RPC_STATUS Status;

    TRACE("StartRpcServer() called\n");

    Status = RpcServerUseProtseqEpW(L"ncacn_np",
                                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    L"\\pipe\\winreg",
                                    NULL);
    if (Status != RPC_S_OK)
    {
        ERR("RpcServerUseProtseqEpW() failed (Status %lx)\n", Status);
        return FALSE;
    }

    Status = RpcServerRegisterIf(winreg_v1_0_s_ifspec,
                                 NULL,
                                 NULL);
    if (Status != RPC_S_OK)
    {
        ERR("RpcServerRegisterIf() failed (Status %lx)\n", Status);
        return FALSE;
    }

    Status = RpcServerListen(1, 20, TRUE);
    if (Status != RPC_S_OK)
    {
        ERR("RpcServerListen() failed (Status %lx)\n", Status);
        return FALSE;
    }

    TRACE("StartRpcServer() done\n");
    return TRUE;
}


void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}


void __RPC_USER MIDL_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}


void __RPC_USER RPC_HKEY_rundown(RPC_HKEY hSCObject)
{
}


/*
 * Only the shutdown calls of this interface are implemented. Every call that
 * would give access to the registry fails with ERROR_CALL_NOT_IMPLEMENTED,
 * and the context handles it would return are set to NULL.
 */

/* Function 0 */
error_status_t
WINAPI
OpenClassesRoot(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 1 */
error_status_t
WINAPI
OpenCurrentUser(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 2 */
error_status_t
WINAPI
OpenLocalMachine(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 3 */
error_status_t
WINAPI
OpenPerformanceData(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 4 */
error_status_t
WINAPI
OpenUsers(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 5 */
error_status_t
WINAPI
BaseRegCloseKey(
    PRPC_HKEY hKey)
{
    TRACE("\n");
    if (hKey)
        *hKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 6 */
error_status_t
WINAPI
BaseRegCreateKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey,
    PRPC_UNICODE_STRING lpClass,
    DWORD dwOptions,
    REGSAM samDesired,
    PRPC_SECURITY_ATTRIBUTES lpSecurityAttributes,
    PRPC_HKEY phkResult,
    LPDWORD lpdwDisposition)
{
    TRACE("\n");
    if (phkResult)
        *phkResult = NULL;
    if (lpdwDisposition)
        *lpdwDisposition = 0;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 7 */
error_status_t
WINAPI
BaseRegDeleteKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 8 */
error_status_t
WINAPI
BaseRegDeleteValue(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpValueName)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 9 */
error_status_t
WINAPI
BaseRegEnumKey(
    RPC_HKEY hKey,
    DWORD dwIndex,
    PRPC_UNICODE_STRING lpNameIn,
    PRPC_UNICODE_STRING lpNameOut,
    PRPC_UNICODE_STRING lpClassIn,
    PRPC_UNICODE_STRING *lplpClassOut,
    PFILETIME lpftLastWriteTime)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 10 */
error_status_t
WINAPI
BaseRegEnumValue(
    RPC_HKEY hKey,
    DWORD dwIndex,
    PRPC_UNICODE_STRING lpValueNameIn,
    PRPC_UNICODE_STRING lpValueNameOut,
    LPDWORD lpType,
    LPBYTE lpData,
    LPDWORD lpcbData,
    LPDWORD lpcbLen)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 11 */
error_status_t
__stdcall
BaseRegFlushKey(
    RPC_HKEY hKey)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 12 */
error_status_t
__stdcall
BaseRegGetKeySecurity(
    RPC_HKEY hKey,
    SECURITY_INFORMATION SecurityInformation,
    PRPC_SECURITY_DESCRIPTOR pRpcSecurityDescriptorIn,
    PRPC_SECURITY_DESCRIPTOR pRpcSecurityDescriptorOut)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 13 */
error_status_t
__stdcall
BaseRegLoadKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey,
    PRPC_UNICODE_STRING lpFile)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 14 - Not used on wire */
void
__stdcall
BaseRegNotifyChangeKeyValue(
    handle_t IDL_handle)
{
    TRACE("\n");
}


/* Function 15 */
error_status_t
__stdcall
BaseRegOpenKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey,
    DWORD dwOptions,
    REGSAM samDesired,
    PRPC_HKEY phkResult)
{
    TRACE("\n");
    if (phkResult)
        *phkResult = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 16 */
error_status_t
__stdcall
BaseRegQueryInfoKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpClassIn,
    PRPC_UNICODE_STRING lpClassOut,
    LPDWORD lpcSubKeys,
    LPDWORD lpcbMaxSubKeyLen,
    LPDWORD lpcbMaxClassLen,
    LPDWORD lpcValues,
    LPDWORD lpcbMaxValueNameLen,
    LPDWORD lpcbMaxValueLen,
    LPDWORD lpcbSecurityDescriptor,
    PFILETIME lpftLastWriteTime)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 17 */
error_status_t
__stdcall
BaseRegQueryValue(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpValueName,
    LPDWORD lpType,
    LPBYTE lpData,
    LPDWORD lpcbData,
    LPDWORD lpcbLen)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 18 */
error_status_t
__stdcall
BaseRegReplaceKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey,
    PRPC_UNICODE_STRING lpNewFile,
    PRPC_UNICODE_STRING lpOldFile)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 19 */
error_status_t
__stdcall
BaseRegRestoreKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpFile,
    DWORD Flags)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 20 */
error_status_t
__stdcall
BaseRegSaveKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpFile,
    PRPC_SECURITY_ATTRIBUTES pSecurityAttributes)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 21 */
error_status_t
__stdcall
BaseRegSetKeySecurity(
    RPC_HKEY hKey,
    SECURITY_INFORMATION SecurityInformation,
    PRPC_SECURITY_DESCRIPTOR pRpcSecurityDescriptor)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 22 */
error_status_t
__stdcall
BaseRegSetValue(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpValueName,
    DWORD dwType,
    LPBYTE lpData,
    DWORD cbData)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 23 */
error_status_t
__stdcall
BaseRegUnLoadKey(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 24 */
ULONG
__stdcall
BaseInitiateSystemShutdown(
    PREGISTRY_SERVER_NAME ServerName,
    PRPC_UNICODE_STRING lpMessage,
    ULONG dwTimeout,
    BOOLEAN bForceAppsClosed,
    BOOLEAN bRebootAfterShutdown)
{
    TRACE("BaseInitiateSystemShutdown()\n");
    return BaseInitiateSystemShutdownEx(ServerName,
                                        lpMessage,
                                        dwTimeout,
                                        bForceAppsClosed,
                                        bRebootAfterShutdown,
                                        0);
}


/* Function 25 */
ULONG
__stdcall
BaseAbortSystemShutdown(
    PREGISTRY_SERVER_NAME ServerName)
{
    ULONG Error;

    TRACE("BaseAbortSystemShutdown()\n");

    /* With nothing pending there is nothing to abort, whatever the state of the privilege */
    if (!IsSystemShutdownPending())
        return ERROR_NO_SHUTDOWN_IN_PROGRESS;

    Error = CheckShutdownPrivilege();
    if (Error != ERROR_SUCCESS)
        return Error;

    return TerminateSystemShutdown();
}


/* Function 26 */
error_status_t
__stdcall
BaseRegGetVersion(
    RPC_HKEY hKey,
    LPDWORD lpdwVersion)
{
    TRACE("\n");
    if (lpdwVersion)
        *lpdwVersion = 0;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 27 */
error_status_t
__stdcall
OpenCurrentConfig(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 28 - Not used on wire */
void
__stdcall
OpenDynData(
    handle_t IDL_handle)
{
    TRACE("\n");
}


/* Function 29 */
error_status_t
__stdcall
BaseRegQueryMultipleValues(
    RPC_HKEY hKey,
    PRVALENT val_listIn,
    PRVALENT val_listOut,
    DWORD num_vals,
    char *lpvalueBuf,
    LPDWORD ldwTotsize)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 30 */
ULONG
__stdcall
BaseInitiateSystemShutdownEx(
    PREGISTRY_SERVER_NAME ServerName,
    PRPC_UNICODE_STRING lpMessage,
    ULONG dwTimeout,
    BOOLEAN bForceAppsClosed,
    BOOLEAN bRebootAfterShutdown,
    ULONG dwReason)
{
    ULONG Error;

    TRACE("BaseInitiateSystemShutdownEx()\n");
    TRACE("  Message: %wZ\n", lpMessage);
    TRACE("  Timeout: %lu\n", dwTimeout);
    TRACE("  Force: %d\n", bForceAppsClosed);
    TRACE("  Reboot: %d\n", bRebootAfterShutdown);
    TRACE("  Reason: %lu\n", dwReason);

    Error = CheckShutdownPrivilege();
    if (Error != ERROR_SUCCESS)
        return Error;

    return StartSystemShutdown((PUNICODE_STRING)lpMessage,
                               dwTimeout,
                               bForceAppsClosed,
                               bRebootAfterShutdown,
                               dwReason);
}


/* Function 31 */
error_status_t
__stdcall
BaseRegSaveKeyEx(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpFile,
    PRPC_SECURITY_ATTRIBUTES pSecurityAttributes,
    DWORD Flags)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 32 */
error_status_t
__stdcall
OpenPerformanceText(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 33 */
error_status_t
__stdcall
OpenPerformanceNlsText(
    PREGISTRY_SERVER_NAME ServerName,
    REGSAM samDesired,
    PRPC_HKEY phKey)
{
    TRACE("\n");
    if (phKey)
        *phKey = NULL;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 34 */
error_status_t
__stdcall
BaseRegQueryMultipleValues2(
    RPC_HKEY hKey,
    PRVALENT val_listIn,
    PRVALENT val_listOut,
    DWORD num_vals,
    char *lpvalueBuf,
    LPDWORD ldwTotsize,
    LPDWORD ldwRequiredSize)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/* Function 35 */
error_status_t
__stdcall
BaseRegDeleteKeyEx(
    RPC_HKEY hKey,
    PRPC_UNICODE_STRING lpSubKey,
    REGSAM AccessMask,
    DWORD Reserved)
{
    TRACE("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* EOF */
