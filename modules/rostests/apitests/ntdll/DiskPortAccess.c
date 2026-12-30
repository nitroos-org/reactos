/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for who may open the disk port devices
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A handle to a port device sends commands to the drive: a standard user gets none, whatever access it asks for.
 * An administrator opens the port and reads the identify and the SMART data of the first drive (nothing is
 * written). The argument "admin" runs the second part only.
 */

#include "precomp.h"

#include <winioctl.h>
#include <ntddscsi.h>

#ifndef FILE_DEVICE_SCSI
#define FILE_DEVICE_SCSI 0x0000001b
#endif

#include <pshpack1.h>
typedef struct
{
    ULONG BufferSize;
    UCHAR Features, SectorCount, SectorNumber, CylinderLow, CylinderHigh, DriveHead, Command, Reserved1;
    UCHAR DriveNumber, Reserved2[3];
    ULONG Reserved3[4];
} DRIVE_REQUEST;

typedef struct
{
    ULONG BufferSize;
    UCHAR DriverError, IdeError, Reserved1[2];
    ULONG Reserved2[2];
    UCHAR Data[512];
} DRIVE_ANSWER;
#include <poppack.h>

static WCHAR Devices[64][160];
static ULONG DeviceCount;

/* An impersonation token of a standard user, made from the test's own */
static HANDLE MakeStandardToken(void)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE];
    HANDLE Self, Restricted = NULL, Token = NULL;
    SID_AND_ATTRIBUTES Disable;
    DWORD Size = sizeof(Admins);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Self))
        return NULL;
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);
    Disable.Sid = Admins;
    Disable.Attributes = 0;
    if (CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
    {
        DuplicateTokenEx(Restricted, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation,
                         TokenImpersonation, &Token);
        CloseHandle(Restricted);
    }
    CloseHandle(Self);
    return Token;
}

static BOOL IsLocalSystem(void)
{
    BYTE Buffer[256];
    HANDLE Self;
    DWORD Size;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Self))
        return FALSE;
    Ret = GetTokenInformation(Self, TokenUser, Buffer, sizeof(Buffer), &Size) &&
          IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, WinLocalSystemSid);
    CloseHandle(Self);
    return Ret;
}

static NTSTATUS OpenDevice(PCWSTR Name, ACCESS_MASK Access, PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING String;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle, Access, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
}

/* Adds the names in an object directory that contain one of the two texts */
static void AddNames(PCWSTR Directory, PCWSTR Text1, PCWSTR Text2)
{
    UCHAR Buffer[2048];
    POBJECT_DIRECTORY_INFORMATION Entry = (POBJECT_DIRECTORY_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING String;
    ULONG Context = 0, Length;
    HANDLE Handle;
    NTSTATUS Status;

    RtlInitUnicodeString(&String, Directory);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Handle, DIRECTORY_QUERY, &Attributes);
    if (!NT_SUCCESS(Status))
    {
        trace("%ls: 0x%lx\n", Directory, Status);
        return;
    }
    while (DeviceCount < RTL_NUMBER_OF(Devices) &&
           NT_SUCCESS(NtQueryDirectoryObject(Handle, Buffer, sizeof(Buffer), TRUE, FALSE, &Context, &Length)))
    {
        if (!wcsstr(Entry->Name.Buffer, Text1) && !wcsstr(Entry->Name.Buffer, Text2))
            continue;
        _snwprintf(Devices[DeviceCount], RTL_NUMBER_OF(Devices[0]) - 1, L"%ls\\%ls", Directory, Entry->Name.Buffer);
        DeviceCount++;
    }
    NtClose(Handle);
}

static void TestStandardUser(void)
{
    static const ACCESS_MASK Accesses[] =
    {
        GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, FILE_WRITE_DATA, FILE_READ_DATA, GENERIC_EXECUTE,
        FILE_READ_ATTRIBUTES | SYNCHRONIZE
    };
    static NTSTATUS Statuses[RTL_NUMBER_OF(Devices)][RTL_NUMBER_OF(Accesses) + 1];
    WCHAR Below[180];
    HANDLE Token, Handle;
    ULONG i, j;
    BOOL Ret;

    if (IsLocalSystem() || !(Token = MakeStandardToken()))
    {
        skip("No token of a standard user\n");
        return;
    }
    Ret = ImpersonateLoggedOnUser(Token);
    ok(Ret, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
    if (Ret)
    {
        for (i = 0; i < DeviceCount; i++)
        {
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
            {
                Statuses[i][j] = OpenDevice(Devices[i], Accesses[j], &Handle);
                if (NT_SUCCESS(Statuses[i][j]))
                    NtClose(Handle);
            }
            /* The device has no names below it */
            _snwprintf(Below, RTL_NUMBER_OF(Below) - 1, L"%ls\\x", Devices[i]);
            Statuses[i][j] = OpenDevice(Below, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &Handle);
            if (NT_SUCCESS(Statuses[i][j]))
                NtClose(Handle);
        }
        RevertToSelf();
        for (i = 0; i < DeviceCount; i++)
        {
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
                ok(Statuses[i][j] == STATUS_ACCESS_DENIED, "%ls, access 0x%lx: 0x%lx\n",
                   Devices[i], Accesses[j], Statuses[i][j]);
            ok(Statuses[i][j] == STATUS_ACCESS_DENIED, "%ls\\x: 0x%lx\n", Devices[i], Statuses[i][j]);
        }
    }
    CloseHandle(Token);
}

/* Identify (Smart FALSE) or the SMART attributes of the first drive of a port, through the miniport request */
static NTSTATUS ReadDrive(HANDLE Handle, BOOL Smart, PUCHAR Data)
{
    struct
    {
        SRB_IO_CONTROL Control;
        union
        {
            DRIVE_REQUEST In;
            DRIVE_ANSWER Out;
            UCHAR Bytes[sizeof(DRIVE_REQUEST) + 512];
        } Params;
    } Request;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    ZeroMemory(&Request, sizeof(Request));
    Request.Control.HeaderLength = sizeof(Request.Control);
    CopyMemory(Request.Control.Signature, "SCSIDISK", 8);
    Request.Control.Timeout = 10;
    Request.Control.Length = sizeof(Request.Params);
    Request.Control.ControlCode = (FILE_DEVICE_SCSI << 16) + (Smart ? 0x0502 : 0x0501);
    Request.Params.In.BufferSize = 512;
    Request.Params.In.SectorCount = 1;
    Request.Params.In.SectorNumber = 1;
    Request.Params.In.DriveHead = 0xA0;
    if (Smart)
    {
        /* SMART READ DATA */
        Request.Params.In.Features = 0xD0;
        Request.Params.In.CylinderLow = 0x4F;
        Request.Params.In.CylinderHigh = 0xC2;
        Request.Params.In.Command = 0xB0;
    }
    else
    {
        /* IDENTIFY DEVICE */
        Request.Params.In.Command = 0xEC;
    }
    Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, IOCTL_SCSI_MINIPORT,
                                   &Request, sizeof(Request), &Request, sizeof(Request));
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(Handle, FALSE, NULL);
        Status = Iosb.Status;
    }
    trace("  %s: 0x%lx, return code 0x%lx, %lu bytes returned\n", Smart ? "SMART" : "identify", Status,
          Request.Control.ReturnCode, NT_SUCCESS(Status) ? (ULONG)Iosb.Information : 0);
    CopyMemory(Data, Request.Params.Out.Data, 512);
    return Status;
}

static void TestAdministrator(void)
{
    UCHAR Data[512], Sum;
    ULONG i, j, Opened = 0, Drives = 0;
    NTSTATUS Status;
    HANDLE Handle;

    for (i = 0; i < DeviceCount; i++)
    {
        Status = OpenDevice(Devices[i], GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &Handle);
        trace("%ls: 0x%lx\n", Devices[i], Status);
        ok(Status == STATUS_SUCCESS, "%ls: 0x%lx\n", Devices[i], Status);
        if (!NT_SUCCESS(Status))
            continue;
        Opened++;
        if (NT_SUCCESS(ReadDrive(Handle, FALSE, Data)))
        {
            Drives++;
            Status = ReadDrive(Handle, TRUE, Data);
            for (Sum = 0, j = 0; j < sizeof(Data); j++)
                Sum += Data[j];
            ok(!NT_SUCCESS(Status) || Sum == 0, "%ls: the SMART data has a bad checksum\n", Devices[i]);
        }
        NtClose(Handle);
    }
    trace("%lu devices, %lu opened, %lu with a drive\n", DeviceCount, Opened, Drives);
}

START_TEST(DiskPortAccess)
{
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    AddNames(L"\\Device\\Ide", L"IdePort", L"Channel");
    AddNames(L"\\Device", L"ScsiPort", L"ScsiPort");
    AddNames(L"\\GLOBAL??", L"{2accfe60-c130-11d2-b082-00a0c91efb8b}", L"{2ACCFE60-C130-11D2-B082-00A0C91EFB8B}");
    if (!DeviceCount)
    {
        skip("No disk port\n");
        return;
    }
    if (Argc < 3 || strcmp(Argv[2], "admin"))
        TestStandardUser();
    TestAdministrator();
}
