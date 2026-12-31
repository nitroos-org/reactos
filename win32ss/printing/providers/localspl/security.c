/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Access checks of the caller against the Print Server and against Print Jobs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <sddl.h>

/**
 * The security descriptor of the Print Server: the system and the administrators may administer it (SERVER_ALL_ACCESS),
 * everybody may read it and enumerate what is on it (SERVER_READ).
 */
static const WCHAR _wszServerDescriptor[] = L"O:SYG:SYD:(A;;0xF0003;;;SY)(A;;0xF0003;;;BA)(A;;0x20002;;;WD)";
static PSECURITY_DESCRIPTOR _pServerDescriptor;

C_ASSERT(SERVER_ALL_ACCESS == 0xF0003);
C_ASSERT(SERVER_READ == 0x20002);

BOOL
InitializeServerSecurity(void)
{
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(_wszServerDescriptor, SDDL_REVISION_1, &_pServerDescriptor, NULL))
    {
        ERR("No security descriptor for the Print Server, error %lu!\n", GetLastError());
        return FALSE;
    }

    return TRUE;
}

/**
 * @name _OpenCallerToken
 *
 * Opens the token of the client that the calling thread impersonates.
 *
 * @return
 * ERROR_SUCCESS with the token, or with NULL if the thread impersonates nobody: then the spooler itself is the caller.
 */
static DWORD
_OpenCallerToken(PHANDLE phToken)
{
    DWORD dwErrorCode;

    *phToken = NULL;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, phToken))
        return ERROR_SUCCESS;

    *phToken = NULL;
    dwErrorCode = GetLastError();
    if (dwErrorCode == ERROR_NO_TOKEN)
        return ERROR_SUCCESS;

    ERR("OpenThreadToken failed with error %lu!\n", dwErrorCode);
    return ERROR_ACCESS_DENIED;
}

/**
 * @name CheckServerAccess
 *
 * Checks whether the caller (the impersonated client, not the spooler) is granted the given SERVER_* rights.
 * The registry keys the spooler keeps open are opened as SYSTEM, so they do not check the caller: this does.
 *
 * @return
 * ERROR_SUCCESS or ERROR_ACCESS_DENIED.
 */
DWORD
CheckServerAccess(ACCESS_MASK DesiredAccess)
{
    static GENERIC_MAPPING Mapping = { SERVER_READ, SERVER_WRITE, SERVER_EXECUTE, SERVER_ALL_ACCESS };

    ACCESS_MASK GrantedAccess;
    BOOL bAccess = FALSE;
    DWORD cbPrivileges;
    DWORD dwErrorCode;
    HANDLE hToken;
    PRIVILEGE_SET Privileges;

    dwErrorCode = _OpenCallerToken(&hToken);
    if (dwErrorCode != ERROR_SUCCESS)
        return dwErrorCode;

    if (!hToken)
        return ERROR_SUCCESS;

    cbPrivileges = sizeof(Privileges);
    if (!AccessCheck(_pServerDescriptor, hToken, DesiredAccess, &Mapping, &Privileges, &cbPrivileges, &GrantedAccess, &bAccess))
    {
        ERR("AccessCheck failed with error %lu!\n", GetLastError());
        bAccess = FALSE;
    }

    CloseHandle(hToken);
    return bAccess ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

// Returns the user of a token in memory to be freed with DllFreeSplMem.
static PTOKEN_USER
_GetTokenUser(HANDLE hToken)
{
    DWORD cbUser = 0;
    PTOKEN_USER pUser;

    GetTokenInformation(hToken, TokenUser, NULL, 0, &cbUser);
    if (!cbUser)
        return NULL;

    pUser = DllAllocSplMem(cbUser);
    if (!pUser)
        return NULL;

    if (!GetTokenInformation(hToken, TokenUser, pUser, cbUser, &cbUser))
    {
        DllFreeSplMem(pUser);
        return NULL;
    }

    return pUser;
}

/**
 * @name GetCallerUser
 *
 * Returns the user that submits a job, to be freed with DllFreeSplMem. NULL if there is no memory or if it cannot be
 * told: then only an administrator may change the job.
 */
PTOKEN_USER
GetCallerUser(void)
{
    HANDLE hToken;
    PTOKEN_USER pUser;

    if (_OpenCallerToken(&hToken) != ERROR_SUCCESS)
        return NULL;

    if (!hToken && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return NULL;

    pUser = _GetTokenUser(hToken);
    CloseHandle(hToken);
    return pUser;
}

/**
 * @name CheckJobAccess
 *
 * Checks whether the caller may change a job: the user who submitted it, an administrator of the Print Server and the
 * spooler itself may.
 *
 * @param pCaller
 * Receives which of these the caller is.
 *
 * @return
 * ERROR_SUCCESS or ERROR_ACCESS_DENIED.
 */
DWORD
CheckJobAccess(PLOCAL_JOB pJob, PJOB_CALLER pCaller)
{
    BOOL bOwner = FALSE;
    DWORD dwErrorCode;
    HANDLE hToken;
    PTOKEN_USER pUser;

    dwErrorCode = _OpenCallerToken(&hToken);
    if (dwErrorCode != ERROR_SUCCESS)
        return dwErrorCode;

    if (!hToken)
    {
        *pCaller = JobCaller_Spooler;
        return ERROR_SUCCESS;
    }

    if (CheckServerAccess(SERVER_ACCESS_ADMINISTER) == ERROR_SUCCESS)
    {
        CloseHandle(hToken);
        *pCaller = JobCaller_Administrator;
        return ERROR_SUCCESS;
    }

    pUser = _GetTokenUser(hToken);
    CloseHandle(hToken);

    if (pUser && pJob->pOwner)
        bOwner = EqualSid(pUser->User.Sid, pJob->pOwner->User.Sid);

    if (pUser)
        DllFreeSplMem(pUser);

    *pCaller = JobCaller_Owner;
    return bOwner ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}
