/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A profile folder that is already there at a logon whose profile list entry is missing:
 *              taken over only when it is the account's, SYSTEM's or an administrator's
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

#define TEST_PASSWORD L"Nt3st-Pass-9!"
#define LIST_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList"

#undef SE_RESTORE_NAME
#define SE_RESTORE_NAME L"SeRestorePrivilege"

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

/* LoadUserProfileW of the token, the profile unloaded again when it loaded */
static BOOL
LogonOnce(TAKEUSER *pUser, DWORD *pdwError)
{
    PROFILEINFOW Profile;
    BOOL bLoaded;

    ZeroMemory(&Profile, sizeof(Profile));
    Profile.dwSize = sizeof(Profile);
    Profile.dwFlags = PI_NOUI;
    Profile.lpUserName = pUser->szName;
    bLoaded = LoadUserProfileW(pUser->hToken, &Profile);
    *pdwError = GetLastError();
    if (bLoaded)
        UnloadUserProfile(pUser->hToken, Profile.hProfile);
    return bLoaded;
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

    /* 2: a folder and a hive that ANOTHER standard user owns, with an entry for the victim in the DACL: not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim2"))
    {
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        RemoveTree(L"C:\\ptkstage");
        ok(PlanterMakesStage(&Planter, Victim.pSid, L"C:\\ptkstage", TRUE), "the planter cannot make the folder\n");
        ok(MoveFileExW(L"C:\\ptkstage", szDir, 0), "cannot move the folder to %ls: %lu\n", szDir, GetLastError());

        bLoaded = LogonOnce(&Victim, &dwError);
        ok(!bLoaded, "the logon took a folder planted by another user\n");
        ok(!EntryExists(Victim.pszSid), "an entry was written for the planted folder\n");
        ok(!HiveLoaded(Victim.pszSid), "the planted hive was loaded\n");
        UnloadIfLoaded(Victim.pszSid);
        trace("planted folder: logon %s, error %lu\n", bLoaded ? "worked" : "failed", dwError);
        RemoveTree(szDir);
    }
    CleanupTakeUser(&Victim);

    /* 3: the folder is the administrator's but the hive in it is the planter's: not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim3"))
    {
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        RemoveTree(L"C:\\ptkstage");
        ok(PlanterMakesStage(&Planter, Victim.pSid, L"C:\\ptkstage", TRUE), "the planter cannot make the hive\n");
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
        RemoveDirectoryW(L"C:\\ptkstage");

        bLoaded = LogonOnce(&Victim, &dwError);
        ok(!bLoaded, "the logon took a hive planted by another user\n");
        ok(!EntryExists(Victim.pszSid), "an entry was written for the planted hive\n");
        ok(!HiveLoaded(Victim.pszSid), "the planted hive was loaded\n");
        UnloadIfLoaded(Victim.pszSid);
        RemoveTree(szDir);
    }
    CleanupTakeUser(&Victim);

    /* 4: the folder is an administrator's but its DACL does not name the account (another account of that name): not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim4"))
    {
        BYTE AdminSid[SECURITY_MAX_SID_SIZE];
        DWORD cb = sizeof(AdminSid);

        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        RemoveTree(szDir);
        ok(CreateDirectoryW(szDir, NULL), "cannot make %ls: %lu\n", szDir, GetLastError());
        ok(CopyDefaultHive(szDir), "cannot copy a hive: %lu\n", GetLastError());
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szDir);
        ok(SetOwnerAndDacl(szHive, AdminSid, Planter.pSid, FALSE), "cannot set the hive security\n");
        ok(SetOwnerAndDacl(szDir, AdminSid, Planter.pSid, TRUE), "cannot set the folder security\n");

        bLoaded = LogonOnce(&Victim, &dwError);
        ok(!bLoaded, "the logon took a folder that does not name the account\n");
        ok(!EntryExists(Victim.pszSid), "an entry was written\n");
        ok(!HiveLoaded(Victim.pszSid), "the hive was loaded\n");
        UnloadIfLoaded(Victim.pszSid);
        RemoveTree(szDir);
    }
    CleanupTakeUser(&Victim);

    /* 5: the folder is a junction to a folder that would pass (the administrator's, naming the victim): not taken */
    if (SetupTakeUser(&Victim, L"ptkvictim5"))
    {
        BYTE AdminSid[SECURITY_MAX_SID_SIZE];
        DWORD cb = sizeof(AdminSid);

        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &cb);
        ProfilePathOf(Victim.szName, szDir, ARRAYSIZE(szDir));
        StringCchPrintfW(szTarget, ARRAYSIZE(szTarget), L"%s.target", szDir);
        RemoveTree(szDir);
        RemoveTree(szTarget);
        ok(CreateDirectoryW(szTarget, NULL), "cannot make %ls: %lu\n", szTarget, GetLastError());
        ok(CopyDefaultHive(szTarget), "cannot copy a hive: %lu\n", GetLastError());
        StringCchPrintfW(szHive, ARRAYSIZE(szHive), L"%s\\ntuser.dat", szTarget);
        ok(SetOwnerAndDacl(szHive, AdminSid, Victim.pSid, FALSE), "cannot set the hive security\n");
        ok(SetOwnerAndDacl(szTarget, AdminSid, Victim.pSid, TRUE), "cannot set the target security\n");
        if (!MakeJunction(szDir, szTarget))
        {
            skip("cannot make the junction: %lu\n", GetLastError());
        }
        else
        {
            bLoaded = LogonOnce(&Victim, &dwError);
            ok(!bLoaded, "the logon took a junction as the profile folder\n");
            ok(!EntryExists(Victim.pszSid), "an entry was written for the junction\n");
            ok(!HiveLoaded(Victim.pszSid), "the hive behind the junction was loaded\n");
            if (HiveLoaded(Victim.pszSid))
                RegUnLoadKeyW(HKEY_USERS, Victim.pszSid);
            RemoveTree(szDir);
        }
        RemoveTree(szTarget);
    }
    CleanupTakeUser(&Victim);

    CleanupTakeUser(&Planter);
}
