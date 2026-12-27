/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            dll/win32/userenv/profile.c
 * PURPOSE:         User profile code
 * PROGRAMMERS:     Eric Kohl
 *                  Hervé Poussineau
 */

#include "precomp.h"
#include <reactos/regacl_sd.h>
#include <reactos/buildno.h>

#include <accctrl.h>
#include <aclapi.h>
#include <sddl.h>
#include <namedobjtrust.h>

#define NDEBUG
#include <debug.h>

/* Windows Vista and later; userenv imports them from advapi32_vista */
LSTATUS WINAPI RegCopyTreeW(_In_ HKEY, _In_opt_ LPCWSTR, _In_ HKEY);
LONG WINAPI RegDeleteTreeW(HKEY hKey, LPCWSTR lpSubKey);

/* FUNCTIONS ***************************************************************/

/*
 * The name of the folder under the profiles directory for an account whose plain name is taken by a folder that
 * is not its own: "NAME.COMPUTERNAME" first, then "NAME.COMPUTERNAME.000", ".001" and so on (dwIndex 0, 1, 2 ...).
 *
 * VERIFY ON ORACLE: this form is provisional. Windows is believed to append the computer name (or the domain name)
 * and then a number, but the exact form is not measured. It is only here, so the measured one is a change of this
 * function alone.
 */
static
BOOL
BuildProfileFolderName(
    _In_ PCWSTR pszUserName,
    _In_ DWORD dwIndex,
    _Out_writes_(cchName) PWSTR pszName,
    _In_ DWORD cchName)
{
    WCHAR szComputer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD dwSize = ARRAYSIZE(szComputer);

    if (!GetComputerNameW(szComputer, &dwSize))
        szComputer[0] = UNICODE_NULL;

    if (szComputer[0] == UNICODE_NULL)
        return SUCCEEDED(StringCchPrintfW(pszName, cchName, L"%s.%03lu", pszUserName, dwIndex));

    if (dwIndex == 0)
        return SUCCEEDED(StringCchPrintfW(pszName, cchName, L"%s.%s", pszUserName, szComputer));

    return SUCCEEDED(StringCchPrintfW(pszName, cchName, L"%s.%s.%03lu", pszUserName, szComputer, dwIndex - 1));
}

BOOL
AppendSystemPostfix(LPWSTR lpName,
                    DWORD dwMaxLength)
{
    WCHAR szSystemRoot[MAX_PATH];
    LPWSTR lpszPostfix;
    LPWSTR lpszPtr;

    /* Build profile name postfix */
    if (!ExpandEnvironmentStringsW(L"%SystemRoot%",
                                   szSystemRoot,
                                   ARRAYSIZE(szSystemRoot)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    _wcsupr(szSystemRoot);

    /* Get name postfix */
    szSystemRoot[2] = L'.';
    lpszPostfix = &szSystemRoot[2];
    lpszPtr = lpszPostfix;
    while (*lpszPtr != (WCHAR)0)
    {
        if (*lpszPtr == L'\\')
            *lpszPtr = L'_';
        lpszPtr++;
    }

    if (wcslen(lpName) + wcslen(lpszPostfix) + 1 >= dwMaxLength)
    {
        DPRINT1("Error: buffer overflow\n");
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return FALSE;
    }

    wcscat(lpName, lpszPostfix);

    return TRUE;
}


static
BOOL
AcquireRemoveRestorePrivilege(IN BOOL bAcquire)
{
    BOOL bRet = FALSE;
    HANDLE Token;
    TOKEN_PRIVILEGES TokenPriv;

    DPRINT("AcquireRemoveRestorePrivilege(%d)\n", bAcquire);

    if (OpenProcessToken(GetCurrentProcess(),
                         TOKEN_ADJUST_PRIVILEGES,
                         &Token))
    {
        TokenPriv.PrivilegeCount = 1;
        TokenPriv.Privileges[0].Attributes = (bAcquire ? SE_PRIVILEGE_ENABLED : 0);

        if (LookupPrivilegeValue(NULL, SE_RESTORE_NAME, &TokenPriv.Privileges[0].Luid))
        {
            bRet = AdjustTokenPrivileges(Token, FALSE, &TokenPriv, 0, NULL, NULL);

            if (!bRet)
            {
                DPRINT1("AdjustTokenPrivileges() failed with error %lu\n", GetLastError());
            }
            else if (GetLastError() == ERROR_NOT_ALL_ASSIGNED)
            {
                DPRINT1("AdjustTokenPrivileges() succeeded, but with not all privileges assigned\n");
                bRet = FALSE;
            }
        }
        else
        {
            DPRINT1("LookupPrivilegeValue() failed with error %lu\n", GetLastError());
        }

        CloseHandle(Token);
    }
    else
    {
        DPRINT1("OpenProcessToken() failed with error %lu\n", GetLastError());
    }

    return bRet;
}

/*
 * The root key of a user's hive carries the descriptor Windows gives it: the user, SYSTEM and
 * the administrators have full access, restricted code read access, and nothing is inherited
 * from the hive the profile was copied from (the Default User template carries the descriptor
 * of HKU\.DEFAULT). Stamped when the profile is created and again when it is loaded, if the
 * user does not hold an access entry on it yet, so that loading is idempotent.
 * A failure is not fatal: the key keeps the descriptor it has.
 */
static
BOOL
UserHiveRootHasUserAce(IN HKEY hKey, IN PSID pSid)
{
    BOOL bFound = FALSE, bPresent, bDefaulted;
    DWORD dwLength = 0, i;
    PSECURITY_DESCRIPTOR pSd;
    PACL pAcl;
    ACCESS_ALLOWED_ACE *pAce;

    RegGetKeySecurity(hKey, DACL_SECURITY_INFORMATION, NULL, &dwLength);
    if (dwLength == 0)
        return FALSE;
    pSd = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (!pSd)
        return FALSE;

    if (RegGetKeySecurity(hKey, DACL_SECURITY_INFORMATION, pSd, &dwLength) == ERROR_SUCCESS &&
        GetSecurityDescriptorDacl(pSd, &bPresent, &pAcl, &bDefaulted) && bPresent && pAcl)
    {
        for (i = 0; i < pAcl->AceCount && !bFound; i++)
        {
            if (!GetAce(pAcl, i, (PVOID *)&pAce))
                break;
            if (pAce->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                (pAce->Mask & KEY_ALL_ACCESS) == KEY_ALL_ACCESS &&
                EqualSid((PSID)&pAce->SidStart, pSid))
                bFound = TRUE;
        }
    }
    HeapFree(GetProcessHeap(), 0, pSd);
    return bFound;
}

/*
 * HKU\<SID>\Software\Policies holds the policy an administrator sets for the account (DisableTaskMgr,
 * DisallowRun, the screen saver policies...). Measured on Windows Server 2022: the user cannot write there,
 * an administrator can. The key is created with that descriptor (REGSD_T_USERPOLICY) when it is missing, and
 * gets it back when it lets anyone but SYSTEM and the administrators write (a profile from before, whose key
 * inherited the user's full access). Its subkeys are the kernel's: the check of the hive at its first load
 * under enforcement replaces their descriptors that let the account write (cmacl.c).
 */
static
BOOL
UserPolicyKeyWritableByOthers(IN HKEY hKey)
{
    static const DWORD Write = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC |
                               WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED;
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    BOOL bWritable = TRUE, bPresent, bDefaulted;
    PSID pSystem = NULL, pAdmins = NULL, pOwner;
    DWORD dwLength = 0, i;
    PSECURITY_DESCRIPTOR pSd = NULL;
    PACL pAcl;
    ACE_HEADER *pHeader;
    ACCESS_ALLOWED_ACE *pAce;

    if (!AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &pSystem) ||
        !AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &pAdmins))
        goto done;

    RegGetKeySecurity(hKey, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, &dwLength);
    if (dwLength == 0)
        goto done;
    pSd = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (!pSd ||
        RegGetKeySecurity(hKey, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, pSd, &dwLength) != ERROR_SUCCESS)
        goto done;

    /* The owner may always change the DACL */
    if (!GetSecurityDescriptorOwner(pSd, &pOwner, &bDefaulted) || !pOwner ||
        (!EqualSid(pOwner, pSystem) && !EqualSid(pOwner, pAdmins)))
        goto done;
    /* No DACL, or a NULL one: everybody writes */
    if (!GetSecurityDescriptorDacl(pSd, &bPresent, &pAcl, &bDefaulted) || !bPresent || !pAcl)
        goto done;

    for (i = 0; i < pAcl->AceCount; i++)
    {
        if (!GetAce(pAcl, i, (PVOID *)&pHeader))
            goto done;
        if (pHeader->AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        if ((pHeader->AceFlags & INHERIT_ONLY_ACE) && !(pHeader->AceFlags & CONTAINER_INHERIT_ACE))
            continue;
        pAce = (ACCESS_ALLOWED_ACE *)pHeader;
        if ((pAce->Mask & Write) &&
            !EqualSid((PSID)&pAce->SidStart, pSystem) && !EqualSid((PSID)&pAce->SidStart, pAdmins))
            goto done;
    }
    bWritable = FALSE;

done:
    if (pSd)
        HeapFree(GetProcessHeap(), 0, pSd);
    if (pSystem)
        FreeSid(pSystem);
    if (pAdmins)
        FreeSid(pAdmins);
    return bWritable;
}

static
VOID
StampUserPolicyKeySecurity(IN PCWSTR pszSidString, IN PSID pSid)
{
    WCHAR szPath[MAX_PATH];
    UCHAR Sd[512];
    SECURITY_ATTRIBUTES Attributes;
    HKEY hKey = NULL;
    DWORD dwDisposition;
    BOOL bRestore;
    LONG Error;

    if (!RegSdBuild(REGSD_T_USERPOLICY, (const UCHAR *)pSid, Sd, sizeof(Sd)) ||
        FAILED(StringCbPrintfW(szPath, sizeof(szPath), L"%s\\Software\\Policies", pszSidString)))
        return;

    /*
     * The template's present NULL SACL is what Windows reports, but a descriptor with a SACL passed to a create
     * asks for ACCESS_SYSTEM_SECURITY (refused without SeSecurityPrivilege, also when the key exists): the
     * create gets the descriptor without it (the NULL SACL says nothing).
     */
    ((PISECURITY_DESCRIPTOR_RELATIVE)Sd)->Control &= ~(SE_SACL_PRESENT | SE_SACL_AUTO_INHERITED);
    ((PISECURITY_DESCRIPTOR_RELATIVE)Sd)->Sacl = 0;
    Attributes.nLength = sizeof(Attributes);
    Attributes.lpSecurityDescriptor = (PSECURITY_DESCRIPTOR)Sd;
    Attributes.bInheritHandle = FALSE;

    /* The owner is not the caller: that needs the restore privilege */
    bRestore = AcquireRemoveRestorePrivilege(TRUE);
    /* An existing key first: its descriptor is only replaced when others may write it */
    Error = RegOpenKeyExW(HKEY_USERS, szPath, 0, READ_CONTROL | WRITE_DAC | WRITE_OWNER, &hKey);
    if (Error == ERROR_SUCCESS)
    {
        dwDisposition = REG_OPENED_EXISTING_KEY;
    }
    else
    {
        hKey = NULL;
        Error = RegCreateKeyExW(HKEY_USERS, szPath, 0, NULL, REG_OPTION_NON_VOLATILE,
                                READ_CONTROL | WRITE_DAC | WRITE_OWNER, &Attributes, &hKey, &dwDisposition);
    }
    if (Error == ERROR_SUCCESS && dwDisposition == REG_OPENED_EXISTING_KEY && UserPolicyKeyWritableByOthers(hKey))
    {
        Error = RegSetKeySecurity(hKey,
                                  OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  (PSECURITY_DESCRIPTOR)Sd);
        DPRINT1("userenv: the descriptor of HKU\\%S\\Software\\Policies is set (Error %ld)\n", pszSidString, Error);
    }
    else if (Error != ERROR_SUCCESS)
    {
        DPRINT1("userenv: HKU\\%S\\Software\\Policies: error %ld\n", pszSidString, Error);
    }
    if (bRestore)
        AcquireRemoveRestorePrivilege(FALSE);
    if (hKey)
        RegCloseKey(hKey);
}

static
VOID
StampUserHiveRootSecurity(IN PCWSTR pszSidString)
{
    UCHAR Sd[512];
    PSID pSid = NULL;
    HKEY hKey = NULL;
    BOOL bRestore;
    LONG Error;

    if (!ConvertStringSidToSidW(pszSidString, &pSid))
        return;

    Error = RegOpenKeyExW(HKEY_USERS, pszSidString, 0, READ_CONTROL | WRITE_DAC | WRITE_OWNER, &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("RegOpenKeyExW(%S) failed for the descriptor (Error %ld)\n", pszSidString, Error);
        goto done;
    }

    if (UserHiveRootHasUserAce(hKey, pSid))
        goto done;

    if (RegSdBuild(REGSD_T_USER, (const UCHAR *)pSid, Sd, sizeof(Sd)))
    {
        /* The owner is not the caller: that needs the restore privilege */
        bRestore = AcquireRemoveRestorePrivilege(TRUE);
        Error = RegSetKeySecurity(hKey,
                                  OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  (PSECURITY_DESCRIPTOR)Sd);
        if (bRestore)
            AcquireRemoveRestorePrivilege(FALSE);
        DPRINT1("userenv: the root descriptor of HKU\\%S is set (Error %ld)\n", pszSidString, Error);
    }

done:
    if (hKey)
        RegCloseKey(hKey);
    /* The account's policy key: read only for the account */
    if (pSid)
        StampUserPolicyKeySecurity(pszSidString, pSid);
    if (pSid)
        LocalFree(pSid);
}



/*
 * The profile list entry of an account is written into the SOFTWARE hive, which the registry saves
 * lazily, while the profile directory and its hive file are on disk as soon as the profile is made.
 * A power loss shortly after the first logon thus leaves a profile directory without its entry: the
 * hive file is there and every later logon failed on the missing entry ("could not load the locally
 * stored user profile", error 2). The functions below tell this state and write the entry again.
 */
static
BOOL
ProfileListEntryExists(
    _In_ PCWSTR pszSidString)
{
    WCHAR szKey[MAX_PATH];
    HKEY hKey;

    if (FAILED(StringCchPrintfW(szKey, ARRAYSIZE(szKey),
                                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s",
                                pszSidString)))
        return TRUE; /* not ours to repair */

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;

    RegCloseKey(hKey);
    return TRUE;
}

/* Does the DACL carry an allowing entry that adds files for this very account? */
static
BOOL
AclGrantsAccount(
    _In_ PACL pAcl,
    _In_ PSID pSid)
{
    DWORD i;

    for (i = 0; i < pAcl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE pAce;

        if (!GetAce(pAcl, i, (PVOID *)&pAce))
            break;
        if (pAce->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            (pAce->Mask & FILE_ADD_FILE) &&
            EqualSid((PSID)&pAce->SidStart, pSid))
            return TRUE;
    }
    return FALSE;
}

/* May a profile folder or hive have been made by this owner: the account itself, SYSTEM or the Administrators group? */
static
BOOL
IsProfileOwnerTrusted(
    _In_opt_ PSID pOwner,
    _In_ PSID pAccount)
{
    BYTE Buffer[SECURITY_MAX_SID_SIZE];
    DWORD cbSid;

    if (!pOwner || !IsValidSid(pOwner))
        return FALSE;
    if (EqualSid(pOwner, pAccount))
        return TRUE;

    cbSid = sizeof(Buffer);
    if (CreateWellKnownSid(WinLocalSystemSid, NULL, Buffer, &cbSid) && EqualSid(pOwner, Buffer))
        return TRUE;
    cbSid = sizeof(Buffer);
    if (CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Buffer, &cbSid) && EqualSid(pOwner, Buffer))
        return TRUE;
    return FALSE;
}

/*
 * Open pszPath as the object itself (a reparse point is not followed) and judge it through that handle: it must be
 * a directory (bDirectory) or a plain file, no reparse point, and its owner the account, SYSTEM or Administrators.
 * With bNeedAccess its DACL must also name the account (an allowing entry that adds files).
 * The owner and the DACL are read from the handle that was checked, not by another lookup of the name.
 */
static
BOOL
ProfileObjectIsTrusted(
    _In_ PCWSTR pszPath,
    _In_ PSID pAccount,
    _In_ BOOL bDirectory,
    _In_ BOOL bNeedAccess)
{
    BY_HANDLE_FILE_INFORMATION Info;
    PSECURITY_DESCRIPTOR pSd = NULL;
    PSID pOwner = NULL;
    PACL pDacl = NULL;
    HANDLE hObject;
    BOOL bTrusted = FALSE;

    hObject = CreateFileW(pszPath, READ_CONTROL | FILE_READ_ATTRIBUTES,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (hObject == INVALID_HANDLE_VALUE)
        return FALSE;

    if (!GetFileInformationByHandle(hObject, &Info) ||
        (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !!(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != !!bDirectory)
    {
        DPRINT1("%S is not a plain %s or is a reparse point\n", pszPath, bDirectory ? "directory" : "file");
        goto done;
    }

    if (GetSecurityInfo(hObject, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &pOwner, NULL, &pDacl, NULL, &pSd) != ERROR_SUCCESS)
        goto done;

    if (!IsProfileOwnerTrusted(pOwner, pAccount))
    {
        DPRINT1("%S has an owner that is neither the account nor SYSTEM nor Administrators\n", pszPath);
        goto done;
    }

    bTrusted = !bNeedAccess || (pDacl && AclGrantsAccount(pDacl, pAccount));

done:
    if (pSd)
        LocalFree(pSd);
    CloseHandle(hObject);
    return bTrusted;
}

/* Is what is in the profile folder (the folder and its hive) the account's, or made by SYSTEM or an administrator? */
static
BOOL
ProfileFilesAreTrusted(
    _In_ PCWSTR pszProfileDir,
    _In_ PSID pAccount)
{
    WCHAR szHive[MAX_PATH];

    return SUCCEEDED(StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", pszProfileDir)) &&
           ProfileObjectIsTrusted(pszProfileDir, pAccount, TRUE, TRUE) &&
           ProfileObjectIsTrusted(szHive, pAccount, FALSE, FALSE);
}

/*
 * The hive file of the account's profile directory exists but the profile list has no entry for the
 * account: write the entry again, and nothing else. Nothing in the profile is changed or copied. It
 * is done only after ProfileFilesAreTrusted() accepted the folder and the hive (the caller checks), so that
 * the directory of another account of the same name, or one that somebody else put there, is never taken over.
 * Returns TRUE when the entry exists afterwards.
 */
static
BOOL
RestoreProfileListEntry(
    _In_ HANDLE hToken,
    _In_ PCWSTR pszSidString,
    _In_ PCWSTR pszProfileDir,
    _In_opt_ PCWSTR pszRawPath)
{
    WCHAR szKey[MAX_PATH], szRaw[MAX_PATH], szPath[MAX_PATH];
    PTOKEN_USER pUser = NULL;
    HKEY hKey = NULL, hList = NULL;
    DWORD dwLength = 0, dwType, dwError;
    PCWSTR pszLeaf;
    BOOL bRet = FALSE;

    GetTokenInformation(hToken, TokenUser, NULL, 0, &dwLength);
    if (dwLength == 0)
        return FALSE;
    pUser = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (!pUser)
        return FALSE;
    if (!GetTokenInformation(hToken, TokenUser, pUser, dwLength, &dwLength))
        goto done;

    if (pszRawPath && *pszRawPath)
    {
        /* The folder is not below the profiles directory (a service account's is below ServiceProfiles): the entry names it by its own path */
        if (FAILED(StringCchCopyW(szPath, ARRAYSIZE(szPath), pszRawPath)))
            goto done;
    }
    else
    {
        dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                                0, KEY_QUERY_VALUE, &hList);
        if (dwError != ERROR_SUCCESS)
            goto done;
        dwLength = sizeof(szRaw);
        dwError = RegQueryValueExW(hList, L"ProfilesDirectory", NULL, &dwType, (LPBYTE)szRaw, &dwLength);
        RegCloseKey(hList);
        if (dwError != ERROR_SUCCESS || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
            goto done;

        pszLeaf = wcsrchr(pszProfileDir, L'\\');
        pszLeaf = pszLeaf ? pszLeaf + 1 : pszProfileDir;
        if (FAILED(StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", szRaw, pszLeaf)))
            goto done;
    }

    if (FAILED(StringCchPrintfW(szKey, ARRAYSIZE(szKey),
                                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s",
                                pszSidString)))
        goto done;

    dwError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, NULL, REG_OPTION_NON_VOLATILE,
                              KEY_ALL_ACCESS, NULL, &hKey, NULL);
    if (dwError != ERROR_SUCCESS)
        goto done;

    if (RegSetValueExW(hKey, L"ProfileImagePath", 0, REG_EXPAND_SZ, (LPBYTE)szPath,
                       (DWORD)((wcslen(szPath) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS &&
        RegSetValueExW(hKey, L"Sid", 0, REG_BINARY, (LPBYTE)pUser->User.Sid,
                       GetLengthSid(pUser->User.Sid)) == ERROR_SUCCESS)
    {
        RegFlushKey(hKey);
        bRet = TRUE;
    }
    else
    {
        /* Never leave a half-written entry that the next logon would take for a complete one */
        RegCloseKey(hKey);
        hKey = NULL;
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, szKey);
    }

done:
    if (hKey)
        RegCloseKey(hKey);
    HeapFree(GetProcessHeap(), 0, pUser);
    return bRet;
}

/*
 * A logon whose profile cannot be loaded ends in a temporary profile (measured on Windows 10: a missing
 * or unreadable hive file, or a missing profile directory, while the profile list names the profile):
 * the entry of the account is kept under the name "<SID>.bak", a fresh copy of the default profile is
 * made in "TEMP" (a numbered name when that exists) and described by a new entry, and the old profile
 * directory is not touched. The temporary entry and directory are removed at logoff
 * (UnloadUserProfile), the ".bak" entry stays. The State values are the measured ones.
 */
#define PROFILE_STATE_TEMP_PROFILE  0x4A04
#define PROFILE_STATE_BACKUP        0x8204  /* State of the entry put aside as "<SID>.bak" (measured on Windows 10) */

#define PROFILELIST_KEY  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList"

/* Copy the profile list entry pszFrom to pszTo (which must not exist), set and clear bits of its State, remove pszFrom */
static
DWORD
MoveProfileListKey(
    _In_ PCWSTR pszFrom,
    _In_ PCWSTR pszTo,
    _In_ DWORD dwNewState,
    _Out_opt_ PDWORD pdwOldState)
{
    HKEY hList = NULL, hSrc = NULL, hDst = NULL;
    DWORD dwError, dwDisposition, dwState = 0, dwLength, dwType;

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROFILELIST_KEY, 0, KEY_ALL_ACCESS, &hList);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = RegOpenKeyExW(hList, pszFrom, 0, KEY_READ, &hSrc);
    if (dwError != ERROR_SUCCESS)
        goto done;

    dwError = RegCreateKeyExW(hList, pszTo, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL,
                              &hDst, &dwDisposition);
    if (dwError != ERROR_SUCCESS)
        goto done;
    if (dwDisposition != REG_CREATED_NEW_KEY)
    {
        dwError = ERROR_ALREADY_EXISTS;
        goto done;
    }

    dwError = RegCopyTreeW(hSrc, NULL, hDst);
    if (dwError == ERROR_SUCCESS)
    {
        dwLength = sizeof(dwState);
        if (RegQueryValueExW(hDst, L"State", NULL, &dwType, (PBYTE)&dwState, &dwLength) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
            dwState = 0;
        if (pdwOldState)
            *pdwOldState = dwState;
        dwError = RegSetValueExW(hDst, L"State", 0, REG_DWORD, (PBYTE)&dwNewState, sizeof(dwNewState));
    }
    if (dwError != ERROR_SUCCESS)
    {
        /* nothing was removed yet: drop the half-made copy */
        RegCloseKey(hDst);
        hDst = NULL;
        RegDeleteTreeW(hList, pszTo);
        goto done;
    }

    RegCloseKey(hSrc);
    hSrc = NULL;
    dwError = RegDeleteTreeW(hList, pszFrom);
    RegFlushKey(hList);

done:
    if (hSrc)
        RegCloseKey(hSrc);
    if (hDst)
        RegCloseKey(hDst);
    if (hList)
        RegCloseKey(hList);
    return dwError;
}

static
BOOL
ReadProfileImagePath(
    _In_ PCWSTR pszKeyName,
    _Out_writes_(cchPath) PWSTR pszPath,
    _In_ DWORD cchPath)
{
    WCHAR szKey[MAX_PATH];
    HKEY hKey;
    DWORD dwLength = (cchPath - 1) * sizeof(WCHAR), dwType;
    BOOL bRet = FALSE;

    if (FAILED(StringCchPrintfW(szKey, ARRAYSIZE(szKey), PROFILELIST_KEY L"\\%s", pszKeyName)))
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(hKey, L"ProfileImagePath", NULL, &dwType, (PBYTE)pszPath, &dwLength) == ERROR_SUCCESS &&
        (dwType == REG_SZ || dwType == REG_EXPAND_SZ))
    {
        pszPath[dwLength / sizeof(WCHAR)] = UNICODE_NULL;
        bRet = TRUE;
    }
    RegCloseKey(hKey);
    return bRet;
}

/*
 * No hive file. A hive file of zero bytes is not missing: Windows loads it as an empty hive and goes on (measured
 * on Windows 10), and so does the registry here.
 */
static
BOOL
HiveFileMissing(
    _In_ PCWSTR pszPath)
{
    WIN32_FILE_ATTRIBUTE_DATA Data;

    return !GetFileAttributesExW(pszPath, GetFileExInfoStandard, &Data);
}

/* Is there something at this path, whatever it is? A reparse point is not followed. */
static
BOOL
ProfilePathExists(
    _In_ PCWSTR pszPath)
{
    HANDLE hObject;
    DWORD dwError;

    hObject = CreateFileW(pszPath, FILE_READ_ATTRIBUTES,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (hObject != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hObject);
        return TRUE;
    }
    dwError = GetLastError();
    return dwError != ERROR_FILE_NOT_FOUND && dwError != ERROR_PATH_NOT_FOUND;
}

/* Is there an entry that an earlier temporary profile put aside ("<SID>.bak")? */
static
BOOL
ProfileBackupEntryExists(
    _In_ PCWSTR pszSidString)
{
    WCHAR szName[MAX_PATH], szPath[MAX_PATH];

    return SUCCEEDED(StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s.bak", pszSidString)) &&
           ReadProfileImagePath(szName, szPath, ARRAYSIZE(szPath));
}

/* Put the account's entry aside as "<SID>.bak" (a numbered name when that is taken by another profile) */
static
DWORD
BackupProfileListEntry(
    _In_ PCWSTR pszSidString,
    _Out_writes_(cchBak) PWSTR pszBakName,
    _In_ DWORD cchBak,
    _Out_ PDWORD pdwOldState)
{
    WCHAR szPath[MAX_PATH], szBakPath[MAX_PATH];
    HKEY hList;
    DWORD dwError;
    UINT i;

    pszBakName[0] = UNICODE_NULL;
    *pdwOldState = 0;

    /* The entry was put aside by the temporary profile of an earlier logon and has not come back: it stays where it is */
    if (!ProfileListEntryExists(pszSidString))
        return ERROR_SUCCESS;

    if (FAILED(StringCchPrintfW(pszBakName, cchBak, L"%s.bak", pszSidString)))
        return ERROR_BUFFER_OVERFLOW;

    for (i = 1; ; i++)
    {
        if (!ReadProfileImagePath(pszBakName, szBakPath, ARRAYSIZE(szBakPath)))
            break; /* the name is free */

        /* The same profile already has its ".bak": nothing is lost when the entry only goes away */
        if (ReadProfileImagePath(pszSidString, szPath, ARRAYSIZE(szPath)) && !_wcsicmp(szPath, szBakPath))
        {
            dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROFILELIST_KEY, 0, KEY_ALL_ACCESS, &hList);
            if (dwError == ERROR_SUCCESS)
            {
                dwError = RegDeleteTreeW(hList, pszSidString);
                RegCloseKey(hList);
            }
            return dwError;
        }

        if (i >= 1000 || FAILED(StringCchPrintfW(pszBakName, cchBak, L"%s.bak.%03u", pszSidString, i)))
            return ERROR_ALREADY_EXISTS;
    }

    return MoveProfileListKey(pszSidString, pszBakName, PROFILE_STATE_BACKUP, pdwOldState);
}

/*
 * Make the temporary profile of the account: put its entry aside, copy the default profile into "TEMP".
 * pszHivePath receives the path of the new hive file. Returns a Win32 error.
 */
static
DWORD
StartTemporaryProfile(
    _In_ HANDLE hToken,
    _In_ PCWSTR pszSidString,
    _Out_writes_(cchHivePath) PWSTR pszHivePath,
    _In_ DWORD cchHivePath)
{
    WCHAR szBak[MAX_PATH] = L"", szDir[MAX_PATH];
    PTOKEN_USER pUser = NULL;
    DWORD dwLength = 0, dwError, dwOldState = 0;
    HKEY hList;

    GetTokenInformation(hToken, TokenUser, NULL, 0, &dwLength);
    if (dwLength == 0)
        return GetLastError();
    pUser = HeapAlloc(GetProcessHeap(), 0, dwLength);
    if (!pUser)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (!GetTokenInformation(hToken, TokenUser, pUser, dwLength, &dwLength))
    {
        dwError = GetLastError();
        goto done;
    }

    dwError = BackupProfileListEntry(pszSidString, szBak, ARRAYSIZE(szBak), &dwOldState);
    if (dwError != ERROR_SUCCESS)
        goto done;

    if (!CreateUserProfileExW(pUser->User.Sid, L"TEMP", NULL, szDir, ARRAYSIZE(szDir), FALSE))
    {
        dwError = GetLastError();
        if (dwError == ERROR_SUCCESS)
            dwError = ERROR_INTERNAL_ERROR;

        /* Give the entry back: remove what was made, move the ".bak" entry to its name */
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROFILELIST_KEY, 0, KEY_ALL_ACCESS, &hList) == ERROR_SUCCESS)
        {
            RegDeleteTreeW(hList, pszSidString);
            RegCloseKey(hList);
        }
        if (szBak[0] != UNICODE_NULL)
            MoveProfileListKey(szBak, pszSidString, dwOldState, NULL);
        goto done;
    }

    if (FAILED(StringCchPrintfW(pszHivePath, cchHivePath, L"%s\\ntuser.dat", szDir)))
        dwError = ERROR_BUFFER_OVERFLOW;
    else
        dwError = ERROR_SUCCESS;

done:
    HeapFree(GetProcessHeap(), 0, pUser);
    return dwError;
}

/* After the temporary profile is loaded: its State, and the notice that the user's session shows */
static
VOID
MarkTemporaryProfile(
    _In_ PCWSTR pszSidString,
    _In_ LPPROFILEINFOW lpProfileInfo)
{
    WCHAR szKey[MAX_PATH];
    HKEY hKey, hRun;
    DWORD dwValue;
    static const WCHAR szNotice[] = L"%SystemRoot%\\system32\\profnotice.exe";

    if (SUCCEEDED(StringCchPrintfW(szKey, ARRAYSIZE(szKey), PROFILELIST_KEY L"\\%s", pszSidString)) &&
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
    {
        dwValue = PROFILE_STATE_TEMP_PROFILE;
        RegSetValueExW(hKey, L"State", 0, REG_DWORD, (PBYTE)&dwValue, sizeof(dwValue));
        dwValue = 0;
        RegSetValueExW(hKey, L"Flags", 0, REG_DWORD, (PBYTE)&dwValue, sizeof(dwValue));
        RegCloseKey(hKey);
    }

    /* The notice is a program of the user's own session, started with the shell: the logon does not wait for it */
    if (!(lpProfileInfo->dwFlags & PI_NOUI) && lpProfileInfo->hProfile &&
        RegCreateKeyExW(lpProfileInfo->hProfile, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL,
                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &hRun, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hRun, L"TemporaryProfileNotice", 0, REG_EXPAND_SZ, (PBYTE)szNotice, sizeof(szNotice));
        RegCloseKey(hRun);
    }
}

/* Is the entry of this account the one of a temporary profile whose directory is a "TEMP" one? (what logoff removes) */
static
BOOL
IsTemporaryProfileEntry(
    _In_ PCWSTR pszSidString)
{
    WCHAR szPath[MAX_PATH], szKey[MAX_PATH];
    HKEY hKey;
    DWORD dwState = 0, dwLength = sizeof(dwState), dwType;
    PCWSTR pszLeaf;
    BOOL bRet = FALSE;

    if (FAILED(StringCchPrintfW(szKey, ARRAYSIZE(szKey), PROFILELIST_KEY L"\\%s", pszSidString)) ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(hKey, L"State", NULL, &dwType, (PBYTE)&dwState, &dwLength) == ERROR_SUCCESS &&
        dwType == REG_DWORD && dwState == PROFILE_STATE_TEMP_PROFILE &&
        ReadProfileImagePath(pszSidString, szPath, ARRAYSIZE(szPath)))
    {
        pszLeaf = wcsrchr(szPath, L'\\');
        pszLeaf = pszLeaf ? pszLeaf + 1 : szPath;
        bRet = !_wcsnicmp(pszLeaf, L"TEMP", 4);
    }
    RegCloseKey(hKey);
    return bRet;
}

static
BOOL
CheckForLoadedProfile(HANDLE hToken)
{
    UNICODE_STRING SidString;
    HKEY hKey;

    DPRINT("CheckForLoadedProfile() called\n");

    /* Get the user SID string */
    if (!GetUserSidStringFromToken(hToken, &SidString))
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        return FALSE;
    }

    if (RegOpenKeyExW(HKEY_USERS,
                      SidString.Buffer,
                      0,
                      MAXIMUM_ALLOWED,
                      &hKey))
    {
        DPRINT("Profile not loaded\n");
        RtlFreeUnicodeString(&SidString);
        return FALSE;
    }

    RegCloseKey(hKey);

    RtlFreeUnicodeString(&SidString);

    DPRINT("Profile already loaded\n");

    return TRUE;
}


static
HANDLE
CreateProfileMutex(
    _In_ PWSTR pszSidString)
{
    SECURITY_DESCRIPTOR SecurityDescriptor;
    SECURITY_ATTRIBUTES SecurityAttributes;
    PWSTR pszMutexName = NULL;
    HANDLE hMutex = NULL;

    pszMutexName = HeapAlloc(GetProcessHeap(),
                             0,
                             (wcslen(L"Global\\userenv:  User Profile Mutex for ") + wcslen(pszSidString) + 1) * sizeof(WCHAR));
    if (pszMutexName == NULL)
    {
        DPRINT("Failed to allocate the mutex name buffer!\n");
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    /* Build the profile mutex name */
    wcscpy(pszMutexName, L"Global\\userenv:  User Profile Mutex for ");
    wcscat(pszMutexName, pszSidString);

    /* Initialize the security descriptor */
    InitializeSecurityDescriptor(&SecurityDescriptor,
                                 SECURITY_DESCRIPTOR_REVISION);

    /* Set a NULL-DACL (everyone has access) */
    SetSecurityDescriptorDacl(&SecurityDescriptor,
                              TRUE,
                              NULL,
                              FALSE);

    /* Initialize the security attributes */
    SecurityAttributes.nLength = sizeof(SecurityAttributes);
    SecurityAttributes.lpSecurityDescriptor = &SecurityDescriptor;
    SecurityAttributes.bInheritHandle = FALSE;

    /*
     * Only SYSTEM and the Administrators take it (LoadUserProfile needs the backup and restore privileges): with
     * the NULL DACL any process, a Low one too, could hold the mutex of another account and stall its logon,
     * which waits for it without a timeout. A mutex of that name that a less trusted process made first is not
     * waited for (nor one this caller may not open): the caller takes an unnamed one, as if alone.
     */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1,
                                                             &SecurityAttributes.lpSecurityDescriptor, NULL))
    {
        hMutex = CreateMutexW(&SecurityAttributes, FALSE, pszMutexName);
        LocalFree(SecurityAttributes.lpSecurityDescriptor);
    }
    else
    {
        /* Create the profile mutex */
        SecurityAttributes.lpSecurityDescriptor = &SecurityDescriptor;
        hMutex = CreateMutexW(&SecurityAttributes,
                              FALSE,
                              pszMutexName);
    }
    if (hMutex != NULL && GetLastError() == ERROR_ALREADY_EXISTS && !NamedObjectIsTrusted(hMutex, TRUE))
    {
        DPRINT1("The profile mutex %S was made by another process: not used\n", pszMutexName);
        CloseHandle(hMutex);
        hMutex = CreateMutexW(NULL, FALSE, NULL);
    }
    else if (hMutex == NULL && GetLastError() == ERROR_ACCESS_DENIED)
    {
        hMutex = CreateMutexW(NULL, FALSE, NULL);
    }
    if (hMutex == NULL)
    {
        DPRINT1("Failed to create the profile mutex (Error %lu)\n", GetLastError());
    }

    HeapFree(GetProcessHeap(), 0, pszMutexName);

    return hMutex;
}


static
DWORD
IncrementRefCount(
    PWSTR pszSidString,
    PDWORD pdwRefCount)
{
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    DWORD dwRefCount = 0, dwLength, dwType;
    DWORD dwError;

    DPRINT1("IncrementRefCount(%S %p)\n",
            pszSidString, pdwRefCount);

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                            0,
                            KEY_QUERY_VALUE,
                            &hProfilesKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwError = RegOpenKeyExW(hProfilesKey,
                            pszSidString,
                            0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &hProfileKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    /* Get the reference counter */
    dwLength = sizeof(dwRefCount);
    RegQueryValueExW(hProfileKey,
                     L"RefCount",
                     NULL,
                     &dwType,
                     (PBYTE)&dwRefCount,
                     &dwLength);

    dwRefCount++;

    dwLength = sizeof(dwRefCount);
    dwError = RegSetValueExW(hProfileKey,
                             L"RefCount",
                             0,
                             REG_DWORD,
                             (PBYTE)&dwRefCount,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    if (pdwRefCount != NULL)
        *pdwRefCount = dwRefCount;

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    return dwError;
}


/* Sets the counter of a profile whose hive is not loaded to zero; a missing counter stays missing */
static
VOID
ResetRefCount(
    PWSTR pszSidString)
{
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    DWORD dwRefCount = 0, dwLength, dwType;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                      0,
                      KEY_QUERY_VALUE,
                      &hProfilesKey) != ERROR_SUCCESS)
        return;

    if (RegOpenKeyExW(hProfilesKey,
                      pszSidString,
                      0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE,
                      &hProfileKey) == ERROR_SUCCESS)
    {
        dwLength = sizeof(dwRefCount);
        if (RegQueryValueExW(hProfileKey,
                             L"RefCount",
                             NULL,
                             &dwType,
                             (PBYTE)&dwRefCount,
                             &dwLength) == ERROR_SUCCESS && dwRefCount != 0)
        {
            DPRINT1("ResetRefCount(%S): the count %lu is left from a session that did not end\n",
                    pszSidString, dwRefCount);

            dwRefCount = 0;
            RegSetValueExW(hProfileKey,
                           L"RefCount",
                           0,
                           REG_DWORD,
                           (PBYTE)&dwRefCount,
                           sizeof(dwRefCount));
        }

        RegCloseKey(hProfileKey);
    }

    RegCloseKey(hProfilesKey);
}


static
DWORD
DecrementRefCount(
    PWSTR pszSidString,
    PDWORD pdwRefCount)
{
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    DWORD dwRefCount = 0, dwLength, dwType;
    DWORD dwError;

    DPRINT1("DecrementRefCount(%S %p)\n",
            pszSidString, pdwRefCount);

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                            0,
                            KEY_QUERY_VALUE,
                            &hProfilesKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwError = RegOpenKeyExW(hProfilesKey,
                            pszSidString,
                            0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &hProfileKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    /* Get the reference counter */
    dwLength = sizeof(dwRefCount);
    dwError = RegQueryValueExW(hProfileKey,
                               L"RefCount",
                               NULL,
                               &dwType,
                               (PBYTE)&dwRefCount,
                               &dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwRefCount--;

    dwLength = sizeof(dwRefCount);
    dwError = RegSetValueExW(hProfileKey,
                             L"RefCount",
                             0,
                             REG_DWORD,
                             (PBYTE)&dwRefCount,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    if (pdwRefCount != NULL)
        *pdwRefCount = dwRefCount;

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    return dwError;
}


static
DWORD
CheckForGuestsAndAdmins(
    _In_ HANDLE hToken,
    _Out_ PDWORD pdwState)
{
    PTOKEN_GROUPS pGroupInfo = NULL;
    PSID pAdministratorsSID = NULL;
    PSID pGuestsSID = NULL;
    DWORD i, dwSize = 0;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("CheckForGuestsAndAdmins(%p %p)\n", hToken, pdwState);

    /* Get the buffer size */
    if (!GetTokenInformation(hToken, TokenGroups, NULL, dwSize, &dwSize))
    {
        dwError = GetLastError();
        if (dwError != ERROR_INSUFFICIENT_BUFFER)
        {
            DPRINT1("GetTokenInformation() failed (Error %lu)\n", dwError);
            return dwError;
        }

        dwError = ERROR_SUCCESS;
    }

    /* Allocate the buffer */
    pGroupInfo = (PTOKEN_GROUPS)HeapAlloc(GetProcessHeap(), 0, dwSize);
    if (pGroupInfo == NULL)
    {
        dwError = ERROR_OUTOFMEMORY;
        DPRINT1("HeapAlloc() failed (Error %lu)\n", dwError);
        goto done;
    }

    /* Get the token groups */
    if (!GetTokenInformation(hToken, TokenGroups, pGroupInfo, dwSize, &dwSize))
    {
        dwError = GetLastError();
        DPRINT1("GetTokenInformation() failed (Error %lu)\n", dwError);
        goto done;
    }

    /* Build the Administrators Group SID */
    if(!AllocateAndInitializeSid(&LocalSystemAuthority,
                                 2,
                                 SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0,
                                 &pAdministratorsSID))
    {
        dwError = GetLastError();
        DPRINT1("AllocateAndInitializeSid() failed (Error %lu)\n", dwError);
        goto done;
    }

    /* Build the Guests Group SID */
    if(!AllocateAndInitializeSid(&LocalSystemAuthority,
                                 2,
                                 SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_GUESTS,
                                 0, 0, 0, 0, 0, 0,
                                 &pGuestsSID))
    {
        dwError = GetLastError();
        DPRINT1("AllocateAndInitializeSid() failed (Error %lu)\n", dwError);
        goto done;
    }

    /* Check for Administratos or Guests group memberships */
    for (i = 0; i < pGroupInfo->GroupCount; i++)
    {
        if (EqualSid(pAdministratorsSID, pGroupInfo->Groups[i].Sid))
        {
            *pdwState |= 0x0100; // PROFILE_ADMIN_USER
        }

        if (EqualSid(pGuestsSID, pGroupInfo->Groups[i].Sid))
        {
            *pdwState |= 0x0080; // PROFILE_GUESTS_USER
        }
    }

    dwError = ERROR_SUCCESS;

done:
    if (pGuestsSID != NULL)
        FreeSid(pGuestsSID);

    if (pAdministratorsSID != NULL)
        FreeSid(pAdministratorsSID);

    if (pGroupInfo != NULL)
        HeapFree(GetProcessHeap(), 0, pGroupInfo);

    return dwError;
}


static
DWORD
SetProfileData(
    _In_ PWSTR pszSidString,
    _In_ DWORD dwFlags,
    _In_ HANDLE hToken)
{
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    FILETIME LoadTime;
    DWORD dwLength, dwState = 0;
    DWORD dwError;

    DPRINT("SetProfileData(%S %p)\n", pszSidString, hToken);

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                            0,
                            KEY_QUERY_VALUE,
                            &hProfilesKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwError = RegOpenKeyExW(hProfilesKey,
                            pszSidString,
                            0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &hProfileKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    /* Set the profile load time */
    GetSystemTimeAsFileTime(&LoadTime);

    dwLength = sizeof(LoadTime.dwLowDateTime);
    dwError = RegSetValueExW(hProfileKey,
                             L"ProfileLoadTimeLow",
                             0,
                             REG_DWORD,
                             (PBYTE)&LoadTime.dwLowDateTime,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwLength = sizeof(LoadTime.dwHighDateTime);
    dwError = RegSetValueExW(hProfileKey,
                             L"ProfileLoadTimeHigh",
                             0,
                             REG_DWORD,
                             (PBYTE)&LoadTime.dwHighDateTime,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwLength = sizeof(dwFlags);
    dwError = RegSetValueExW(hProfileKey,
                             L"Flags",
                             0,
                             REG_DWORD,
                             (PBYTE)&dwFlags,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwError = CheckForGuestsAndAdmins(hToken,
                                      &dwState);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    dwLength = sizeof(dwState);
    dwError = RegSetValueExW(hProfileKey,
                             L"State",
                             0,
                             REG_DWORD,
                             (PBYTE)&dwState,
                             dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    return dwError;
}


/*
 * The profile folders of LocalService and NetworkService are below %SystemRoot%\ServiceProfiles and named after the
 * account (measured on Windows 10), not below the profiles directory. The name of the folder of one of those accounts,
 * NULL for any other.
 */
static PCWSTR
GetServiceProfileName(
    _In_ PSID pSid)
{
    if (IsWellKnownSid(pSid, WinLocalServiceSid))
        return L"LocalService";
    if (IsWellKnownSid(pSid, WinNetworkServiceSid))
        return L"NetworkService";
    return NULL;
}

/* The profile folder of a service account: the path with the variable of the ProfileList value, and the expanded one */
static BOOL
GetServiceProfilePath(
    _In_ PCWSTR pszName,
    _Out_writes_(cchRaw) PWSTR pszRawPath,
    _In_ DWORD cchRaw,
    _Out_writes_(cchPath) PWSTR pszPath,
    _In_ DWORD cchPath)
{
    if (FAILED(StringCchPrintfW(pszRawPath, cchRaw, L"%%systemroot%%\\ServiceProfiles\\%s", pszName)))
    {
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return FALSE;
    }

    if (!ExpandEnvironmentStringsW(pszRawPath, pszPath, cchPath))
        return FALSE;

    return TRUE;
}

/* The folder that holds the profiles of the service accounts: it takes what its parent hands down, as on Windows */
static BOOL
CreateServiceProfilesFolder(VOID)
{
    WCHAR szPath[MAX_PATH];

    if (!ExpandEnvironmentStringsW(L"%systemroot%\\ServiceProfiles", szPath, ARRAYSIZE(szPath)))
        return FALSE;

    if (!CreateDirectoryW(szPath, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return FALSE;

    return TRUE;
}


/* PUBLIC FUNCTIONS ********************************************************/

BOOL
WINAPI
CopySystemProfile(
    _In_ ULONG Unused)
{
    WCHAR szKeyName[MAX_PATH];
    WCHAR szRawProfilePath[MAX_PATH];
    WCHAR szProfilePath[MAX_PATH];
    WCHAR szDefaultProfilePath[MAX_PATH];
    UNICODE_STRING SidString = {0, 0, NULL};
    HANDLE hToken = NULL;
    PSID pUserSid = NULL;
    HKEY hProfileKey = NULL;
    DWORD dwDisposition;
    BOOL bResult = FALSE;
    DWORD cchSize;
    DWORD dwError;

    DPRINT1("CopySystemProfile()\n");

    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_QUERY | TOKEN_IMPERSONATE,
                          &hToken))
    {
        DPRINT1("Failed to open the process token (Error %lu)\n", GetLastError());
        return FALSE;
    }

    pUserSid = GetUserSid(hToken);
    if (pUserSid == NULL)
    {
        DPRINT1("Failed to get the users SID (Error %lu)\n", GetLastError());
        goto done;
    }

    /* Get the user SID string */
    if (!GetUserSidStringFromToken(hToken, &SidString))
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        goto done;
    }

    StringCbCopyW(szKeyName, sizeof(szKeyName),
                  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    StringCbCatW(szKeyName, sizeof(szKeyName), SidString.Buffer);

    RtlFreeUnicodeString(&SidString);

    dwError = RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                              szKeyName,
                              0, NULL, 0,
                              KEY_WRITE,
                              NULL,
                              &hProfileKey,
                              &dwDisposition);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Failed to create the profile key for the %s profile (Error %lu)\n",
                SidString.Buffer, dwError);
        goto done;
    }

    dwError = RegSetValueExW(hProfileKey,
                             L"Sid",
                             0,
                             REG_BINARY,
                             (PBYTE)pUserSid,
                             RtlLengthSid(pUserSid));
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Failed to set the SID value (Error %lu)\n", dwError);
        goto done;
    }

    wcscpy(szRawProfilePath,
           L"%systemroot%\\system32\\config\\systemprofile");

    dwError = RegSetValueExW(hProfileKey,
                             L"ProfileImagePath",
                             0,
                             REG_EXPAND_SZ,
                             (PBYTE)szRawProfilePath,
                             (wcslen(szRawProfilePath) + 1) * sizeof(WCHAR));
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Failed to set the ProfileImagePath value (Error %lu)\n", dwError);
        goto done;
    }

    /* Expand the raw profile path */
    if (!ExpandEnvironmentStringsW(szRawProfilePath,
                                   szProfilePath,
                                   ARRAYSIZE(szProfilePath)))
    {
        DPRINT1("Failled to expand the raw profile path (Error %lu)\n", GetLastError());
        goto done;
    }

    /*
     * Create the profile directory if it does not exist yet: for SYSTEM and the Administrators only, as on Windows;
     * what is copied into it inherits that. One that is there already gets the same if it is not protected.
     */
    if (!CreateSecuredProfileDir(szProfilePath, ProfileDirSystemProfile, NULL))
    {
        if (GetLastError() != ERROR_ALREADY_EXISTS)
        {
            DPRINT1("Failed to create the profile directory (Error %lu)\n", GetLastError());
            goto done;
        }

        SecureExistingProfileDirectory(szProfilePath, ProfileDirSystemProfile, NULL, TRUE);
    }

    /* Get the path of the default profile */
    cchSize = ARRAYSIZE(szDefaultProfilePath);
    if (!GetDefaultUserProfileDirectoryW(szDefaultProfilePath, &cchSize))
    {
        DPRINT1("Failed to create the default profile path (Error %lu)\n", GetLastError());
        goto done;
    }

    /* Copy the default profile into the new profile directory */
    // FIXME: Security!
    if (!CopyDirectory(szProfilePath, szDefaultProfilePath))
    {
        DPRINT1("Failed to copy the default profile directory (Error %lu)\n", GetLastError());
        goto done;
    }

    CreateLegacyProfileJunctions(szProfilePath);

    /* The copy does not carry labels: AppData\LocalLow gets its Low label here */
    SetLowIntegrityProfileFolder(szProfilePath);

    bResult = TRUE;

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    RtlFreeUnicodeString(&SidString);

    if (pUserSid != NULL)
        LocalFree(pUserSid);

    if (hToken != NULL)
        CloseHandle(hToken);

    return bResult;
}


BOOL
WINAPI
CreateUserProfileA(
    _In_ PSID pSid,
    _In_ LPCSTR lpUserName)
{
    LPWSTR pUserNameW = NULL;
    INT nLength;
    BOOL bResult;

    DPRINT("CreateUserProfileA(%p %s)\n", pSid, lpUserName);

    /* Convert lpUserName to Unicode */
    nLength = MultiByteToWideChar(CP_ACP, 0, lpUserName, -1, NULL, 0);
    pUserNameW = HeapAlloc(GetProcessHeap(), 0, nLength * sizeof(WCHAR));
    if (pUserNameW == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    MultiByteToWideChar(CP_ACP, 0, lpUserName, -1, pUserNameW, nLength);

    /* Call the Ex function */
    bResult = CreateUserProfileExW(pSid,
                                   pUserNameW,
                                   NULL,
                                   NULL,
                                   0,
                                   FALSE);

    HeapFree(GetProcessHeap(), 0, pUserNameW);

    return bResult;
}


BOOL
WINAPI
CreateUserProfileW(
    _In_ PSID pSid,
    _In_ LPCWSTR lpUserName)
{
    DPRINT("CreateUserProfileW(%p %S)\n", pSid, lpUserName);

    /* Call the Ex function */
    return CreateUserProfileExW(pSid,
                                lpUserName,
                                NULL,
                                NULL,
                                0,
                                FALSE);
}


BOOL
WINAPI
CreateUserProfileExA(
    _In_ PSID pSid,
    _In_ LPCSTR lpUserName,
    _In_opt_ LPCSTR lpUserHive,
    _Out_opt_ LPSTR lpProfileDir,
    _In_ DWORD dwDirSize,
    _In_ BOOL bWin9xUpg)
{
    LPWSTR pUserNameW = NULL;
    LPWSTR pUserHiveW = NULL;
    LPWSTR pProfileDirW = NULL;
    INT nLength;
    BOOL bResult = FALSE;

    DPRINT("CreateUserProfileExA(%p %s %s %p %lu %d)\n",
           pSid, lpUserName, lpUserHive, lpProfileDir, dwDirSize, bWin9xUpg);

    /* Check the parameters */
    if (lpProfileDir != NULL && dwDirSize == 0)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Convert lpUserName to Unicode */
    nLength = MultiByteToWideChar(CP_ACP, 0, lpUserName, -1, NULL, 0);
    pUserNameW = HeapAlloc(GetProcessHeap(), 0, nLength * sizeof(WCHAR));
    if (pUserNameW == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto done;
    }
    MultiByteToWideChar(CP_ACP, 0, lpUserName, -1, pUserNameW, nLength);

    /* Convert lpUserHive to Unicode */
    if (lpUserHive != NULL)
    {
        nLength = MultiByteToWideChar(CP_ACP, 0, lpUserHive, -1, NULL, 0);
        pUserHiveW = HeapAlloc(GetProcessHeap(), 0, nLength * sizeof(WCHAR));
        if (pUserHiveW == NULL)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto done;
        }
        MultiByteToWideChar(CP_ACP, 0, lpUserHive, -1, pUserHiveW, nLength);
    }

    /* Allocate a Unicode buffer for lpProfileDir */
    if (lpProfileDir != NULL)
    {
        pProfileDirW = HeapAlloc(GetProcessHeap(), 0, dwDirSize * sizeof(WCHAR));
        if (pProfileDirW == NULL)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto done;
        }
    }

    /* Call the Unicode function */
    bResult = CreateUserProfileExW(pSid,
                                   (LPCWSTR)pUserNameW,
                                   (LPCWSTR)pUserHiveW,
                                   pProfileDirW,
                                   dwDirSize,
                                   bWin9xUpg);

    /* Convert the profile path to ANSI */
    if (bResult && lpProfileDir != NULL)
    {
        WideCharToMultiByte(CP_ACP, 0, pProfileDirW, -1, lpProfileDir, dwDirSize, NULL, NULL);
    }

done:
    /* Free the buffers */
    if (pProfileDirW != NULL)
        HeapFree(GetProcessHeap(), 0, pProfileDirW);

    if (pUserHiveW != NULL)
        HeapFree(GetProcessHeap(), 0, pUserHiveW);

    if (pUserNameW != NULL)
        HeapFree(GetProcessHeap(), 0, pUserNameW);

    return bResult;
}


BOOL
WINAPI
CreateUserProfileExW(
    _In_ PSID pSid,
    _In_ LPCWSTR lpUserName,
    _In_opt_ LPCWSTR lpUserHive,
    _Out_opt_ LPWSTR lpProfileDir,
    _In_ DWORD dwDirSize,
    _In_ BOOL bWin9xUpg)
{
    WCHAR szRawProfilesPath[MAX_PATH];
    WCHAR szProfilesPath[MAX_PATH];
    WCHAR szUserProfilePath[MAX_PATH];
    WCHAR szDefaultUserPath[MAX_PATH];
    WCHAR szUserProfileName[MAX_PATH];
    WCHAR szRawServicePath[MAX_PATH];
    WCHAR szBuffer[MAX_PATH];
    PCWSTR pszServiceName;
    LPWSTR SidString;
    DWORD dwType, dwLength;
    DWORD dwDisposition;
    UINT i;
    HKEY hKey;
    BOOL bRet = TRUE;
    LONG Error;

    DPRINT("CreateUserProfileExW(%p %S %S %p %lu %d)\n",
           pSid, lpUserName, lpUserHive, lpProfileDir, dwDirSize, bWin9xUpg);

    /* Parameters validation */
    if (!pSid || !lpUserName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /*
     * TODO:
     *  - Add support for lpUserHive.
     *  - bWin9xUpg is obsolete. Don't waste your time implementing this.
     */

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                          0,
                          KEY_QUERY_VALUE,
                          &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Get profiles path */
    dwLength = sizeof(szRawProfilesPath);
    Error = RegQueryValueExW(hKey,
                             L"ProfilesDirectory",
                             NULL,
                             &dwType,
                             (LPBYTE)szRawProfilesPath,
                             &dwLength);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Expand it */
    if (!ExpandEnvironmentStringsW(szRawProfilesPath,
                                   szProfilesPath,
                                   ARRAYSIZE(szProfilesPath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        RegCloseKey(hKey);
        return FALSE;
    }

    /* Create the profiles directory if it does not exist yet */
    if (!CreateSecuredProfileDir(szProfilesPath, ProfileDirUsers, NULL))
    {
        if (GetLastError() != ERROR_ALREADY_EXISTS)
        {
            DPRINT1("Error: %lu\n", GetLastError());
            return FALSE;
        }
    }

    /* Get default user path */
    dwLength = sizeof(szBuffer);
    Error = RegQueryValueExW(hKey,
                             L"Default",
                             NULL,
                             &dwType,
                             (LPBYTE)szBuffer,
                             &dwLength);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    if (!ExpandEnvironmentStringsW(szBuffer,
                                   szDefaultUserPath,
                                   ARRAYSIZE(szDefaultUserPath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        RegCloseKey(hKey);
        return FALSE;
    }

    RegCloseKey(hKey);

    StringCbCopyW(szUserProfileName, sizeof(szUserProfileName), lpUserName);

    /* Create user profile directory */

    pszServiceName = GetServiceProfileName(pSid);
    if (pszServiceName)
    {
        /* LocalService and NetworkService: below ServiceProfiles, with the folder of that name */
        if (!GetServiceProfilePath(pszServiceName,
                                   szRawServicePath, ARRAYSIZE(szRawServicePath),
                                   szUserProfilePath, ARRAYSIZE(szUserProfilePath)) ||
            !CreateServiceProfilesFolder())
        {
            DPRINT1("Error: %lu\n", GetLastError());
            return FALSE;
        }

        if (!CreateSecuredProfileDir(szUserProfilePath, ProfileDirUser, pSid))
        {
            if (GetLastError() != ERROR_ALREADY_EXISTS)
            {
                DPRINT1("Error: %lu\n", GetLastError());
                return FALSE;
            }

            SecureExistingProfileDirectory(szUserProfilePath, ProfileDirUser, pSid, TRUE);
        }
    }
    else
    {
        StringCbCopyW(szUserProfilePath, sizeof(szUserProfilePath), szProfilesPath);
        StringCbCatW(szUserProfilePath, sizeof(szUserProfilePath), L"\\");
        StringCbCatW(szUserProfilePath, sizeof(szUserProfilePath), szUserProfileName);

        if (!CreateSecuredProfileDir(szUserProfilePath, ProfileDirUser, pSid))
        {
            if (GetLastError() != ERROR_ALREADY_EXISTS)
            {
                DPRINT1("Error: %lu\n", GetLastError());
                return FALSE;
            }

            for (i = 0; i < 1000; i++)
            {
                if (!BuildProfileFolderName(lpUserName, i, szUserProfileName, ARRAYSIZE(szUserProfileName)))
                {
                    SetLastError(ERROR_BUFFER_OVERFLOW);
                    return FALSE;
                }

                StringCbCopyW(szUserProfilePath, sizeof(szUserProfilePath), szProfilesPath);
                StringCbCatW(szUserProfilePath, sizeof(szUserProfilePath), L"\\");
                StringCbCatW(szUserProfilePath, sizeof(szUserProfilePath), szUserProfileName);

                if (CreateSecuredProfileDir(szUserProfilePath, ProfileDirUser, pSid))
                    break;

                if (GetLastError() != ERROR_ALREADY_EXISTS)
                {
                    DPRINT1("Error: %lu\n", GetLastError());
                    return FALSE;
                }
            }
        }
    }

    /* Copy default user directory */

    // FIXME: Security!
    if (!CopyDirectory(szUserProfilePath, szDefaultUserPath))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    CreateLegacyProfileJunctions(szUserProfilePath);

    /* The copy does not carry labels: AppData\LocalLow gets its Low label here */
    SetLowIntegrityProfileFolder(szUserProfilePath);

    /* Add profile to profile list */
    if (!ConvertSidToStringSidW(pSid,
                                &SidString))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    StringCbCopyW(szBuffer, sizeof(szBuffer),
                  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    StringCbCatW(szBuffer, sizeof(szBuffer), SidString);

    /* Create user profile key */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                            szBuffer,
                            0,
                            NULL,
                            REG_OPTION_NON_VOLATILE,
                            KEY_ALL_ACCESS,
                            NULL,
                            &hKey,
                            &dwDisposition);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        bRet = FALSE;
        goto done;
    }

    /* Create non-expanded user profile path */
    if (pszServiceName)
    {
        StringCbCopyW(szBuffer, sizeof(szBuffer), szRawServicePath);
    }
    else
    {
        StringCbCopyW(szBuffer, sizeof(szBuffer), szRawProfilesPath);
        StringCbCatW(szBuffer, sizeof(szBuffer), L"\\");
        StringCbCatW(szBuffer, sizeof(szBuffer), szUserProfileName);
    }

    /* Set 'ProfileImagePath' value (non-expanded) */
    Error = RegSetValueExW(hKey,
                           L"ProfileImagePath",
                           0,
                           REG_EXPAND_SZ,
                           (LPBYTE)szBuffer,
                           (wcslen(szBuffer) + 1) * sizeof(WCHAR));
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        bRet = FALSE;
        goto done;
    }

    /* Set 'Sid' value */
    Error = RegSetValueExW(hKey,
                           L"Sid",
                           0,
                           REG_BINARY,
                           pSid,
                           GetLengthSid(pSid));
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        bRet = FALSE;
        goto done;
    }

    RegCloseKey(hKey);

    /* Create user hive file */

    /* Use the default hive file name */
    StringCbCopyW(szBuffer, sizeof(szBuffer), szUserProfilePath);
    StringCbCatW(szBuffer, sizeof(szBuffer), L"\\ntuser.dat");

    /* Acquire restore privilege */
    if (!AcquireRemoveRestorePrivilege(TRUE))
    {
        Error = GetLastError();
        DPRINT1("Error: %lu\n", Error);
        bRet = FALSE;
        goto done;
    }

    /* Load the user hive */
    Error = RegLoadKeyW(HKEY_USERS,
                        SidString,
                        szBuffer);
    AcquireRemoveRestorePrivilege(FALSE);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        bRet = FALSE;
        goto done;
    }

    /* The root key gets the descriptor of a user's hive */
    StampUserHiveRootSecurity(SidString);

    /* Initialize user hive */
    if (!CreateUserHive(SidString, szUserProfilePath))
    {
        Error = GetLastError();
        DPRINT1("Error: %lu\n", Error);
        bRet = FALSE;
    }

    /* Unload the hive */
    AcquireRemoveRestorePrivilege(TRUE);
    RegUnLoadKeyW(HKEY_USERS, SidString);
    AcquireRemoveRestorePrivilege(FALSE);

    /* The hive is saved by the unload above: now the profile list entry, which names it, is saved too,
       so that a power loss never leaves a profile that no entry of the profile list names */
    StringCbCopyW(szBuffer, sizeof(szBuffer),
                  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    StringCbCatW(szBuffer, sizeof(szBuffer), SidString);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szBuffer, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        RegFlushKey(hKey);
        RegCloseKey(hKey);
    }

    /*
     * If the caller wants to retrieve the user profile path,
     * give it now. 'dwDirSize' is the number of characters.
     */
    if (lpProfileDir && dwDirSize)
        StringCchCopyW(lpProfileDir, dwDirSize, szUserProfilePath);

done:
    LocalFree((HLOCAL)SidString);
    SetLastError((DWORD)Error);

    DPRINT("CreateUserProfileExW() done\n");

    return bRet;
}


BOOL
WINAPI
DeleteProfileA(
    _In_ LPCSTR lpSidString,
    _In_opt_ LPCSTR lpProfilePath,
    _In_opt_ LPCSTR lpComputerName)
{
    BOOL bResult;
    UNICODE_STRING SidString = {0, 0, NULL}, ProfilePath = {0, 0, NULL}, ComputerName = {0, 0, NULL};

    DPRINT("DeleteProfileA() called\n");

    /* Conversion to UNICODE */
    if (lpSidString)
        RtlCreateUnicodeStringFromAsciiz(&SidString,
                                         (LPSTR)lpSidString);

    if (lpProfilePath)
        RtlCreateUnicodeStringFromAsciiz(&ProfilePath,
                                         (LPSTR)lpProfilePath);

    if (lpComputerName)
        RtlCreateUnicodeStringFromAsciiz(&ComputerName,
                                         (LPSTR)lpComputerName);

    /* Call the UNICODE function */
    bResult = DeleteProfileW(SidString.Buffer,
                             ProfilePath.Buffer,
                             ComputerName.Buffer);

    /* Memory cleanup */
    if (lpSidString)
        RtlFreeUnicodeString(&SidString);

    if (lpProfilePath)
        RtlFreeUnicodeString(&ProfilePath);

    if (lpComputerName)
        RtlFreeUnicodeString(&ComputerName);

    return bResult;
}


BOOL
WINAPI
DeleteProfileW(
    _In_ LPCWSTR lpSidString,
    _In_opt_ LPCWSTR lpProfilePath,
    _In_opt_ LPCWSTR lpComputerName)
{
    HKEY hProfilesKey = NULL, hProfileKey = NULL, hUserKey;
    WCHAR szRawProfilePath[MAX_PATH], szProfilePath[MAX_PATH];
    DWORD dwLength, dwType;
    DWORD dwError = ERROR_SUCCESS;
    BOOL bRet = FALSE;

    DPRINT("DeleteProfileW(%S %S %S)\n", lpSidString, lpProfilePath, lpComputerName);

    if (lpSidString == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                            0,
                            KEY_QUERY_VALUE,
                            &hProfilesKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    /* Never delete the profile of a user who is logged on, not even in part */
    dwError = RegOpenKeyExW(HKEY_USERS,
                            lpSidString,
                            0,
                            KEY_QUERY_VALUE,
                            &hUserKey);
    if (dwError == ERROR_SUCCESS)
        RegCloseKey(hUserKey);
    if (dwError != ERROR_FILE_NOT_FOUND)
    {
        DPRINT1("The profile of %S is in use (Error %lu)\n", lpSidString, dwError);
        if (dwError == ERROR_SUCCESS || dwError == ERROR_ACCESS_DENIED)
            dwError = ERROR_INVALID_PARAMETER;
        goto done;
    }

    if (lpProfilePath == NULL)
    {
        dwError = RegOpenKeyExW(hProfilesKey,
                                lpSidString,
                                0,
                                KEY_QUERY_VALUE,
                                &hProfileKey);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("Error: %lu\n", dwError);
            goto done;
        }

        /* Get the profile image path */
        dwLength = sizeof(szRawProfilePath) - sizeof(WCHAR);
        dwError = RegQueryValueExW(hProfileKey,
                                   L"ProfileImagePath",
                                   NULL,
                                   &dwType,
                                   (PBYTE)szRawProfilePath,
                                   &dwLength);
        if (dwError != ERROR_SUCCESS)
        {
             DPRINT1("Error: %lu\n", dwError);
             goto done;
        }

        if (dwType != REG_SZ && dwType != REG_EXPAND_SZ)
        {
            dwError = ERROR_INVALID_DATA;
            goto done;
        }
        szRawProfilePath[dwLength / sizeof(WCHAR)] = UNICODE_NULL;

        dwLength = ExpandEnvironmentStringsW(szRawProfilePath,
                                             szProfilePath,
                                             ARRAYSIZE(szProfilePath));
        if (dwLength == 0 || dwLength > ARRAYSIZE(szProfilePath))
        {
            dwError = dwLength ? ERROR_BUFFER_OVERFLOW : GetLastError();
            DPRINT1("Failled to expand the raw profile path (Error %lu)\n", dwError);
            goto done;
        }

        RegCloseKey(hProfileKey);
        hProfileKey = NULL;
    }
    else
    {
        if (FAILED(StringCchCopyW(szProfilePath, ARRAYSIZE(szProfilePath), lpProfilePath)))
        {
            dwError = ERROR_INVALID_PARAMETER;
            goto done;
        }
    }

    DPRINT("ProfilePath: %S\n", szProfilePath);

    if (!RemoveDirectoryPath(szProfilePath))
    {
        dwError = GetLastError();
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    /* Remove the profile list entry of the user */
    dwError = RegDeleteKeyW(hProfilesKey, lpSidString);
    if (dwError != ERROR_SUCCESS && dwError != ERROR_FILE_NOT_FOUND)
    {
        DPRINT1("Error: %lu\n", dwError);
        goto done;
    }

    bRet = TRUE;

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    if (!bRet)
        SetLastError(dwError);

    return bRet;
}


BOOL
WINAPI
GetAllUsersProfileDirectoryA(
    _Out_opt_ LPSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    LPWSTR lpBuffer;
    BOOL bResult;

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    lpBuffer = GlobalAlloc(GMEM_FIXED,
                           *lpcchSize * sizeof(WCHAR));
    if (lpBuffer == NULL)
        return FALSE;

    bResult = GetAllUsersProfileDirectoryW(lpBuffer,
                                           lpcchSize);
    if (bResult && lpProfileDir)
    {
        bResult = WideCharToMultiByte(CP_ACP,
                                      0,
                                      lpBuffer,
                                      -1,
                                      lpProfileDir,
                                      *lpcchSize,
                                      NULL,
                                      NULL);
    }

    GlobalFree(lpBuffer);

    return bResult;
}


BOOL
WINAPI
GetAllUsersProfileDirectoryW(
    _Out_opt_ LPWSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    WCHAR szProfilePath[MAX_PATH];
    WCHAR szBuffer[MAX_PATH];
    DWORD dwType, dwLength;
    HKEY hKey;
    LONG Error;

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                          0,
                          KEY_QUERY_VALUE,
                          &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Get Public profile path */
    dwLength = sizeof(szBuffer);
    Error = RegQueryValueExW(hKey,
                             L"ProgramData",
                             NULL,
                             &dwType,
                             (LPBYTE)szBuffer,
                             &dwLength);
    RegCloseKey(hKey);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Expand it */
    if (!ExpandEnvironmentStringsW(szBuffer,
                                   szProfilePath,
                                   ARRAYSIZE(szProfilePath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    dwLength = wcslen(szProfilePath) + 1;
    if (lpProfileDir && (*lpcchSize >= dwLength))
    {
        StringCchCopyW(lpProfileDir, *lpcchSize, szProfilePath);
        *lpcchSize = dwLength;
        return TRUE;
    }
    else // if (!lpProfileDir || (*lpcchSize < dwLength))
    {
        *lpcchSize = dwLength;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
}


BOOL
WINAPI
GetDefaultUserProfileDirectoryA(
    _Out_opt_ LPSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    LPWSTR lpBuffer;
    BOOL bResult;

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    lpBuffer = GlobalAlloc(GMEM_FIXED,
                           *lpcchSize * sizeof(WCHAR));
    if (lpBuffer == NULL)
        return FALSE;

    bResult = GetDefaultUserProfileDirectoryW(lpBuffer,
                                              lpcchSize);
    if (bResult && lpProfileDir)
    {
        bResult = WideCharToMultiByte(CP_ACP,
                                      0,
                                      lpBuffer,
                                      -1,
                                      lpProfileDir,
                                      *lpcchSize,
                                      NULL,
                                      NULL);
    }

    GlobalFree(lpBuffer);

    return bResult;
}


BOOL
WINAPI
GetDefaultUserProfileDirectoryW(
    _Out_opt_ LPWSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    WCHAR szProfilePath[MAX_PATH];
    WCHAR szBuffer[MAX_PATH];
    DWORD dwType, dwLength;
    HKEY hKey;
    LONG Error;

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                          0,
                          KEY_QUERY_VALUE,
                          &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Get profiles path */
    dwLength = sizeof(szBuffer);
    Error = RegQueryValueExW(hKey,
                             L"Default",
                             NULL,
                             &dwType,
                             (LPBYTE)szBuffer,
                             &dwLength);
    RegCloseKey(hKey);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Expand it */
    if (!ExpandEnvironmentStringsW(szBuffer,
                                   szProfilePath,
                                   ARRAYSIZE(szProfilePath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    dwLength = wcslen(szProfilePath) + 1;
    if (lpProfileDir && (*lpcchSize >= dwLength))
    {
        StringCchCopyW(lpProfileDir, *lpcchSize, szProfilePath);
        *lpcchSize = dwLength;
        return TRUE;
    }
    else // if (!lpProfileDir || (*lpcchSize < dwLength))
    {
        *lpcchSize = dwLength;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
}


BOOL
WINAPI
GetProfilesDirectoryA(
    _Out_ LPSTR lpProfileDir, // _Out_opt_
    _Inout_ LPDWORD lpcchSize)
{
    LPWSTR lpBuffer;
    BOOL bResult;

    if (!lpcchSize || !lpProfileDir)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    lpBuffer = GlobalAlloc(GMEM_FIXED,
                           *lpcchSize * sizeof(WCHAR));
    if (lpBuffer == NULL)
        return FALSE;

    bResult = GetProfilesDirectoryW(lpBuffer,
                                    lpcchSize);
    if (bResult && lpProfileDir)
    {
        bResult = WideCharToMultiByte(CP_ACP,
                                      0,
                                      lpBuffer,
                                      -1,
                                      lpProfileDir,
                                      *lpcchSize,
                                      NULL,
                                      NULL);
    }

    GlobalFree(lpBuffer);

    return bResult;
}


BOOL
WINAPI
GetProfilesDirectoryW(
    _Out_ LPWSTR lpProfilesDir, // _Out_opt_
    _Inout_ LPDWORD lpcchSize)
{
    WCHAR szProfilesPath[MAX_PATH];
    WCHAR szBuffer[MAX_PATH];
    DWORD dwType, dwLength;
    HKEY hKey;
    LONG Error;

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                          0,
                          KEY_QUERY_VALUE,
                          &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    /* Get profiles path */
    dwLength = sizeof(szBuffer);
    Error = RegQueryValueExW(hKey,
                             L"ProfilesDirectory",
                             NULL,
                             &dwType,
                             (LPBYTE)szBuffer,
                             &dwLength);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    RegCloseKey(hKey);

    /* Expand it */
    if (!ExpandEnvironmentStringsW(szBuffer,
                                   szProfilesPath,
                                   ARRAYSIZE(szProfilesPath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    dwLength = wcslen(szProfilesPath) + 1;
    if (lpProfilesDir && (*lpcchSize >= dwLength))
    {
        StringCchCopyW(lpProfilesDir, *lpcchSize, szProfilesPath);
        *lpcchSize = dwLength;
        return TRUE;
    }
    else // if (!lpProfilesDir || (*lpcchSize < dwLength))
    {
        *lpcchSize = dwLength;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
}


BOOL
WINAPI
GetProfileType(
    _Out_ PDWORD pdwFlags)
{
    UNICODE_STRING SidString = {0, 0, NULL};
    HANDLE hToken;
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    DWORD dwType, dwLength, dwState = 0;
    DWORD dwError;
    BOOL bResult = FALSE;

    DPRINT("GetProfileType(%p)\n", pdwFlags);

    if (pdwFlags == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        {
            DPRINT1("Failed to open a token (Error %lu)\n", GetLastError());
            return FALSE;
        }
    }

    /* Get the user SID string */
    if (!GetUserSidStringFromToken(hToken, &SidString))
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        goto done;
    }

    DPRINT("SID: %wZ\n", &SidString);

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                            0,
                            KEY_QUERY_VALUE,
                            &hProfilesKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        SetLastError(dwError);
        goto done;
    }

    dwError = RegOpenKeyExW(hProfilesKey,
                            SidString.Buffer,
                            0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &hProfileKey);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        SetLastError(dwError);
        goto done;
    }

    /* Get the State value */
    dwLength = sizeof(dwState);
    dwError = RegQueryValueExW(hProfileKey,
                               L"State",
                               NULL,
                               &dwType,
                               (PBYTE)&dwState,
                               &dwLength);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", dwError);
        SetLastError(dwError);
        goto done;
    }

    *pdwFlags = 0;

    if (dwState & 0x80) /* PROFILE_GUEST_USER */
        *pdwFlags |= PT_TEMPORARY;

    /* FIXME: Add checks for PT_MANDATORY and PT_ROAMING */

    bResult = TRUE;

done:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    RtlFreeUnicodeString(&SidString);

    CloseHandle(hToken);

    return bResult;
}


BOOL
WINAPI
GetUserProfileDirectoryA(
    _In_ HANDLE hToken,
    _Out_opt_ LPSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    LPWSTR lpBuffer;
    BOOL bResult;

    if (!lpcchSize || !lpProfileDir)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    lpBuffer = GlobalAlloc(GMEM_FIXED,
                           *lpcchSize * sizeof(WCHAR));
    if (lpBuffer == NULL)
        return FALSE;

    bResult = GetUserProfileDirectoryW(hToken,
                                       lpBuffer,
                                       lpcchSize);
    if (bResult && lpProfileDir)
    {
        bResult = WideCharToMultiByte(CP_ACP,
                                      0,
                                      lpBuffer,
                                      -1,
                                      lpProfileDir,
                                      *lpcchSize,
                                      NULL,
                                      NULL);
    }

    GlobalFree(lpBuffer);

    return bResult;
}


BOOL
WINAPI
GetUserProfileDirectoryW(
    _In_ HANDLE hToken,
    _Out_opt_ LPWSTR lpProfileDir,
    _Inout_ LPDWORD lpcchSize)
{
    UNICODE_STRING SidString;
    WCHAR szKeyName[MAX_PATH];
    WCHAR szRawImagePath[MAX_PATH];
    WCHAR szImagePath[MAX_PATH];
    DWORD dwType, dwLength;
    HKEY hKey;
    LONG Error;

    if (!hToken)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Get the user SID string */
    if (!GetUserSidStringFromToken(hToken, &SidString))
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        return FALSE;
    }

    DPRINT("SidString: '%wZ'\n", &SidString);

    StringCbCopyW(szKeyName, sizeof(szKeyName),
                  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    StringCbCatW(szKeyName, sizeof(szKeyName), SidString.Buffer);

    RtlFreeUnicodeString(&SidString);

    DPRINT("KeyName: '%S'\n", szKeyName);

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          szKeyName,
                          0,
                          KEY_QUERY_VALUE,
                          &hKey);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Error: %lu\n", Error);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    dwLength = sizeof(szRawImagePath);
    Error = RegQueryValueExW(hKey,
                             L"ProfileImagePath",
                             NULL,
                             &dwType,
                             (LPBYTE)szRawImagePath,
                             &dwLength);
    if ((Error != ERROR_SUCCESS) || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
    {
        DPRINT1("Error: %lu\n", Error);
        RegCloseKey(hKey);
        SetLastError((DWORD)Error);
        return FALSE;
    }

    RegCloseKey(hKey);

    DPRINT("RawImagePath: '%S'\n", szRawImagePath);

    /* Expand it */
    if (!ExpandEnvironmentStringsW(szRawImagePath,
                                   szImagePath,
                                   ARRAYSIZE(szImagePath)))
    {
        DPRINT1("Error: %lu\n", GetLastError());
        return FALSE;
    }

    DPRINT("ImagePath: '%S'\n", szImagePath);

    dwLength = wcslen(szImagePath) + 1;
    if (lpProfileDir && (*lpcchSize >= dwLength))
    {
        StringCchCopyW(lpProfileDir, *lpcchSize, szImagePath);
        *lpcchSize = dwLength;
        return TRUE;
    }
    else // if (!lpProfileDir || (*lpcchSize < dwLength))
    {
        *lpcchSize = dwLength;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
}


BOOL
WINAPI
LoadUserProfileA(
    _In_ HANDLE hToken,
    _Inout_ LPPROFILEINFOA lpProfileInfo)
{
    BOOL bResult = FALSE;
    PROFILEINFOW ProfileInfoW = {0};
    int len;

    DPRINT("LoadUserProfileA() called\n");

    /* Check profile info */
    if (!lpProfileInfo || (lpProfileInfo->dwSize != sizeof(PROFILEINFOA)) ||
        (lpProfileInfo->lpUserName == NULL) || (lpProfileInfo->lpUserName[0] == 0))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Convert the structure to UNICODE... */
    ProfileInfoW.dwSize = sizeof(ProfileInfoW);
    ProfileInfoW.dwFlags = lpProfileInfo->dwFlags;

    if (lpProfileInfo->lpUserName)
    {
        len = MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpUserName, -1, NULL, 0);
        ProfileInfoW.lpUserName = HeapAlloc(GetProcessHeap(), 0, len * sizeof(WCHAR));
        if (!ProfileInfoW.lpUserName)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
        MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpUserName, -1, ProfileInfoW.lpUserName, len);
    }

    if (lpProfileInfo->lpProfilePath)
    {
        len = MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpProfilePath, -1, NULL, 0);
        ProfileInfoW.lpProfilePath = HeapAlloc(GetProcessHeap(), 0, len * sizeof(WCHAR));
        if (!ProfileInfoW.lpProfilePath)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
        MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpProfilePath, -1, ProfileInfoW.lpProfilePath, len);
    }

    if (lpProfileInfo->lpDefaultPath)
    {
        len = MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpDefaultPath, -1, NULL, 0);
        ProfileInfoW.lpDefaultPath = HeapAlloc(GetProcessHeap(), 0, len * sizeof(WCHAR));
        if (!ProfileInfoW.lpDefaultPath)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
        MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpDefaultPath, -1, ProfileInfoW.lpDefaultPath, len);
    }

    if (lpProfileInfo->lpServerName)
    {
        len = MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpServerName, -1, NULL, 0);
        ProfileInfoW.lpServerName = HeapAlloc(GetProcessHeap(), 0, len * sizeof(WCHAR));
        if (!ProfileInfoW.lpServerName)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
        MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpServerName, -1, ProfileInfoW.lpServerName, len);
    }

    if ((ProfileInfoW.dwFlags & PI_APPLYPOLICY) != 0 && lpProfileInfo->lpPolicyPath)
    {
        len = MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpPolicyPath, -1, NULL, 0);
        ProfileInfoW.lpPolicyPath = HeapAlloc(GetProcessHeap(), 0, len * sizeof(WCHAR));
        if (!ProfileInfoW.lpPolicyPath)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
        MultiByteToWideChar(CP_ACP, 0, lpProfileInfo->lpPolicyPath, -1, ProfileInfoW.lpPolicyPath, len);
    }

    /* ... and call the UNICODE function */
    bResult = LoadUserProfileW(hToken, &ProfileInfoW);

    /* Save the returned value */
    lpProfileInfo->hProfile = ProfileInfoW.hProfile;

cleanup:
    /* Memory cleanup */
    if (ProfileInfoW.lpUserName)
        HeapFree(GetProcessHeap(), 0, ProfileInfoW.lpUserName);

    if (ProfileInfoW.lpProfilePath)
        HeapFree(GetProcessHeap(), 0, ProfileInfoW.lpProfilePath);

    if (ProfileInfoW.lpDefaultPath)
        HeapFree(GetProcessHeap(), 0, ProfileInfoW.lpDefaultPath);

    if (ProfileInfoW.lpServerName)
        HeapFree(GetProcessHeap(), 0, ProfileInfoW.lpServerName);

    if ((ProfileInfoW.dwFlags & PI_APPLYPOLICY) != 0 && ProfileInfoW.lpPolicyPath)
        HeapFree(GetProcessHeap(), 0, ProfileInfoW.lpPolicyPath);

    return bResult;
}


/*
 * Profiles that were made before the profile directories got the DACLs of Windows have the one of the
 * volume root (Authenticated Users: Modify, so any user can change the profile of another). Fix the ones
 * this logon touches the first time it loads: the profiles directory, the Default and Public profiles
 * and the profile of this user. Nothing is done to a directory whose DACL is already protected.
 */
static VOID
UpgradeProfileSecurity(
    _In_ HANDLE hToken,
    _In_ PCWSTR pszProfilePath,
    _In_ BOOL bUserDirectory)
{
    WCHAR szPath[MAX_PATH], szRaw[MAX_PATH];
    DWORD dwLength, dwType;
    PSID pUserSid;
    HKEY hKey;

    dwLength = ARRAYSIZE(szPath);
    if (GetProfilesDirectoryW(szPath, &dwLength))
        SecureExistingProfileDirectory(szPath, ProfileDirUsers, NULL, FALSE);

    dwLength = ARRAYSIZE(szPath);
    if (GetDefaultUserProfileDirectoryW(szPath, &dwLength))
        SecureExistingProfileDirectory(szPath, ProfileDirUsers, NULL, TRUE);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        dwLength = sizeof(szRaw);
        if (RegQueryValueExW(hKey, L"Public", NULL, &dwType, (LPBYTE)szRaw, &dwLength) == ERROR_SUCCESS &&
            (dwType == REG_SZ || dwType == REG_EXPAND_SZ) &&
            ExpandEnvironmentStringsW(szRaw, szPath, ARRAYSIZE(szPath)))
        {
            SecureExistingProfileDirectory(szPath, ProfileDirPublic, NULL, TRUE);
        }
        RegCloseKey(hKey);
    }

    /* A folder that is not this account's (bUserDirectory FALSE) is left exactly as it is */
    if (!bUserDirectory)
        return;

    pUserSid = GetUserSid(hToken);
    if (pUserSid)
    {
        SecureExistingProfileDirectory(pszProfilePath, ProfileDirUser, pUserSid, TRUE);
        LocalFree(pUserSid);
    }

    /* A profile made before LocalLow was labelled gets its label at its next load */
    SetLowIntegrityProfileFolder(pszProfilePath);
}


BOOL
WINAPI
LoadUserProfileW(
    _In_ HANDLE hToken,
    _Inout_ LPPROFILEINFOW lpProfileInfo)
{
    WCHAR szUserHivePath[MAX_PATH];
    WCHAR szNewDir[MAX_PATH];
    DWORD dwLength;
    PTOKEN_USER UserSid = NULL;
    UNICODE_STRING SidString = { 0, 0, NULL };
    HANDLE hProfileMutex = NULL;
    DWORD dwError = MAXDWORD;
    BOOL bLoaded;
    BOOL bTemporary = FALSE;
    BOOL bForeign = FALSE;
    BOOL bService = FALSE;
    BOOL bUserDirectory = TRUE;
    WCHAR szRawServicePath[MAX_PATH] = L"";
    BOOL ret = FALSE;

    DPRINT("LoadUserProfileW(%p %p)\n", hToken, lpProfileInfo);

    /* Check profile info */
    if (!lpProfileInfo || (lpProfileInfo->dwSize != sizeof(PROFILEINFOW)) ||
        (lpProfileInfo->lpUserName == NULL) || (lpProfileInfo->lpUserName[0] == 0))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    DPRINT("UserName: %S\n", lpProfileInfo->lpUserName);

    /* Get the user SID string */
    ret = GetUserSidStringFromToken(hToken, &SidString);
    if (!ret)
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        goto cleanup;
    }
    ret = FALSE;

    /* Create the profile mutex */
    hProfileMutex = CreateProfileMutex(SidString.Buffer);
    if (hProfileMutex == NULL)
    {
        DPRINT1("Failed to create the profile mutex\n");
        goto cleanup;
    }

    /* Wait for the profile mutex */
    WaitForSingleObject(hProfileMutex, INFINITE);

    /* Don't load a profile twice */
    if (CheckForLoadedProfile(hToken))
    {
        DPRINT1("Profile %S already loaded\n", SidString.Buffer);
    }
    else
    {
        DPRINT1("Loading profile %S\n", SidString.Buffer);

        /*
         * NOTE: lpProfilePath specifies the path to a *roaming* user profile,
         * for example on a domain server, if any. It is then used to create
         * a local image (copy) of the profile on the local computer.
         *
         * FIXME: We currently don't implement this in ReactOS; instead, we use
         * it directly as *the* user's profile path, without doing any copy...
         */
        if (lpProfileInfo->lpProfilePath)
        {
            /* Use the caller's specified roaming user profile path */
            StringCbCopyW(szUserHivePath, sizeof(szUserHivePath), lpProfileInfo->lpProfilePath);
        }
        else
        {
            /* Build a default user profile path: the folder of a service account is below ServiceProfiles */
            PSID pTokenSid = GetUserSid(hToken);
            PCWSTR pszServiceName = pTokenSid ? GetServiceProfileName(pTokenSid) : NULL;

            if (pTokenSid)
                LocalFree(pTokenSid);

            bService = (pszServiceName != NULL);

            if (pszServiceName)
            {
                if (!GetServiceProfilePath(pszServiceName,
                                           szRawServicePath, ARRAYSIZE(szRawServicePath),
                                           szUserHivePath, ARRAYSIZE(szUserHivePath)))
                {
                    DPRINT1("GetServiceProfilePath() failed (Error %ld)\n", GetLastError());
                    goto cleanup;
                }
            }
            else
            {
                dwLength = _countof(szUserHivePath);
                if (!GetProfilesDirectoryW(szUserHivePath, &dwLength))
                {
                    DPRINT1("GetProfilesDirectoryW() failed (Error %ld)\n", GetLastError());
                    goto cleanup;
                }
                StringCbCatW(szUserHivePath, sizeof(szUserHivePath), L"\\");
                StringCbCatW(szUserHivePath, sizeof(szUserHivePath), lpProfileInfo->lpUserName);
            }

            if (ProfileListEntryExists(SidString.Buffer))
            {
                /* The entry names the folder: not "Users\NAME" when the account has its profile in another one */
                WCHAR szRaw[MAX_PATH], szEntryPath[MAX_PATH];

                if (!IsTemporaryProfileEntry(SidString.Buffer) &&
                    ReadProfileImagePath(SidString.Buffer, szRaw, ARRAYSIZE(szRaw)) &&
                    ExpandEnvironmentStringsW(szRaw, szEntryPath, ARRAYSIZE(szEntryPath)) &&
                    szEntryPath[0] != UNICODE_NULL)
                {
                    StringCbCopyW(szUserHivePath, sizeof(szUserHivePath), szEntryPath);
                }
                else
                {
                    /* A temporary profile or an entry without a usable path: nothing says that the folder of the
                       plain name is this account's, so it is not given the DACL of this account below */
                    bUserDirectory = FALSE;
                }
            }
            else if (!bService && ProfilePathExists(szUserHivePath))
            {
                /*
                 * No entry, but something is in the way of the account's folder. If the folder or a hive in it was
                 * not made by the account, SYSTEM or an administrator it is another account's (or somebody's plant):
                 * it is left exactly as it is, not even given the DACL of this account below, and the account gets
                 * a folder of its own. (The folder of a service account has a fixed place below ServiceProfiles and
                 * keeps the rules it had: it is checked by the repair below and refused, not moved.)
                 */
                PSID pAccount = GetUserSid(hToken);
                WCHAR szHiveFile[MAX_PATH];

                bForeign = !pAccount || !ProfileObjectIsTrusted(szUserHivePath, pAccount, TRUE, FALSE);
                if (!bForeign &&
                    SUCCEEDED(StringCchPrintfW(szHiveFile, ARRAYSIZE(szHiveFile), L"%s\\ntuser.dat", szUserHivePath)) &&
                    !HiveFileMissing(szHiveFile) &&
                    !ProfileObjectIsTrusted(szHiveFile, pAccount, FALSE, FALSE))
                {
                    bForeign = TRUE;
                }
                if (pAccount)
                    LocalFree(pAccount);
            }

            UpgradeProfileSecurity(hToken, szUserHivePath, bUserDirectory && !bForeign);
        }

        /* The profile directory exists with its hive but the profile list lost the entry (power loss
           after the first logon): write the entry again, the profile itself is kept as it is */
        if (!lpProfileInfo->lpProfilePath && !bForeign)
        {
            WCHAR szHive[MAX_PATH];

            if (SUCCEEDED(StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szUserHivePath)) &&
                !HiveFileMissing(szHive) &&
                !ProfileListEntryExists(SidString.Buffer))
            {
                PSID pAccount = GetUserSid(hToken);

                DPRINT1("Profile list entry of %S is missing, hive exists\n", SidString.Buffer);

                /*
                 * Without an entry nothing says that this folder is this account's. Whoever could create it before the
                 * first logon can name the account in its DACL and put a hive there: it is taken (and its hive loaded)
                 * only when the folder and the hive belong to the account, SYSTEM or the Administrators and are no
                 * reparse points. Anything else is left alone: the account gets a folder of its own below.
                 */
                if (!pAccount || !ProfileFilesAreTrusted(szUserHivePath, pAccount))
                {
                    DPRINT1("%S is not a profile folder this account may take over\n", szUserHivePath);
                    if (bService)
                    {
                        /* No other folder to go to: the logon ends here, with the hive not loaded */
                        if (pAccount)
                            LocalFree(pAccount);
                        dwError = ERROR_ACCESS_DENIED;
                        goto cleanup;
                    }
                    bForeign = TRUE;
                }
                else
                {
                    RestoreProfileListEntry(hToken, SidString.Buffer, szUserHivePath, bService ? szRawServicePath : NULL);
                }
                if (pAccount)
                    LocalFree(pAccount);
            }
        }

        /* The folder of the plain name is taken: the account's own profile is made in another (this is the same
           code path as for a first logon: its folder, hive, DACL and profile list entry). The folder in the way
           is not read, written or loaded. */
        if (bForeign)
        {
            PSID pAccount = GetUserSid(hToken);

            if (!pAccount)
            {
                dwError = GetLastError();
                goto cleanup;
            }
            ret = CreateUserProfileExW(pAccount, lpProfileInfo->lpUserName, NULL, szNewDir, ARRAYSIZE(szNewDir), FALSE);
            dwError = GetLastError();
            LocalFree(pAccount);
            if (!ret)
            {
                DPRINT1("CreateUserProfileExW() failed (Error %lu)\n", dwError);
                if (dwError == ERROR_SUCCESS)
                    dwError = ERROR_INTERNAL_ERROR;
                goto cleanup;
            }
            ret = FALSE;
            StringCbCopyW(szUserHivePath, sizeof(szUserHivePath), szNewDir);
        }

        /* Create user hive name */
        StringCbCatW(szUserHivePath, sizeof(szUserHivePath), L"\\ntuser.dat");
        DPRINT("szUserHivePath: %S\n", szUserHivePath);

        /* The profile list names this account's profile but its hive file (or its directory) is gone:
           a temporary profile, the old directory stays as it is */
        if (!lpProfileInfo->lpProfilePath &&
            HiveFileMissing(szUserHivePath) &&
            (ProfileListEntryExists(SidString.Buffer) || ProfileBackupEntryExists(SidString.Buffer)))
        {
            DPRINT1("The hive %S is missing but the profile is listed: temporary profile\n", szUserHivePath);
            dwError = StartTemporaryProfile(hToken, SidString.Buffer, szUserHivePath, ARRAYSIZE(szUserHivePath));
            if (dwError != ERROR_SUCCESS)
            {
                DPRINT1("StartTemporaryProfile() failed (Error %lu)\n", dwError);
                goto cleanup;
            }
            bTemporary = TRUE;
        }

        /* Create user profile directory if needed */
        if (GetFileAttributesW(szUserHivePath) == INVALID_FILE_ATTRIBUTES)
        {
            /* Get user sid */
            if (GetTokenInformation(hToken, TokenUser, NULL, 0, &dwLength) ||
                GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            {
                DPRINT1("GetTokenInformation() failed\n");
                goto cleanup;
            }

            UserSid = (PTOKEN_USER)HeapAlloc(GetProcessHeap(), 0, dwLength);
            if (!UserSid)
            {
                dwError = ERROR_NOT_ENOUGH_MEMORY;
                DPRINT1("HeapAlloc() failed\n");
                goto cleanup;
            }

            if (!GetTokenInformation(hToken, TokenUser, UserSid, dwLength, &dwLength))
            {
                DPRINT1("GetTokenInformation() failed\n");
                goto cleanup;
            }

            /* Create profile; its folder is not the plain name when that is taken */
            ret = CreateUserProfileExW(UserSid->User.Sid, lpProfileInfo->lpUserName, NULL,
                                       szNewDir, ARRAYSIZE(szNewDir), FALSE);
            if (!ret)
            {
                DPRINT1("CreateUserProfileExW() failed\n");
                goto cleanup;
            }
            ret = FALSE;
            StringCbCatW(szNewDir, sizeof(szNewDir), L"\\ntuser.dat");
            StringCbCopyW(szUserHivePath, sizeof(szUserHivePath), szNewDir);
        }

        /* Acquire restore privilege */
        if (!AcquireRemoveRestorePrivilege(TRUE))
        {
            DPRINT1("AcquireRemoveRestorePrivilege() failed (Error %ld)\n", GetLastError());
            goto cleanup;
        }

        /* Load the user registry hive */
        dwError = RegLoadKeyW(HKEY_USERS,
                              SidString.Buffer,
                              szUserHivePath);
        AcquireRemoveRestorePrivilege(FALSE);

        bLoaded = (dwError == ERROR_SUCCESS);

        /* A hive that cannot be loaded (damaged file): a temporary profile, the old files stay as they are */
        if (dwError != ERROR_SUCCESS && dwError != ERROR_SHARING_VIOLATION && !bTemporary &&
            !lpProfileInfo->lpProfilePath && ProfileListEntryExists(SidString.Buffer))
        {
            DPRINT1("RegLoadKeyW(%S) failed (Error %lu): temporary profile\n", szUserHivePath, dwError);
            if (StartTemporaryProfile(hToken, SidString.Buffer, szUserHivePath,
                                      ARRAYSIZE(szUserHivePath)) == ERROR_SUCCESS)
            {
                bTemporary = TRUE;
                if (AcquireRemoveRestorePrivilege(TRUE))
                {
                    dwError = RegLoadKeyW(HKEY_USERS, SidString.Buffer, szUserHivePath);
                    AcquireRemoveRestorePrivilege(FALSE);
                    bLoaded = (dwError == ERROR_SUCCESS);
                }
            }
        }

        /* HACK: Do not fail if the profile has already been loaded! */
        if (dwError == ERROR_SHARING_VIOLATION)
            dwError = ERROR_SUCCESS;

        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("RegLoadKeyW() failed (Error %ld)\n", dwError);
            goto cleanup;
        }

        StampUserHiveRootSecurity(SidString.Buffer);

        /* The hive has been loaded just now, so nobody holds it, whatever the count in the
           registry says: it survives a restart, and a count left behind by a session that
           was not logged off (power loss, a killed machine) would keep the hive loaded at
           every logoff of this boot. Only a load that succeeded is reset: with a sharing
           violation (see above) the hive may be in use. */
        if (bLoaded)
            ResetRefCount(SidString.Buffer);

        SetProfileData(SidString.Buffer,
                       lpProfileInfo->dwFlags,
                       hToken);
    }

    /* Open future HKEY_CURRENT_USER */
    dwError = RegOpenKeyExW(HKEY_USERS,
                            SidString.Buffer,
                            0,
                            MAXIMUM_ALLOWED,
                            (PHKEY)&lpProfileInfo->hProfile);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("RegOpenKeyExW() failed (Error %ld)\n", dwError);
        goto cleanup;
    }

    dwError = IncrementRefCount(SidString.Buffer, NULL);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("IncrementRefCount() failed (Error %ld)\n", dwError);
        goto cleanup;
    }

    if (bTemporary)
        MarkTemporaryProfile(SidString.Buffer, lpProfileInfo);

    ret = TRUE;

cleanup:
    if (dwError == MAXDWORD)
        dwError = GetLastError();

    if (UserSid != NULL)
        HeapFree(GetProcessHeap(), 0, UserSid);

    if (hProfileMutex != NULL)
    {
        ReleaseMutex(hProfileMutex);
        CloseHandle(hProfileMutex);
    }

    RtlFreeUnicodeString(&SidString);

    /* Report any error occurred */
    if (!ret)
    {
        // TODO: Use a localized *.mc resource message* error.
        ReportError(lpProfileInfo->dwFlags,
                    BRAND_PRODUCT_NAME_W L" could not load the locally stored user profile. "
                    L"Possible causes of this error include insufficient security rights or a corrupt local profile.\n"
                    L"\nError: %lu\n",
                    dwError);
    }

    DPRINT("LoadUserProfileW() done\n");
    SetLastError(dwError);
    return ret;
}


BOOL
WINAPI
UnloadUserProfile(
    _In_ HANDLE hToken,
    _In_ HANDLE hProfile)
{
    UNICODE_STRING SidString = {0, 0, NULL};
    HANDLE hProfileMutex = NULL;
    HKEY hProfilesKey = NULL, hProfileKey = NULL;
    DWORD dwRefCount = 0, dwLength, dwType, dwState = 0, dwTry;
    DWORD dwError;
    BOOL bRet = FALSE;

    DPRINT("UnloadUserProfile() called\n");

    if (hProfile == NULL)
    {
        DPRINT1("Invalid profile handle\n");
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Get the user SID string */
    if (!GetUserSidStringFromToken(hToken, &SidString))
    {
        DPRINT1("GetUserSidStringFromToken() failed\n");
        return FALSE;
    }

    DPRINT("SidString: '%wZ'\n", &SidString);

    /* Create the profile mutex */
    hProfileMutex = CreateProfileMutex(SidString.Buffer);
    if (hProfileMutex == NULL)
    {
        DPRINT1("Failed to create the profile mutex\n");
        goto cleanup;
    }

    /* Wait for the profile mutex */
    WaitForSingleObject(hProfileMutex, INFINITE);

    /* Close the profile handle */
    RegFlushKey(hProfile);
    RegCloseKey(hProfile);

    dwError = DecrementRefCount(SidString.Buffer, &dwRefCount);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("DecrementRefCount() failed (Error %lu)\n", dwError);
        SetLastError(dwError);
        goto cleanup;
    }

    if (dwRefCount == 0)
    {
        DPRINT("RefCount is 0: Unload the Hive!\n");

        /* Acquire restore privilege */
        if (!AcquireRemoveRestorePrivilege(TRUE))
        {
            DPRINT1("AcquireRemoveRestorePrivilege() failed (Error %lu)\n", GetLastError());
            goto cleanup;
        }

        /* HACK */
        {
            HKEY hUserKey;

            dwError = RegOpenKeyExW(HKEY_USERS,
                                    SidString.Buffer,
                                    0,
                                    KEY_WRITE,
                                    &hUserKey);
            if (dwError == ERROR_SUCCESS)
            {
                RegDeleteKeyW(hUserKey,
                              L"Volatile Environment");

                RegCloseKey(hUserKey);
            }
        }
        /* End of HACK */

        /*
         * Unload the hive. Right after the last program of the user has ended a key of the hive can still be
         * open for a moment: the unload is refused with access denied then. Try again for up to five seconds;
         * any other error, or a key that stays open, ends it as before.
         */
        for (dwTry = 0; ; dwTry++)
        {
            dwError = RegUnLoadKeyW(HKEY_USERS,
                                    SidString.Buffer);
            if (dwError != ERROR_ACCESS_DENIED || dwTry >= 50)
                break;
            Sleep(100);
        }

        /* Remove restore privilege */
        AcquireRemoveRestorePrivilege(FALSE);

        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("RegUnLoadKeyW() failed (Error %lu)\n", dwError);
            SetLastError(dwError);
            goto cleanup;
        }

        dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                                0,
                                KEY_QUERY_VALUE,
                                &hProfilesKey);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("RegOpenKeyExW() failed (Error %lu)\n", dwError);
            SetLastError(dwError);
            goto cleanup;
        }

        dwError = RegOpenKeyExW(hProfilesKey,
                                SidString.Buffer,
                                0,
                                KEY_QUERY_VALUE,
                                &hProfileKey);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("RegOpenKeyExW() failed (Error %lu)\n", dwError);
            SetLastError(dwError);
            goto cleanup;
        }

        /* Get the State value */
        dwLength = sizeof(dwState);
        dwError = RegQueryValueExW(hProfileKey,
                                   L"State",
                                   NULL,
                                   &dwType,
                                   (PBYTE)&dwState,
                                   &dwLength);
        if (dwError != ERROR_SUCCESS)
        {
            DPRINT1("RegQueryValueExW() failed (Error %lu)\n", dwError);
            SetLastError(dwError);
            goto cleanup;
        }

        /* Delete a guest profile, and a temporary one (its entry and its "TEMP" directory; the ".bak" entry stays) */
        if ((dwState & 0x80) || // PROFILE_GUEST_USER
            (dwState == PROFILE_STATE_TEMP_PROFILE && IsTemporaryProfileEntry(SidString.Buffer)))
        {
            if (!DeleteProfileW(SidString.Buffer, NULL, NULL))
            {
                DPRINT1("DeleteProfile(%S, NULL, NULL) failed (Error %lu)\n",
                        SidString.Buffer, GetLastError());
                goto cleanup;
            }
        }
    }

    bRet = TRUE;

cleanup:
    if (hProfileKey != NULL)
        RegCloseKey(hProfileKey);

    if (hProfilesKey != NULL)
        RegCloseKey(hProfilesKey);

    if (hProfileMutex != NULL)
    {
        ReleaseMutex(hProfileMutex);
        CloseHandle(hProfileMutex);
    }

    RtlFreeUnicodeString(&SidString);

    DPRINT("UnloadUserProfile() done\n");

    return bRet;
}

/* EOF */
