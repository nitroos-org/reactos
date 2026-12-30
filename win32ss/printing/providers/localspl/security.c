/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Access checks of the caller against the Print Server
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
