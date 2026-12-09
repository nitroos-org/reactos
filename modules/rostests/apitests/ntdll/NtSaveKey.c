/*
 * PROJECT:         ReactOS API Tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for NtSaveKey
 * PROGRAMMERS:     Aleksandar Andrejevic <theflash AT sdf DOT lonestar DOT org>
 */

#include "precomp.h"

static
NTSTATUS
OpenRegistryKeyHandle(PHANDLE KeyHandle,
                      ACCESS_MASK AccessMask,
                      PWCHAR RegistryPath)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&KeyName, RegistryPath);
    InitializeObjectAttributes(&Attributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    return NtOpenKey(KeyHandle, AccessMask, &Attributes);
}

static
NTSTATUS
CreateTestKey(PHANDLE KeyHandle,
              HANDLE Parent,
              PWSTR Name,
              ULONG Options)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&KeyName, Name);
    InitializeObjectAttributes(&Attributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               Parent,
                               NULL);
    return NtCreateKey(KeyHandle, KEY_ALL_ACCESS, &Attributes, 0, NULL, Options, NULL);
}

/* The saved copy of a key holds the stable subkeys only: a volatile one (the CurrentControlSet link of the
 * SYSTEM hive is one) is not part of what is saved. Needs the backup and restore privileges. */
static
void
TestSavedHoldsStableOnly(void)
{
    static const WCHAR SavedFile[] = L"saved_stable_only.dat";
    NTSTATUS Status;
    HANDLE Parent = NULL, Sub = NULL, Vol = NULL, FileHandle, Loaded = NULL;
    UNICODE_STRING FileName, MountName;
    OBJECT_ATTRIBUTES FileAttributes, MountAttributes;
    ULONG Index, ResultLength, StableSeen = 0, VolatileSeen = 0;
    /* (the handles stay open until the cleanup) */
    BOOLEAN Dummy;
    UCHAR Buffer[256];
    PKEY_BASIC_INFORMATION Info = (PKEY_BASIC_INFORMATION)Buffer;
    WCHAR Path[MAX_PATH];

    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Dummy);
    if (!NT_SUCCESS(Status))
    {
        skip("No restore privilege: 0x%08lX\n", Status);
        return;
    }

    /* A stable key with a stable and a volatile subkey */
    Status = CreateTestKey(&Parent, NULL, L"\\Registry\\Machine\\Software\\NtSaveKeyStableOnly", 0);
    if (!NT_SUCCESS(Status))
    {
        skip("Cannot create the test key: 0x%08lX\n", Status);
        return;
    }
    Status = CreateTestKey(&Sub, Parent, L"StableSub", REG_OPTION_NON_VOLATILE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CreateTestKey(&Vol, Parent, L"VolatileSub", REG_OPTION_VOLATILE);
    ok_ntstatus(Status, STATUS_SUCCESS);

    GetCurrentDirectoryW(_countof(Path), Path);
    wcscat(Path, L"\\");
    wcscat(Path, SavedFile);
    DeleteFileW(Path);
    FileHandle = CreateFileW(SavedFile, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    if (FileHandle == INVALID_HANDLE_VALUE)
    {
        skip("CreateFileW failed with error: %lu\n", GetLastError());
        goto Cleanup;
    }
    Status = NtSaveKey(Parent, FileHandle);
    ok_ntstatus(Status, STATUS_SUCCESS);
    CloseHandle(FileHandle);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* Load the saved copy and list what it holds */
    RtlDosPathNameToNtPathName_U(Path, &FileName, NULL, NULL);
    InitializeObjectAttributes(&FileAttributes, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    RtlInitUnicodeString(&MountName, L"\\Registry\\Machine\\NtSaveKeyStableOnlyLoaded");
    InitializeObjectAttributes(&MountAttributes, &MountName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtLoadKey(&MountAttributes, &FileAttributes);
    RtlFreeUnicodeString(&FileName);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = NtOpenKey(&Loaded, KEY_ENUMERATE_SUB_KEYS, &MountAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    for (Index = 0; NT_SUCCESS(Status); Index++)
    {
        Status = NtEnumerateKey(Loaded, Index, KeyBasicInformation, Buffer, sizeof(Buffer), &ResultLength);
        if (!NT_SUCCESS(Status))
            break;
        Info->Name[Info->NameLength / sizeof(WCHAR)] = UNICODE_NULL;
        if (!_wcsicmp(Info->Name, L"StableSub"))
            StableSeen++;
        else if (!_wcsicmp(Info->Name, L"VolatileSub"))
            VolatileSeen++;
        else
            ok(0, "Unexpected subkey %ls\n", Info->Name);
    }
    ok_ntstatus(Status, STATUS_NO_MORE_ENTRIES);
    ok_int(StableSeen, 1);
    ok_int(VolatileSeen, 0);
    if (Loaded) NtClose(Loaded);
    NtUnloadKey(&MountAttributes);

Cleanup:
    if (Sub)
    {
        NtDeleteKey(Sub);
        NtClose(Sub);
    }
    if (Vol)
    {
        NtDeleteKey(Vol);
        NtClose(Vol);
    }
    if (Parent)
    {
        NtDeleteKey(Parent);
        NtClose(Parent);
    }
    DeleteFileW(Path);
    wcscat(Path, L".LOG");
    DeleteFileW(Path);
}

START_TEST(NtSaveKey)
{
    NTSTATUS Status;
    HANDLE KeyHandle;
    HANDLE FileHandle;
    BOOLEAN PrivilegeEnabled = FALSE;
    BOOLEAN OldPrivilegeStatus;

    /* Make sure we don't have backup privileges initially, otherwise WHS testbot fails */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, FALSE, FALSE, &PrivilegeEnabled);
    ok(Status == STATUS_SUCCESS, "RtlAdjustPrivilege returned %lx\n", Status);

    /* Open the file */
    FileHandle = CreateFileW(L"saved_key.dat",
                             GENERIC_READ | GENERIC_WRITE,
                             0,
                             NULL,
                             CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE,
                             NULL);
    if (FileHandle == INVALID_HANDLE_VALUE)
    {
        skip("CreateFileW failed with error: %lu\n", GetLastError());
        return;
    }

    /* Try saving HKEY_LOCAL_MACHINE\Hardware */
    Status = OpenRegistryKeyHandle(&KeyHandle, KEY_READ, L"\\Registry\\Machine\\Hardware");
    if (!NT_SUCCESS(Status))
    {
        skip("NtOpenKey failed with status: 0x%08lX\n", Status);
        NtClose(FileHandle);
        return;
    }

    Status = NtSaveKey(KeyHandle, FileHandle);
    ok_ntstatus(Status, STATUS_PRIVILEGE_NOT_HELD);

    NtClose(KeyHandle);

    /* Set the SeBackupPrivilege */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE,
                                TRUE,
                                FALSE,
                                &OldPrivilegeStatus);
    if (!NT_SUCCESS(Status))
    {
        skip("RtlAdjustPrivilege failed with status: 0x%08lX\n", (ULONG)Status);
        NtClose(FileHandle);
        return;
    }

    /* Try saving HKEY_LOCAL_MACHINE\Hardware again */
    Status = OpenRegistryKeyHandle(&KeyHandle, KEY_READ, L"\\Registry\\Machine\\Hardware");
    if (!NT_SUCCESS(Status))
    {
        skip("NtOpenKey failed with status: 0x%08lX\n", Status);
        goto Cleanup;
    }

    Status = NtSaveKey(KeyHandle, FileHandle);
    ok_ntstatus(Status, STATUS_SUCCESS);

    NtClose(KeyHandle);

    /* Try saving HKEY_LOCAL_MACHINE */
    Status = OpenRegistryKeyHandle(&KeyHandle, KEY_READ, L"\\Registry\\Machine");
    if (!NT_SUCCESS(Status))
    {
        skip("NtOpenKey failed with status: 0x%08lX\n", Status);
        goto Cleanup;
    }

    Status = NtSaveKey(KeyHandle, FileHandle);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    NtClose(KeyHandle);

    /* Try saving HKEY_USERS */
    Status = OpenRegistryKeyHandle(&KeyHandle, KEY_READ, L"\\Registry\\User");
    if (!NT_SUCCESS(Status))
    {
        skip("NtOpenKey failed with status: 0x%08lX\n", Status);
        goto Cleanup;
    }

    Status = NtSaveKey(KeyHandle, FileHandle);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    NtClose(KeyHandle);

    TestSavedHoldsStableOnly();

Cleanup:

    /* Restore the SeBackupPrivilege */
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE,
                       OldPrivilegeStatus,
                       FALSE,
                       &OldPrivilegeStatus);

    /* Close the file handle */
    NtClose(FileHandle);
}
