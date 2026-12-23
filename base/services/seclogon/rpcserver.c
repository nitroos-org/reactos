/*
 * PROJECT:     ReactOS Secondary Logon Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Secondary Logon service RPC server
 * COPYRIGHT:   Eric Kohl 2022 <eric.kohl@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include <ndk/setypes.h>

#include <seclogon_s.h>

WINE_DEFAULT_DEBUG_CHANNEL(seclogon);

/* Not in the SDK headers */
BOOL
WINAPI
LogonUserExExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _In_opt_ PTOKEN_GROUPS pTokenGroups,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits);

/* FUNCTIONS *****************************************************************/


void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}


void __RPC_USER midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}


DWORD
StartRpcServer(VOID)
{
    NTSTATUS Status;

    Status = lpServiceGlobals->StartRpcServer(L"seclogon", ISeclogon_v1_0_s_ifspec);
    TRACE("StartRpcServer returned 0x%08lx\n", Status);

    return RtlNtStatusToDosError(Status);
}


DWORD
StopRpcServer(VOID)
{
    NTSTATUS Status;

    Status = lpServiceGlobals->StopRpcServer(ISeclogon_v1_0_s_ifspec);
    TRACE("StopRpcServer returned 0x%08lx\n", Status);

    return RtlNtStatusToDosError(Status);
}


/*
 * The session of the RPC caller: the session of the process at the other end of the call, which the
 * kernel recorded when that process opened the pipe. Never the session of the token the call came
 * with: a token's session id is only what its creator set (a token from LogonUser and the anonymous
 * token say session 0 whatever session the program runs in), and any program may impersonate one.
 * The caller must also be the process the request names, the one that gets the handles.
 */
static
DWORD
SeclGetCallerSession(
    _In_ handle_t hBinding,
    _In_ DWORD dwRequestProcessId,
    _Out_ PDWORD SessionId)
{
    ULONG ClientProcessId = 0;
    RPC_STATUS RpcStatus;

    RpcStatus = I_RpcBindingInqLocalClientPID(hBinding, &ClientProcessId);
    if (RpcStatus != RPC_S_OK || ClientProcessId == 0)
    {
        WARN("No local client process for the call, RPC status %lu\n", RpcStatus);
        return ERROR_ACCESS_DENIED;
    }
    if (ClientProcessId != dwRequestProcessId)
    {
        WARN("The request names process %lu, the caller is process %lu\n", dwRequestProcessId, ClientProcessId);
        return ERROR_ACCESS_DENIED;
    }
    if (!ProcessIdToSessionId(ClientProcessId, SessionId))
    {
        WARN("Cannot read the session of process %lu, Error %lu\n", ClientProcessId, GetLastError());
        return ERROR_ACCESS_DENIED;
    }
    return ERROR_SUCCESS;
}

/*
 * Whether the token confines its program (restricted SIDs, an AppContainer, less than medium integrity). Such a
 * program must not get back, through a program of a second account, what was taken from it. A token that cannot be
 * read counts as confined.
 */
static
BOOL
SeclIsConfinedToken(
    _In_ HANDLE hToken)
{
    UCHAR Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD IsAppContainer = TRUE, Length;

    if (IsTokenRestricted(hToken))
        return TRUE;
    if (!GetTokenInformation(hToken, TokenIsAppContainer, &IsAppContainer, sizeof(IsAppContainer), &Length) ||
        IsAppContainer)
    {
        return TRUE;
    }
    if (!GetTokenInformation(hToken, TokenIntegrityLevel, Label, sizeof(Buffer), &Length))
        return TRUE;
    return *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1) <
           SECURITY_MANDATORY_MEDIUM_RID;
}

/*
 * The logon SID of the caller for the program of the new logon: with it the program may use the caller's window
 * station, desktop and named objects, and no DACL has to change. *ppLogonSid is a heap copy, or NULL when the
 * program gets a logon SID of its own: the caller has none it may use, or its token confines it.
 *
 * The SID comes from the token of the calling process, never from the request. The token the call came with must
 * carry it too: a process id alone could name another process by now. (advapi32 makes the call with the token of the
 * process, also for a thread that impersonates somebody.)
 */
static
DWORD
SeclGetCallerLogonSid(
    _In_ handle_t hBinding,
    _In_ HANDLE hCallerProcess,
    _Out_ PSID *ppLogonSid)
{
    HANDLE hToken, hClientToken = NULL;
    PSID ClientSid = NULL, Sid;
    DWORD dwError;

    *ppLogonSid = NULL;

    if (!OpenProcessToken(hCallerProcess, TOKEN_QUERY, &hToken))
    {
        dwError = GetLastError();
        WARN("Cannot open the token of the caller, Error %lu\n", dwError);
        return dwError;
    }
    Sid = SeclGetLogonSid(hToken, TRUE);
    if (Sid != NULL && !SeclIsConfinedToken(hToken) && RpcImpersonateClient(hBinding) == RPC_S_OK)
    {
        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hClientToken))
            hClientToken = NULL;
        RpcRevertToSelfEx(hBinding);
    }
    if (hClientToken != NULL)
    {
        ClientSid = SeclGetLogonSid(hClientToken, TRUE);
        if (ClientSid != NULL && EqualSid(ClientSid, Sid) && !SeclIsConfinedToken(hClientToken))
        {
            *ppLogonSid = Sid;
            Sid = NULL;
        }
        if (ClientSid != NULL)
            HeapFree(GetProcessHeap(), 0, ClientSid);
        CloseHandle(hClientToken);
    }
    if (Sid != NULL)
        HeapFree(GetProcessHeap(), 0, Sid);
    CloseHandle(hToken);
    if (*ppLogonSid == NULL)
        TRACE("The program gets a logon SID of its own\n");
    return ERROR_SUCCESS;
}

/*
 * The environment block of a request, as CreateProcessAsUserW reads it (UTF-16 with CREATE_UNICODE_ENVIRONMENT,
 * ANSI otherwise): every entry ends inside the Size bytes of the block, and so does the empty entry that ends
 * the block.
 */
static
BOOL
SeclIsValidEnvironment(
    _In_ const BYTE *Environment,
    _In_ DWORD Size,
    _In_ BOOL Unicode)
{
    SIZE_T Count, i = 0;

    if (Unicode)
    {
        const WCHAR *p = (const WCHAR *)Environment;

        Count = Size / sizeof(WCHAR);
        for (;;)
        {
            if (i >= Count)
                return FALSE;
            if (p[i] == UNICODE_NULL)
                return TRUE;
            while (i < Count && p[i] != UNICODE_NULL)
                i++;
            if (i >= Count)
                return FALSE;
            i++;
        }
    }
    else
    {
        const CHAR *p = (const CHAR *)Environment;

        Count = Size;
        for (;;)
        {
            if (i >= Count)
                return FALSE;
            if (p[i] == ANSI_NULL)
                return TRUE;
            while (i < Count && p[i] != ANSI_NULL)
                i++;
            if (i >= Count)
                return FALSE;
            i++;
        }
    }
}

VOID
__stdcall
SeclCreateProcessWithLogonW(
    _In_ handle_t hBinding,
    _In_ SECL_REQUEST *pRequest,
    _Out_ SECL_RESPONSE *pResponse)
{
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;

    PROFILEINFOW ProfileInfo;
    SECL_DESKTOP_ACCESS *DesktopAccess = NULL;
    SECL_NAMESPACE_ACCESS *NamespaceAccess = NULL;
    PWSTR pszDesktop = NULL;
    PCWSTR ClientDesktop = NULL;
    LPVOID pEnvironment = NULL;
    PBYTE pEnvironmentCopy = NULL;
    DWORD dwCreationFlags;
    HANDLE hToken = NULL;
    HANDLE hTargetProcessHandle = NULL;
    PSID CallerLogonSid = NULL;
    TOKEN_GROUPS LogonGroups;

    ULONG dwError = ERROR_SUCCESS;
    BOOL rc;
    DWORD CallerSessionId = 0, OwnSessionId = 0;
    BOOL bOtherSession = FALSE;

    /* The cleanup below looks at both, whatever step fails first */
    ZeroMemory(&ProfileInfo, sizeof(ProfileInfo));
    ZeroMemory(&ProcessInfo, sizeof(ProcessInfo));

    TRACE("SeclCreateProcessWithLogonW(%p %p %p)\n", hBinding, pRequest, pResponse);

    if (pRequest != NULL)
    {
        TRACE("Username: '%S'\n", pRequest->Username);
        TRACE("Domain: '%S'\n", pRequest->Domain);
        TRACE("Password: '%S'\n", pRequest->Password);
        TRACE("ApplicationName: '%S'\n", pRequest->ApplicationName);
        TRACE("CommandLine: '%S'\n", pRequest->CommandLine);
        TRACE("CurrentDirectory: '%S'\n", pRequest->CurrentDirectory);
        TRACE("Desktop: '%S'\n", pRequest->Desktop);
        TRACE("LogonFlags: 0x%lx\n", pRequest->dwLogonFlags);
        TRACE("CreationFlags: 0x%lx\n", pRequest->dwCreationFlags);
        TRACE("ProcessId: %lu\n", pRequest->dwProcessId);
        TRACE("RequestFlags: 0x%lx\n", pRequest->dwRequestFlags);
    }

    if (pResponse != NULL)
    {
        pResponse->dwFlags = 0;
        pResponse->dwLogonSidLength = 0;
    }

    hTargetProcessHandle = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION,
                                       FALSE,
                                       pRequest->dwProcessId);
    if (hTargetProcessHandle == NULL)
    {
        dwError = GetLastError();
        WARN("OpenProcess() failed with Error %lu\n", dwError);
        goto done;
    }

    /*
     * The program runs in the caller's session, as runas does on Windows (on the caller's desktop). The
     * session is the one of the calling process, never anything the request or the caller's token says;
     * the process the handles go to is the calling process.
     */
    dwError = SeclGetCallerSession(hBinding, pRequest->dwProcessId, &CallerSessionId);
    if (dwError != ERROR_SUCCESS)
        goto done;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &OwnSessionId))
        OwnSessionId = 0;
    bOtherSession = (CallerSessionId != OwnSessionId);

    /* An environment block from the caller ends inside its size */
    if (pRequest->Environment != NULL &&
        !SeclIsValidEnvironment(pRequest->Environment,
                                pRequest->dwEnvironmentSize,
                                (pRequest->dwCreationFlags & CREATE_UNICODE_ENVIRONMENT) != 0))
    {
        dwError = ERROR_INVALID_PARAMETER;
        goto done;
    }

    /*
     * Measured on Windows 10 (19045), administrator and standard user: when no desktop is named (NULL or an empty
     * string) the token of the program has the logon SID of the caller. When one is named, also the caller's own,
     * the token has a new logon SID.
     */
    if (pRequest->dwRequestFlags & SECL_REQUEST_CALLER_DESKTOP)
    {
        dwError = SeclGetCallerLogonSid(hBinding, hTargetProcessHandle, &CallerLogonSid);
        if (dwError != ERROR_SUCCESS)
            goto done;
    }
    LogonGroups.GroupCount = 1;
    LogonGroups.Groups[0].Sid = CallerLogonSid;
    LogonGroups.Groups[0].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT |
                                       SE_GROUP_LOGON_ID;

    /* Logon */
    rc = LogonUserExExW(pRequest->Username,
                        pRequest->Domain,
                        pRequest->Password,
                        LOGON32_LOGON_INTERACTIVE,
                        LOGON32_PROVIDER_DEFAULT,
                        (CallerLogonSid != NULL) ? &LogonGroups : NULL,
                        &hToken,
                        NULL,
                        NULL,
                        NULL,
                        NULL);
    if (rc == FALSE)
    {
        dwError = GetLastError();
        WARN("LogonUserExEx() failed with Error %lu\n", dwError);
        goto done;
    }

    /* The new logon's process is created in the caller's session (setting it needs SeTcbPrivilege) */
    if (bOtherSession)
    {
        BOOLEAN Old;

        RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, FALSE, &Old);
        if (!SetTokenInformation(hToken, TokenSessionId, &CallerSessionId, sizeof(CallerSessionId)))
        {
            dwError = GetLastError();
            WARN("Cannot give the token session %lu, Error %lu\n", CallerSessionId, dwError);
            goto done;
        }
    }

    /* Load the user profile */
    if (pRequest->dwLogonFlags & LOGON_WITH_PROFILE)
    {
        ProfileInfo.dwSize = sizeof(ProfileInfo);
        ProfileInfo.lpUserName = pRequest->Username;

        rc = LoadUserProfileW(hToken,
                              &ProfileInfo);
        if (rc == FALSE)
        {
            dwError = GetLastError();
            WARN("LoadUserProfile() failed with Error %lu\n", dwError);
            goto done;
        }
    }

    /* Initialize the startup information */
    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);

    /* FIXME: Get more startup info from the caller */

    /*
     * The process runs on the desktop the caller named, else on the interactive one (WinSta0\Default).
     * With the logon SID of the caller it has the caller's access there. A logon SID of its own needs access to the
     * window station and the desktop to create a window; it gets it where the caller may change the access itself.
     * Elsewhere the process starts without.
     */
    if (CallerLogonSid != NULL)
    {
        StartupInfo.lpDesktop = pRequest->Desktop ? pRequest->Desktop : L"WinSta0\\Default";
    }
    else if (!bOtherSession)
    {
        SeclGrantDesktopAccess(hBinding, hToken, pRequest->Desktop, &DesktopAccess, &pszDesktop);
        StartupInfo.lpDesktop = pszDesktop;
    }
    else
    {
        /* This service cannot reach the window stations of another session: its helper there gives the access
           (SeclGrantClientDesktop), the process waits suspended until it has */
        StartupInfo.lpDesktop = pRequest->Desktop ? pRequest->Desktop : L"WinSta0\\Default";
    }

    /*
     * Without an environment from the caller, the new process gets one made from the profile of
     * the user (CreateProcessWithLogonW documents that); passing none would give it the one of this
     * service, with the profile of the system as USERPROFILE.
     */
    dwCreationFlags = pRequest->dwCreationFlags;
    if (bOtherSession)
        dwCreationFlags |= CREATE_SUSPENDED;
    if (pRequest->Environment != NULL)
    {
        /* A copy with two more zero characters: an ANSI block is read in pairs of characters */
        pEnvironmentCopy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                     (SIZE_T)pRequest->dwEnvironmentSize + 2 * sizeof(WCHAR));
        if (pEnvironmentCopy == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }
        CopyMemory(pEnvironmentCopy, pRequest->Environment, pRequest->dwEnvironmentSize);
        pEnvironment = pEnvironmentCopy;
    }
    else if (CreateEnvironmentBlock(&pEnvironment, hToken, FALSE))
    {
        dwCreationFlags |= CREATE_UNICODE_ENVIRONMENT;
    }
    else
    {
        WARN("CreateEnvironmentBlock() failed with Error %lu\n", GetLastError());
        pEnvironment = NULL;
    }

    /* Create Process */
    rc = CreateProcessAsUserW(hToken,
                              pRequest->ApplicationName,
                              pRequest->CommandLine,
                              NULL,  // lpProcessAttributes,
                              NULL,  // lpThreadAttributes,
                              FALSE, // bInheritHandles,
                              dwCreationFlags,
                              pEnvironment,  // lpEnvironment,
                              pRequest->CurrentDirectory,
                              &StartupInfo,
                              &ProcessInfo);
    if (pEnvironmentCopy != NULL)
    {
        HeapFree(GetProcessHeap(), 0, pEnvironmentCopy);
        pEnvironmentCopy = NULL;
    }
    else if (pEnvironment != NULL)
    {
        DestroyEnvironmentBlock(pEnvironment);
    }
    pEnvironment = NULL;

    if (rc == FALSE)
    {
        dwError = GetLastError();
        WARN("CreateProcessAsUser() failed with Error %lu\n", dwError);
        goto done;
    }

    /*
     * The program's named objects in the caller's session (unqualified and Local\ names): a new logon SID
     * gets the rights a program of a secondary logon has there on Windows. The process is still suspended
     * (it runs in another session than this service); the entries go when no process has the logon SID any more.
     * The caller's logon SID has its entries already.
     */
    if (bOtherSession && CallerLogonSid == NULL &&
        SeclGrantNamespaceAccess(hToken, CallerSessionId, &NamespaceAccess) != ERROR_SUCCESS)
    {
        WARN("The new logon gets no access to the named objects of session %lu\n", CallerSessionId);
    }

    /*
     * The window station and the desktop in the caller's session: the helper gives the new logon its entries there,
     * as far as the caller may change them itself (it opens both with the caller's token; the caller waits for
     * this answer). A name that is not a plain window station and desktop name gets no entry.
     */
    if (bOtherSession && CallerLogonSid == NULL)
    {
        PSID LogonSid = SeclGetLogonSid(hToken, FALSE);

        if (LogonSid != NULL && SeclValidDesktopName(StartupInfo.lpDesktop))
        {
            ClientDesktop = StartupInfo.lpDesktop;
            if (!SeclGrantClientDesktop(CallerSessionId, pRequest->dwProcessId, LogonSid, ClientDesktop))
                WARN("The new logon gets no access to desktop %S of session %lu\n", ClientDesktop, CallerSessionId);
        }
        else
        {
            WARN("No window station and desktop access for the new logon (desktop name refused)\n");
        }
        if (LogonSid != NULL)
            HeapFree(GetProcessHeap(), 0, LogonSid);
    }

    /*
     * Keep the access of the logon and the user's profile (HKEY_CURRENT_USER of the new process is
     * its hive) until the logon has no process left: the program may be a launcher that starts the real
     * one and exits. In another session the window station and desktop entries the helper gave are taken
     * back by the helper as well. If that cannot be arranged, the profile stays loaded (it is reference
     * counted, a later logon of the user reuses it) rather than being unloaded under the running process.
     */
    if (DesktopAccess != NULL || NamespaceAccess != NULL || ProfileInfo.hProfile != NULL || ClientDesktop != NULL)
    {
        if (SeclStartLogonWait(DesktopAccess, NamespaceAccess, hToken, ProfileInfo.hProfile, ProcessInfo.hProcess,
                               CallerSessionId, ClientDesktop))
        {
            DesktopAccess = NULL;
            NamespaceAccess = NULL;
            ProfileInfo.hProfile = NULL;
        }
        else
        {
            /* The entries in the named-object directories go now (below): never left after the process */
            WARN("Cannot wait for the process to exit, Error %lu\n", GetLastError());
            ProfileInfo.hProfile = NULL;
        }
    }

    /* Return process info to the caller */
    if (pResponse != NULL)
    {
        HANDLE hProcessCopy = NULL, hThreadCopy = NULL;

        if (!DuplicateHandle(GetCurrentProcess(),
                             ProcessInfo.hProcess,
                             hTargetProcessHandle,
                             &hProcessCopy,
                             0,
                             FALSE,
                             DUPLICATE_SAME_ACCESS) ||
            !DuplicateHandle(GetCurrentProcess(),
                             ProcessInfo.hThread,
                             hTargetProcessHandle,
                             &hThreadCopy,
                             0,
                             FALSE,
                             DUPLICATE_SAME_ACCESS))
        {
            dwError = GetLastError();
            WARN("DuplicateHandle() failed with Error %lu\n", dwError);
            if (hProcessCopy != NULL)
            {
                /* Close the copy in the caller */
                DuplicateHandle(hTargetProcessHandle, hProcessCopy, NULL, NULL, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
            }
            goto done;
        }

        pResponse->hProcess = (DWORD)(ULONG_PTR)hProcessCopy;
        pResponse->hThread = (DWORD)(ULONG_PTR)hThreadCopy;
        pResponse->dwProcessId = ProcessInfo.dwProcessId;
        pResponse->dwThreadId = ProcessInfo.dwThreadId;
    }

    /* Created suspended in another session for the grant: it runs now, unless the caller asked otherwise */
    if (bOtherSession && !(pRequest->dwCreationFlags & CREATE_SUSPENDED))
        ResumeThread(ProcessInfo.hThread);

done:
    /* A process created suspended for the caller that the caller will not get is ended */
    if (dwError != ERROR_SUCCESS && bOtherSession && ProcessInfo.hProcess)
        TerminateProcess(ProcessInfo.hProcess, dwError);

    SeclRevokeDesktopAccess(DesktopAccess);
    SeclRevokeNamespaceAccess(NamespaceAccess);

    if (pszDesktop)
        HeapFree(GetProcessHeap(), 0, pszDesktop);

    if (CallerLogonSid != NULL)
        HeapFree(GetProcessHeap(), 0, CallerLogonSid);

    if (hTargetProcessHandle)
        CloseHandle(hTargetProcessHandle);

    if (ProcessInfo.hThread)
        CloseHandle(ProcessInfo.hThread);

    if (ProcessInfo.hProcess)
        CloseHandle(ProcessInfo.hProcess);

    if (ProfileInfo.hProfile != NULL)
        UnloadUserProfile(hToken, ProfileInfo.hProfile);

    if (hToken != NULL)
        CloseHandle(hToken);

    if (pResponse != NULL)
        pResponse->dwError = dwError;
}
