/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A file opened with FILE_OPEN_FOR_BACKUP_INTENT can be used with the access that the backup
 *              and restore privileges grant
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * "ntdll_apitest NtOpenFileBackupIntent <directory>..." runs in the directories named, on any file system.
 * Without one the directory for temporary files is used. The checks that need access lists are skipped on a
 * volume without them.
 */

#include "precomp.h"

#include <sddl.h>

/* Only the system has access, so an administrator needs the privileges */
#define CLOSED_SDDL L"D:P(A;;FA;;;SY)"

static WCHAR FilePath[MAX_PATH];

static
BOOL
SetPrivilege(
    PCWSTR Name,
    BOOL Enable)
{
    TOKEN_PRIVILEGES Privileges = { 1 };
    HANDLE Token;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Privileges.Privileges[0].Attributes = Enable ? SE_PRIVILEGE_ENABLED : 0;
    Ret = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
          AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ret;
}

static
NTSTATUS
Open(
    PHANDLE Handle,
    ACCESS_MASK Access,
    ULONG Share,
    ULONG Options)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING NtPath;
    NTSTATUS Status;

    *Handle = NULL;
    if (!RtlDosPathNameToNtPathName_U(FilePath, &NtPath, NULL, NULL))
        return STATUS_NO_MEMORY;
    InitializeObjectAttributes(&Attributes, &NtPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(Handle, Access | SYNCHRONIZE, &Attributes, &Iosb, Share,
                        Options | FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    RtlFreeUnicodeString(&NtPath);
    return Status;
}

static
BOOL
MakeFile(
    PCWSTR Sddl)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security) };
    HANDLE Handle;
    DWORD Written = 0;

    if (Sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1,
                                                                      &Security.lpSecurityDescriptor, NULL))
    {
        return FALSE;
    }
    Handle = CreateFileW(FilePath, GENERIC_WRITE, 0, Sddl ? &Security : NULL, CREATE_NEW, 0, NULL);
    if (Sddl)
        LocalFree(Security.lpSecurityDescriptor);
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(Handle, "data", 4, &Written, NULL);
    CloseHandle(Handle);
    return Written == 4;
}

static
VOID
DeleteWithPrivilege(VOID)
{
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;

    Status = Open(&Handle, DELETE | FILE_WRITE_ATTRIBUTES, 0, FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtSetInformationFile(Handle, &Iosb, &Disposition, sizeof(Disposition), FileDispositionInformation);
    ok_ntstatus(Status, STATUS_SUCCESS);
    NtClose(Handle);
    ok(GetFileAttributesW(FilePath) == INVALID_FILE_ATTRIBUTES, "The file is still there\n");
}

static
VOID
TestDirectory(
    PCWSTR Directory)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    WCHAR Root[4], FsName[32] = L"";
    HANDLE Handle, Second;
    DWORD Flags = 0;
    NTSTATUS Status;
    char Buffer[8];
    BOOL Acls;

    StringCchPrintfW(Root, _countof(Root), L"%.3s", Directory);
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, FsName, _countof(FsName)))
    {
        skip("No volume information for %S (%lu)\n", Directory, GetLastError());
        return;
    }
    Acls = (Flags & FILE_PERSISTENT_ACLS) != 0;
    trace("%S: %S, %s access lists\n", Directory, FsName, Acls ? "with" : "without");
    StringCchPrintfW(FilePath, _countof(FilePath), L"%s\\backup%lu.tmp", Directory, GetCurrentProcessId());

    /* A file that everything is granted on */
    ok(MakeFile(NULL), "Cannot make the file (%lu)\n", GetLastError());
    DeleteWithPrivilege();
    SetFileAttributesW(FilePath, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(FilePath);

    /* A file that only the privileges open */
    ok(MakeFile(Acls ? CLOSED_SDDL : NULL), "Cannot make the file (%lu)\n", GetLastError());

    Status = Open(&Handle, FILE_READ_DATA | FILE_READ_ATTRIBUTES | READ_CONTROL, 0, FILE_OPEN_FOR_BACKUP_INTENT);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Offset.QuadPart = 0;
        Status = NtReadFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer), &Offset, NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Iosb.Information == 4 && !memcmp(Buffer, "data", 4), "Read %lu bytes\n", (ULONG)Iosb.Information);

        /* It shares nothing. FAT does not count what a privilege granted */
        Status = Open(&Second, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_FOR_BACKUP_INTENT);
        if (Acls)
            ok_ntstatus(Status, STATUS_SHARING_VIOLATION);
        else
            trace("A second open returns 0x%08lx\n", Status);
        if (NT_SUCCESS(Status))
            NtClose(Second);
        NtClose(Handle);
    }

    Status = Open(&Handle, FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, FILE_OPEN_FOR_BACKUP_INTENT);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Offset.QuadPart = 0;
        Status = NtWriteFile(Handle, NULL, NULL, NULL, &Iosb, "DATA", 4, &Offset, NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        RtlZeroMemory(&Basic, sizeof(Basic));
        Basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        Status = NtSetInformationFile(Handle, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtClose(Handle);
    }

    if (Acls)
    {
        /* Without backup intent the privileges give nothing */
        Status = Open(&Handle, FILE_WRITE_DATA, 0, 0);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
            NtClose(Handle);

        /* The backup privilege alone gives no write access, also not next to what it gives */
        ok(SetPrivilege(L"SeRestorePrivilege", FALSE), "Cannot disable the privilege\n");
        Status = Open(&Handle, FILE_READ_DATA | FILE_WRITE_DATA, 0, FILE_OPEN_FOR_BACKUP_INTENT);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
            NtClose(Handle);

        ok(SetPrivilege(L"SeBackupPrivilege", FALSE), "Cannot disable the privilege\n");
        Status = Open(&Handle, FILE_READ_DATA, 0, FILE_OPEN_FOR_BACKUP_INTENT);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
            NtClose(Handle);
        SetPrivilege(L"SeBackupPrivilege", TRUE);
        SetPrivilege(L"SeRestorePrivilege", TRUE);
    }

    DeleteWithPrivilege();
}

START_TEST(NtOpenFileBackupIntent)
{
    WCHAR Directory[MAX_PATH];
    char **Argv;
    int Argc, i;

    if (!SetPrivilege(L"SeBackupPrivilege", TRUE) || !SetPrivilege(L"SeRestorePrivilege", TRUE))
    {
        skip("The backup and restore privileges are needed\n");
        return;
    }

    Argc = winetest_get_mainargs(&Argv);
    if (Argc > 2)
    {
        for (i = 2; i < Argc; i++)
        {
            StringCchPrintfW(Directory, _countof(Directory), L"%hs", Argv[i]);
            TestDirectory(Directory);
        }
    }
    else
    {
        GetTempPathW(_countof(Directory), Directory);
        TestDirectory(Directory);
    }
}
