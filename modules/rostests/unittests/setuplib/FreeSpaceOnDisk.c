/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for FindFreeSpaceOnDisk: unattended setup takes free space of the named disk, and nothing else
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <utils/partlist.h>

#define SECTORS(MegaBytes) ((MegaBytes) * 2048ULL)

/* Lists in memory only: no disk is opened */
static PARTLIST List;
static DISKENTRY Disks[3];
static PARTENTRY Parts[8];
static ULONG PartCount;

static void
NewList(
    _In_ BOOLEAN IsUefi)
{
    ULONG i;

    RtlZeroMemory(&List, sizeof(List));
    RtlZeroMemory(Disks, sizeof(Disks));
    RtlZeroMemory(Parts, sizeof(Parts));
    PartCount = 0;
    List.IsUefi = IsUefi;
    InitializeListHead(&List.DiskListHead);
    for (i = 0; i < _countof(Disks); ++i)
    {
        Disks[i].PartList = &List;
        Disks[i].DiskNumber = i;
        Disks[i].MediaType = FixedMedia;
        Disks[i].BytesPerSector = 512;
        Disks[i].SectorAlignment = 2048;
        Disks[i].SectorCount.QuadPart = SECTORS(100000);
        Disks[i].DiskStyle = IsUefi ? PARTITION_STYLE_GPT : PARTITION_STYLE_MBR;
        Disks[i].GptMaxEntries = 128;
        InitializeListHead(&Disks[i].PrimaryPartListHead);
        InitializeListHead(&Disks[i].LogicalPartListHead);
        InsertTailList(&List.DiskListHead, &Disks[i].ListEntry);
    }
}

/* A region of SizeInMB; Type 0 is free space */
static PPARTENTRY
Add(
    _In_ ULONG Disk,
    _In_ UCHAR Type,
    _In_ ULONG SizeInMB)
{
    PPARTENTRY Part = &Parts[PartCount++];

    Part->DiskEntry = &Disks[Disk];
    Part->PartitionType = Type;
    Part->IsPartitioned = (Type != 0);
    Part->SectorCount.QuadPart = SECTORS(SizeInMB);
    InsertTailList(&Disks[Disk].PrimaryPartListHead, &Part->ListEntry);
    return Part;
}

#define CHECK(Disk, MinSize, Expected) \
do { \
    PPARTENTRY Found = FindFreeSpaceOnDisk(&List, Disk, MinSize); \
    ok(Found == (Expected), "disk %lu, %lu MB: got region %d, expected %d\n", (ULONG)(Disk), (ULONG)(MinSize), \
       Found ? (int)(Found - Parts) : -1, (Expected) ? (int)((PPARTENTRY)(Expected) - Parts) : -1); \
} while (0)

START_TEST(FreeSpaceOnDisk)
{
    PPARTENTRY Free0, Free1;
    BOOLEAN IsUefi;
    ULONG i;

    for (IsUefi = FALSE; IsUefi <= TRUE; ++IsUefi)
    {
        /* Disk 0 is full, disk 1 is empty */
        NewList(IsUefi);
        Add(0, PARTITION_IFS, 100000);
        Free1 = Add(1, 0, 100000);
        CHECK(0, 1000, NULL);
        CHECK(1, 1000, Free1);
        CHECK(2, 1000, NULL);   /* nothing known about it */
        CHECK(7, 1000, NULL);   /* no such disk */

        /* The free space is behind somebody's partitions, and too small in front of them */
        NewList(IsUefi);
        Add(0, 0, 500);
        Add(0, PARTITION_IFS, 50000);
        Free0 = Add(0, 0, 40000);
        Free1 = Add(1, 0, 100000);
        CHECK(0, 1000, Free0);
        CHECK(0, 50000, NULL);  /* not on the other disk either */
        CHECK(1, 50000, Free1);

        /* Not on a removable disk */
        Disks[1].MediaType = RemovableMedia;
        CHECK(1, 1000, NULL);

        /* No disk has free space */
        NewList(IsUefi);
        Add(0, PARTITION_IFS, 100000);
        Add(1, PARTITION_IFS, 100000);
        CHECK(0, 0, NULL);
        CHECK(1, 0, NULL);
    }

    /* An MBR disk with four partitions has no entry for the free space behind them */
    NewList(FALSE);
    for (i = 0; i < 4; ++i)
        Add(0, PARTITION_IFS, 10000);
    Add(0, 0, 60000);
    CHECK(0, 1000, NULL);

    /* Free space in an extended partition is not used, free space behind it is */
    NewList(FALSE);
    Disks[0].ExtendedPartition = Add(0, PARTITION_EXTENDED, 60000);
    Free0 = Add(0, 0, 60000);
    Free0->LogicalPartition = TRUE;
    RemoveEntryList(&Free0->ListEntry);
    InsertTailList(&Disks[0].LogicalPartListHead, &Free0->ListEntry);
    CHECK(0, 1000, NULL);
    Free1 = Add(0, 0, 40000);
    CHECK(0, 1000, Free1);

    /* UEFI: the EFI system partition and the reserved one (216 MB) need room in the same space */
    NewList(TRUE);
    Free0 = Add(0, 0, 1215);
    CHECK(0, 1000, NULL);
    Free0->SectorCount.QuadPart = SECTORS(1216);
    CHECK(0, 1000, Free0);
}
