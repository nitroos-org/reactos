/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Backup, clear and open-backup of the event log act with the caller's rights
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (standard user and elevated administrator): a standard user opens Application, backs it up into
 * a directory it may write and the backup file belongs to it; a backup under the Windows directory gives 0 / 5; a backup
 * file with an administrators-only ACL cannot be opened by it (NULL / 5) but its own can; ClearEventLog gives 0 / 5.
 * An administrator backs up and clears.
 * The standard user is the process itself when it is not an administrator, otherwise a filtered thread token
 * (Administrators deny-only, no privileges). The clear rows run last: they empty the Application log.
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

static HANDLE StdImpersonation;
static BOOL ProcessIsAdmin;

static BOOL
IsAdminNow(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    PSID Admins = NULL;
    BOOL Member = FALSE;

    if (!AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Admins))
        return FALSE;
    if (!CheckTokenMembership(NULL, Admins, &Member))
        Member = FALSE;
    FreeSid(Admins);
    return Member;
}

static BOOL
InitTokens(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    HANDLE Process, Filtered = NULL;
    PSID Admins = NULL;
    SID_AND_ATTRIBUTES Deny;
    BOOL Ok;

    ProcessIsAdmin = IsAdminNow();
    if (!ProcessIsAdmin)
        return TRUE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Process))
        return FALSE;
    if (!AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Admins))
    {
        CloseHandle(Process);
        return FALSE;
    }
    Deny.Sid = Admins;
    Deny.Attributes = 0;
    Ok = CreateRestrictedToken(Process, DISABLE_MAX_PRIVILEGE, 1, &Deny, 0, NULL, 0, NULL, &Filtered);
    if (Ok)
    {
        Ok = DuplicateTokenEx(Filtered, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation,
                              TokenImpersonation, &StdImpersonation);
        CloseHandle(Filtered);
    }
    FreeSid(Admins);
    CloseHandle(Process);
    return Ok;
}

static BOOL
BeStandard(void)
{
    if (!StdImpersonation)
        return TRUE;
    if (!ImpersonateLoggedOnUser(StdImpersonation))
    {
        ok(0, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
        return FALSE;
    }
    return TRUE;
}

static void
BeSelf(void)
{
    if (StdImpersonation)
        RevertToSelf();
}

/* The owner of a file, as a string SID (LocalFree), or NULL */
static PWSTR
FileOwner(PCWSTR Path)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PSID Owner = NULL;
    PWSTR String = NULL;

    if (GetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &Owner, NULL, NULL, NULL, &Sd) ==
        ERROR_SUCCESS)
    {
        ConvertSidToStringSidW(Owner, &String);
        LocalFree(Sd);
    }
    return String;
}

/* The default owner of the standard user's token, as a string SID (LocalFree), or NULL */
static PWSTR
StandardOwner(void)
{
    BYTE Buffer[sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE];
    HANDLE Token;
    DWORD Size;
    PWSTR String = NULL;

    if (StdImpersonation)
        Token = StdImpersonation;
    else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return NULL;
    if (GetTokenInformation(Token, TokenOwner, Buffer, sizeof(Buffer), &Size))
        ConvertSidToStringSidW(((PTOKEN_OWNER)Buffer)->Owner, &String);
    if (!StdImpersonation)
        CloseHandle(Token);
    return String;
}

static void
MakeName(PWSTR Path, SIZE_T Cch, PCWSTR Dir, PCWSTR Tag)
{
    StringCchPrintfW(Path, Cch, L"%s\\k18elf-%s-%lu.evt", Dir, Tag, GetCurrentProcessId());
}

/* Only the administrators (and the system) may touch the file */
static BOOL
MakeAdminOnly(PCWSTR Path)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, Ret = FALSE;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &Sd, NULL))
        return FALSE;
    if (GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present)
        Ret = SetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    NULL, NULL, Dacl, NULL) == ERROR_SUCCESS;
    LocalFree(Sd);
    return Ret;
}

START_TEST(EventLogCallerAccess)
{
    WCHAR Temp[MAX_PATH], WinDir[MAX_PATH], Own[MAX_PATH], AdminFile[MAX_PATH], InWin[MAX_PATH], AdminBk[MAX_PATH];
    HANDLE hLog, hBackup;
    PWSTR Owner, Expected;
    BOOL Ret;
    DWORD Error;

    if (!InitTokens())
    {
        skip("no standard user token\n");
        return;
    }
    if (!GetTempPathW(_countof(Temp), Temp) || !GetWindowsDirectoryW(WinDir, _countof(WinDir)))
    {
        skip("no temporary or Windows directory\n");
        return;
    }
    if (Temp[0] && Temp[wcslen(Temp) - 1] == L'\\')
        Temp[wcslen(Temp) - 1] = 0;
    MakeName(Own, _countof(Own), Temp, L"own");
    MakeName(AdminFile, _countof(AdminFile), Temp, L"adm");
    MakeName(AdminBk, _countof(AdminBk), Temp, L"admclear");
    MakeName(InWin, _countof(InWin), WinDir, L"win");
    DeleteFileW(Own);
    DeleteFileW(AdminFile);
    DeleteFileW(AdminBk);
    DeleteFileW(InWin);

    /* An administrators-only backup file, made by the administrator */
    if (ProcessIsAdmin)
    {
        hLog = OpenEventLogW(NULL, L"Application");
        ok(hLog != NULL, "OpenEventLog(Application) as an administrator: %lu\n", GetLastError());
        if (hLog)
        {
            Ret = BackupEventLogW(hLog, AdminFile);
            ok(Ret, "BackupEventLog to the temporary directory as an administrator: %lu\n", GetLastError());
            CloseEventLog(hLog);
            if (Ret)
                ok(MakeAdminOnly(AdminFile), "cannot restrict the administrator's backup file\n");
        }
    }

    /* The standard user: open, backup into its own directory (the file is its own), not into the Windows directory */
    if (!BeStandard())
        return;
    hLog = OpenEventLogW(NULL, L"Application");
    Error = GetLastError();
    if (hLog)
    {
        Ret = BackupEventLogW(hLog, Own);
        ok(Ret, "BackupEventLog to its own directory as a standard user: %lu\n", Ret ? 0 : GetLastError());

        SetLastError(0xdeadbeef);
        Ret = BackupEventLogW(hLog, InWin);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_ACCESS_DENIED, "BackupEventLog under the Windows directory as a standard user: %d, %lu\n",
           Ret, Error);

        hBackup = OpenBackupEventLogW(NULL, Own);
        ok(hBackup != NULL, "OpenBackupEventLog of its own backup as a standard user: %lu\n", GetLastError());
        if (hBackup)
            CloseEventLog(hBackup);

        if (GetFileAttributesW(AdminFile) != INVALID_FILE_ATTRIBUTES)
        {
            SetLastError(0xdeadbeef);
            hBackup = OpenBackupEventLogW(NULL, AdminFile);
            Error = GetLastError();
            ok(hBackup == NULL && Error == ERROR_ACCESS_DENIED,
               "OpenBackupEventLog of an administrators-only file as a standard user: %p, %lu\n", hBackup, Error);
            if (hBackup)
                CloseEventLog(hBackup);
        }

        /* last: on a service that does not check, this empties the log */
        SetLastError(0xdeadbeef);
        Ret = ClearEventLogW(hLog, NULL);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_ACCESS_DENIED, "ClearEventLog as a standard user: %d, %lu\n", Ret, Error);
        CloseEventLog(hLog);
    }
    else
    {
        ok(0, "OpenEventLog(Application) as a standard user: %lu\n", Error);
    }
    BeSelf();

    /* The owner of the standard user's backup is the standard user's default owner, not the service */
    Owner = FileOwner(Own);
    Expected = StandardOwner();
    ok(Owner && Expected && !wcscmp(Owner, Expected), "owner of the standard user's backup: %S, expected %S\n",
       Owner ? Owner : L"(none)", Expected ? Expected : L"(none)");
    ok(!Owner || wcscmp(Owner, L"S-1-5-18"), "the standard user's backup belongs to the system\n");
    if (Owner) LocalFree(Owner);
    if (Expected) LocalFree(Expected);
    ok(GetFileAttributesW(InWin) == INVALID_FILE_ATTRIBUTES, "the refused backup under the Windows directory exists\n");

    /* The administrator: backup with clear */
    if (ProcessIsAdmin)
    {
        hLog = OpenEventLogW(NULL, L"Application");
        ok(hLog != NULL, "OpenEventLog(Application) as an administrator: %lu\n", GetLastError());
        if (hLog)
        {
            hBackup = OpenBackupEventLogW(NULL, AdminFile);
            ok(hBackup != NULL, "OpenBackupEventLog of the administrators-only file as an administrator: %lu\n",
               GetLastError());
            if (hBackup)
                CloseEventLog(hBackup);
            Ret = ClearEventLogW(hLog, AdminBk);
            ok(Ret, "ClearEventLog with a backup as an administrator: %lu\n", Ret ? 0 : GetLastError());
            ok(GetFileAttributesW(AdminBk) != INVALID_FILE_ATTRIBUTES, "the backup of the clear does not exist\n");
            CloseEventLog(hLog);
        }
    }
    else
    {
        skip("Not an administrator: the administrator rows are not run\n");
    }

    DeleteFileW(Own);
    DeleteFileW(AdminFile);
    DeleteFileW(AdminBk);
    DeleteFileW(InWin);
    if (StdImpersonation)
        CloseHandle(StdImpersonation);
}
