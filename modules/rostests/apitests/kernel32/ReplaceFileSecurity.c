/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The mandatory label and the audit list of a file after ReplaceFileW and MoveFileExW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 (19045) lines: after ReplaceFile the file under the name of the replaced file (the target) has the label
 * and the audit list of the target; after MoveFileEx with MOVEFILE_REPLACE_EXISTING those of the file that was
 * moved in. Without SeSecurityPrivilege switched on, ReplaceFile still gives the target's label. A target without a
 * label leaves the replacement's. When the target has any label or audit entry the replacement keeps nothing of its
 * own of either kind. A ReplaceFile that fails after the security was written (the backup name is a directory) leaves it on
 * the replacement under its own name; one that fails because the target is held open without delete sharing writes
 * nothing.
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

#define TARGET_LABEL    L"(ML;;NW;;;HI)"
#define SOURCE_LABEL    L"(ML;;NW;;;LW)"
#define TARGET_AUDIT    L"(AU;SAFA;FA;;;WD)"
#define SOURCE_AUDIT    L"(AU;FA;FA;;;BU)"

static WCHAR g_Dir[MAX_PATH];
static BOOL g_Audit;

static void RemoveSecurityPrivilege(void)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_REMOVED;
    if (LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(Token);
}

static BOOL EnableSecurityPrivilege(void)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;
    BOOL Ok = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &Privileges.Privileges[0].Luid))
        Ok = AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ok;
}

static void Path(PWSTR Out, PCWSTR Name)
{
    _snwprintf(Out, MAX_PATH, L"%ls\\%ls", g_Dir, Name);
}

static BOOL MakeFile(PCWSTR Name)
{
    WCHAR P[MAX_PATH];
    HANDLE File;

    Path(P, Name);
    File = CreateFileW(P, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "Create %ls failed: %lu\n", Name, GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);
    return TRUE;
}

/* The label (and with the audit flag the audit entries) of SDDL text "S:..." */
static BOOL SetSacl(PCWSTR Name, PCWSTR Sddl)
{
    WCHAR P[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Sacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;
    DWORD Error = ERROR_INVALID_DATA;

    Path(P, Name);
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL) &&
        GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted) && Present)
    {
        Error = SetNamedSecurityInfoW(P, SE_FILE_OBJECT,
                                      LABEL_SECURITY_INFORMATION | (g_Audit ? SACL_SECURITY_INFORMATION : 0),
                                      NULL, NULL, NULL, Sacl);
    }
    if (Sd)
        LocalFree(Sd);
    ok(Error == ERROR_SUCCESS, "Setting the label of %ls failed: %lu\n", Name, Error);
    return Error == ERROR_SUCCESS;
}

static BOOL SetSaclInfo(PCWSTR Name, PCWSTR Sddl, SECURITY_INFORMATION Info)
{
    WCHAR P[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Sacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;
    DWORD Error = ERROR_INVALID_DATA;

    Path(P, Name);
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL) &&
        GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted) && Present)
        Error = SetNamedSecurityInfoW(P, SE_FILE_OBJECT, Info, NULL, NULL, NULL, Sacl);
    if (Sd)
        LocalFree(Sd);
    return Error == ERROR_SUCCESS;
}

static BOOL GetSacl(PCWSTR Name, PWSTR Text, ULONG Count)
{
    WCHAR P[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PWSTR String = NULL;
    SECURITY_INFORMATION Info = LABEL_SECURITY_INFORMATION | (g_Audit ? SACL_SECURITY_INFORMATION : 0);
    DWORD Error;

    Text[0] = UNICODE_NULL;
    Path(P, Name);
    Error = GetNamedSecurityInfoW(P, SE_FILE_OBJECT, Info, NULL, NULL, NULL, NULL, &Sd);
    ok(Error == ERROR_SUCCESS, "Reading the label of %ls failed: %lu\n", Name, Error);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1, Info, &String, NULL))
    {
        StringCchCopyW(Text, Count, String);
        LocalFree(String);
    }
    LocalFree(Sd);
    return Text[0] != UNICODE_NULL;
}

static void Cleanup(void)
{
    WCHAR P[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE Search;

    _snwprintf(P, _countof(P), L"%ls\\*", g_Dir);
    Search = FindFirstFileW(P, &Find);
    if (Search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Find.cFileName[0] != L'.')
            {
                _snwprintf(P, _countof(P), L"%ls\\%ls", g_Dir, Find.cFileName);
                SetFileAttributesW(P, FILE_ATTRIBUTE_NORMAL);
                if (!DeleteFileW(P))
                    RemoveDirectoryW(P);
            }
        } while (FindNextFileW(Search, &Find));
        FindClose(Search);
    }
}

/* The access list as SDDL text of "D:..." */
static BOOL GetDacl(PCWSTR Name, PWSTR Text, ULONG Count)
{
    WCHAR P[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PWSTR String = NULL;

    Text[0] = UNICODE_NULL;
    Path(P, Name);
    if (GetNamedSecurityInfoW(P, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &Sd) != ERROR_SUCCESS)
        return FALSE;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &String, NULL))
    {
        StringCchCopyW(Text, Count, String);
        LocalFree(String);
    }
    LocalFree(Sd);
    return Text[0] != UNICODE_NULL;
}

static BOOL SetDacl(PCWSTR Name, PCWSTR Sddl)
{
    WCHAR P[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;
    DWORD Error = ERROR_INVALID_DATA;

    Path(P, Name);
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL) &&
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present)
    {
        Error = SetNamedSecurityInfoW(P, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                      NULL, NULL, Dacl, NULL);
    }
    if (Sd)
        LocalFree(Sd);
    ok(Error == ERROR_SUCCESS, "Setting the access list of %ls failed: %lu\n", Name, Error);
    return Error == ERROR_SUCCESS;
}


/* A ReplaceFile that fails: Case 0, the backup name is a directory: the replacement under its own name has what the
   replaced file had; Case 1, the replaced file is held open without delete sharing: nothing is written and the call fails */
static void RunFailing(int Case)
{
    WCHAR Target[MAX_PATH], Source[MAX_PATH], Backup[MAX_PATH], Before[512], After[512], DaclBefore[512], DaclAfter[512], DaclTarget[512];
    DWORD AttrBefore, AttrAfter, Error;
    HANDLE Hold = INVALID_HANDLE_VALUE;
    BOOL Ok;
    const DWORD Mask = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE;

    Path(Target, L"ftarget.txt");
    Path(Source, L"fsource.txt");
    Path(Backup, L"fbackup");
    Cleanup();
    if (!MakeFile(L"ftarget.txt") || !MakeFile(L"fsource.txt") ||
        !SetSacl(L"ftarget.txt", g_Audit ? L"S:" TARGET_LABEL TARGET_AUDIT : L"S:" TARGET_LABEL) ||
        !SetSacl(L"fsource.txt", g_Audit ? L"S:" SOURCE_LABEL SOURCE_AUDIT : L"S:" SOURCE_LABEL) ||
        !SetDacl(L"ftarget.txt", L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;WD)") ||
        !SetDacl(L"fsource.txt", L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFW;;;WD)"))
    {
        skip("The files for the failing call cannot be made\n");
        return;
    }
    SetFileAttributesW(Source, FILE_ATTRIBUTE_HIDDEN);
    if (Case == 0)
    {
        if (!CreateDirectoryW(Backup, NULL))
        {
            skip("Cannot create %ls\n", Backup);
            return;
        }
    }
    else
    {
        Hold = CreateFileW(Target, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Hold == INVALID_HANDLE_VALUE)
        {
            skip("Cannot hold the target\n");
            return;
        }
    }
    GetSacl(L"fsource.txt", Before, _countof(Before));
    GetDacl(L"fsource.txt", DaclBefore, _countof(DaclBefore));
    GetDacl(L"ftarget.txt", DaclTarget, _countof(DaclTarget));
    AttrBefore = GetFileAttributesW(Source) & Mask;
    SetLastError(0xdeadbeef);
    Ok = ReplaceFileW(Target, Source, Case == 0 ? Backup : NULL, 0, NULL, NULL);
    Error = GetLastError();
    ok(!Ok, "Case %d: ReplaceFile succeeded\n", Case);
    GetSacl(L"fsource.txt", After, _countof(After));
    GetDacl(L"fsource.txt", DaclAfter, _countof(DaclAfter));
    AttrAfter = GetFileAttributesW(Source) & Mask;
    if (Case == 0)
    {
        ok(Error == ERROR_UNABLE_TO_REMOVE_REPLACED, "Case 0: error %lu\n", Error);
        /* what the replaced file had is on the replacement: access list and label, and not hidden */
        ok(wcsstr(After, L"ML;;NW;;;HI") != NULL, "Case 0: the label of the replacement is not the replaced file's: %ls\n", After);
        ok(wcscmp(DaclAfter, DaclTarget) == 0, "Case 0: the access list of the replacement is not the replaced file's: %ls, expected %ls\n", DaclAfter, DaclTarget);
        ok((AttrAfter & FILE_ATTRIBUTE_HIDDEN) == 0, "Case 0: the replacement is still hidden: %lx\n", AttrAfter);
    }
    else
    {
        ok(Error == ERROR_SHARING_VIOLATION, "Case 1: error %lu\n", Error);
        ok(wcscmp(Before, After) == 0, "Case 1: the label or audit list of the replacement changed: %ls, then %ls\n", Before, After);
        ok(wcscmp(DaclBefore, DaclAfter) == 0, "Case 1: the access list of the replacement changed: %ls, then %ls\n", DaclBefore, DaclAfter);
        ok(AttrBefore == AttrAfter, "Case 1: the attributes of the replacement changed: %lx, then %lx\n", AttrBefore, AttrAfter);
    }
    if (Hold != INVALID_HANDLE_VALUE)
        CloseHandle(Hold);
    RemoveDirectoryW(Backup);
}

/* A replaced file without a label leaves the replacement's label */
static void RunNoLabel(BOOL Replace)
{
    const char *Call = Replace ? "ReplaceFile" : "MoveFileEx";
    WCHAR Target[MAX_PATH], Source[MAX_PATH], After[512];
    BOOL Ok;

    Path(Target, L"ntarget.txt");
    Path(Source, L"nsource.txt");
    Cleanup();
    if (!MakeFile(L"ntarget.txt") || !MakeFile(L"nsource.txt") || !SetSaclInfo(L"nsource.txt", L"S:" SOURCE_LABEL, LABEL_SECURITY_INFORMATION))
    {
        skip("%s: the files cannot be made\n", Call);
        return;
    }
    Ok = Replace ? ReplaceFileW(Target, Source, NULL, 0, NULL, NULL) : MoveFileExW(Source, Target, MOVEFILE_REPLACE_EXISTING);
    ok(Ok, "%s failed: %lu\n", Call, GetLastError());
    if (Ok && GetSacl(L"ntarget.txt", After, _countof(After)))
        ok(wcsstr(After, L"ML;;NW;;;LW") != NULL, "%s: the label of the replacement is not kept: %ls\n", Call, After);
}

/* The replaced file has only a label, or only an audit entry; the replacement has the other kind or both */
static void RunMixed(void)
{
    static const struct { PCWSTR Target, Source; SECURITY_INFORMATION TargetInfo, SourceInfo; BOOL WantLabel, WantAudit; } Cases[4] = {
        { L"S:" TARGET_LABEL, L"S:" SOURCE_AUDIT, LABEL_SECURITY_INFORMATION, SACL_SECURITY_INFORMATION, TRUE, FALSE },
        { L"S:" TARGET_AUDIT, L"S:" SOURCE_LABEL, SACL_SECURITY_INFORMATION, LABEL_SECURITY_INFORMATION, FALSE, TRUE },
        { L"S:" TARGET_LABEL, L"S:" SOURCE_LABEL SOURCE_AUDIT, LABEL_SECURITY_INFORMATION, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, TRUE, FALSE },
        { L"S:" TARGET_AUDIT, L"S:" SOURCE_LABEL SOURCE_AUDIT, SACL_SECURITY_INFORMATION, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, FALSE, TRUE } };
    WCHAR Target[MAX_PATH], Source[MAX_PATH], After[512];
    int i;

    for (i = 0; i < 4; i++)
    {
        BOOL Ok;

        Path(Target, L"mtarget.txt");
        Path(Source, L"msource.txt");
        Cleanup();
        if (!MakeFile(L"mtarget.txt") || !MakeFile(L"msource.txt") ||
            !SetSaclInfo(L"mtarget.txt", Cases[i].Target, Cases[i].TargetInfo) || !SetSaclInfo(L"msource.txt", Cases[i].Source, Cases[i].SourceInfo))
        {
            skip("Mixed case %d: the files cannot be made\n", i);
            continue;
        }
        Ok = ReplaceFileW(Target, Source, NULL, 0, NULL, NULL);
        ok(Ok, "Mixed case %d: ReplaceFile failed: %lu\n", i, GetLastError());
        if (!Ok || !GetSacl(L"mtarget.txt", After, _countof(After)))
            continue;
        /* only what the replaced file had: the replacement's label and audit entries of the other kind are gone */
        ok((wcsstr(After, L"ML;;NW;;;HI") != NULL) == Cases[i].WantLabel, "Mixed case %d: label HI: %ls\n", i, After);
        ok(wcsstr(After, L"ML;;NW;;;LW") == NULL, "Mixed case %d: the replacement's label is still there: %ls\n", i, After);
        ok((wcsstr(After, L"AU;SAFA;FA;;;WD") != NULL) == Cases[i].WantAudit, "Mixed case %d: audit of the replaced file: %ls\n", i, After);
        ok(wcsstr(After, L"AU;FA;FA;;;BU") == NULL, "Mixed case %d: the replacement's audit entry is still there: %ls\n", i, After);
    }
}

/* The ordinary call: the content is the replacement's, the access list and the hidden attribute are the replaced file's */
static void RunPlain(BOOL WithBackup)
{
    WCHAR Target[MAX_PATH], Source[MAX_PATH], Backup[MAX_PATH], Text[512], Expected[512];
    const char *Call = WithBackup ? "ReplaceFile with a backup" : "ReplaceFile";
    char Data[16] = { 0 };
    DWORD Read = 0;
    HANDLE File;
    BOOL Ok;

    Path(Target, L"ptarget.txt");
    Path(Source, L"psource.txt");
    Path(Backup, L"pbackup.txt");
    Cleanup();
    if (!MakeFile(L"ptarget.txt") || !MakeFile(L"psource.txt") ||
        !SetDacl(L"ptarget.txt", L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;WD)") ||
        !SetDacl(L"psource.txt", L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFW;;;WD)"))
    {
        skip("%s: the files cannot be made\n", Call);
        return;
    }
    File = CreateFileW(Source, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, "source", 6, &Read, NULL);
        CloseHandle(File);
    }
    SetFileAttributesW(Target, FILE_ATTRIBUTE_HIDDEN);
    GetDacl(L"ptarget.txt", Expected, _countof(Expected));
    Ok = ReplaceFileW(Target, Source, WithBackup ? Backup : NULL, 0, NULL, NULL);
    ok(Ok, "%s failed: %lu\n", Call, GetLastError());
    if (!Ok)
        return;
    ok(GetFileAttributesW(Source) == INVALID_FILE_ATTRIBUTES, "%s: the replacement name is still there\n", Call);
    ok((GetFileAttributesW(Target) & FILE_ATTRIBUTE_HIDDEN) != 0, "%s: the result is not hidden\n", Call);
    GetDacl(L"ptarget.txt", Text, _countof(Text));
    ok(wcscmp(Text, Expected) == 0, "%s: the access list is not the one of the replaced file: %ls, expected %ls\n", Call, Text, Expected);
    File = CreateFileW(Target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "%s: the result cannot be opened: %lu\n", Call, GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        ReadFile(File, Data, sizeof(Data) - 1, &Read, NULL);
        CloseHandle(File);
        ok(Read == 6 && !memcmp(Data, "source", 6), "%s: the content is not the replacement's (%lu bytes)\n", Call, Read);
    }
    if (WithBackup)
        ok(GetFileAttributesW(Backup) != INVALID_FILE_ATTRIBUTES, "%s: the backup is missing\n", Call);
}

static void Run(BOOL Replace)
{
    const char *Call = Replace ? "ReplaceFile" : "MoveFileEx";
    WCHAR Target[MAX_PATH], Source[MAX_PATH], After[512];
    BOOL Ok;
    PCWSTR WantLabel = Replace ? L"ML;;NW;;;HI" : L"ML;;NW;;;LW";
    PCWSTR OtherLabel = Replace ? L"ML;;NW;;;LW" : L"ML;;NW;;;HI";
    PCWSTR WantAudit = Replace ? L"AU;SAFA;FA;;;WD" : L"AU;FA;FA;;;BU";
    PCWSTR OtherAudit = Replace ? L"AU;FA;FA;;;BU" : L"AU;SAFA;FA;;;WD";

    Path(Target, L"target.txt");
    Path(Source, L"source.txt");
    Cleanup();
    if (!MakeFile(L"target.txt") || !MakeFile(L"source.txt"))
        return;
    if (!SetSacl(L"target.txt", g_Audit ? L"S:" TARGET_LABEL TARGET_AUDIT : L"S:" TARGET_LABEL) ||
        !SetSacl(L"source.txt", g_Audit ? L"S:" SOURCE_LABEL SOURCE_AUDIT : L"S:" SOURCE_LABEL))
    {
        skip("%s: the labels cannot be set\n", Call);
        return;
    }
    if (Replace)
        Ok = ReplaceFileW(Target, Source, NULL, 0, NULL, NULL);
    else
        Ok = MoveFileExW(Source, Target, MOVEFILE_REPLACE_EXISTING);
    ok(Ok, "%s failed: %lu\n", Call, GetLastError());
    if (!Ok)
        return;
    ok(GetFileAttributesW(Source) == INVALID_FILE_ATTRIBUTES, "%s: the source name is still there\n", Call);
    if (!GetSacl(L"target.txt", After, _countof(After)))
        return;
    ok(wcsstr(After, WantLabel) != NULL, "%s: the label is not the one of the %s: %ls\n", Call,
       Replace ? "replaced file" : "moved file", After);
    ok(wcsstr(After, OtherLabel) == NULL, "%s: the label is the one of the %s: %ls\n", Call,
       Replace ? "replacement" : "target", After);
    if (g_Audit)
    {
        ok(wcsstr(After, WantAudit) != NULL, "%s: the audit entry is not the one of the %s: %ls\n", Call,
           Replace ? "replaced file" : "moved file", After);
        ok(wcsstr(After, OtherAudit) == NULL, "%s: the audit entry is the one of the %s: %ls\n", Call,
           Replace ? "replacement" : "target", After);
    }
}

static BOOL FileHasContent(PCWSTR Name, const char *Text)
{
    WCHAR P[MAX_PATH];
    char Buffer[16] = "";
    DWORD Read = 0;
    HANDLE File;

    Path(P, Name);
    File = CreateFileW(P, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    ReadFile(File, Buffer, sizeof(Buffer) - 1, &Read, NULL);
    CloseHandle(File);
    return Read == strlen(Text) && memcmp(Buffer, Text, Read) == 0;
}

static void WriteContent(PCWSTR Name, const char *Text)
{
    WCHAR P[MAX_PATH];
    DWORD Written;
    HANDLE File;

    Path(P, Name);
    File = CreateFileW(P, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Text, (DWORD)strlen(Text), &Written, NULL);
        CloseHandle(File);
    }
}

/* A backup name the replaced file cannot be moved to: Case 0, in a directory that does not exist; 1, an existing
   read-only file; 2, an existing file held open without sharing. Windows 10 (19045): error 1175 each time, the
   replaced file stays under its name and the replacement under its own, the existing backup file is not changed */
static void RunBackupFails(int Case)
{
    WCHAR Target[MAX_PATH], Source[MAX_PATH], Backup[MAX_PATH];
    HANDLE Hold = INVALID_HANDLE_VALUE;
    BOOL Ok;
    DWORD Error;

    Path(Target, L"btarget.txt");
    Path(Source, L"bsource.txt");
    Cleanup();
    if (Case == 0)
        Path(Backup, L"nodir\\bbackup.txt");
    else
        Path(Backup, L"bbackup.txt");
    WriteContent(L"btarget.txt", "TARGET");
    WriteContent(L"bsource.txt", "SOURCE");
    if (Case != 0)
        WriteContent(L"bbackup.txt", "BACKUP");
    if (Case == 1)
        SetFileAttributesW(Backup, FILE_ATTRIBUTE_READONLY);
    if (Case == 2)
    {
        Hold = CreateFileW(Backup, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (Hold == INVALID_HANDLE_VALUE)
        {
            skip("Cannot hold the backup file\n");
            return;
        }
    }
    SetLastError(0xdeadbeef);
    Ok = ReplaceFileW(Target, Source, Backup, 0, NULL, NULL);
    Error = GetLastError();
    ok(!Ok, "Backup case %d: ReplaceFile succeeded\n", Case);
    ok(Error == ERROR_UNABLE_TO_REMOVE_REPLACED, "Backup case %d: error %lu\n", Case, Error);
    ok(FileHasContent(L"btarget.txt", "TARGET"), "Backup case %d: the replaced file is not under its name\n", Case);
    ok(GetFileAttributesW(Source) != INVALID_FILE_ATTRIBUTES, "Backup case %d: the replacement is gone from its name\n", Case);
    if (Hold != INVALID_HANDLE_VALUE)
        CloseHandle(Hold);
    if (Case != 0)
    {
        ok(FileHasContent(L"bbackup.txt", "BACKUP"), "Backup case %d: the existing backup file changed\n", Case);
        SetFileAttributesW(Backup, FILE_ATTRIBUTE_NORMAL);
    }
}

/* The same name for the replaced file and the replacement: error 32 with a backup name and without; the file stays
   (Windows 10, 19045) */
static void RunSameName(BOOL WithBackup)
{
    WCHAR Name[MAX_PATH], Backup[MAX_PATH];
    BOOL Ok;
    DWORD Error;

    Path(Name, L"same.txt");
    Path(Backup, L"sbackup.txt");
    Cleanup();
    WriteContent(L"same.txt", "ONEFILE");
    SetLastError(0xdeadbeef);
    Ok = ReplaceFileW(Name, Name, WithBackup ? Backup : NULL, 0, NULL, NULL);
    Error = GetLastError();
    ok(!Ok, "Same name, backup %d: ReplaceFile succeeded\n", WithBackup);
    ok(Error == ERROR_SHARING_VIOLATION, "Same name, backup %d: error %lu\n", WithBackup, Error);
    ok(FileHasContent(L"same.txt", "ONEFILE"), "Same name, backup %d: the file changed\n", WithBackup);
    ok(GetFileAttributesW(Backup) == INVALID_FILE_ATTRIBUTES, "Same name, backup %d: the backup name exists\n", WithBackup);
}

/* The backup name is the replacement's own name: error 1175 each time (Windows 10, 19045), the replaced file stays under its
   name, the replacement under its own with the replaced file's access list when it was given one. Case 0: same spelling, 1:
   the name in upper case, 2: two plain files, 3: the name in the \\?\ form, 4: the 8.3 spelling of the name (also 1175 on
   Windows 10, 19045) */
static void RunBackupIsReplacement(int Case)
{
    WCHAR Target[MAX_PATH], Source[MAX_PATH], Backup[MAX_PATH], DaclTarget[512], DaclAfter[512];
    BOOL Ok;
    DWORD Error;
    const WCHAR *SourceName = Case == 4 ? L"usource with a long name.txt" : L"usource.txt";

    Path(Target, L"utarget.txt");
    Path(Source, SourceName);
    Path(Backup, Case == 1 ? L"USOURCE.TXT" : SourceName);
    Cleanup();
    WriteContent(L"utarget.txt", "TARGET");
    WriteContent(SourceName, "SOURCE");
    if (Case == 3)
        _snwprintf(Backup, _countof(Backup), L"\\\\?\\%ls", Source);
    if (Case == 4 && (!GetShortPathNameW(Source, Backup, _countof(Backup)) || !wcscmp(Backup, Source)))
    {
        skip("The volume gives the replacement no 8.3 name\n");
        return;
    }
    if (Case != 2 && (!SetDacl(L"utarget.txt", L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;WD)") ||
                      !SetDacl(SourceName, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFW;;;WD)")))
    {
        skip("The files cannot be made\n");
        return;
    }
    GetDacl(L"utarget.txt", DaclTarget, _countof(DaclTarget));
    SetLastError(0xdeadbeef);
    Ok = ReplaceFileW(Target, Source, Backup, 0, NULL, NULL);
    Error = GetLastError();
    ok(!Ok, "Backup is the replacement, case %d: ReplaceFile succeeded\n", Case);
    ok(Error == ERROR_UNABLE_TO_REMOVE_REPLACED, "Backup is the replacement, case %d: error %lu\n", Case, Error);
    ok(FileHasContent(L"utarget.txt", "TARGET"), "Backup is the replacement, case %d: the replaced file is not under its name\n", Case);
    ok(FileHasContent(SourceName, "SOURCE"), "Backup is the replacement, case %d: the replacement is not under its own name\n", Case);
    if (Case != 2)
    {
        GetDacl(SourceName, DaclAfter, _countof(DaclAfter));
        ok(wcscmp(DaclTarget, DaclAfter) == 0, "Backup is the replacement, case %d: the access list of the replacement is %ls, expected %ls\n",
           Case, DaclAfter, DaclTarget);
    }
}

/* The backup name is the 8.3 name of the replacement, which has one link or two: error 1175 each time and nothing
   changes, the replaced file under its name, the replacement under its long name, the second link with its
   content (Windows 10, 19045) */
static void RunBackupIsShortName(int Links)
{
    WCHAR Target[MAX_PATH], Source[MAX_PATH], Other[MAX_PATH], Backup[MAX_PATH];
    const WCHAR *SourceName = L"vsource with a long name.txt";
    BOOL Ok;
    DWORD Error;

    Path(Target, L"vtarget.txt");
    Path(Source, SourceName);
    Path(Other, L"vother.txt");
    Cleanup();
    WriteContent(L"vtarget.txt", "TARGET");
    WriteContent(SourceName, "SOURCE");
    if (!GetShortPathNameW(Source, Backup, _countof(Backup)) || !wcscmp(Backup, Source))
    {
        skip("The volume gives the replacement no 8.3 name\n");
        return;
    }
    if (Links == 2 && !CreateHardLinkW(Other, Source, NULL))
    {
        skip("The volume has no hard links: %lu\n", GetLastError());
        return;
    }
    SetLastError(0xdeadbeef);
    Ok = ReplaceFileW(Target, Source, Backup, 0, NULL, NULL);
    Error = GetLastError();
    ok(!Ok, "Backup is the short name, %d links: ReplaceFile succeeded\n", Links);
    ok(Error == ERROR_UNABLE_TO_REMOVE_REPLACED, "Backup is the short name, %d links: error %lu\n", Links, Error);
    ok(FileHasContent(L"vtarget.txt", "TARGET"), "Backup is the short name, %d links: the replaced file is not under its name\n", Links);
    ok(FileHasContent(SourceName, "SOURCE"), "Backup is the short name, %d links: the replacement is not under its own name\n", Links);
    if (Links == 2)
        ok(FileHasContent(L"vother.txt", "SOURCE"), "Backup is the short name, 2 links: the second link changed\n");
}

START_TEST(ReplaceFileSecurity)
{
    WCHAR Temp[MAX_PATH];

    g_Audit = EnableSecurityPrivilege();
    GetTempPathW(_countof(Temp), Temp);
    _snwprintf(g_Dir, _countof(g_Dir), L"%lsrfsec%lu", Temp, GetCurrentProcessId());
    if (!CreateDirectoryW(g_Dir, NULL))
    {
        skip("Cannot create %ls: %lu\n", g_Dir, GetLastError());
        return;
    }
    if (!g_Audit)
        skip("SeSecurityPrivilege cannot be switched on: only the label is tested\n");

    Run(FALSE);
    Run(TRUE);
    RunPlain(FALSE);
    RunPlain(TRUE);
    RunFailing(0);
    RunFailing(1);
    RunBackupFails(0);
    RunBackupFails(1);
    RunBackupFails(2);
    RunSameName(FALSE);
    RunSameName(TRUE);
    RunBackupIsReplacement(0);
    RunBackupIsReplacement(1);
    RunBackupIsReplacement(2);
    RunBackupIsReplacement(3);
    RunBackupIsReplacement(4);
    RunBackupIsShortName(1);
    RunBackupIsShortName(2);
    RunNoLabel(FALSE);
    RunNoLabel(TRUE);
    if (g_Audit)
        RunMixed();
    if (g_Audit)
    {
        /* Without the privilege ReplaceFile still gives the label of the replaced file (measured); the privilege cannot be
           switched on again in this process */
        RemoveSecurityPrivilege();
        g_Audit = FALSE;
        Run(FALSE);
        Run(TRUE);
    }

    Cleanup();
    RemoveDirectoryW(g_Dir);
}
