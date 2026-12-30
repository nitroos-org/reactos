/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the RAM disk bus: who may open it, and requests it does not know
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The bus exists only in a system that was started from a RAM disk; elsewhere the test is skipped.
 */

#include "precomp.h"

#define TEST_CREATE_RAM_DISK    CTL_CODE(FILE_DEVICE_VIRTUAL_DISK, 0x0000, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TEST_UNKNOWN_CODE       CTL_CODE(FILE_DEVICE_VIRTUAL_DISK, 0x0777, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TEST_QUERY_PROPERTY     CTL_CODE(0x2d, 0x500, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TEST_QUERY_UNIQUE_ID    CTL_CODE('M', 0, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* The device interface of the bus */
#define RAMDISK_BUS_INTERFACE   L"{5dc52df0-2f8a-410f-80e4-05f810e7a88a}"

typedef struct _TEST_CREATE_INPUT
{
    ULONG Version;
    GUID DiskGuid;
    ULONG DiskType;
    ULONG Options;
    LARGE_INTEGER DiskLength;
    LONG DiskOffset;
    union
    {
        struct
        {
            ULONG ViewCount;
            SIZE_T ViewLength;
            WCHAR FileName[ANYSIZE_ARRAY];
        };
        PVOID BaseAddress;
    };
} TEST_CREATE_INPUT;

static WCHAR Names[8][200];
static ULONG NameCount;

/* An impersonation token made from the test's own, with neither its user nor the administrators enabled */
static HANDLE MakeStandardToken(void)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE], UserBuffer[256];
    HANDLE Self, Restricted = NULL, Token = NULL;
    SID_AND_ATTRIBUTES Disable[2];
    DWORD Size = sizeof(Admins);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Self))
        return NULL;
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);
    Disable[0].Sid = Admins;
    Disable[0].Attributes = 0;
    if (GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Size))
    {
        Disable[1].Sid = ((PTOKEN_USER)UserBuffer)->User.Sid;
        Disable[1].Attributes = 0;
        if (CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 2, Disable, 0, NULL, 0, NULL, &Restricted))
        {
            DuplicateTokenEx(Restricted, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation,
                             TokenImpersonation, &Token);
            CloseHandle(Restricted);
        }
    }
    CloseHandle(Self);
    return Token;
}

static NTSTATUS OpenDevice(PCWSTR Name, ACCESS_MASK Access, PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING String;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle, Access, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      (Access & SYNCHRONIZE) ? FILE_SYNCHRONOUS_IO_NONALERT : 0);
}

/* Adds the names in an object directory that contain the text */
static void AddNames(PCWSTR Directory, PCWSTR Text)
{
    UCHAR Buffer[2048];
    POBJECT_DIRECTORY_INFORMATION Entry = (POBJECT_DIRECTORY_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING String;
    ULONG Context = 0, Length;
    WCHAR Name[200];
    HANDLE Handle;
    NTSTATUS Status;

    RtlInitUnicodeString(&String, Directory);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Handle, DIRECTORY_QUERY, &Attributes);
    ok(Status == STATUS_SUCCESS, "%ls: 0x%lx\n", Directory, Status);
    if (!NT_SUCCESS(Status))
        return;
    while (NameCount < RTL_NUMBER_OF(Names) &&
           NT_SUCCESS(NtQueryDirectoryObject(Handle, Buffer, sizeof(Buffer), TRUE, FALSE, &Context, &Length)))
    {
        lstrcpynW(Name, Entry->Name.Buffer, RTL_NUMBER_OF(Name));
        _wcslwr(Name);
        if (!wcsstr(Name, Text))
            continue;
        _snwprintf(Names[NameCount], RTL_NUMBER_OF(Names[0]) - 1, L"%ls\\%ls", Directory, Entry->Name.Buffer);
        NameCount++;
    }
    NtClose(Handle);
}

static NTSTATUS Control(HANDLE Handle, ULONG Code, PVOID Input, ULONG InputLength)
{
    IO_STATUS_BLOCK Iosb;
    UCHAR Output[512];
    NTSTATUS Status;

    Iosb.Status = 0x55555555;
    Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, Input, InputLength,
                                   Output, sizeof(Output));
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(Handle, FALSE, NULL);
        Status = Iosb.Status;
    }
    return Status;
}

START_TEST(RamdiskAccess)
{
    static const ACCESS_MASK Accesses[] =
    {
        GENERIC_READ | SYNCHRONIZE, GENERIC_WRITE, GENERIC_EXECUTE, FILE_READ_ATTRIBUTES, READ_CONTROL, SYNCHRONIZE
    };
    static const ULONG DiskCodes[] =
    {
        IOCTL_DISK_GET_DRIVE_LAYOUT, IOCTL_DISK_IS_WRITABLE, TEST_QUERY_PROPERTY, TEST_QUERY_UNIQUE_ID,
        IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, TEST_UNKNOWN_CODE
    };
    static NTSTATUS Statuses[RTL_NUMBER_OF(Names)][RTL_NUMBER_OF(Accesses)];
    TEST_CREATE_INPUT Create;
    ULONG i, j, BusNames;
    HANDLE Handle, Token;
    NTSTATUS Status;
    BOOL Ret;

    Status = OpenDevice(L"\\Device\\Ramdisk", FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Handle);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        skip("The system was not started from a RAM disk\n");
        return;
    }
    ok(Status == STATUS_SUCCESS, "Open of the bus: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    Status = Control(Handle, TEST_UNKNOWN_CODE, NULL, 0);
    ok(Status == STATUS_INVALID_DEVICE_REQUEST, "Unknown code: 0x%lx\n", Status);
    ZeroMemory(&Create, sizeof(Create));
    Status = Control(Handle, TEST_CREATE_RAM_DISK, &Create, sizeof(Create));
    ok(Status == STATUS_INVALID_PARAMETER, "Create, no version: 0x%lx\n", Status);
    Create.Version = sizeof(Create);
    for (i = 0; i <= 5; i++)
    {
        Create.DiskType = i;
        Status = Control(Handle, TEST_CREATE_RAM_DISK, &Create, sizeof(Create));
        ok(!NT_SUCCESS(Status), "Create, type %lu: 0x%lx\n", i, Status);
    }
    NtClose(Handle);

    lstrcpyW(Names[NameCount++], L"\\Device\\Ramdisk");
    AddNames(L"\\GLOBAL??", RAMDISK_BUS_INTERFACE);
    BusNames = NameCount;
    ok(BusNames > 1, "The bus has no interface\n");
    AddNames(L"\\Device", L"ramdisk{");
    ok(NameCount > BusNames, "No RAM disk\n");

    for (i = 0; i < NameCount; i++)
    {
        Status = OpenDevice(Names[i], FILE_READ_DATA | SYNCHRONIZE, &Handle);
        ok(Status == STATUS_SUCCESS, "%ls: 0x%lx\n", Names[i], Status);
        if (!NT_SUCCESS(Status))
            continue;
        for (j = 0; i >= BusNames && j < RTL_NUMBER_OF(DiskCodes); j++)
        {
            Status = Control(Handle, DiskCodes[j], NULL, 0);
            ok(!NT_SUCCESS(Status), "%ls, code 0x%lx: 0x%lx\n", Names[i], DiskCodes[j], Status);
        }
        NtClose(Handle);
    }

    Token = MakeStandardToken();
    ok(Token != NULL, "No token of a standard user: %lu\n", GetLastError());
    if (!Token)
        return;
    Ret = ImpersonateLoggedOnUser(Token);
    ok(Ret, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
    if (Ret)
    {
        for (i = 0; i < BusNames; i++)
        {
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
            {
                Statuses[i][j] = OpenDevice(Names[i], Accesses[j], &Handle);
                if (NT_SUCCESS(Statuses[i][j]))
                    NtClose(Handle);
            }
        }
        RevertToSelf();
        for (i = 0; i < BusNames; i++)
        {
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
                ok(Statuses[i][j] == STATUS_ACCESS_DENIED, "%ls, access 0x%lx: 0x%lx\n",
                   Names[i], Accesses[j], Statuses[i][j]);
        }
    }
    CloseHandle(Token);
}
