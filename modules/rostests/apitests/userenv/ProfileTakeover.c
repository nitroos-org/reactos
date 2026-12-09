/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A profile folder that is already there at a logon whose profile list entry is missing:
 *              taken over only when it is the account's, SYSTEM's or an administrator's; otherwise the account
 *              gets a folder of its own and the folder in the way is left alone. A zero-byte hive is an empty one.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <winioctl.h>
#include <aclapi.h>
#include <sddl.h>
#include <lm.h>
#include <userenv.h>
#include <strsafe.h>
#include <tlhelp32.h>

#define TEST_PASSWORD L"Nt3st-Pass-9!"
#define LIST_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList"

#undef SE_RESTORE_NAME
#define SE_RESTORE_NAME L"SeRestorePrivilege"
#undef SE_BACKUP_NAME
#define SE_BACKUP_NAME L"SeBackupPrivilege"

typedef struct _TAKEUSER
{
    WCHAR szName[32];
    HANDLE hToken;
    PSID pSid;
    PWSTR pszSid;
    BOOL bAdded;
} TAKEUSER;

static BOOL
EnablePriv(PCWSTR pszName)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES Tp;
    BOOL bOk = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;
    Tp.PrivilegeCount = 1;
    Tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, pszName, &Tp.Privileges[0].Luid))
        bOk = AdjustTokenPrivileges(hToken, FALSE, &Tp, 0, NULL, NULL);
    CloseHandle(hToken);
    return bOk;
}

static BOOL
SetupTakeUser(TAKEUSER *pUser, PCWSTR pszName)
{
    USER_INFO_1 Info;
    DWORD dwParm, cb = 0;
    PTOKEN_USER pTu;

    ZeroMemory(pUser, sizeof(*pUser));
    StringCchCopyW(pUser->szName, ARRAYSIZE(pUser->szName), pszName);
    NetUserDel(NULL, pszName);
    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (PWSTR)pszName;
    Info.usri1_password = (PWSTR)TEST_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    if (NetUserAdd(NULL, 1, (PBYTE)&Info, &dwParm) != NERR_Success)
        return FALSE;
    pUser->bAdded = TRUE;
    if (!LogonUserW((PWSTR)pszName, (PWSTR)L".", (PWSTR)TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE,
                    LOGON32_PROVIDER_DEFAULT, &pUser->hToken))
        return FALSE;
    GetTokenInformation(pUser->hToken, TokenUser, NULL, 0, &cb);
    pTu = LocalAlloc(LMEM_FIXED, cb);
    if (!pTu || !GetTokenInformation(pUser->hToken, TokenUser, pTu, cb, &cb))
        return FALSE;
    cb = GetLengthSid(pTu->User.Sid);
    pUser->pSid = LocalAlloc(LMEM_FIXED, cb);
    CopySid(cb, pUser->pSid, pTu->User.Sid);
    LocalFree(pTu);
    return ConvertSidToStringSidW(pUser->pSid, &pUser->pszSid);
}

static void
CleanupTakeUser(TAKEUSER *pUser)
{
    if (pUser->pszSid)
    {
        DeleteProfileW(pUser->pszSid, NULL, NULL);
        LocalFree(pUser->pszSid);
    }
    if (pUser->hToken)
        CloseHandle(pUser->hToken);
    if (pUser->pSid)
        LocalFree(pUser->pSid);
    if (pUser->bAdded)
        NetUserDel(NULL, pUser->szName);
}

static BOOL
EntryExists(PCWSTR pszSid)
{
    WCHAR szKey[MAX_PATH];
    HKEY hKey;

    StringCchPrintfW(szKey, ARRAYSIZE(szKey), LIST_KEY L"\\%s", pszSid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static BOOL
HiveLoaded(PCWSTR pszSid)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_USERS, pszSid, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static void
UnloadIfLoaded(PCWSTR pszSid)
{
    if (HiveLoaded(pszSid))
    {
        trace("the hive of %ls is still loaded after the logon failed: unloading it\n", pszSid);
        RegUnLoadKeyW(HKEY_USERS, pszSid);
    }
}

static void
DropEntry(PCWSTR pszSid)
{
    HKEY hList;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, LIST_KEY, 0, KEY_ALL_ACCESS, &hList) == ERROR_SUCCESS)
    {
        RegDeleteKeyW(hList, pszSid);
        RegCloseKey(hList);
    }
}

/* Owner and a protected DACL: SYSTEM, Administrators and pUserSid (and pExtra) full */
static BOOL
SetOwnerAndDacl(PCWSTR pszPath, PSID pOwner, PSID pUserSid, BOOL bDirectory)
{
    BYTE SystemSid[SECURITY_MAX_SID_SIZE], AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD cb;
    EXPLICIT_ACCESSW Ea[3];
    PACL pAcl = NULL;
    DWORD dwError;
    BYTE Flags = bDirectory ? (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) : NO_INHERITANCE;
    UINT i;

    cb = sizeof(SystemSid);
    CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &cb);
    cb = sizeof(AdminSid);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);

    ZeroMemory(Ea, sizeof(Ea));
    for (i = 0; i < 3; i++)
    {
        Ea[i].grfAccessPermissions = FILE_ALL_ACCESS;
        Ea[i].grfAccessMode = GRANT_ACCESS;
        Ea[i].grfInheritance = Flags;
        Ea[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    }
    Ea[0].Trustee.ptstrName = (PWSTR)SystemSid;
    Ea[1].Trustee.ptstrName = (PWSTR)AdminSid;
    Ea[2].Trustee.ptstrName = (PWSTR)pUserSid;
    if (SetEntriesInAclW(3, Ea, NULL, &pAcl) != ERROR_SUCCESS)
        return FALSE;

    dwError = SetNamedSecurityInfoW((PWSTR)pszPath, SE_FILE_OBJECT,
                                    OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                    PROTECTED_DACL_SECURITY_INFORMATION,
                                    pOwner, NULL, pAcl, NULL);
    LocalFree(pAcl);
    if (dwError != ERROR_SUCCESS)
        trace("SetNamedSecurityInfo(%ls) failed: %lu\n", pszPath, dwError);
    return dwError == ERROR_SUCCESS;
}

static void
ProfilePathOf(PCWSTR pszName, PWSTR pszPath, DWORD cch)
{
    WCHAR szProfiles[MAX_PATH];
    DWORD cchP = ARRAYSIZE(szProfiles);

    GetProfilesDirectoryW(szProfiles, &cchP);
    StringCchPrintfW(pszPath, cch, L"%s\\%s", szProfiles, pszName);
}

/* A hive of any content that loads: the one of the Default profile */
static BOOL
CopyDefaultHive(PCWSTR pszDirectory)
{
    WCHAR szSrc[MAX_PATH], szDst[MAX_PATH];
    DWORD cch = ARRAYSIZE(szSrc);

    if (!GetDefaultUserProfileDirectoryW(szSrc, &cch))
        return FALSE;
    StringCchCatW(szSrc, ARRAYSIZE(szSrc), L"\\NTUSER.DAT");
    StringCchPrintfW(szDst, ARRAYSIZE(szDst), L"%s\\ntuser.dat", pszDirectory);
    return CopyFileW(szSrc, szDst, FALSE);
}

static void
RemoveTree(PCWSTR pszDirectory)
{
    WCHAR szPattern[MAX_PATH], szItem[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;
    DWORD dwAttr = GetFileAttributesW(pszDirectory);

    if (dwAttr == INVALID_FILE_ATTRIBUTES)
        return;
    if (!(dwAttr & FILE_ATTRIBUTE_DIRECTORY))
    {
        SetFileAttributesW(pszDirectory, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(pszDirectory);
        return;
    }
    if (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT)
    {
        RemoveDirectoryW(pszDirectory);     /* the link itself, never what it points to */
        return;
    }
    StringCchPrintfW(szPattern, ARRAYSIZE(szPattern), L"%s\\*", pszDirectory);
    hFind = FindFirstFileW(szPattern, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Find.cFileName, L".") || !wcscmp(Find.cFileName, L".."))
                continue;
            StringCchPrintfW(szItem, ARRAYSIZE(szItem), L"%s\\%s", pszDirectory, Find.cFileName);
            RemoveTree(szItem);
        } while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }
    RemoveDirectoryW(pszDirectory);
}


/*
 * What a user who can create things where the profile will be does: the PLANTER (impersonated) makes a folder and puts a hive in it, so both
 * are owned by the planter, and as their owner sets a DACL that names the victim (and gives SYSTEM, Administrators and the planter full
 * control). Where the planter can create them is the volume root (Authenticated Users create folders there); the profiles directory of this
 * tree does not let a standard user create anything (see above). The folder is then renamed to its place (a rename keeps owner and DACL).
 */
static BOOL
PlanterMakesStage(TAKEUSER *pPlanter, PSID pVictimSid, PCWSTR pszStage, BOOL bWithHive)
{
    BYTE SystemSid[SECURITY_MAX_SID_SIZE], AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD cb;
    EXPLICIT_ACCESSW Ea[4];
    PACL pAcl = NULL;
    WCHAR szHive[MAX_PATH];
    BOOL bOk = FALSE;
    UINT i;

    cb = sizeof(SystemSid); CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &cb);
    cb = sizeof(AdminSid); CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
    ZeroMemory(Ea, sizeof(Ea));
    for (i = 0; i < 4; i++)
    {
        Ea[i].grfAccessPermissions = FILE_ALL_ACCESS;
        Ea[i].grfAccessMode = GRANT_ACCESS;
        Ea[i].grfInheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
        Ea[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    }
    Ea[0].Trustee.ptstrName = (PWSTR)SystemSid;
    Ea[1].Trustee.ptstrName = (PWSTR)AdminSid;
    Ea[2].Trustee.ptstrName = (PWSTR)pVictimSid;
    Ea[3].Trustee.ptstrName = (PWSTR)pPlanter->pSid;
    if (SetEntriesInAclW(4, Ea, NULL, &pAcl) != ERROR_SUCCESS)
        return FALSE;

    if (!ImpersonateLoggedOnUser(pPlanter->hToken))
    {
        LocalFree(pAcl);
        return FALSE;
    }
    if (CreateDirectoryW(pszStage, NULL))
    {
        bOk = TRUE;
        if (bWithHive)
        {
            StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", pszStage);
            bOk = CopyDefaultHive(pszStage) &&
                  SetNamedSecurityInfoW(szHive, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                        NULL, NULL, pAcl, NULL) == ERROR_SUCCESS;
        }
        bOk = bOk && SetNamedSecurityInfoW((PWSTR)pszStage, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                           NULL, NULL, pAcl, NULL) == ERROR_SUCCESS;
    }
    RevertToSelf();
    LocalFree(pAcl);
    if (!bOk)
        trace("the planter cannot make %ls: %lu\n", pszStage, GetLastError());
    return bOk;
}

typedef struct _MOUNTBUF
{
    DWORD ReparseTag;
    WORD ReparseDataLength;
    WORD Reserved;
    WORD SubstituteNameOffset;
    WORD SubstituteNameLength;
    WORD PrintNameOffset;
    WORD PrintNameLength;
    WCHAR PathBuffer[MAX_PATH * 2];
} MOUNTBUF;

static BOOL
MakeJunction(PCWSTR pszLink, PCWSTR pszTarget)
{
    MOUNTBUF Buf;
    WCHAR szSub[MAX_PATH];
    HANDLE hLink;
    DWORD cbPath, cbRet, cbTotal;
    BOOL bOk;

    if (!CreateDirectoryW(pszLink, NULL))
        return FALSE;
    hLink = CreateFileW(pszLink, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hLink == INVALID_HANDLE_VALUE)
        return FALSE;

    StringCchPrintfW(szSub, ARRAYSIZE(szSub), L"\\??\\%s", pszTarget);
    cbPath = (DWORD)wcslen(szSub) * sizeof(WCHAR);
    ZeroMemory(&Buf, sizeof(Buf));
    Buf.ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    Buf.SubstituteNameOffset = 0;
    Buf.SubstituteNameLength = (WORD)cbPath;
    Buf.PrintNameOffset = (WORD)(cbPath + sizeof(WCHAR));
    Buf.PrintNameLength = 0;
    memcpy(Buf.PathBuffer, szSub, cbPath);
    Buf.ReparseDataLength = (WORD)(8 + cbPath + sizeof(WCHAR) * 2);
    cbTotal = Buf.ReparseDataLength + 8;
    bOk = DeviceIoControl(hLink, FSCTL_SET_REPARSE_POINT, &Buf, cbTotal, NULL, 0, &cbRet, NULL);
    CloseHandle(hLink);
    if (!bOk)
    {
        RemoveDirectoryW(pszLink);
        return FALSE;
    }
    return TRUE;
}

/* LoadUserProfileW of the token, the profile unloaded again when it loaded. *pbMarker: the loaded hive holds the key "PtkMarker" */
static BOOL
LogonOnceEx(TAKEUSER *pUser, DWORD *pdwError, BOOL *pbMarker)
{
    PROFILEINFOW Profile;
    BOOL bLoaded;
    HKEY hKey;

    ZeroMemory(&Profile, sizeof(Profile));
    Profile.dwSize = sizeof(Profile);
    Profile.dwFlags = PI_NOUI;
    Profile.lpUserName = pUser->szName;
    bLoaded = LoadUserProfileW(pUser->hToken, &Profile);
    *pdwError = GetLastError();
    if (pbMarker)
        *pbMarker = FALSE;
    if (bLoaded)
    {
        if (pbMarker && RegOpenKeyExW(Profile.hProfile, L"PtkMarker", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
        {
            *pbMarker = TRUE;
            RegCloseKey(hKey);
        }
        UnloadUserProfile(pUser->hToken, Profile.hProfile);
    }
    return bLoaded;
}

static BOOL
LogonOnce(TAKEUSER *pUser, DWORD *pdwError)
{
    return LogonOnceEx(pUser, pdwError, NULL);
}

/*
 * A service logon of LocalService (or NetworkService) is refused to an administrator (it takes SeTcbPrivilege), so
 * the logon is made while the thread impersonates the token of lsass. Returns NULL when that is not possible.
 */
static HANDLE
GetServiceToken(PCWSTR pszAccount)
{
    PROCESSENTRY32W Pe;
    HANDLE hSnap, hProcess, hLsass = NULL, hImp = NULL, hService = NULL;
    DWORD dwPid = 0;

    EnablePriv(L"SeDebugPrivilege");
    hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE)
        return NULL;
    Pe.dwSize = sizeof(Pe);
    if (Process32FirstW(hSnap, &Pe))
    {
        do
        {
            if (!_wcsicmp(Pe.szExeFile, L"lsass.exe"))
            {
                dwPid = Pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(hSnap, &Pe));
    }
    CloseHandle(hSnap);
    if (!dwPid)
        return NULL;

    hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, dwPid);
    if (!hProcess)
        return NULL;
    if (OpenProcessToken(hProcess, TOKEN_DUPLICATE | TOKEN_QUERY, &hLsass))
    {
        if (DuplicateTokenEx(hLsass, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, SecurityImpersonation,
                             TokenImpersonation, &hImp))
        {
            if (SetThreadToken(NULL, hImp))
            {
                if (!LogonUserW((PWSTR)pszAccount, L"NT AUTHORITY", L"", LOGON32_LOGON_SERVICE,
                                LOGON32_PROVIDER_DEFAULT, &hService))
                    hService = NULL;
                RevertToSelf();
            }
            CloseHandle(hImp);
        }
        CloseHandle(hLsass);
    }
    CloseHandle(hProcess);
    return hService;
}

/* Put the key "PtkMarker" into a hive file, so that a logon that loaded this very hive can be told */
static BOOL
AddMarker(PCWSTR pszHive)
{
    HKEY hRoot, hKey;
    BOOL bOk = FALSE;

    EnablePriv(SE_RESTORE_NAME);    /* LoadUserProfile switches it off again after each logon */
    if (RegLoadKeyW(HKEY_LOCAL_MACHINE, L"ptkmark", pszHive) != ERROR_SUCCESS)
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"ptkmark", 0, KEY_CREATE_SUB_KEY, &hRoot) == ERROR_SUCCESS)
    {
        if (RegCreateKeyExW(hRoot, L"PtkMarker", 0, NULL, 0, KEY_READ, NULL, &hKey, NULL) == ERROR_SUCCESS)
        {
            RegCloseKey(hKey);
            bOk = TRUE;
        }
        RegCloseKey(hRoot);
    }
    EnablePriv(SE_RESTORE_NAME);
    RegUnLoadKeyW(HKEY_LOCAL_MACHINE, L"ptkmark");
    return bOk;
}

/* What a folder in the way looked like before the logon, to see that the logon did not touch it */
typedef struct _FOREIGN
{
    ULONGLONG Hash;
    ULONGLONG Size;
    DWORD Files;
    WCHAR szDirSd[600];
    WCHAR szHiveSd[600];
} FOREIGN;

static void
SdString(PCWSTR pszPath, PWSTR pszOut, DWORD cch)
{
    PSECURITY_DESCRIPTOR pSd = NULL;
    PWSTR pszSdl = NULL;

    pszOut[0] = 0;
    if (GetNamedSecurityInfoW((PWSTR)pszPath, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL, &pSd) == ERROR_SUCCESS)
    {
        if (ConvertSecurityDescriptorToStringSecurityDescriptorW(pSd, SDDL_REVISION_1,
                                                                 OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                                                 &pszSdl, NULL))
        {
            StringCchCopyW(pszOut, cch, pszSdl);
            LocalFree(pszSdl);
        }
        LocalFree(pSd);
    }
}

static BOOL
Snapshot(PCWSTR pszDir, FOREIGN *pF)
{
    WCHAR szHive[MAX_PATH], szPattern[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE hFind, hFile;
    BYTE Buf[4096];
    DWORD cb;

    ZeroMemory(pF, sizeof(*pF));
    pF->Hash = 14695981039346656037ULL;
    StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", pszDir);
    hFile = CreateFileW(szHive, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    while (ReadFile(hFile, Buf, sizeof(Buf), &cb, NULL) && cb)
    {
        DWORD i;
        for (i = 0; i < cb; i++)
            pF->Hash = (pF->Hash ^ Buf[i]) * 1099511628211ULL;
        pF->Size += cb;
    }
    CloseHandle(hFile);
    StringCchPrintfW(szPattern, ARRAYSIZE(szPattern), L"%s\\*", pszDir);
    hFind = FindFirstFileW(szPattern, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do { pF->Files++; } while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }
    SdString(pszDir, pF->szDirSd, ARRAYSIZE(pF->szDirSd));
    SdString(szHive, pF->szHiveSd, ARRAYSIZE(pF->szHiveSd));
    return TRUE;
}

/* The name of the second folder as it is chosen now: NAME.COMPUTERNAME (VERIFY ON ORACLE: provisional, see userenv) */
static BOOL
EntryPath(PCWSTR pszSid, PWSTR pszPath, DWORD cch)
{
    WCHAR szKey[MAX_PATH], szRaw[MAX_PATH];
    HKEY hKey;
    DWORD cb = sizeof(szRaw), dwType;
    BOOL bOk = FALSE;

    StringCchPrintfW(szKey, ARRAYSIZE(szKey), LIST_KEY L"\\%s", pszSid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(hKey, L"ProfileImagePath", NULL, &dwType, (PBYTE)szRaw, &cb) == ERROR_SUCCESS)
        bOk = ExpandEnvironmentStringsW(szRaw, pszPath, cch) != 0;
    RegCloseKey(hKey);
    return bOk;
}

/*
 * The logon of the victim with a folder of someone else in the way of Users\NAME: it works, in a folder of its own
 * (a new entry points at it, another name, with its hive), and the folder in the way is as it was (hive bytes, files,
 * owner and DACL) and its hive was never the one that got loaded (the marker key). A second logon uses the same folder.
 */
static void
CheckSecondFolder(TAKEUSER *pVictim, PCWSTR pszForeignDir, const FOREIGN *pBefore, PWSTR pszOwnDir, DWORD cchOwn)
{
    FOREIGN After;
    DWORD dwError;
    BOOL bLoaded, bMarker = TRUE;
    WCHAR szHive[MAX_PATH], szPrefix[MAX_PATH], szSecond[MAX_PATH];
    BOOL bAgain;

    bLoaded = LogonOnceEx(pVictim, &dwError, &bMarker);
    ok(bLoaded, "the logon with a folder of someone else in the way failed: %lu\n", dwError);
    ok(!bMarker, "the hive of the folder in the way was the one that was loaded\n");
    ok(EntryExists(pVictim->pszSid), "no entry after the logon\n");
    pszOwnDir[0] = 0;
    ok(EntryPath(pVictim->pszSid, pszOwnDir, cchOwn), "no ProfileImagePath\n");
    trace("the folder in the way: %ls, the account's own: %ls\n", pszForeignDir, pszOwnDir);
    ok(_wcsicmp(pszOwnDir, pszForeignDir) != 0 && pszOwnDir[0], "the entry names the folder in the way: %ls\n", pszOwnDir);
    StringCchPrintfW(szPrefix, ARRAYSIZE(szPrefix), L"%s.", pVictim->szName);
    ok(wcsstr(pszOwnDir, szPrefix) != NULL, "the folder %ls has not the name of the account and a postfix\n", pszOwnDir);
    StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", pszOwnDir);
    ok(GetFileAttributesW(szHive) != INVALID_FILE_ATTRIBUTES, "no hive in %ls\n", pszOwnDir);

    ok(Snapshot(pszForeignDir, &After), "the folder in the way is gone or its hive unreadable\n");
    ok(After.Hash == pBefore->Hash && After.Size == pBefore->Size, "the hive in the way was changed\n");
    ok(After.Files == pBefore->Files, "the folder in the way has %lu entries, it had %lu\n", After.Files, pBefore->Files);
    ok(!wcscmp(After.szDirSd, pBefore->szDirSd), "the security of the folder in the way changed:\n %ls\n %ls\n", pBefore->szDirSd, After.szDirSd);
    ok(!wcscmp(After.szHiveSd, pBefore->szHiveSd), "the security of the hive in the way changed\n");
    ok(!HiveLoaded(pVictim->pszSid), "the hive of the account is still loaded after the unload\n");
    UnloadIfLoaded(pVictim->pszSid);

    /* the next logon finds the profile by its entry: the same folder, no third one */
    bAgain = LogonOnceEx(pVictim, &dwError, &bMarker);
    ok(bAgain, "the second logon failed: %lu\n", dwError);
    ok(!bMarker, "the second logon loaded the hive in the way\n");
    szSecond[0] = 0;
    EntryPath(pVictim->pszSid, szSecond, ARRAYSIZE(szSecond));
    ok(!_wcsicmp(szSecond, pszOwnDir), "the second logon uses %ls, not %ls\n", szSecond, pszOwnDir);
    UnloadIfLoaded(pVictim->pszSid);
}

/* A directory that a standard user can name another account in: what the profiles directory lets a standard user do */
static void
TestStandardUserCannotCreate(TAKEUSER *pUser)
{
    WCHAR szProfiles[MAX_PATH], szDir[MAX_PATH], szSd[MAX_PATH];
    PSECURITY_DESCRIPTOR pSd = NULL;
    PWSTR pszSdl = NULL;
    DWORD cch = ARRAYSIZE(szProfiles), dwError;
    BOOL bCreated;

    GetProfilesDirectoryW(szProfiles, &cch);
    if (GetNamedSecurityInfoW(szProfiles, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSd) ==
            ERROR_SUCCESS &&
        ConvertSecurityDescriptorToStringSecurityDescriptorW(pSd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &pszSdl, NULL))
    {
        trace("DACL of %ls: %ls\n", szProfiles, pszSdl);
        LocalFree(pszSdl);
    }
    if (pSd)
        LocalFree(pSd);

    StringCchPrintfW(szDir, ARRAYSIZE(szDir), L"%s\\ptk-standard-user-dir", szProfiles);
    StringCchCopyW(szSd, ARRAYSIZE(szSd), szDir);
    if (!ImpersonateLoggedOnUser(pUser->hToken))
    {
        skip("ImpersonateLoggedOnUser failed\n");
        return;
    }
    bCreated = CreateDirectoryW(szDir, NULL);
    dwError = GetLastError();
    RevertToSelf();
    trace("a standard user creates a directory in %ls: %s (error %lu)\n", szProfiles, bCreated ? "ALLOWED" : "denied", dwError);
    ok(!bCreated, "a standard user could create %ls\n", szDir);
    if (bCreated)
        RemoveDirectoryW(szDir);
}

START_TEST(ProfileTakeover)
{
    TAKEUSER Victim, Planter;
    WCHAR szDir[MAX_PATH], szTarget[MAX_PATH], szHive[MAX_PATH];
    DWORD dwError;
    BOOL bLoaded, bRestore;

    bRestore = EnablePriv(SE_RESTORE_NAME);
    EnablePriv(SE_BACKUP_NAME);     /* RegLoadKey needs both */
    if (!bRestore)
        trace("cannot enable %ls: %lu\n", SE_RESTORE_NAME, GetLastError());
    if (!SetupTakeUser(&Planter, L"ptkplanter") || !bRestore)
    {
        trace("planter setup: added %d token %p sid %p error %lu\n", Planter.bAdded, Planter.hToken, Planter.pSid, GetLastError());
        skip("cannot set up the test accounts (not an administrator?)\n");
        CleanupTakeUser(&Planter);
        return;
    }

    TestStandardUserCannotCreate(&Planter);

    /* 1: the entry is lost, the folder and the hive are the account's own (made by the logon): restored, logon works */
    if (SetupTakeUser(&Victim, L"ptkvictim1"))
    {
        ok(LogonOnce(&Victim, &dwError), "first logon failed: %lu\n", dwError);
        ok(EntryExists(Victim.pszSid), "no entry after the first logon\n");
        DropEntry(Victim.pszSid);
        ok(!EntryExists(Victim.pszSid), "entry not dropped\n");
        bLoaded = LogonOnce(&Victim, &dwError);
        ok(bLoaded, "logon after the entry was lost failed: %lu\n", dwError);
        ok(EntryExists(Victim.pszSid), "the entry was not restored\n");
        UnloadIfLoaded(Victim.pszSid);
    }
    CleanupTakeUser(&Victim);

    /* 2: a folder and a hive that ANOTHER standard user owns, with an entry for the victim in the DACL: not taken, not touched */
    if (SetupTakeUser(&Victim, L"ptkvictim2"))
    {
        FOREIGN Before;
        WCHAR szOwn[MAX_PATH];

        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        RemoveTree(L"C:\\ptkstage");
        ok(PlanterMakesStage(&Planter, Victim.pSid, L"C:\\ptkstage", TRUE), "the planter cannot make the folder\n");
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", L"C:\\ptkstage");
        ok(AddMarker(szHive), "cannot add the marker\n");
        ok(MoveFileExW(L"C:\\ptkstage", szDir, 0), "cannot move the folder to %ls: %lu\n", szDir, GetLastError());
        ok(Snapshot(szDir, &Before), "cannot read the planted folder\n");

        CheckSecondFolder(&Victim, szDir, &Before, szOwn, ARRAYSIZE(szOwn));
        CleanupTakeUser(&Victim);       /* deletes the account's own profile (its entry names it) */
        ok(GetFileAttributesW(szOwn) == INVALID_FILE_ATTRIBUTES || !szOwn[0], "the own folder is still there\n");
        RemoveTree(szDir);
    }
    else
        CleanupTakeUser(&Victim);

    /* 3: the folder is the administrator's but the hive in it is the planter's: not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim3"))
    {
        FOREIGN Before;
        WCHAR szOwn[MAX_PATH];

        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        RemoveTree(L"C:\\ptkstage");
        ok(PlanterMakesStage(&Planter, Victim.pSid, L"C:\\ptkstage", TRUE), "the planter cannot make the hive\n");
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", L"C:\\ptkstage");
        ok(AddMarker(szHive), "cannot add the marker\n");
        /* the folder is the administrator's (this process made it) and names the victim; only the hive comes from the planter */
        {
            BYTE AdminSid[SECURITY_MAX_SID_SIZE];
            DWORD cb = sizeof(AdminSid);
            CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
            ok(CreateDirectoryW(szDir, NULL), "cannot make %ls: %lu\n", szDir, GetLastError());
            ok(SetOwnerAndDacl(szDir, AdminSid, Victim.pSid, TRUE), "cannot set the owner of the folder\n");
        }
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szDir);
        ok(MoveFileExW(L"C:\\ptkstage\\ntuser.dat", szHive, 0), "cannot move the hive: %lu\n", GetLastError());
        RemoveTree(L"C:\\ptkstage");
        ok(Snapshot(szDir, &Before), "cannot read the planted folder\n");

        CheckSecondFolder(&Victim, szDir, &Before, szOwn, ARRAYSIZE(szOwn));
        CleanupTakeUser(&Victim);
        RemoveTree(szDir);
    }
    else
        CleanupTakeUser(&Victim);

    /* 4: the folder is an administrator's but its DACL does not name the account (another account of that name): not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim4"))
    {
        BYTE AdminSid[SECURITY_MAX_SID_SIZE];
        DWORD cb = sizeof(AdminSid);
        FOREIGN Before;
        WCHAR szOwn[MAX_PATH];

        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        ok(CreateDirectoryW(szDir, NULL), "cannot make %ls: %lu\n", szDir, GetLastError());
        ok(CopyDefaultHive(szDir), "cannot copy a hive: %lu\n", GetLastError());
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szDir);
        ok(AddMarker(szHive), "cannot add the marker\n");
        ok(SetOwnerAndDacl(szHive, AdminSid, Planter.pSid, FALSE), "cannot set the hive security\n");
        ok(SetOwnerAndDacl(szDir, AdminSid, Planter.pSid, TRUE), "cannot set the folder security\n");
        ok(Snapshot(szDir, &Before), "cannot read the folder\n");

        CheckSecondFolder(&Victim, szDir, &Before, szOwn, ARRAYSIZE(szOwn));
        CleanupTakeUser(&Victim);
        RemoveTree(szDir);
    }
    else
        CleanupTakeUser(&Victim);

    /* 5: the folder is a junction to a folder that would pass (the administrator's, naming the victim): not taken, the target not touched */
    if (SetupTakeUser(&Victim, L"ptkvictim5"))
    {
        BYTE AdminSid[SECURITY_MAX_SID_SIZE];
        DWORD cb = sizeof(AdminSid);
        FOREIGN Before;
        WCHAR szOwn[MAX_PATH];

        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        StringCchPrintfW(szTarget, ARRAYSIZE(szTarget), L"%s.target", szDir);
        RemoveTree(szDir);
        RemoveTree(szTarget);
        ok(CreateDirectoryW(szTarget, NULL), "cannot make %ls: %lu\n", szTarget, GetLastError());
        ok(CopyDefaultHive(szTarget), "cannot copy a hive: %lu\n", GetLastError());
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szTarget);
        ok(AddMarker(szHive), "cannot add the marker\n");
        ok(SetOwnerAndDacl(szHive, AdminSid, Victim.pSid, FALSE), "cannot set the hive security\n");
        ok(SetOwnerAndDacl(szTarget, AdminSid, Victim.pSid, TRUE), "cannot set the target security\n");
        if (!MakeJunction(szDir, szTarget))
        {
            skip("cannot make the junction: %lu\n", GetLastError());
            CleanupTakeUser(&Victim);
        }
        else
        {
            ok(Snapshot(szTarget, &Before), "cannot read the target\n");
            CheckSecondFolder(&Victim, szTarget, &Before, szOwn, ARRAYSIZE(szOwn));
            ok(_wcsicmp(szOwn, szDir) != 0, "the account's folder is the junction\n");
            CleanupTakeUser(&Victim);
            RemoveTree(szDir);      /* the link itself */
        }
        RemoveTree(szTarget);
    }
    else
        CleanupTakeUser(&Victim);

    /* 6: the name NAME.COMPUTERNAME is taken as well: the next one (provisional form, VERIFY ON ORACLE; the test names it once) */
    if (SetupTakeUser(&Victim, L"ptkvictim6"))
    {
        WCHAR szComputer[MAX_COMPUTERNAME_LENGTH + 1], szName[MAX_PATH], szOwn[MAX_PATH], szWant[MAX_PATH];
        DWORD cchC = ARRAYSIZE(szComputer);
        FOREIGN Before;

        GetComputerNameW(szComputer, &cchC);
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s.%s", Victim.szName, szComputer);
        ProfilePathOf(szName, szTarget, ARRAYSIZE(szTarget));
        RemoveTree(szDir);
        RemoveTree(szTarget);
        RemoveTree(L"C:\\ptkstage");
        ok(PlanterMakesStage(&Planter, Victim.pSid, L"C:\\ptkstage", TRUE), "the planter cannot make the folder\n");
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", L"C:\\ptkstage");
        ok(AddMarker(szHive), "cannot add the marker\n");
        ok(MoveFileExW(L"C:\\ptkstage", szDir, 0), "cannot move the folder: %lu\n", GetLastError());
        ok(CreateDirectoryW(szTarget, NULL), "cannot make %ls: %lu\n", szTarget, GetLastError());
        ok(Snapshot(szDir, &Before), "cannot read the planted folder\n");

        CheckSecondFolder(&Victim, szDir, &Before, szOwn, ARRAYSIZE(szOwn));
        StringCchPrintfW(szWant, ARRAYSIZE(szWant), L"%s.000", szTarget);
        ok(!_wcsicmp(szOwn, szWant), "the third choice is %ls, expected %ls\n", szOwn, szWant);
        CleanupTakeUser(&Victim);
        RemoveTree(szDir);
        RemoveTree(szTarget);
    }
    else
        CleanupTakeUser(&Victim);

    /* 7: a hive of zero bytes in the account's own folder is an empty hive, no temporary profile (Windows 10: measured) */
    if (SetupTakeUser(&Victim, L"ptkvictim7"))
    {
        WCHAR szOwn[MAX_PATH], szOwn2[MAX_PATH];
        HANDLE hFile;
        HKEY hKey;
        PROFILEINFOW Profile;
        BOOL bOk;

        ok(LogonOnce(&Victim, &dwError), "first logon failed: %lu\n", dwError);
        ok(EntryPath(Victim.pszSid, szOwn, ARRAYSIZE(szOwn)), "no entry\n");
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szOwn);
        hFile = CreateFileW(szHive, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "cannot truncate %ls: %lu\n", szHive, GetLastError());
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);

        ZeroMemory(&Profile, sizeof(Profile));
        Profile.dwSize = sizeof(Profile);
        Profile.dwFlags = PI_NOUI;
        Profile.lpUserName = Victim.szName;
        bOk = LoadUserProfileW(Victim.hToken, &Profile);
        ok(bOk, "the logon with a zero-byte hive failed: %lu\n", GetLastError());
        szOwn2[0] = 0;
        EntryPath(Victim.pszSid, szOwn2, ARRAYSIZE(szOwn2));
        ok(!_wcsicmp(szOwn, szOwn2), "while the profile is loaded the entry names %ls, not %ls (a temporary profile?)\n", szOwn2, szOwn);
        if (bOk)
        {
            /* the logon (SetProfileData) may add keys of its own: only what the file held before is not there */
            ok(RegOpenKeyExW(Profile.hProfile, L"Control Panel", 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS,
               "the hive of a zero-byte file has the keys of the default profile\n");
            UnloadUserProfile(Victim.hToken, Profile.hProfile);
        }
        szOwn2[0] = 0;
        EntryPath(Victim.pszSid, szOwn2, ARRAYSIZE(szOwn2));
        ok(!_wcsicmp(szOwn, szOwn2), "the entry names %ls now, not %ls (a temporary profile?)\n", szOwn2, szOwn);
        UnloadIfLoaded(Victim.pszSid);
        ok(GetFileAttributesW(szHive) != INVALID_FILE_ATTRIBUTES, "the hive file is gone\n");
    }
    CleanupTakeUser(&Victim);

    /* 8: the registry itself loads a file of zero bytes as a hive with no keys (what the profile code relies on in 7) */
    {
        HANDLE hFile;
        HKEY hRoot;
        DWORD dwLoad, cSubKeys = 99, cValues = 99;
        WCHAR szZero[] = L"C:\\ptkzero.dat";

        DeleteFileW(szZero);
        hFile = CreateFileW(szZero, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "cannot make %ls: %lu\n", szZero, GetLastError());
        if (hFile != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile);
            EnablePriv(SE_RESTORE_NAME);
            dwLoad = RegLoadKeyW(HKEY_LOCAL_MACHINE, L"ptkzero", szZero);
            ok(dwLoad == ERROR_SUCCESS, "RegLoadKey of a zero-byte file failed: %lu\n", dwLoad);
            if (dwLoad == ERROR_SUCCESS)
            {
                if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"ptkzero", 0, KEY_READ, &hRoot) == ERROR_SUCCESS)
                {
                    RegQueryInfoKeyW(hRoot, NULL, NULL, NULL, &cSubKeys, NULL, NULL, &cValues, NULL, NULL, NULL, NULL);
                    RegCloseKey(hRoot);
                }
                ok(cSubKeys == 0 && cValues == 0, "the hive of a zero-byte file has %lu keys and %lu values\n", cSubKeys, cValues);
                EnablePriv(SE_RESTORE_NAME);
                RegUnLoadKeyW(HKEY_LOCAL_MACHINE, L"ptkzero");
            }
            DeleteFileW(szZero);
            DeleteFileW(L"C:\\ptkzero.dat.LOG");
            DeleteFileW(L"C:\\ptkzero.dat.LOG1");
            DeleteFileW(L"C:\\ptkzero.dat.LOG2");
        }
    }

    /*
     * 9: a service account has its folder at a fixed place below ServiceProfiles and keeps it. With no entry,
     * (a) a folder there that the planter made (with a hive) is not taken: the logon is refused, nothing in the folder
     * is read, loaded, written or given a DACL, no entry is written; (b) the account's own folder (put back) with
     * its entry lost is taken again, the entry is written back and names the same folder.
     */
    {
        TAKEUSER Svc;
        BYTE SvcSid[SECURITY_MAX_SID_SIZE];
        DWORD cbSid = sizeof(SvcSid);
        WCHAR szSvcDir[MAX_PATH], szAside[MAX_PATH], szEntry[MAX_PATH];
        FOREIGN Before, After;
        BOOL bMarker;

        ZeroMemory(&Svc, sizeof(Svc));
        StringCchCopyW(Svc.szName, ARRAYSIZE(Svc.szName), L"LocalService");
        Svc.pszSid = (PWSTR)L"S-1-5-19";
        CreateWellKnownSid(WinLocalServiceSid, NULL, SvcSid, &cbSid);
        GetWindowsDirectoryW(szSvcDir, ARRAYSIZE(szSvcDir));
        StringCchCatW(szSvcDir, ARRAYSIZE(szSvcDir), L"\\ServiceProfiles\\LocalService");
        StringCchPrintfW(szAside, ARRAYSIZE(szAside), L"%s.ptkaside", szSvcDir);

        Svc.hToken = GetServiceToken(Svc.szName);
        if (!Svc.hToken)
            skip("no service logon of LocalService (%lu)\n", GetLastError());
        else if (HiveLoaded(Svc.pszSid) || GetFileAttributesW(szSvcDir) == INVALID_FILE_ATTRIBUTES)
            skip("the profile of LocalService is loaded by a service or has no folder\n");
        else
        {
            RemoveTree(szAside);
            RemoveTree(L"C:\\ptkstage");
            if (!MoveFileExW(szSvcDir, szAside, 0))
                skip("cannot put the folder of LocalService aside: %lu\n", GetLastError());
            else
            {
                ok(PlanterMakesStage(&Planter, (PSID)SvcSid, L"C:\\ptkstage", TRUE), "the planter cannot make the folder\n");
                StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"C:\\ptkstage\\ntuser.dat");
                ok(AddMarker(szHive), "cannot add the marker\n");
                ok(MoveFileExW(L"C:\\ptkstage", szSvcDir, 0), "cannot move the folder: %lu\n", GetLastError());
                ok(Snapshot(szSvcDir, &Before), "cannot read the planted folder\n");
                DropEntry(Svc.pszSid);

                bLoaded = LogonOnceEx(&Svc, &dwError, &bMarker);
                ok(!bLoaded, "a service account took a folder that is not its own\n");
                ok(dwError == ERROR_ACCESS_DENIED || bLoaded, "the logon failed with %lu, not access denied\n", dwError);
                ok(!bMarker, "the hive in the planted folder was loaded\n");
                ok(!EntryExists(Svc.pszSid), "an entry was written for the planted folder\n");
                UnloadIfLoaded(Svc.pszSid);
                ok(Snapshot(szSvcDir, &After), "the planted folder is gone or its hive unreadable\n");
                ok(After.Hash == Before.Hash && After.Size == Before.Size && After.Files == Before.Files,
                   "the planted folder was changed\n");
                ok(!wcscmp(After.szDirSd, Before.szDirSd), "the security of the planted folder changed\n");
                ok(!wcscmp(After.szHiveSd, Before.szHiveSd), "the security of the planted hive changed\n");

                RemoveTree(szSvcDir);
                ok(MoveFileExW(szAside, szSvcDir, 0), "cannot put the folder of LocalService back: %lu\n", GetLastError());

                /* (b) its own folder, entry lost */
                DropEntry(Svc.pszSid);
                bLoaded = LogonOnceEx(&Svc, &dwError, NULL);
                ok(bLoaded, "the logon of the service account with its own folder and no entry failed: %lu\n", dwError);
                ok(EntryExists(Svc.pszSid), "the entry was not written back\n");
                szEntry[0] = 0;
                ok(EntryPath(Svc.pszSid, szEntry, ARRAYSIZE(szEntry)) && !_wcsicmp(szEntry, szSvcDir),
                   "the entry names %ls, not %ls\n", szEntry, szSvcDir);
                UnloadIfLoaded(Svc.pszSid);
            }
        }
        if (Svc.hToken)
            CloseHandle(Svc.hToken);
    }

    CleanupTakeUser(&Planter);
}
