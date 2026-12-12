/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CreateFile with FILE_FLAG_BACKUP_SEMANTICS alone asks for backup intent
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Rows measured on Windows 10: a directory whose DACL grants the caller nothing (only SYSTEM) opens for READ_CONTROL only, or
 * for generic read, or to list it, with FILE_FLAG_BACKUP_SEMANTICS when SeBackupPrivilege is enabled in the token; with the
 * privilege disabled, or without the flag, the open is refused (5).
 */

#include "precomp.h"
#include <sddl.h>

static BOOL SetBackupPrivilege(BOOL Enable)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Tp;
    BOOL Ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token)) return FALSE;
    Tp.PrivilegeCount = 1;
    Tp.Privileges[0].Attributes = Enable ? SE_PRIVILEGE_ENABLED : 0;
    Ok = LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Tp.Privileges[0].Luid) &&
         AdjustTokenPrivileges(Token, FALSE, &Tp, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ok;
}

static DWORD OpenDir(PCWSTR Path, DWORD Access, DWORD Flags)
{
    HANDLE H = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, Flags, NULL);
    DWORD Error;

    if (H == INVALID_HANDLE_VALUE) return GetLastError();
    Error = ERROR_SUCCESS;
    CloseHandle(H);
    return Error;
}

START_TEST(CreateFileBackupIntent)
{
    WCHAR Dir[MAX_PATH];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    PSECURITY_DESCRIPTOR Sd;
    BOOL HavePrivilege;

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    lstrcatW(Dir, L"cfbi_dir");
    RemoveDirectoryW(Dir);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAD:P(A;OICI;FA;;;SY)", SDDL_REVISION_1, &Sd, NULL))
    {
        skip("no security descriptor (%lu)\n", GetLastError());
        return;
    }
    Sa.lpSecurityDescriptor = Sd;
    if (!CreateDirectoryW(Dir, &Sa))
    {
        skip("no directory (%lu)\n", GetLastError());
        LocalFree(Sd);
        return;
    }
    LocalFree(Sd);

    HavePrivilege = SetBackupPrivilege(TRUE);
    if (!HavePrivilege)
        skip("the token has no SeBackupPrivilege\n");
    else
    {
        ok_dec(OpenDir(Dir, READ_CONTROL, FILE_FLAG_BACKUP_SEMANTICS), ERROR_SUCCESS);
        ok_dec(OpenDir(Dir, GENERIC_READ, FILE_FLAG_BACKUP_SEMANTICS), ERROR_SUCCESS);
        ok_dec(OpenDir(Dir, FILE_LIST_DIRECTORY, FILE_FLAG_BACKUP_SEMANTICS), ERROR_SUCCESS);
        /* the privilege is only used with the flag */
        ok_dec(OpenDir(Dir, READ_CONTROL, 0), ERROR_ACCESS_DENIED);
    }
    SetBackupPrivilege(FALSE);
    ok_dec(OpenDir(Dir, READ_CONTROL, FILE_FLAG_BACKUP_SEMANTICS), ERROR_ACCESS_DENIED);
    ok_dec(OpenDir(Dir, GENERIC_READ, FILE_FLAG_BACKUP_SEMANTICS), ERROR_ACCESS_DENIED);
    ok_dec(OpenDir(Dir, FILE_LIST_DIRECTORY, FILE_FLAG_BACKUP_SEMANTICS), ERROR_ACCESS_DENIED);

    /* a directory the caller owns again: the owner may always set a DACL, then remove it */
    SetBackupPrivilege(TRUE);
    {
        PSECURITY_DESCRIPTOR All;

        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &All, NULL))
        {
            SetFileSecurityW(Dir, DACL_SECURITY_INFORMATION, All);
            LocalFree(All);
        }
    }
    SetBackupPrivilege(FALSE);
    RemoveDirectoryW(Dir);
}
