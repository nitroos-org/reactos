/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test how a table of four MBR entries with one partition reads back after it is set
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DESTRUCTIVE: repartitions the disk whose number is in the environment
 * variable PARTMGR_TEST_DISK (at least 512 MB, nothing on it that matters).
 * The test is skipped unless that variable names a scratch disk (see
 * DiskGuard.h: not the Windows or the system partition disk, and empty or
 * carrying the signature of these tests).
 *
 * Both forms of IOCTL_DISK_SET_DRIVE_LAYOUT take a table of four entries of
 * which only the first is used, and the table reads back as set, numbered
 * from 1 (as on Windows 10): a partition at 1 MB to the end of the disk, a
 * FAT16 partition from offset 0 over the whole disk, and that FAT16 table
 * replaced by a table of four partitions.
 */

#include "precomp.h"
#include "DiskGuard.h"
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>

#define MiB (1024LL * 1024LL)
#define SIGNATURE 0x0DCE0006

static ULONG DiskNumber;

static HANDLE OpenDisk(DWORD Access)
{
    CHAR Name[64];
    sprintf(Name, "\\\\.\\PhysicalDrive%lu", DiskNumber);
    return CreateFileA(Name, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static void Refresh(HANDLE Disk)
{
    DWORD Returned;
    ok(DeviceIoControl(Disk, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &Returned, NULL),
       "IOCTL_DISK_UPDATE_PROPERTIES failed: %lu\n", GetLastError());
    /* The partition devices appear asynchronously. */
    Sleep(1000);
}

static BOOL CreateMbrDisk(HANDLE Disk)
{
    CREATE_DISK Create;
    DWORD Returned;
    BOOL Ok;

    ZeroMemory(&Create, sizeof(Create));
    Create.PartitionStyle = PARTITION_STYLE_MBR;
    Create.Mbr.Signature = SIGNATURE;
    Ok = DeviceIoControl(Disk, IOCTL_DISK_CREATE_DISK, &Create, sizeof(Create), NULL, 0, &Returned, NULL);
    Refresh(Disk);
    return Ok;
}

typedef struct _ENTRY
{
    LONGLONG Start;
    LONGLONG Length;
    BYTE Type;
} ENTRY;

/* A table of four entries; an entry of type 0 is empty. A used entry away from offset 0 has its hidden sectors set. */
static DWORD MakeLayoutEx(PDRIVE_LAYOUT_INFORMATION_EX Layout, const ENTRY *Entries)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[4]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionStyle = PARTITION_STYLE_MBR;
    Layout->PartitionCount = 4;
    Layout->Mbr.Signature = SIGNATURE;
    for (i = 0; i < 4; i++)
    {
        Layout->PartitionEntry[i].PartitionStyle = PARTITION_STYLE_MBR;
        Layout->PartitionEntry[i].RewritePartition = TRUE;
        Layout->PartitionEntry[i].StartingOffset.QuadPart = Entries[i].Start;
        Layout->PartitionEntry[i].PartitionLength.QuadPart = Entries[i].Length;
        Layout->PartitionEntry[i].Mbr.PartitionType = Entries[i].Type;
        Layout->PartitionEntry[i].Mbr.RecognizedPartition = Entries[i].Type != 0;
        Layout->PartitionEntry[i].Mbr.HiddenSectors = Entries[i].Type ? (DWORD)(Entries[i].Start / 512) : 0;
    }
    return Size;
}

static DWORD MakeLayout(PDRIVE_LAYOUT_INFORMATION Layout, const ENTRY *Entries)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry[4]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionCount = 4;
    Layout->Signature = SIGNATURE;
    for (i = 0; i < 4; i++)
    {
        Layout->PartitionEntry[i].RewritePartition = TRUE;
        Layout->PartitionEntry[i].StartingOffset.QuadPart = Entries[i].Start;
        Layout->PartitionEntry[i].PartitionLength.QuadPart = Entries[i].Length;
        Layout->PartitionEntry[i].PartitionType = Entries[i].Type;
        Layout->PartitionEntry[i].RecognizedPartition = Entries[i].Type != 0;
        Layout->PartitionEntry[i].HiddenSectors = Entries[i].Type ? (DWORD)(Entries[i].Start / 512) : 0;
    }
    return Size;
}

static BOOL SetLayout(HANDLE Disk, BOOL Ex, const ENTRY *Entries)
{
    BYTE Buffer[1024];
    DWORD Size, Returned;

    Size = Ex ? MakeLayoutEx((PVOID)Buffer, Entries) : MakeLayout((PVOID)Buffer, Entries);
    return DeviceIoControl(Disk, Ex ? IOCTL_DISK_SET_DRIVE_LAYOUT_EX : IOCTL_DISK_SET_DRIVE_LAYOUT,
                           Buffer, Size, Buffer, Size, &Returned, NULL);
}

/* The layout must read back as the four entries given, the used ones numbered from 1 */
static void ExpectLayout(HANDLE Disk, const char *When, const ENTRY *Entries)
{
    BYTE Buffer[4096];
    PDRIVE_LAYOUT_INFORMATION_EX Layout = (PVOID)Buffer;
    PPARTITION_INFORMATION_EX Entry;
    DWORD Returned;
    ULONG i, Number = 0;

    if (!DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, sizeof(Buffer), &Returned, NULL))
    {
        ok(FALSE, "%s: the layout cannot be read: %lu\n", When, GetLastError());
        return;
    }
    ok(Layout->PartitionStyle == PARTITION_STYLE_MBR && Layout->PartitionCount == 4,
       "%s: style %lu, %lu entries\n", When, Layout->PartitionStyle, Layout->PartitionCount);
    if (Layout->PartitionCount != 4)
        return;
    for (i = 0; i < 4; i++)
    {
        Entry = &Layout->PartitionEntry[i];
        if (Entries[i].Type)
            Number++;
        ok(Entry->StartingOffset.QuadPart == (Entries[i].Type ? Entries[i].Start : 0) &&
           Entry->PartitionLength.QuadPart == (Entries[i].Type ? Entries[i].Length : 0) &&
           Entry->Mbr.PartitionType == Entries[i].Type &&
           Entry->PartitionNumber == (Entries[i].Type ? Number : 0) &&
           Entry->Mbr.HiddenSectors == (Entries[i].Type ? (DWORD)(Entries[i].Start / 512) : 0),
           "%s: entry %lu at %I64d, %I64d bytes, type 0x%02x, number %lu, %lu hidden sectors\n", When, i,
           Entry->StartingOffset.QuadPart, Entry->PartitionLength.QuadPart, Entry->Mbr.PartitionType,
           Entry->PartitionNumber, Entry->Mbr.HiddenSectors);
    }
}

START_TEST(MbrLayoutReadBack)
{
    DISK_GEOMETRY_EX Geometry;
    ENTRY AtOneMiB[4], Fat16AtZero[4], Four[4];
    CHAR When[96];
    DWORD Returned;
    HANDLE Disk;
    BOOL Ex;
    ULONG i;

    if (!PartmgrGetScratchDisk(&DiskNumber))
        return;

    Disk = OpenDisk(GENERIC_READ | GENERIC_WRITE);
    if (Disk == INVALID_HANDLE_VALUE ||
        !DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &Geometry, sizeof(Geometry), &Returned, NULL) ||
        Geometry.Geometry.BytesPerSector != 512 || Geometry.DiskSize.QuadPart < 512 * MiB)
    {
        skip("Disk %lu is not a 512-byte-sector disk of at least 512 MB\n", DiskNumber);
        if (Disk != INVALID_HANDLE_VALUE)
            CloseHandle(Disk);
        return;
    }

    ZeroMemory(AtOneMiB, sizeof(AtOneMiB));
    AtOneMiB[0].Start = 1 * MiB;
    AtOneMiB[0].Length = Geometry.DiskSize.QuadPart - 1 * MiB;
    AtOneMiB[0].Type = PARTITION_IFS;

    ZeroMemory(Fat16AtZero, sizeof(Fat16AtZero));
    Fat16AtZero[0].Start = 0;
    Fat16AtZero[0].Length = Geometry.DiskSize.QuadPart;
    Fat16AtZero[0].Type = PARTITION_HUGE;

    for (i = 0; i < 4; i++)
    {
        Four[i].Start = (1 + 100 * (LONGLONG)i) * MiB;
        Four[i].Length = 90 * MiB;
    }
    Four[0].Type = PARTITION_IFS;
    Four[1].Type = PARTITION_HUGE;
    Four[2].Type = PARTITION_FAT32;
    Four[3].Type = PARTITION_FAT32_XINT13;

    for (Ex = FALSE; Ex <= TRUE; Ex++)
    {
        /* One partition at 1 MB to the end of the disk */
        if (!CreateMbrDisk(Disk))
        {
            skip("IOCTL_DISK_CREATE_DISK failed: %lu\n", GetLastError());
            break;
        }
        ok(SetLayout(Disk, Ex, AtOneMiB), "%s: the table with a partition at 1 MB was not set: %lu\n",
           Ex ? "EX" : "plain", GetLastError());
        Refresh(Disk);
        sprintf(When, "%s, a partition at 1 MB", Ex ? "EX" : "plain");
        ExpectLayout(Disk, When, AtOneMiB);

        /* One FAT16 partition from offset 0 over the whole disk, then four partitions in its place */
        ok(CreateMbrDisk(Disk), "IOCTL_DISK_CREATE_DISK failed: %lu\n", GetLastError());
        ok(SetLayout(Disk, Ex, Fat16AtZero), "%s: the table with a FAT16 partition at 0 was not set: %lu\n",
           Ex ? "EX" : "plain", GetLastError());
        Refresh(Disk);
        sprintf(When, "%s, a FAT16 partition at 0", Ex ? "EX" : "plain");
        ExpectLayout(Disk, When, Fat16AtZero);

        ok(SetLayout(Disk, Ex, Four), "%s: four partitions were not set after the FAT16 partition at 0: %lu\n",
           Ex ? "EX" : "plain", GetLastError());
        Refresh(Disk);
        sprintf(When, "%s, four partitions after the FAT16 partition at 0", Ex ? "EX" : "plain");
        ExpectLayout(Disk, When, Four);
    }

    CreateMbrDisk(Disk);
    CloseHandle(Disk);
}
