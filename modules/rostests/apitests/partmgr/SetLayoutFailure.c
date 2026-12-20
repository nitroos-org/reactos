/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that IOCTL_DISK_SET_DRIVE_LAYOUT(_EX) reports a table it could not write
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DESTRUCTIVE: repartitions the disk whose number is in the environment
 * variable PARTMGR_TEST_DISK (at least 512 MB, nothing on it that matters).
 * The test is skipped unless that variable names a scratch disk (see
 * DiskGuard.h: not the Windows or the system partition disk, and empty or
 * carrying the signature of these tests).
 *
 * The partition table writer refuses a single MBR entry that starts at
 * offset 0 with no hidden sectors unless it is a non-bootable FAT16
 * partition (the form of a disk without a partition table). Both forms of
 * the request must report that refusal, leave the output buffer alone, and
 * the disk must keep the layout it had.
 *
 * A table that is set with no output buffer or one too short for the new
 * layout succeeds and returns the bytes that fit (as on Windows 10).
 */

#include "precomp.h"
#include "DiskGuard.h"
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>

#define MiB (1024LL * 1024LL)
#define GUARD 0xA5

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
    Create.Mbr.Signature = 0x0DCE0004;
    Ok = DeviceIoControl(Disk, IOCTL_DISK_CREATE_DISK, &Create, sizeof(Create), NULL, 0, &Returned, NULL);
    Refresh(Disk);
    return Ok;
}

/*
 * An MBR layout of Count entries (one table of 4, or the single entry of the refused form): the first is a
 * partition of Length bytes at Start with Hidden hidden sectors, the others are empty.
 */
static DWORD MakeLayoutEx(PDRIVE_LAYOUT_INFORMATION_EX Layout, ULONG Count, LONGLONG Start, LONGLONG Length, DWORD Hidden)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[Count]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionStyle = PARTITION_STYLE_MBR;
    Layout->PartitionCount = Count;
    Layout->Mbr.Signature = 0x0DCE0004;
    for (i = 0; i < Count; i++)
    {
        Layout->PartitionEntry[i].PartitionStyle = PARTITION_STYLE_MBR;
        Layout->PartitionEntry[i].RewritePartition = TRUE;
    }
    Layout->PartitionEntry[0].StartingOffset.QuadPart = Start;
    Layout->PartitionEntry[0].PartitionLength.QuadPart = Length;
    Layout->PartitionEntry[0].Mbr.PartitionType = PARTITION_IFS;
    Layout->PartitionEntry[0].Mbr.RecognizedPartition = TRUE;
    Layout->PartitionEntry[0].Mbr.HiddenSectors = Hidden;
    return Size;
}

static DWORD MakeLayout(PDRIVE_LAYOUT_INFORMATION Layout, ULONG Count, LONGLONG Start, LONGLONG Length, DWORD Hidden)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry[Count]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionCount = Count;
    Layout->Signature = 0x0DCE0004;
    for (i = 0; i < Count; i++)
        Layout->PartitionEntry[i].RewritePartition = TRUE;
    Layout->PartitionEntry[0].StartingOffset.QuadPart = Start;
    Layout->PartitionEntry[0].PartitionLength.QuadPart = Length;
    Layout->PartitionEntry[0].PartitionType = PARTITION_IFS;
    Layout->PartitionEntry[0].RecognizedPartition = TRUE;
    Layout->PartitionEntry[0].HiddenSectors = Hidden;
    return Size;
}

/* Start and length of the first used partition of the disk's layout; FALSE if there is none. */
static BOOL FirstPartition(HANDLE Disk, LONGLONG *Start, LONGLONG *Length)
{
    BYTE Buffer[4096];
    PDRIVE_LAYOUT_INFORMATION_EX Layout = (PVOID)Buffer;
    DWORD Returned;
    ULONG i;

    *Start = *Length = -1;
    if (!DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, sizeof(Buffer), &Returned, NULL))
        return FALSE;
    for (i = 0; i < Layout->PartitionCount; i++)
    {
        if (Layout->PartitionEntry[i].Mbr.PartitionType != PARTITION_ENTRY_UNUSED)
        {
            *Start = Layout->PartitionEntry[i].StartingOffset.QuadPart;
            *Length = Layout->PartitionEntry[i].PartitionLength.QuadPart;
            return TRUE;
        }
    }
    return FALSE;
}

static void ExpectLayout(HANDLE Disk, const char *When, LONGLONG Length)
{
    LONGLONG Start, Got;

    ok(FirstPartition(Disk, &Start, &Got), "%s: the disk has no partition\n", When);
    ok(Start == 1 * MiB && Got == Length, "%s: first partition at %I64d, %I64d bytes; expected 1 MB, %I64d\n",
       When, Start, Got, Length);
}

static void TestRefusedTable(HANDLE Disk)
{
    BYTE InBuffer[1024], Out[1024];
    PDRIVE_LAYOUT_INFORMATION_EX LayoutEx = (PVOID)InBuffer;
    PDRIVE_LAYOUT_INFORMATION Layout = (PVOID)InBuffer;
    DWORD Size, Returned;
    BOOL Ok;

    /* A layout the writer takes */
    Size = MakeLayoutEx(LayoutEx, 4, 1 * MiB, 48 * MiB, (DWORD)(1 * MiB / 512));
    ok(DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, LayoutEx, Size, NULL, 0, &Returned, NULL),
       "setting a 48 MB partition failed: %lu\n", GetLastError());
    Refresh(Disk);
    ExpectLayout(Disk, "after the first layout", 48 * MiB);

    /* The extended form, a table the writer refuses (nothing is returned for a failed call, so only the
       caller's buffer is looked at) */
    Size = MakeLayoutEx(LayoutEx, 1, 0, 64 * MiB, 0);
    memset(Out, GUARD, sizeof(Out));
    SetLastError(0xDEADBEEF);
    Ok = DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, LayoutEx, Size, Out, sizeof(Out), &Returned, NULL);
    ok(!Ok, "EX: a table that was not written was reported as set\n");
    if (!Ok)
        ok(GetLastError() != ERROR_SUCCESS && GetLastError() != 0xDEADBEEF, "EX: no error code: %lu\n", GetLastError());
    ok(Out[0] == GUARD && Out[Size - 1] == GUARD, "EX: the output buffer was written for a failed write\n");
    Refresh(Disk);
    ExpectLayout(Disk, "after the refused EX table", 48 * MiB);

    /* The first form, the same table */
    Size = MakeLayout(Layout, 1, 0, 64 * MiB, 0);
    memset(Out, GUARD, sizeof(Out));
    SetLastError(0xDEADBEEF);
    Ok = DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT, Layout, Size, Out, sizeof(Out), &Returned, NULL);
    ok(!Ok, "plain: a table that was not written was reported as set\n");
    if (!Ok)
        ok(GetLastError() != ERROR_SUCCESS && GetLastError() != 0xDEADBEEF, "plain: no error code: %lu\n", GetLastError());
    ok(Out[0] == GUARD && Out[Size - 1] == GUARD, "plain: the output buffer was written for a failed write\n");
    Refresh(Disk);
    ExpectLayout(Disk, "after the refused plain table", 48 * MiB);

    /* A good table is still taken by both forms */
    Size = MakeLayout(Layout, 4, 1 * MiB, 40 * MiB, (DWORD)(1 * MiB / 512));
    Returned = 0xDEADBEEF;
    ok(DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT, Layout, Size, Layout, Size, &Returned, NULL),
       "plain: setting a 40 MB partition failed: %lu\n", GetLastError());
    ok(Returned == Size, "plain: %lu bytes returned, expected %lu\n", Returned, Size);
    Refresh(Disk);
    ExpectLayout(Disk, "after the good plain table", 40 * MiB);

    Size = MakeLayoutEx(LayoutEx, 4, 1 * MiB, 56 * MiB, (DWORD)(1 * MiB / 512));
    Returned = 0xDEADBEEF;
    ok(DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, LayoutEx, Size, LayoutEx, Size, &Returned, NULL),
       "EX: setting a 56 MB partition failed: %lu\n", GetLastError());
    ok(Returned == Size, "EX: %lu bytes returned, expected %lu\n", Returned, Size);
    Refresh(Disk);
    ExpectLayout(Disk, "after the good EX table", 56 * MiB);
}

/* A table that is set returns as much of the new layout as fits in the caller's buffer, and no more */
static void TestShortOutput(HANDLE Disk)
{
    BYTE InBuffer[1024], Out[1024];
    PDRIVE_LAYOUT_INFORMATION_EX LayoutEx = (PVOID)InBuffer;
    PDRIVE_LAYOUT_INFORMATION Layout = (PVOID)InBuffer;
    DWORD Size, OutSize, Returned, Sizes[3];
    ULONG Form, i;
    BOOL Ok;

    for (Form = 0; Form < 2; Form++)
    {
        Size = Form ? MakeLayoutEx(LayoutEx, 4, 1 * MiB, 44 * MiB, (DWORD)(1 * MiB / 512))
                    : MakeLayout(Layout, 4, 1 * MiB, 44 * MiB, (DWORD)(1 * MiB / 512));
        Sizes[0] = 0;
        Sizes[1] = 4;
        Sizes[2] = Size - 1;
        for (i = 0; i < 3; i++)
        {
            OutSize = Sizes[i];
            memset(Out, GUARD, sizeof(Out));
            Returned = 0xDEADBEEF;
            Ok = DeviceIoControl(Disk, Form ? IOCTL_DISK_SET_DRIVE_LAYOUT_EX : IOCTL_DISK_SET_DRIVE_LAYOUT,
                                 InBuffer, Size, OutSize ? Out : NULL, OutSize, &Returned, NULL);
            ok(Ok, "%s, %lu-byte output: the table was not set: %lu\n", Form ? "EX" : "plain", OutSize, GetLastError());
            ok(Returned == OutSize, "%s, %lu-byte output: %lu bytes returned\n", Form ? "EX" : "plain", OutSize, Returned);
            ok(Out[OutSize] == GUARD, "%s, %lu-byte output: a byte past the buffer was written\n", Form ? "EX" : "plain", OutSize);
            /* The first field: the partition count of the first form, the partition style of the second */
            if (OutSize >= sizeof(DWORD))
                ok(*(PDWORD)Out == (Form ? (DWORD)PARTITION_STYLE_MBR : 4), "%s, %lu-byte output: the layout starts with %lu\n",
                   Form ? "EX" : "plain", OutSize, *(PDWORD)Out);
        }
        Refresh(Disk);
        ExpectLayout(Disk, Form ? "after the EX tables with a short output" : "after the plain tables with a short output", 44 * MiB);
    }
}

START_TEST(SetLayoutFailure)
{
    DISK_GEOMETRY_EX Geometry;
    DWORD Returned;
    HANDLE Disk;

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

    if (!CreateMbrDisk(Disk))
    {
        skip("IOCTL_DISK_CREATE_DISK failed: %lu\n", GetLastError());
        CloseHandle(Disk);
        return;
    }

    TestRefusedTable(Disk);
    TestShortOutput(Disk);
    CloseHandle(Disk);
}
