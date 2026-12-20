/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test an MBR table whose only partition, not FAT16, starts at offset 0
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DESTRUCTIVE: repartitions the disk whose number is in the environment
 * variable PARTMGR_TEST_DISK (at least 512 MB, nothing on it that matters).
 * The test is skipped unless that variable names a scratch disk (see
 * DiskGuard.h).
 *
 * Both forms of IOCTL_DISK_SET_DRIVE_LAYOUT are given a table of four entries
 * whose first is an IFS partition from offset 0 over the whole disk, with no
 * hidden sectors, on a disk that holds a plain MBR. On Windows 10 the table
 * is set and reads back as set, numbered 1.
 */

#include "precomp.h"
#include "DiskGuard.h"
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>

#define MiB (1024LL * 1024LL)
#define SIGNATURE 0x0DCE0007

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
    DeviceIoControl(Disk, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &Returned, NULL);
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

START_TEST(MbrIfsAtZero)
{
    DISK_GEOMETRY_EX Geometry;
    BYTE Buffer[1024], Read[4096];
    PDRIVE_LAYOUT_INFORMATION_EX LayoutEx = (PVOID)Buffer, Layout2 = (PVOID)Read;
    PDRIVE_LAYOUT_INFORMATION Layout = (PVOID)Buffer;
    PPARTITION_INFORMATION_EX Entry;
    DWORD Size, Returned;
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

    for (Ex = FALSE; Ex <= TRUE; Ex++)
    {
        if (!CreateMbrDisk(Disk))
        {
            skip("IOCTL_DISK_CREATE_DISK failed: %lu\n", GetLastError());
            break;
        }
        if (Ex)
        {
            Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[4]);
            ZeroMemory(LayoutEx, Size);
            LayoutEx->PartitionStyle = PARTITION_STYLE_MBR;
            LayoutEx->PartitionCount = 4;
            LayoutEx->Mbr.Signature = SIGNATURE;
            for (i = 0; i < 4; i++)
            {
                LayoutEx->PartitionEntry[i].PartitionStyle = PARTITION_STYLE_MBR;
                LayoutEx->PartitionEntry[i].RewritePartition = TRUE;
            }
            LayoutEx->PartitionEntry[0].PartitionLength = Geometry.DiskSize;
            LayoutEx->PartitionEntry[0].Mbr.PartitionType = PARTITION_IFS;
            LayoutEx->PartitionEntry[0].Mbr.RecognizedPartition = TRUE;
        }
        else
        {
            Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry[4]);
            ZeroMemory(Layout, Size);
            Layout->PartitionCount = 4;
            Layout->Signature = SIGNATURE;
            for (i = 0; i < 4; i++)
                Layout->PartitionEntry[i].RewritePartition = TRUE;
            Layout->PartitionEntry[0].PartitionLength = Geometry.DiskSize;
            Layout->PartitionEntry[0].PartitionType = PARTITION_IFS;
            Layout->PartitionEntry[0].RecognizedPartition = TRUE;
        }
        ok(DeviceIoControl(Disk, Ex ? IOCTL_DISK_SET_DRIVE_LAYOUT_EX : IOCTL_DISK_SET_DRIVE_LAYOUT,
                           Buffer, Size, Buffer, Size, &Returned, NULL),
           "%s: the table was not set: %lu\n", Ex ? "EX" : "plain", GetLastError());
        Refresh(Disk);
        if (!DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout2, sizeof(Read), &Returned, NULL))
        {
            ok(FALSE, "%s: the layout cannot be read: %lu\n", Ex ? "EX" : "plain", GetLastError());
            continue;
        }
        ok(Layout2->PartitionCount == 4, "%s: %lu entries\n", Ex ? "EX" : "plain", Layout2->PartitionCount);
        if (Layout2->PartitionCount < 1)
            continue;
        Entry = &Layout2->PartitionEntry[0];
        ok(Entry->StartingOffset.QuadPart == 0 && Entry->PartitionLength.QuadPart == Geometry.DiskSize.QuadPart &&
           Entry->Mbr.PartitionType == PARTITION_IFS && Entry->PartitionNumber == 1 && Entry->Mbr.HiddenSectors == 0,
           "%s: entry 0 at %I64d, %I64d bytes, type 0x%02x, number %lu, %lu hidden sectors\n", Ex ? "EX" : "plain",
           Entry->StartingOffset.QuadPart, Entry->PartitionLength.QuadPart, Entry->Mbr.PartitionType,
           Entry->PartitionNumber, Entry->Mbr.HiddenSectors);
    }

    CreateMbrDisk(Disk);
    CloseHandle(Disk);
}
