/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A hive is loaded, a key of it opened and closed, and the hive unloaded, many times over: every
 *              unload with the key bodies of the hive still to be freed (a kernel that reads what an unload has
 *              freed is caught by a pool that checks, and by a profile that is unloaded at log off)
 */

#include "precomp.h"

#ifndef REG_DWORD
#define REG_DWORD 4
#endif

#define PROTO_NAME  L"\\Registry\\Machine\\SYSTEM\\NtLoadUnloadManyProto"
#define TARGET_NAME L"\\Registry\\Machine\\NtLoadUnloadManyHive"
#define ROUNDS      150

static WCHAR HivePath[MAX_PATH + 32];

static BOOLEAN
MakeHiveFile(VOID)
{
    UNICODE_STRING Name, FileName;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Proto, Sub, File;
    ULONG Disposition, Seed = 7;
    NTSTATUS Status;
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"Seed");

    RtlInitUnicodeString(&Name, PROTO_NAME);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&Proto, KEY_ALL_ACCESS, &Attr, 0, NULL, REG_OPTION_NON_VOLATILE, &Disposition);
    if (!NT_SUCCESS(Status))
        return FALSE;
    NtSetValueKey(Proto, &ValueName, 0, REG_DWORD, &Seed, sizeof(Seed));
    RtlInitUnicodeString(&Name, L"Sub");
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, Proto, NULL);
    if (NT_SUCCESS(NtCreateKey(&Sub, KEY_ALL_ACCESS, &Attr, 0, NULL, REG_OPTION_NON_VOLATILE, &Disposition)))
        NtClose(Sub);
    NtFlushKey(Proto);

    RtlInitUnicodeString(&FileName, HivePath);
    InitializeObjectAttributes(&Attr, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&File, FILE_GENERIC_WRITE, &Attr, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(Status))
    {
        Status = NtSaveKeyEx(Proto, File, REG_LATEST_FORMAT);
        NtClose(File);
    }
    NtDeleteKey(Proto);
    NtClose(Proto);
    return NT_SUCCESS(Status);
}

static VOID
DeleteHiveFile(VOID)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE File;
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };

    RtlInitUnicodeString(&Name, HivePath);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(NtOpenFile(&File, DELETE | SYNCHRONIZE, &Attr, &Iosb, FILE_SHARE_DELETE,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE)))
    {
        NtSetInformationFile(File, &Iosb, &Disposition, sizeof(Disposition), FileDispositionInformation);
        NtClose(File);
    }
}

START_TEST(NtLoadUnloadMany)
{
    NTSTATUS Status;
    BOOLEAN Old[2];
    UNICODE_STRING TargetName, FileName, KeyName;
    OBJECT_ATTRIBUTES TargetAttr, FileAttr, KeyAttr;
    WCHAR Dir[MAX_PATH];
    PWCHAR Slash;
    HANDLE Root, Sub;
    ULONG i, Failures = 0;

    if (!NT_SUCCESS(RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &Old[0])) ||
        !NT_SUCCESS(RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &Old[1])))
    {
        skip("The restore and backup privileges are needed\n");
        return;
    }

    GetModuleFileNameW(NULL, Dir, RTL_NUMBER_OF(Dir));
    Slash = wcsrchr(Dir, L'\\');
    if (Slash) *Slash = UNICODE_NULL;
    wcscpy(HivePath, L"\\??\\");
    wcscat(HivePath, Dir);
    wcscat(HivePath, L"\\NtLoadUnloadMany.hiv");
    DeleteHiveFile();
    if (!MakeHiveFile())
    {
        skip("The hive file could not be made\n");
        return;
    }

    RtlInitUnicodeString(&TargetName, TARGET_NAME);
    InitializeObjectAttributes(&TargetAttr, &TargetName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    RtlInitUnicodeString(&FileName, HivePath);
    InitializeObjectAttributes(&FileAttr, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);

    i = 0;
    _SEH2_TRY
    {
    for (i = 0; i < ROUNDS; i++)
    {
        Status = NtLoadKey(&TargetAttr, &FileAttr);
        if (!NT_SUCCESS(Status))
        {
            Failures++;
            ok_ntstatus(Status, STATUS_SUCCESS);
            break;
        }

        /* Keys of the hive are opened and closed (their key bodies are freed after the unload is asked for) */
        Root = Sub = NULL;
        InitializeObjectAttributes(&KeyAttr, &TargetName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenKey(&Root, KEY_READ, &KeyAttr);
        if (NT_SUCCESS(Status))
        {
            RtlInitUnicodeString(&KeyName, L"Sub");
            InitializeObjectAttributes(&KeyAttr, &KeyName, OBJ_CASE_INSENSITIVE, Root, NULL);
            if (NT_SUCCESS(NtOpenKey(&Sub, KEY_READ, &KeyAttr)))
                NtClose(Sub);
            NtClose(Root);
        }
        else
        {
            Failures++;
            ok_ntstatus(Status, STATUS_SUCCESS);
        }

        InitializeObjectAttributes(&TargetAttr, &TargetName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtUnloadKey(&TargetAttr);
        if (!NT_SUCCESS(Status))
        {
            /* The close of a handle frees its key body a moment later */
            Sleep(50);
            Status = NtUnloadKey(&TargetAttr);
        }
        if (!NT_SUCCESS(Status))
        {
            Failures++;
            ok_ntstatus(Status, STATUS_SUCCESS);
            break;
        }
    }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Failures++;
        ok(0, "Exception %lx in round %lu\n", (ULONG)_SEH2_GetExceptionCode(), i);
    }
    _SEH2_END;
    ok(Failures == 0, "%lu failures in %lu rounds\n", Failures, i);

    /* Whatever happened above, the hive is not left loaded (it is unloaded already when the loop went well) */
    InitializeObjectAttributes(&TargetAttr, &TargetName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    NtUnloadKey(&TargetAttr);

    /* The file is free again */
    {
        IO_STATUS_BLOCK Iosb;
        HANDLE File;

        Status = NtOpenFile(&File, DELETE | SYNCHRONIZE, &FileAttr, &Iosb, 0,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(File);
    }

    DeleteHiveFile();
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Old[1], FALSE, &Old[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Old[0], FALSE, &Old[0]);
}
