/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that a super-floppy disk refuses a multi-partition layout without keeping anything
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DESTRUCTIVE: repartitions the disk whose number is in the environment
 * variable PARTMGR_TEST_DISK (at least 512 MB, nothing on it that matters).
 * The test is skipped unless that variable names a scratch disk (see
 * DiskGuard.h: not the Windows or the system partition disk, and empty or
 * carrying the signature of these tests).
 *
 * Sector 0 is written so that the disk reads as a super-floppy (one FAT16
 * entry covering the disk from offset 0). Both forms of IOCTL_DISK_SET_DRIVE_LAYOUT then refuse a
 * layout of more than one partition, many times over, and the number of
 * the partition manager's outstanding pool allocations stays where it was.
 */

#include "precomp.h"
#include "DiskGuard.h"
#include <ndk/exfuncs.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>

#define MiB (1024LL * 1024LL)
#define REFUSALS 2000
#define PARTMGR_POOL_TAG 0x4D747250 /* the driver's tag, "PrtM" in memory */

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
    Create.Mbr.Signature = 0x0DCE0005;
    Ok = DeviceIoControl(Disk, IOCTL_DISK_CREATE_DISK, &Create, sizeof(Create), NULL, 0, &Returned, NULL);
    Refresh(Disk);
    return Ok;
}

/* Allocations of the partition manager's pool tag not freed yet; -1 if that cannot be read. */
static LONGLONG OutstandingAllocations(void)
{
    PSYSTEM_POOLTAG_INFORMATION Info;
    ULONG Size = 0x10000, Length = 0, i;
    LONGLONG Count = -1;
    NTSTATUS Status;

    for (;;)
    {
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Info)
            return -1;
        Status = NtQuerySystemInformation(SystemPoolTagInformation, Info, Size, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Info);
        Size = Length + 0x10000;
    }
    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < Info->Count; i++)
        {
            if (Info->TagInfo[i].TagUlong == PARTMGR_POOL_TAG)
            {
                Count = (LONGLONG)Info->TagInfo[i].PagedAllocs - Info->TagInfo[i].PagedFrees +
                        (LONGLONG)Info->TagInfo[i].NonPagedAllocs - Info->TagInfo[i].NonPagedFrees;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Count;
}

/* Number of entries and offset of the first one in the disk's layout; FALSE if it cannot be read. */
static BOOL ReadLayout(HANDLE Disk, ULONG *Count, LONGLONG *FirstStart)
{
    BYTE Buffer[4096];
    PDRIVE_LAYOUT_INFORMATION_EX Layout = (PVOID)Buffer;
    DWORD Returned;

    if (!DeviceIoControl(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, sizeof(Buffer), &Returned, NULL))
        return FALSE;
    *Count = Layout->PartitionCount;
    *FirstStart = Layout->PartitionCount ? Layout->PartitionEntry[0].StartingOffset.QuadPart : -1;
    return TRUE;
}

/* Four entries, the first a 32 MB partition at 1 MB. */
static DWORD MakeLayout(PDRIVE_LAYOUT_INFORMATION Layout)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry[4]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionCount = 4;
    Layout->Signature = 0x0DCE0005;
    for (i = 0; i < 4; i++)
        Layout->PartitionEntry[i].RewritePartition = TRUE;
    Layout->PartitionEntry[0].StartingOffset.QuadPart = 1 * MiB;
    Layout->PartitionEntry[0].PartitionLength.QuadPart = 32 * MiB;
    Layout->PartitionEntry[0].PartitionType = PARTITION_IFS;
    Layout->PartitionEntry[0].RecognizedPartition = TRUE;
    Layout->PartitionEntry[0].HiddenSectors = (DWORD)(1 * MiB / 512);
    return Size;
}

static DWORD MakeLayoutEx(PDRIVE_LAYOUT_INFORMATION_EX Layout)
{
    DWORD Size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry[4]);
    ULONG i;

    ZeroMemory(Layout, Size);
    Layout->PartitionStyle = PARTITION_STYLE_MBR;
    Layout->PartitionCount = 4;
    Layout->Mbr.Signature = 0x0DCE0005;
    for (i = 0; i < 4; i++)
    {
        Layout->PartitionEntry[i].PartitionStyle = PARTITION_STYLE_MBR;
        Layout->PartitionEntry[i].RewritePartition = TRUE;
    }
    Layout->PartitionEntry[0].StartingOffset.QuadPart = 1 * MiB;
    Layout->PartitionEntry[0].PartitionLength.QuadPart = 32 * MiB;
    Layout->PartitionEntry[0].Mbr.PartitionType = PARTITION_IFS;
    Layout->PartitionEntry[0].Mbr.RecognizedPartition = TRUE;
    Layout->PartitionEntry[0].Mbr.HiddenSectors = (DWORD)(1 * MiB / 512);
    return Size;
}

/*
 * Writes sector 0 the way a disk formatted without a partition table looks to the partition reader: a jump
 * instruction, the boot signature, and where a table would be, bytes that are no valid table (here a first
 * entry that runs past the end of the disk). The reader then reports one FAT16 entry from offset 0 over the
 * whole disk: a super-floppy.
 */
static BOOL MakeSuperFloppy(HANDLE Disk, LONGLONG DiskSize)
{
    PBYTE Sector;
    LARGE_INTEGER Zero;
    DWORD Written = 0;
    BOOL Ok;

    UNREFERENCED_PARAMETER(DiskSize);
    Sector = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Sector)
        return FALSE;
    Sector[0] = 0xEB; Sector[1] = 0x3C; Sector[2] = 0x90;
    Sector[0x1BE + 4] = PARTITION_FAT_16;
    *(PULONG)&Sector[0x1BE + 8] = 1;            /* first sector */
    *(PULONG)&Sector[0x1BE + 12] = 0x7FFFFFFF;  /* length: far past the end of the disk */
    Sector[510] = 0x55; Sector[511] = 0xAA;

    Zero.QuadPart = 0;
    Ok = SetFilePointerEx(Disk, Zero, NULL, FILE_BEGIN) &&
         WriteFile(Disk, Sector, 512, &Written, NULL) && Written == 512;
    VirtualFree(Sector, 0, MEM_RELEASE);
    Refresh(Disk);
    return Ok;
}

static void TestRefusal(HANDLE Disk, LONGLONG DiskSize)
{
    BYTE Buffer[1024];
    PDRIVE_LAYOUT_INFORMATION Layout = (PVOID)Buffer;
    PDRIVE_LAYOUT_INFORMATION_EX LayoutEx = (PVOID)Buffer;
    LONGLONG Before, After, Start;
    ULONG i, Count, Refused = 0, OtherError = 0;
    DWORD Size, Returned;
    BOOL Ok;

    if (!MakeSuperFloppy(Disk, DiskSize))
    {
        skip("Sector 0 of the scratch disk could not be written: %lu\n", GetLastError());
        return;
    }
    Count = 0; Start = -1;
    ok(ReadLayout(Disk, &Count, &Start) && Count == 1 && Start == 0,
       "the disk does not read as a super-floppy: %lu entries, first at %I64d\n", Count, Start);
    if (Count != 1 || Start != 0)
        return;

    Before = OutstandingAllocations();
    if (Before < 0)
    {
        skip("The pool tag counters cannot be read\n");
        return;
    }

    /* The first form */
    for (i = 0; i < REFUSALS; i++)
    {
        Size = MakeLayout(Layout);
        Ok = DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT, Layout, Size, NULL, 0, &Returned, NULL);
        if (!Ok && GetLastError() == ERROR_INVALID_FUNCTION)
            Refused++;
        else if (!Ok)
            OtherError++;
    }
    After = OutstandingAllocations();
    ok(Refused == REFUSALS, "plain: %lu of %u layouts refused as not supported (%lu other errors)\n", Refused, REFUSALS, OtherError);
    ok(After - Before < REFUSALS / 20, "plain: %I64d more outstanding allocations after %u refusals\n", After - Before, REFUSALS);
    ok(ReadLayout(Disk, &Count, &Start) && Count == 1 && Start == 0, "plain: the super-floppy layout changed: %lu entries, first at %I64d\n", Count, Start);

    /* The extended form */
    Before = OutstandingAllocations();
    Refused = OtherError = 0;
    for (i = 0; i < REFUSALS; i++)
    {
        Size = MakeLayoutEx(LayoutEx);
        Ok = DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, LayoutEx, Size, NULL, 0, &Returned, NULL);
        if (!Ok && GetLastError() == ERROR_INVALID_FUNCTION)
            Refused++;
        else if (!Ok)
            OtherError++;
    }
    After = OutstandingAllocations();
    ok(Refused == REFUSALS, "EX: %lu of %u layouts refused as not supported (%lu other errors)\n", Refused, REFUSALS, OtherError);
    ok(After - Before < REFUSALS / 20, "EX: %I64d more outstanding allocations after %u refusals\n", After - Before, REFUSALS);
    ok(ReadLayout(Disk, &Count, &Start) && Count == 1 && Start == 0, "EX: the super-floppy layout changed: %lu entries, first at %I64d\n", Count, Start);

    /* Initialised again, the disk takes the same layout */
    ok(CreateMbrDisk(Disk), "IOCTL_DISK_CREATE_DISK failed: %lu\n", GetLastError());
    ok(ReadLayout(Disk, &Count, &Start), "the layout cannot be read: %lu\n", GetLastError());
    Size = MakeLayout(Layout);
    ok(DeviceIoControl(Disk, IOCTL_DISK_SET_DRIVE_LAYOUT, Layout, Size, Layout, Size, &Returned, NULL),
       "plain: the layout was not taken after the disk was initialised again: %lu\n", GetLastError());
    Refresh(Disk);
    ok(ReadLayout(Disk, &Count, &Start) && Start == 1 * MiB, "the new layout starts at %I64d\n", Start);
}

START_TEST(SuperFloppyRefusal)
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

    TestRefusal(Disk, Geometry.DiskSize.QuadPart);
    CloseHandle(Disk);
}
