/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The guard shared by the partition manager rows that repartition a disk
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>
#include <stdlib.h>
#include <winreg.h>

#include "DiskGuard.h"

/* TRUE and the disk number when Path names a device that answers IOCTL_STORAGE_GET_DEVICE_NUMBER */
static BOOL DiskOfPath(const CHAR *Path, PULONG Number)
{
    STORAGE_DEVICE_NUMBER Device;
    DWORD Returned;
    HANDLE Handle;
    BOOL Ok;

    Handle = CreateFileA(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = DeviceIoControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Device, sizeof(Device), &Returned, NULL);
    CloseHandle(Handle);
    if (Ok)
        *Number = Device.DeviceNumber;
    return Ok;
}

/* The disk of the volume of the Windows directory */
static BOOL WindowsDisk(PULONG Number)
{
    CHAR Windows[MAX_PATH], Volume[16];

    if (!GetSystemWindowsDirectoryA(Windows, sizeof(Windows)) || Windows[1] != ':')
        return FALSE;
    sprintf(Volume, "\\\\.\\%c:", Windows[0]);
    return DiskOfPath(Volume, Number);
}

/*
 * The disk of the system partition: HKLM\SYSTEM\Setup\SystemPartition is the link target of the partition that holds
 * the boot loader (\Device\HarddiskN\PartitionM). Both the device number of that partition and the N in the name are
 * asked; every one that is found is reported, so that the caller refuses when either names the disk.
 * Returns the count of answers found (0 = could not be told).
 */
static UINT SystemPartitionDisks(ULONG Numbers[2])
{
    CHAR Value[260], Path[300];
    DWORD Size = sizeof(Value) - 1, Type;
    HKEY Key;
    UINT Count = 0;
    const CHAR *Name;
    CHAR *End;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\Setup", 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return 0;
    ZeroMemory(Value, sizeof(Value));
    if (RegQueryValueExA(Key, "SystemPartition", NULL, &Type, (LPBYTE)Value, &Size) != ERROR_SUCCESS || Type != REG_SZ ||
        Value[0] != '\\')
    {
        RegCloseKey(Key);
        return 0;
    }
    RegCloseKey(Key);

    sprintf(Path, "\\\\?\\GLOBALROOT%s", Value);
    if (DiskOfPath(Path, &Numbers[Count]))
        Count++;

    Name = strstr(Value, "\\Harddisk");
    if (Name)
    {
        Name += 9;
        if (*Name >= '0' && *Name <= '9')
        {
            Numbers[Count] = strtoul(Name, &End, 10);
            if (*End == '\\' || *End == 0)
                Count++;
        }
    }
    return Count;
}

/*
 * The positive rule. 1 = the disk has no layout, is RAW, or has an MBR with no partition entry in use, or carries a
 * signature of these rows; 0 = anything else, or when it cannot be read.
 */
static BOOL LayoutIsScratch(ULONG Number)
{
    static BYTE Buffer[64 * 1024];
    PDRIVE_LAYOUT_INFORMATION_EX Layout = (PDRIVE_LAYOUT_INFORMATION_EX)Buffer;
    CHAR Name[64];
    DWORD Returned, Error;
    HANDLE Disk;
    BOOL Ok;
    UINT i;

    sprintf(Name, "\\\\.\\PhysicalDrive%lu", Number);
    Disk = CreateFileA(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Disk == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Buffer, sizeof(Buffer), &Returned, NULL);
    Error = GetLastError();
    CloseHandle(Disk);
    if (!Ok)
        return Error == ERROR_UNRECOGNIZED_VOLUME;   /* a disk with no recognised layout */

    switch (Layout->PartitionStyle)
    {
        case PARTITION_STYLE_RAW:
            return TRUE;
        case PARTITION_STYLE_MBR:
            if ((Layout->Mbr.Signature & PARTMGR_ROW_SIGNATURE_MASK) == PARTMGR_ROW_SIGNATURE)
                return TRUE;
            for (i = 0; i < Layout->PartitionCount && i < 128; i++)
            {
                if (Layout->PartitionEntry[i].Mbr.PartitionType != PARTITION_ENTRY_UNUSED)
                    return FALSE;
            }
            return TRUE;
        case PARTITION_STYLE_GPT:
            return (Layout->Gpt.DiskId.Data1 & PARTMGR_ROW_SIGNATURE_MASK) == PARTMGR_ROW_SIGNATURE;
    }
    return FALSE;
}

BOOL PartmgrGetScratchDisk(PULONG Number)
{
    CHAR Value[16], *End;
    ULONG Disk, Windows, Boot[2];
    UINT Found, i;

    if (!GetEnvironmentVariableA("PARTMGR_TEST_DISK", Value, sizeof(Value)) || Value[0] == 0)
    {
        skip("PARTMGR_TEST_DISK is not set: no scratch disk to repartition\n");
        return FALSE;
    }
    if (Value[0] < '0' || Value[0] > '9')
    {
        skip("PARTMGR_TEST_DISK is not a disk number: not repartitioned\n");
        return FALSE;
    }
    Disk = strtoul(Value, &End, 10);
    if (*End != 0 || Disk > 999)
    {
        skip("PARTMGR_TEST_DISK is not a disk number: not repartitioned\n");
        return FALSE;
    }

    if (!WindowsDisk(&Windows))
    {
        skip("The disk of the Windows directory cannot be told: disk %lu is not repartitioned\n", Disk);
        return FALSE;
    }
    if (Windows == Disk)
    {
        skip("Disk %lu holds the Windows directory: not repartitioned\n", Disk);
        return FALSE;
    }

    Found = SystemPartitionDisks(Boot);
    if (Found == 0)
    {
        skip("The disk of the system partition cannot be told: disk %lu is not repartitioned\n", Disk);
        return FALSE;
    }
    for (i = 0; i < Found; i++)
    {
        if (Boot[i] == Disk)
        {
            skip("Disk %lu holds the system partition (the boot loader): not repartitioned\n", Disk);
            return FALSE;
        }
    }

    if (!LayoutIsScratch(Disk))
    {
        skip("Disk %lu has a layout that is not empty and not one of these tests': not repartitioned\n", Disk);
        return FALSE;
    }

    *Number = Disk;
    return TRUE;
}
