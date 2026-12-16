/*
 * PROJECT:     ReactOS advapi32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CredIsProtected[AW], CredProtect[AW], CredUnprotect[AW], CredFindBestCredentialW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (an administrator, a throwaway VM). Protecting and unprotecting needs the
 * credential manager's keys, which do not exist here, so CredProtect*, CredUnprotect* and
 * CredFindBestCredentialW return ERROR_NOT_SUPPORTED once the arguments pass the checks that Windows makes
 * first (a NULL string or a NULL length pointer). Windows gives ERROR_INVALID_PARAMETER for every valid
 * CredFindBestCredentialW call in an interactive session and ERROR_NO_SUCH_LOGON_SESSION in a network logon;
 * a NULL target is ERROR_INVALID_PARAMETER in both.
 *
 * CredIsProtected cannot tell whether a string was made by CredProtect without the keys of the credential
 * manager, so after the argument checks it answers ERROR_NOT_SUPPORTED too and leaves *ProtectionType alone.
 */

#include <advapi32.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

typedef ULONG K_CRED_PROTECTION_TYPE;

/******************************************************************************
 * CredIsProtectedW [ADVAPI32.@]
 *
 * A NULL string or a NULL type pointer is ERROR_INVALID_PARAMETER.
 */
BOOL
WINAPI
CredIsProtectedW(
    _In_ LPWSTR ProtectedCredentials,
    _Out_ K_CRED_PROTECTION_TYPE *ProtectionType)
{
    if (!ProtectedCredentials || !ProtectionType)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredIsProtectedA [ADVAPI32.@]
 */
BOOL
WINAPI
CredIsProtectedA(
    _In_ LPSTR ProtectedCredentials,
    _Out_ K_CRED_PROTECTION_TYPE *ProtectionType)
{
    if (!ProtectedCredentials || !ProtectionType)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredProtectW [ADVAPI32.@]
 */
BOOL
WINAPI
CredProtectW(
    _In_ BOOL AsSelf,
    _In_ LPWSTR Credentials,
    _In_ DWORD CredentialsCharacters,
    _Out_ LPWSTR ProtectedCredentials,
    _Inout_ DWORD *ProtectedCharacters,
    _Out_opt_ K_CRED_PROTECTION_TYPE *ProtectionType)
{
    if (!Credentials || !ProtectedCharacters)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredProtectA [ADVAPI32.@]
 */
BOOL
WINAPI
CredProtectA(
    _In_ BOOL AsSelf,
    _In_ LPSTR Credentials,
    _In_ DWORD CredentialsCharacters,
    _Out_ LPSTR ProtectedCredentials,
    _Inout_ DWORD *ProtectedCharacters,
    _Out_opt_ K_CRED_PROTECTION_TYPE *ProtectionType)
{
    if (!Credentials || !ProtectedCharacters)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredUnprotectW [ADVAPI32.@]
 */
BOOL
WINAPI
CredUnprotectW(
    _In_ BOOL AsSelf,
    _In_ LPWSTR ProtectedCredentials,
    _In_ DWORD ProtectedCharacters,
    _Out_ LPWSTR Credentials,
    _Inout_ DWORD *CredentialsCharacters)
{
    if (!ProtectedCredentials)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredUnprotectA [ADVAPI32.@]
 */
BOOL
WINAPI
CredUnprotectA(
    _In_ BOOL AsSelf,
    _In_ LPSTR ProtectedCredentials,
    _In_ DWORD ProtectedCharacters,
    _Out_ LPSTR Credentials,
    _Inout_ DWORD *CredentialsCharacters)
{
    if (!ProtectedCredentials)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/******************************************************************************
 * CredFindBestCredentialW [ADVAPI32.@]
 */
BOOL
WINAPI
CredFindBestCredentialW(
    _In_ LPCWSTR TargetName,
    _In_ DWORD Type,
    _In_ DWORD Flags,
    _Outptr_ PVOID *Credential)
{
    if (!TargetName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
