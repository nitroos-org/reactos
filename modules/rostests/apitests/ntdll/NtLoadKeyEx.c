/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtLoadKeyEx with REG_APP_HIVE: an application hive is loaded at \REGISTRY\A\<name>, the
 *              caller gets a handle to its root, no path leads into it, links in it are not followed,
 *              and it is unloaded when the last handle into it is closed. The caller holds the
 *              restore privilege (the load needs it).
 */

#include "precomp.h"

#ifndef REG_DWORD
#define REG_DWORD 4
#endif
#ifndef REG_LINK
#define REG_LINK 6
#endif
#ifndef REG_APP_HIVE
#define REG_APP_HIVE 0x10
#endif
#define REG_CREATED_NEW_KEY 1
#ifndef STATUS_INVALID_PARAMETER_7
#define STATUS_INVALID_PARAMETER_7 ((NTSTATUS)0xC00000F5)
#endif

#define APP_NAME   L"\\Registry\\A\\NtLoadKeyExTest"
#define PROTO_NAME L"\\Registry\\Machine\\SYSTEM\\NtLoadKeyExProto"
#define PLAIN_NAME L"PlainHive"

typedef NTSTATUS (NTAPI *PNT_LOAD_KEY_EX)(POBJECT_ATTRIBUTES, POBJECT_ATTRIBUTES, ULONG, HANDLE, HANDLE,
                                          ACCESS_MASK, PHANDLE, PIO_STATUS_BLOCK);
static PNT_LOAD_KEY_EX pNtLoadKeyEx;

static WCHAR HivePath[MAX_PATH + 32];
static WCHAR Hive2Path[MAX_PATH + 32];

static NTSTATUS (NTAPI *pNtUnloadKey2)(POBJECT_ATTRIBUTES, ULONG);

static NTSTATUS
Load(PCWSTR Target, ULONG Flags, ACCESS_MASK Access, PHANDLE Root)
{
    UNICODE_STRING TargetName, FileName;
    OBJECT_ATTRIBUTES TargetAttr, FileAttr;

    RtlInitUnicodeString(&TargetName, Target);
    InitializeObjectAttributes(&TargetAttr, &TargetName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    RtlInitUnicodeString(&FileName, HivePath);
    InitializeObjectAttributes(&FileAttr, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return pNtLoadKeyEx(&TargetAttr, &FileAttr, Flags, NULL, NULL, Access, Root, NULL);
}

static NTSTATUS
OpenKey(PHANDLE Key, HANDLE Root, PCWSTR Name, ACCESS_MASK Access, ULONG Options)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES Attr;

    RtlInitUnicodeString(&KeyName, Name);
    InitializeObjectAttributes(&Attr, &KeyName, OBJ_CASE_INSENSITIVE | Options, Root, NULL);
    return NtOpenKey(Key, Access, &Attr);
}

static NTSTATUS
QueryDword(HANDLE Key, PCWSTR Name, PULONG Value)
{
    UNICODE_STRING ValueName;
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Buffer;
    ULONG Length;
    NTSTATUS Status;

    RtlInitUnicodeString(&ValueName, Name);
    Status = NtQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
    if (NT_SUCCESS(Status))
        *Value = *(PULONG)Info->Data;
    return Status;
}

static NTSTATUS
SetDword(HANDLE Key, PCWSTR Name, ULONG Value)
{
    UNICODE_STRING ValueName;

    RtlInitUnicodeString(&ValueName, Name);
    return NtSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
}

/* The file is closed (nobody else has it open) when it can be opened for delete without sharing */
static BOOLEAN
FileIsFree(PCWSTR Path, ULONG Tries)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE File;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    for (i = 0; i < Tries; i++)
    {
        Status = NtOpenFile(&File, DELETE | SYNCHRONIZE, &Attr, &Iosb, 0,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
        if (NT_SUCCESS(Status))
        {
            NtClose(File);
            return TRUE;
        }
        Sleep(200);
    }
    (void)Status;
    return FALSE;
}

static BOOLEAN
MakeHiveFileAt(PCWSTR Path)
{
    UNICODE_STRING Name, FileName;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Proto, Sub, File;
    ULONG Disposition;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, PROTO_NAME);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&Proto, KEY_ALL_ACCESS, &Attr, 0, NULL, REG_OPTION_NON_VOLATILE, &Disposition);
    if (!NT_SUCCESS(Status))
        return FALSE;
    SetDword(Proto, L"Seed", 7);
    Status = OpenKey(&Sub, Proto, L"Sub", KEY_READ, 0);
    if (!NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&Name, L"Sub");
        InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, Proto, NULL);
        Status = NtCreateKey(&Sub, KEY_ALL_ACCESS, &Attr, 0, NULL, REG_OPTION_NON_VOLATILE, &Disposition);
    }
    if (NT_SUCCESS(Status))
    {
        SetDword(Sub, L"Inner", 11);
        NtClose(Sub);
    }
    NtFlushKey(Proto);

    RtlInitUnicodeString(&FileName, Path);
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
DeleteHiveFileAt(PCWSTR Path)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE File;
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(NtOpenFile(&File, DELETE | SYNCHRONIZE, &Attr, &Iosb, FILE_SHARE_DELETE,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE)))
    {
        NtSetInformationFile(File, &Iosb, &Disposition, sizeof(Disposition), FileDispositionInformation);
        NtClose(File);
    }
}


static BOOLEAN
MakeHiveFile(VOID)
{
    return MakeHiveFileAt(HivePath);
}

static VOID
DeleteHiveFile(VOID)
{
    DeleteHiveFileAt(HivePath);
}

/*
 * Several threads load, read and close the same application hive while others try the paths that are refused:
 * what is not a refusal or a sharing conflict of the moment is a failure, and the hive is gone at the end.
 */
#define STRESS_THREADS 4
#define STRESS_LOOPS   150

static volatile LONG StressBad;
static volatile LONG StressLoads;

static DWORD WINAPI
StressThread(PVOID Context)
{
    ULONG i;

    for (i = 0; i < STRESS_LOOPS; i++)
    {
        HANDLE Root = NULL, Key = NULL;
        NTSTATUS Status;

        if (Context)
        {
            Status = OpenKey(&Key, NULL, APP_NAME, KEY_READ, 0);
            if (Status != STATUS_ACCESS_DENIED && Status != STATUS_SUCCESS)
                InterlockedIncrement(&StressBad);
            if (NT_SUCCESS(Status))
            {
                InterlockedIncrement(&StressBad);
                NtClose(Key);
            }
            continue;
        }
        Status = Load(APP_NAME, REG_APP_HIVE, KEY_READ, &Root);
        if (NT_SUCCESS(Status))
        {
            ULONG Value = 0;

            InterlockedIncrement(&StressLoads);
            if (!NT_SUCCESS(QueryDword(Root, L"Seed", &Value)) || Value != 7)
                InterlockedIncrement(&StressBad);
            NtClose(Root);
        }
        else if (Status != STATUS_SHARING_VIOLATION && Status != STATUS_ACCESS_DENIED)
        {
            InterlockedIncrement(&StressBad);
        }
    }
    return 0;
}

static VOID
StressTest(VOID)
{
    HANDLE Threads[STRESS_THREADS + 1];
    ULONG i;

    for (i = 0; i < STRESS_THREADS + 1; i++)
        Threads[i] = CreateThread(NULL, 0, StressThread, (PVOID)(ULONG_PTR)(i == STRESS_THREADS), 0, NULL);
    WaitForMultipleObjects(STRESS_THREADS + 1, Threads, TRUE, 120000);
    for (i = 0; i < STRESS_THREADS + 1; i++)
        CloseHandle(Threads[i]);
    ok(StressLoads > 0, "No load succeeded\n");
    ok_dec(StressBad, 0);
    ok(FileIsFree(HivePath, 10), "The hive file is still open after the stress\n");
}

START_TEST(NtLoadKeyEx)
{
    NTSTATUS Status;
    BOOLEAN Old[2];
    HANDLE Root = NULL, Second = NULL, Key = NULL, Sub = NULL;
    ULONG Value;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attr;
    WCHAR Dir[MAX_PATH];
    PWCHAR Slash;
    ULONG Disposition;

    pNtLoadKeyEx = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtLoadKeyEx");
    if (!pNtLoadKeyEx)
    {
        skip("NtLoadKeyEx is not exported\n");
        return;
    }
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
    wcscat(HivePath, L"\\NtLoadKeyExTest.hiv");
    wcscpy(Hive2Path, L"\\??\\");
    wcscat(Hive2Path, Dir);
    wcscat(Hive2Path, L"\\NtLoadKeyExTest2.hiv");
    pNtUnloadKey2 = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtUnloadKey2");
    DeleteHiveFile();
    DeleteHiveFileAt(Hive2Path);
    if (!MakeHiveFile())
    {
        skip("The hive file could not be made\n");
        return;
    }

    /* The root handle goes with the flag, and only with it */
    Root = (HANDLE)(ULONG_PTR)0x1234;
    Status = Load(APP_NAME, 0, KEY_READ, &Root);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_7);
    Status = Load(APP_NAME, REG_APP_HIVE, KEY_READ, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_7);

    /* An application hive is loaded below \Registry\A, and nothing else is */
    Status = Load(L"\\Registry\\Machine\\NtLoadKeyExOutside", REG_APP_HIVE, KEY_READ, &Root);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = Load(L"\\Registry\\A\\NtLoadKeyExPlain", 0, 0, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = Load(L"\\Registry\\A\\One\\Two", REG_APP_HIVE, KEY_READ, &Root);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = Load(L"\\Registry\\A", REG_APP_HIVE, KEY_READ, &Root);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    /* Load it */
    Root = NULL;
    Status = Load(APP_NAME, REG_APP_HIVE, KEY_ALL_ACCESS, &Root);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Done;
    ok(Root != NULL, "No root handle\n");

    Value = 0;
    Status = QueryDword(Root, L"Seed", &Value);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_dec(Value, 7);
    Status = SetDword(Root, L"Written", 42);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* No path leads into it */
    Key = NULL;
    Status = OpenKey(&Key, NULL, APP_NAME, KEY_READ, 0);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status)) NtClose(Key);
    Status = OpenKey(&Key, NULL, L"\\Registry\\A", KEY_READ, 0);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status)) NtClose(Key);
    Status = OpenKey(&Key, NULL, APP_NAME L"\\Sub", KEY_READ, 0);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    if (NT_SUCCESS(Status)) NtClose(Key);
    {
        HANDLE RegistryRoot;

        Status = OpenKey(&RegistryRoot, NULL, L"\\Registry", KEY_READ, 0);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = OpenKey(&Key, RegistryRoot, L"A\\NtLoadKeyExTest", KEY_READ, 0);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
            if (NT_SUCCESS(Status)) NtClose(Key);
            NtClose(RegistryRoot);
        }
    }

    /* Keys below the root are opened from its handle */
    Status = OpenKey(&Sub, Root, L"Sub", KEY_READ, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Value = 0;
        Status = QueryDword(Sub, L"Inner", &Value);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_dec(Value, 11);
    }

    /* The same name and file again: the hive is shared, each load gets a handle */
    Status = Load(APP_NAME, REG_APP_HIVE, KEY_READ, &Second);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Value = 0;
        Status = QueryDword(Second, L"Written", &Value);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_dec(Value, 42);
        Status = SetDword(Second, L"Denied", 1);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    }

    /* A link in the hive is stored, and not followed */
    {
        UNICODE_STRING Link = RTL_CONSTANT_STRING(L"SymbolicLinkValue");
        static const WCHAR Target[] = L"\\Registry\\Machine\\SYSTEM\\Select";
        HANDLE LinkKey;

        RtlInitUnicodeString(&Name, L"Link");
        InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, Root, NULL);
        Status = NtCreateKey(&LinkKey, KEY_ALL_ACCESS, &Attr, 0, NULL, REG_OPTION_CREATE_LINK, &Disposition);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = NtSetValueKey(LinkKey, &Link, 0, REG_LINK, (PVOID)Target, sizeof(Target) - sizeof(WCHAR));
            ok_ntstatus(Status, STATUS_SUCCESS);
            NtClose(LinkKey);
            Key = NULL;
            Status = OpenKey(&Key, Root, L"Link", KEY_READ, 0);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
            if (NT_SUCCESS(Status)) NtClose(Key);
            Key = NULL;
            Status = OpenKey(&Key, Root, L"Link\\Current", KEY_READ, 0);
            ok(!NT_SUCCESS(Status), "A key beyond a link was opened\n");
            if (NT_SUCCESS(Status)) NtClose(Key);
        }
    }

    /*
     * Nothing unloads an application hive but the close of the last handle into it: an unload by name,
     * forced or not, is refused, and the hive stays usable
     */
    {
        UNICODE_STRING AppName;
        OBJECT_ATTRIBUTES AppAttr;

        RtlInitUnicodeString(&AppName, APP_NAME);
        InitializeObjectAttributes(&AppAttr, &AppName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtUnloadKey(&AppAttr);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        if (pNtUnloadKey2)
        {
            Status = pNtUnloadKey2(&AppAttr, 1 /* REG_FORCE_UNLOAD */);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        }
        Value = 0;
        Status = QueryDword(Root, L"Written", &Value);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_dec(Value, 42);
    }

    /*
     * Nothing is linked inside an application hive: a hive loaded at a key below its root (a root directory
     * handle of the hive) is refused, and so is a plain load of the hive's own root by a root directory
     */
    if (MakeHiveFileAt(Hive2Path))
    {
        UNICODE_STRING LinkName, FileName;
        OBJECT_ATTRIBUTES LinkAttr, FileAttr;

        RtlInitUnicodeString(&LinkName, PLAIN_NAME);
        InitializeObjectAttributes(&LinkAttr, &LinkName, OBJ_CASE_INSENSITIVE, Root, NULL);
        RtlInitUnicodeString(&FileName, Hive2Path);
        InitializeObjectAttributes(&FileAttr, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtLoadKey(&LinkAttr, &FileAttr);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status))
        {
            NtUnloadKey(&LinkAttr);
        }
        else
        {
            Key = NULL;
            Status = OpenKey(&Key, Root, PLAIN_NAME, KEY_READ, 0);
            ok(!NT_SUCCESS(Status), "A hive was linked inside the application hive\n");
            if (NT_SUCCESS(Status)) NtClose(Key);
        }
        ok(FileIsFree(Hive2Path, 5), "The second hive file is open\n");

        RtlInitUnicodeString(&LinkName, L"");
        InitializeObjectAttributes(&LinkAttr, &LinkName, OBJ_CASE_INSENSITIVE, Root, NULL);
        RtlInitUnicodeString(&FileName, HivePath);
        InitializeObjectAttributes(&FileAttr, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtLoadKey(&LinkAttr, &FileAttr);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        DeleteHiveFileAt(Hive2Path);
    }

    /* The hive stays while any handle into it is open */
    NtClose(Root);
    Root = NULL;
    NtClose(Second);
    Second = NULL;
    Value = 0;
    if (Sub)
    {
        Status = QueryDword(Sub, L"Inner", &Value);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_dec(Value, 11);
    }
    ok(!FileIsFree(HivePath, 2), "The hive was unloaded with a key of it open\n");

    /* And goes with the last one */
    if (Sub)
        NtClose(Sub);
    Sub = NULL;
    ok(FileIsFree(HivePath, 10), "The hive file is still open\n");

    /* What was written is in the file */
    Status = Load(APP_NAME, REG_APP_HIVE, KEY_READ, &Root);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Value = 0;
        Status = QueryDword(Root, L"Written", &Value);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_dec(Value, 42);
        NtClose(Root);
        Root = NULL;
        ok(FileIsFree(HivePath, 10), "The hive file is still open after the second load\n");
    }

    if (GetEnvironmentVariableA("NLKE_STRESS", NULL, 0))
        StressTest();

Done:
    if (Root) NtClose(Root);
    DeleteHiveFile();
    DeleteHiveFileAt(Hive2Path);
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, Old[1], FALSE, &Old[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, Old[0], FALSE, &Old[0]);
}
