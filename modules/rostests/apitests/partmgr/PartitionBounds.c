/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that reads, writes and verifies of a partition stay inside it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DESTRUCTIVE: repartitions the disk whose number is in the environment
 * variable PARTMGR_TEST_DISK (at least 512 MB, nothing on it that matters).
 * Without that variable the test is skipped.  Two partitions lie next to each
 * other; a transfer through the first one that reaches past its end must fail
 * and must not touch the second one, and one that ends at the first one's last
 * sector must succeed.  The status (ERROR_INVALID_PARAMETER) is the one the disk
 * class driver gives a transfer outside its partition; it was not compared with
 * Windows.
 */

#include "precomp.h"
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>

#define MiB (1024LL * 1024LL)

static ULONG DiskNumber;

static HANDLE OpenDisk(DWORD Access)
{
    CHAR Name[64];
    sprintf(Name, "\\\\.\\PhysicalDrive%lu", DiskNumber);
    return CreateFileA(Name, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static HANDLE OpenPartition(ULONG Number, DWORD Access)
{
    CHAR Name[64];
    sprintf(Name, "\\\\?\\GLOBALROOT\\Device\\Harddisk%lu\\Partition%lu", DiskNumber, Number);
    return CreateFileA(Name, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* One transfer of Length bytes at Offset; returns the Win32 error (0 on success, with all bytes moved). */
static DWORD Transfer(HANDLE Handle, BOOL Write, LONGLONG Offset, PVOID Buffer, DWORD Length)
{
    OVERLAPPED Ov;
    DWORD Done = 0;
    BOOL Ok;

    ZeroMemory(&Ov, sizeof(Ov));
    Ov.Offset = (DWORD)Offset;
    Ov.OffsetHigh = (DWORD)(Offset >> 32);
    Ok = Write ? WriteFile(Handle, Buffer, Length, &Done, &Ov) : ReadFile(Handle, Buffer, Length, &Done, &Ov);
    if (!Ok)
        return GetLastError();
    return Done == Length ? 0 : ERROR_HANDLE_EOF;
}

static DWORD Verify(HANDLE Handle, LONGLONG Offset, DWORD Length)
{
    VERIFY_INFORMATION Info;
    DWORD Returned;

    Info.StartingOffset.QuadPart = Offset;
    Info.Length = Length;
    return DeviceIoControl(Handle, IOCTL_DISK_VERIFY, &Info, sizeof(Info), NULL, 0, &Returned, NULL) ? 0 : GetLastError();
}

typedef struct _TRIM_REQUEST
{
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES Attributes;
    DEVICE_DATA_SET_RANGE Range;
} TRIM_REQUEST;

/* A trim of one range, or of "the entire data set" when Length is 0. */
static DWORD Trim(HANDLE Handle, LONGLONG Offset, ULONGLONG Length)
{
    TRIM_REQUEST Request;
    DWORD Returned;

    ZeroMemory(&Request, sizeof(Request));
    Request.Attributes.Size = sizeof(Request.Attributes);
    Request.Attributes.Action = DeviceDsmAction_Trim;
    if (Length)
    {
        Request.Attributes.DataSetRangesOffset = FIELD_OFFSET(TRIM_REQUEST, Range);
        Request.Attributes.DataSetRangesLength = sizeof(Request.Range);
        Request.Range.StartingOffset = Offset;
        Request.Range.LengthInBytes = Length;
    }
    else
    {
        Request.Attributes.Flags = DEVICE_DSM_FLAG_ENTIRE_DATA_SET_RANGE;
    }
    return DeviceIoControl(Handle, IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES, &Request, sizeof(Request), NULL, 0, &Returned, NULL) ?
           0 : GetLastError();
}

static BOOL SetTwoPartitions(LONGLONG Length)
{
    BYTE Buffer[8192];
    PDRIVE_LAYOUT_INFORMATION_EX Layout = (PVOID)Buffer;
    CREATE_DISK Create;
    DWORD Returned;
    HANDLE Disk = OpenDisk(GENERIC_READ | GENERIC_WRITE);
    BOOL Ok;
    ULONG i;

    if (Disk == INVALID_HANDLE_VALUE)
        return FALSE;
    ZeroMemory(&Create, sizeof(Create));
    Create.PartitionStyle = PARTITION_STYLE_MBR;
    Create.Mbr.Signature = 0x0DCE0032;
    Ok = DeviceIoControl(Disk, IOCTL_DISK_CREATE_DISK, &Create, sizeof(Create), NULL, 0, &Returned, NULL);
    ZeroMemory(Buffer, sizeof(Buffer));
    Layout->PartitionStyle = PARTITION_STYLE_MBR;
    Layout->PartitionCount = 4;
    Layout->Mbr.Signature = 0x0DCE0032;
    for (i = 0; i < 2; i++)
    {
        PPARTITION_INFORMATION_EX Entry = &Layout->PartitionEntry[i];
        Entry->PartitionStyle = PARTITION_STYLE_MBR;
        Entry->StartingOffset.QuadPart = MiB + i * Length;
        Entry->PartitionLength.QuadPart = Length;
        Entry->RewritePartition = TRUE;
        Entry->Mbr.PartitionType = PARTITION_IFS;
        Entry->Mbr.RecognizedPartition = TRUE;
        Entry->Mbr.HiddenSectors = (DWORD)(Entry->StartingOffset.QuadPart / 512);
    }
    for (i = 2; i < 4; i++)
        Layout->PartitionEntry[i].RewritePartition = TRUE;
    Ok = Ok && DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, Layout,
                               FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[4]), NULL, 0, &Returned, NULL);
    DeviceIoControl(Disk, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &Returned, NULL);
    CloseHandle(Disk);
    /* The partition devices appear asynchronously. */
    Sleep(2000);
    return Ok;
}

static void TestBounds(void)
{
    const LONGLONG Length = 64 * MiB;
    BYTE *Mark = VirtualAlloc(NULL, 8192, MEM_COMMIT, PAGE_READWRITE);
    BYTE *Data = VirtualAlloc(NULL, 8192, MEM_COMMIT, PAGE_READWRITE);
    HANDLE P1, P2;
    DWORD Err;

    ok(SetTwoPartitions(Length), "Setting the layout failed: %lu\n", GetLastError());
    P1 = OpenPartition(1, GENERIC_READ | GENERIC_WRITE);
    P2 = OpenPartition(2, GENERIC_READ | GENERIC_WRITE);
    ok(P1 != INVALID_HANDLE_VALUE && P2 != INVALID_HANDLE_VALUE, "Opening the partitions failed: %lu\n", GetLastError());
    if (P1 == INVALID_HANDLE_VALUE || P2 == INVALID_HANDLE_VALUE)
        goto out;

    /* The first sectors of P2 carry a mark that nothing written through P1 may change. */
    FillMemory(Mark, 8192, 0xA2);
    ok_long(Transfer(P2, TRUE, 0, Mark, 8192), 0);

    /* P1's last sector, read and written: the bound is not off by one. */
    ok_long(Transfer(P1, FALSE, Length - 512, Data, 512), 0);
    FillMemory(Data, 512, 0x51);
    ok_long(Transfer(P1, TRUE, Length - 512, Data, 512), 0);
    ZeroMemory(Data, 512);
    ok_long(Transfer(P1, FALSE, Length - 512, Data, 512), 0);
    ok(Data[0] == 0x51 && Data[511] == 0x51, "P1's last sector reads %02x..%02x\n", Data[0], Data[511]);
    ok_long(Transfer(P1, FALSE, Length - 4096, Data, 4096), 0);

    /* Past P1's end, and across it: refused, P2 not read nor written. */
    FillMemory(Data, 8192, 0x5A);
    Err = Transfer(P1, FALSE, Length, Data, 512);
    ok(Err == ERROR_INVALID_PARAMETER, "A read at P1's end: %lu\n", Err);
    ok(Data[0] == 0x5A, "A read at P1's end returned P2's data (%02x)\n", Data[0]);
    ok_long(Transfer(P1, TRUE, Length, Data, 512), ERROR_INVALID_PARAMETER);
    ok_long(Transfer(P1, TRUE, Length - 512, Data, 1024), ERROR_INVALID_PARAMETER);
    ok_long(Transfer(P1, TRUE, Length + 64 * 1024, Data, 4096), ERROR_INVALID_PARAMETER);
    ok_long(Transfer(P1, FALSE, Length - 4096, Data, 8192), ERROR_INVALID_PARAMETER);

    /* A verify of P1's last sector goes on; one past it is refused. */
    ok_long(Verify(P1, Length - 512, 512), 0);
    ok_long(Verify(P1, Length, 512), ERROR_INVALID_PARAMETER);
    ok_long(Verify(P1, Length - 512, 1024), ERROR_INVALID_PARAMETER);

    /* A trim past P1's end, or of P1's "entire data set" (the whole disk below it), is refused. */
    ok_long(Trim(P1, Length, 4096), ERROR_INVALID_PARAMETER);
    ok_long(Trim(P1, Length - 4096, 8192), ERROR_INVALID_PARAMETER);
    ok_long(Trim(P1, 0, 0), ERROR_INVALID_PARAMETER);

    ZeroMemory(Data, 8192);
    ok_long(Transfer(P2, FALSE, 0, Data, 8192), 0);
    ok(!memcmp(Data, Mark, 8192), "P2's first sectors changed\n");

out:
    if (P1 != INVALID_HANDLE_VALUE)
        CloseHandle(P1);
    if (P2 != INVALID_HANDLE_VALUE)
        CloseHandle(P2);
    VirtualFree(Mark, 0, MEM_RELEASE);
    VirtualFree(Data, 0, MEM_RELEASE);
}

START_TEST(PartitionBounds)
{
    CHAR Value[16];
    DISK_GEOMETRY_EX Geometry;
    DWORD Returned;
    HANDLE Disk;

    if (!GetEnvironmentVariableA("PARTMGR_TEST_DISK", Value, sizeof(Value)))
    {
        skip("PARTMGR_TEST_DISK is not set: no scratch disk to repartition\n");
        return;
    }
    DiskNumber = strtoul(Value, NULL, 10);

    Disk = OpenDisk(GENERIC_READ);
    if (Disk == INVALID_HANDLE_VALUE ||
        !DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &Geometry, sizeof(Geometry), &Returned, NULL) ||
        Geometry.Geometry.BytesPerSector != 512 || Geometry.DiskSize.QuadPart < 512 * MiB)
    {
        skip("Disk %lu is not a 512-byte-sector disk of at least 512 MB\n", DiskNumber);
        if (Disk != INVALID_HANDLE_VALUE)
            CloseHandle(Disk);
        return;
    }
    CloseHandle(Disk);

    TestBounds();
}
