/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The profiles of LocalService and NetworkService are below ServiceProfiles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * As measured on Windows 10: the profile folder of LocalService and of NetworkService is
 * %SystemRoot%\ServiceProfiles\<account> (the ProfileList value is that path with %systemroot%, REG_EXPAND_SZ), owned
 * by the Administrators, with a protected DACL that holds SYSTEM, the Administrators and the account, each with full
 * control inherited by files and folders. The hives of the accounts of the services, and the default one, name the
 * WindowsApps folder of their profile in the Path of their Environment key, and TEMP and TMP in the profile.
 */

#include <apitest.h>
#include <windows.h>
#include <sddl.h>
#include <userenv.h>
#include <strsafe.h>

#define PROFILELIST L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\"
#define OI_CI (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)

static void CheckValue(HKEY Root, PCWSTR Key, PCWSTR Name, PCWSTR Expected)
{
    WCHAR Data[MAX_PATH];
    DWORD Size = sizeof(Data), Type = 0;
    LONG Error;
    HKEY hKey;

    Error = RegOpenKeyExW(Root, Key, 0, KEY_QUERY_VALUE, &hKey);
    if (Error != ERROR_SUCCESS)
    {
        skip("%ls: not there (%ld)\n", Key, Error);
        return;
    }
    Error = RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)Data, &Size);
    RegCloseKey(hKey);
    ok(Error == ERROR_SUCCESS, "%ls\\%ls: error %ld\n", Key, Name, Error);
    if (Error != ERROR_SUCCESS)
        return;
    ok(Type == REG_EXPAND_SZ, "%ls\\%ls: type %lu\n", Key, Name, Type);
    ok(!_wcsicmp(Data, Expected), "%ls\\%ls: '%ls', expected '%ls'\n", Key, Name, Data, Expected);
}

static void CheckAce(PACL Dacl, PSID Sid, PCWSTR Path, PCSTR Who)
{
    DWORD i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;

        if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid((PSID)&Ace->SidStart, Sid))
        {
            ok(Ace->Mask == FILE_ALL_ACCESS, "%ls: %s has 0x%lx\n", Path, Who, Ace->Mask);
            ok(Ace->Header.AceFlags == OI_CI, "%ls: %s has flags 0x%x\n", Path, Who, Ace->Header.AceFlags);
            return;
        }
    }
    ok(0, "%ls: no entry for %s\n", Path, Who);
}

static void CheckFolder(PCWSTR Name, WELL_KNOWN_SID_TYPE AccountType)
{
    WCHAR Key[MAX_PATH], Expected[MAX_PATH], Path[MAX_PATH];
    BYTE Buffer[8192];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    SECURITY_DESCRIPTOR_CONTROL Control;
    BYTE System[SECURITY_MAX_SID_SIZE], Admins[SECURITY_MAX_SID_SIZE], Account[SECURITY_MAX_SID_SIZE];
    PSID Owner = NULL;
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    DWORD Size, Needed = 0, Revision;
    LPWSTR SidString;
    HKEY hKey;

    Size = sizeof(Account);
    CreateWellKnownSid(AccountType, NULL, Account, &Size);
    ConvertSidToStringSidW(Account, &SidString);
    StringCchPrintfW(Key, ARRAYSIZE(Key), PROFILELIST L"%s", SidString);
    LocalFree(SidString);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
    {
        skip("%ls has no profile yet\n", Name);
        return;
    }
    RegCloseKey(hKey);

    StringCchPrintfW(Expected, ARRAYSIZE(Expected), L"%%systemroot%%\\ServiceProfiles\\%s", Name);
    CheckValue(HKEY_LOCAL_MACHINE, Key, L"ProfileImagePath", Expected);

    GetWindowsDirectoryW(Path, ARRAYSIZE(Path));
    StringCchCatW(Path, ARRAYSIZE(Path), L"\\ServiceProfiles\\");
    StringCchCatW(Path, ARRAYSIZE(Path), Name);
    ok(GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES, "%ls does not exist\n", Path);

    if (!GetFileSecurityW(Path, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, Sd, sizeof(Buffer), &Needed) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) ||
        !GetSecurityDescriptorControl(Sd, &Control, &Revision) ||
        !GetSecurityDescriptorOwner(Sd, &Owner, &Defaulted))
    {
        ok(0, "%ls: descriptor not read (%lu)\n", Path, GetLastError());
        return;
    }

    Size = sizeof(System);
    CreateWellKnownSid(WinLocalSystemSid, NULL, System, &Size);
    Size = sizeof(Admins);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);

    ok(Owner && EqualSid(Owner, Admins), "%ls: the owner is not the Administrators\n", Path);
    ok(Present && Dacl != NULL, "%ls: no DACL\n", Path);
    if (!Present || !Dacl)
        return;
    ok(Control & SE_DACL_PROTECTED, "%ls: the DACL is not protected\n", Path);
    ok(Dacl->AceCount == 3, "%ls: %u entries\n", Path, Dacl->AceCount);
    CheckAce(Dacl, System, Path, "SYSTEM");
    CheckAce(Dacl, Admins, Path, "the Administrators");
    CheckAce(Dacl, Account, Path, "the account");
}

/* HOMEDRIVE and HOMEPATH of an interactive logon are kept in its volatile environment, from the profile folder */
static void CheckHomeInVolatileEnvironment(void)
{
    WCHAR Profile[MAX_PATH], Session[32], Drive[8], Home[MAX_PATH];
    DWORD Size = ARRAYSIZE(Profile), Type;
    HANDLE Token;
    HKEY hKey;
    LONG Error;

    if (!GetEnvironmentVariableW(L"SESSIONNAME", Session, ARRAYSIZE(Session)) || _wcsicmp(Session, L"Console"))
    {
        skip("Not the console session\n");
        return;
    }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        skip("No token\n");
        return;
    }
    Error = GetUserProfileDirectoryW(Token, Profile, &Size);
    CloseHandle(Token);
    if (!Error || wcslen(Profile) < 3 || Profile[1] != L':')
    {
        skip("No profile folder\n");
        return;
    }

    Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Volatile Environment", 0, KEY_QUERY_VALUE, &hKey);
    ok(Error == ERROR_SUCCESS, "Volatile Environment: error %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;

    Size = sizeof(Drive);
    Error = RegQueryValueExW(hKey, L"HOMEDRIVE", NULL, &Type, (PBYTE)Drive, &Size);
    ok(Error == ERROR_SUCCESS, "HOMEDRIVE: error %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        ok(Type == REG_SZ, "HOMEDRIVE: type %lu\n", Type);
        ok(Drive[0] == Profile[0] && Drive[1] == L':' && !Drive[2], "HOMEDRIVE is '%ls' for '%ls'\n", Drive, Profile);
    }

    Size = sizeof(Home);
    Error = RegQueryValueExW(hKey, L"HOMEPATH", NULL, &Type, (PBYTE)Home, &Size);
    ok(Error == ERROR_SUCCESS, "HOMEPATH: error %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        ok(Type == REG_SZ, "HOMEPATH: type %lu\n", Type);
        ok(!wcscmp(Home, Profile + 2), "HOMEPATH is '%ls' for '%ls'\n", Home, Profile);
    }
    RegCloseKey(hKey);
}

/* The Path an environment block gets from the Environment key of the hive is expanded (the key holds %USERPROFILE%) */
static void CheckBlockPathIsExpanded(void)
{
    PWSTR Block, p;
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Token))
    {
        skip("No token\n");
        return;
    }
    if (!CreateEnvironmentBlock((PVOID *)&Block, Token, FALSE))
    {
        skip("No environment block\n");
        CloseHandle(Token);
        return;
    }
    for (p = Block; *p; p += wcslen(p) + 1)
    {
        if (!_wcsnicmp(p, L"Path=", 5))
            ok(!wcschr(p, L'%'), "Path of the block is not expanded: '%ls'\n", p);
    }
    DestroyEnvironmentBlock(Block);
    CloseHandle(Token);
}

START_TEST(ServiceProfiles)
{
    WCHAR Path[MAX_PATH];

    CheckHomeInVolatileEnvironment();
    CheckBlockPathIsExpanded();

    CheckFolder(L"LocalService", WinLocalServiceSid);
    CheckFolder(L"NetworkService", WinNetworkServiceSid);

    /* S-1-5-18: where it always was */
    CheckValue(HKEY_LOCAL_MACHINE, PROFILELIST L"S-1-5-18", L"ProfileImagePath",
               L"%systemroot%\\system32\\config\\systemprofile");

    /* The folder that holds them takes what its parent hands down: nothing of its own is protected */
    GetWindowsDirectoryW(Path, ARRAYSIZE(Path));
    StringCchCatW(Path, ARRAYSIZE(Path), L"\\ServiceProfiles");
    if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
    {
        BYTE Buffer[8192];
        SECURITY_DESCRIPTOR_CONTROL Control;
        DWORD Needed = 0, Revision;

        if (GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)Buffer, sizeof(Buffer), &Needed) &&
            GetSecurityDescriptorControl((PSECURITY_DESCRIPTOR)Buffer, &Control, &Revision))
            ok(!(Control & SE_DACL_PROTECTED), "%ls: the DACL is protected\n", Path);
    }
    else
        skip("%ls does not exist\n", Path);

    /* Path, TEMP and TMP of the hive of the default user and of the accounts of the services */
    CheckValue(HKEY_USERS, L".DEFAULT\\Environment", L"Path", L"%USERPROFILE%\\AppData\\Local\\Microsoft\\WindowsApps;");
    CheckValue(HKEY_USERS, L".DEFAULT\\Environment", L"TEMP", L"%USERPROFILE%\\AppData\\Local\\Temp");
    CheckValue(HKEY_USERS, L".DEFAULT\\Environment", L"TMP", L"%USERPROFILE%\\AppData\\Local\\Temp");
}
