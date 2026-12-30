/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An open that replaces an existing file needs the rights to do that, also when it asks for less
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * "ntdll_apitest NtCreateFileReplace <directory>..." runs in the directories named. Without one the directory for
 * temporary files is used. A volume without access lists is skipped.
 *
 * Measured on NTFS of Windows 10 22H2 (build 19045, 2026-12-30), the same for 32 and 64 bit.
 */

#include "precomp.h"

#include <sddl.h>

#define ATTRIBUTE_RIGHTS (FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES)
#define OVERWRITE_RIGHTS (FILE_WRITE_DATA | ATTRIBUTE_RIGHTS)

static WCHAR DirectoryPath[MAX_PATH], FilePath[MAX_PATH];
static ULONG CreateOptions;
static BOOL UsePrivileges;
static BOOL IsNtfs;

/* The privileges to back up and restore, FALSE when the token does not have them */
static
BOOL
SetPrivileges(
    BOOLEAN Enable)
{
    BOOLEAN Dummy;

    return NT_SUCCESS(RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Enable, FALSE, &Dummy)) &&
           NT_SUCCESS(RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Enable, FALSE, &Dummy));
}

/* Rights for everyone, nobody has others */
static
BOOL
SetRights(
    PCWSTR Path,
    ACCESS_MASK Rights)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    WCHAR Sddl[64];
    BOOL Ret;

    StringCchPrintfW(Sddl, _countof(Sddl), L"D:P(A;;0x%lx;;;WD)", Rights);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return FALSE;
    Ret = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Descriptor);
    LocalFree(Descriptor);
    return Ret;
}

static
BOOL
MakeFile(
    PCWSTR Path)
{
    HANDLE Handle;
    DWORD Written = 0;

    Handle = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(Handle, "data", 4, &Written, NULL);
    CloseHandle(Handle);
    return Written == 4;
}

static
VOID
TestReplace(
    ACCESS_MASK Rights,
    PCWSTR Stream,
    ACCESS_MASK Desired,
    ULONG Disposition,
    BOOL Allowed,
    BOOL DiffersOnOurNtfs)
{
    OBJECT_ATTRIBUTES Attributes;
    OBJECT_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING NtPath;
    LARGE_INTEGER Size;
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    NTSTATUS Status;

    winetest_push_context("rights %lx%S, asked for %lx, disposition %lu, options %lx", Rights, Stream, Desired, Disposition, CreateOptions);
    StringCchPrintfW(Path, _countof(Path), L"%s%s", FilePath, Stream);
    ok(MakeFile(FilePath) && (!Stream[0] || MakeFile(Path)) && SetRights(FilePath, Rights),
       "Cannot make the file (%lu)\n", GetLastError());

    ok(RtlDosPathNameToNtPathName_U(Path, &NtPath, NULL, NULL), "No path\n");
    InitializeObjectAttributes(&Attributes, &NtPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* Only for this open, the privileges change other calls too */
    if (UsePrivileges)
        SetPrivileges(TRUE);
    Status = NtCreateFile(&Handle, Desired | SYNCHRONIZE, &Attributes, &Iosb, NULL, 0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, Disposition,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | CreateOptions, NULL, 0);
    SetPrivileges(FALSE);
    RtlFreeUnicodeString(&NtPath);
    todo_ros_if(DiffersOnOurNtfs && IsNtfs)
        ok(Status == (Allowed ? STATUS_SUCCESS : STATUS_ACCESS_DENIED), "The status is 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        /* The handle has what was asked for and no more */
        Status = NtQueryObject(Handle, ObjectBasicInformation, &Basic, sizeof(Basic), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Basic.GrantedAccess == (Desired | SYNCHRONIZE), "The handle has access %lx\n", Basic.GrantedAccess);
        NtClose(Handle);
    }

    /* The owner can open the file up again */
    ok(SetRights(FilePath, FILE_ALL_ACCESS), "Cannot set the rights (%lu)\n", GetLastError());
    Size.QuadPart = -1;
    Handle = CreateFileW(Path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Handle != INVALID_HANDLE_VALUE)
    {
        GetFileSizeEx(Handle, &Size);
        CloseHandle(Handle);
    }
    todo_ros_if(DiffersOnOurNtfs && IsNtfs)
        ok(Size.QuadPart == (Allowed ? 0 : 4), "The file has %ld bytes\n", (LONG)Size.QuadPart);
    ok(DeleteFileW(FilePath), "Cannot delete the file (%lu)\n", GetLastError());
    winetest_pop_context();
}

static
VOID
TestRights(
    ACCESS_MASK Desired)
{
    static const ULONG Overwrite[] = { FILE_OVERWRITE, FILE_OVERWRITE_IF };
    UINT i;

    ok(SetRights(DirectoryPath, FILE_ALL_ACCESS & ~FILE_DELETE_CHILD), "Cannot set the rights (%lu)\n", GetLastError());
    for (i = 0; i < _countof(Overwrite); i++)
    {
        TestReplace(FILE_GENERIC_READ, L"", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_EA, L"", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, L"", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | FILE_APPEND_DATA | ATTRIBUTE_RIGHTS, L"", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | DELETE, L"", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS, L"", Desired, Overwrite[i], TRUE, FALSE);
        TestReplace(FILE_GENERIC_READ, L":s", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | DELETE, L":s", Desired, Overwrite[i], FALSE, FALSE);
        TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS, L":s", Desired, Overwrite[i], TRUE, FALSE);
    }
    TestReplace(FILE_GENERIC_READ, L"", Desired, FILE_SUPERSEDE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS, L"", Desired, FILE_SUPERSEDE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ | DELETE, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | DELETE, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS | DELETE, L"", Desired, FILE_SUPERSEDE, TRUE, FALSE);
    /* A stream needs only DELETE */
    TestReplace(FILE_GENERIC_READ, L":s", Desired, FILE_SUPERSEDE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS, L":s", Desired, FILE_SUPERSEDE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ | DELETE, L":s", Desired, FILE_SUPERSEDE, TRUE, FALSE);

    /* FILE_DELETE_CHILD on the directory stands for DELETE on the file, not for the other rights */
    ok(SetRights(DirectoryPath, FILE_ALL_ACCESS), "Cannot set the rights (%lu)\n", GetLastError());
    TestReplace(FILE_GENERIC_READ, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_EA, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | DELETE, L"", Desired, FILE_SUPERSEDE, FALSE, TRUE);
    TestReplace(FILE_GENERIC_READ | ATTRIBUTE_RIGHTS, L"", Desired, FILE_SUPERSEDE, TRUE, FALSE);
    TestReplace(FILE_GENERIC_READ | OVERWRITE_RIGHTS, L"", Desired, FILE_SUPERSEDE, TRUE, FALSE);
    TestReplace(FILE_GENERIC_READ | ATTRIBUTE_RIGHTS, L"", Desired, FILE_OVERWRITE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ | ATTRIBUTE_RIGHTS, L"", Desired, FILE_OVERWRITE_IF, FALSE, FALSE);
}

static
VOID
TestPrivileges(VOID)
{
    ok(SetRights(DirectoryPath, FILE_ALL_ACCESS & ~FILE_DELETE_CHILD), "Cannot set the rights (%lu)\n", GetLastError());
    UsePrivileges = SetPrivileges(TRUE);
    SetPrivileges(FALSE);
    if (!UsePrivileges)
    {
        skip("No backup or restore privilege\n");
        return;
    }
    /* Without backup intent they change nothing */
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_SUPERSEDE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_OVERWRITE, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_OVERWRITE_IF, FALSE, FALSE);

    CreateOptions = FILE_OPEN_FOR_BACKUP_INTENT;
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_SUPERSEDE, TRUE, TRUE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_OVERWRITE, TRUE, TRUE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA, FILE_OVERWRITE_IF, FALSE, FALSE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA | OVERWRITE_RIGHTS | DELETE, FILE_SUPERSEDE, TRUE, FALSE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA | OVERWRITE_RIGHTS | DELETE, FILE_OVERWRITE, TRUE, FALSE);
    TestReplace(FILE_GENERIC_READ, L"", FILE_READ_DATA | OVERWRITE_RIGHTS | DELETE, FILE_OVERWRITE_IF, TRUE, FALSE);
    CreateOptions = 0;
    UsePrivileges = FALSE;
}

static
VOID
TestDirectory(
    PCWSTR Directory)
{
    WCHAR Root[4], FsName[32] = L"";
    DWORD Flags = 0;

    StringCchPrintfW(Root, _countof(Root), L"%.3s", Directory);
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, FsName, _countof(FsName)) || !(Flags & FILE_PERSISTENT_ACLS))
    {
        skip("No access lists in %S (%S)\n", Directory, FsName);
        return;
    }
    trace("%S: %S\n", Directory, FsName);
    IsNtfs = !wcscmp(FsName, L"NTFS");
    StringCchPrintfW(DirectoryPath, _countof(DirectoryPath), L"%s\\replace%lu.tmp", Directory, GetCurrentProcessId());
    StringCchPrintfW(FilePath, _countof(FilePath), L"%s\\file.txt", DirectoryPath);
    ok(CreateDirectoryW(DirectoryPath, NULL), "Cannot make the directory (%lu)\n", GetLastError());

    TestRights(0);
    TestRights(FILE_READ_DATA);
    TestPrivileges();

    ok(SetRights(DirectoryPath, FILE_ALL_ACCESS) && RemoveDirectoryW(DirectoryPath), "The directory stays (%lu)\n", GetLastError());
}

START_TEST(NtCreateFileReplace)
{
    WCHAR Directory[MAX_PATH];
    char **Argv;
    int Argc, i;

    Argc = winetest_get_mainargs(&Argv);
    for (i = 2; i < Argc; i++)
    {
        StringCchPrintfW(Directory, _countof(Directory), L"%hs", Argv[i]);
        TestDirectory(Directory);
    }
    if (Argc <= 2)
    {
        GetTempPathW(_countof(Directory), Directory);
        TestDirectory(Directory);
    }
}
