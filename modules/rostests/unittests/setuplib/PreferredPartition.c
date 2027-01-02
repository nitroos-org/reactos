/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for FindPreferredFreeSpace, GetUefiInstallRefusal and PartitionCreateChecks:
 *              boot partitions are never the target, nor is space that an MBR cannot describe
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <utils/gptlayout.h>
#include <utils/partlist.h>

#define SECTORS(MegaBytes) ((MegaBytes) * 2048ULL)
#define FREE_SPACE ((GPT_PARTITION_ROLE)-1)

/* Lists in memory only: no disk is opened */
static PARTLIST List;
static DISKENTRY Disks[2];
static PARTENTRY Parts[8];
static VOLENTRY Volumes[8];
static ULONG PartCount;
static PCWSTR SourcePath;

static void
NewList(
    _In_ BOOLEAN IsUefi,
    _In_ PARTITION_STYLE Style)
{
    ULONG i;

    RtlZeroMemory(&List, sizeof(List));
    RtlZeroMemory(Disks, sizeof(Disks));
    RtlZeroMemory(Parts, sizeof(Parts));
    RtlZeroMemory(Volumes, sizeof(Volumes));
    PartCount = 0;
    SourcePath = L"\\Device\\CdRom0\\amd64";
    List.IsUefi = IsUefi;
    InitializeListHead(&List.DiskListHead);
    for (i = 0; i < _countof(Disks); ++i)
    {
        Disks[i].PartList = &List;
        Disks[i].DiskNumber = i;
        Disks[i].MediaType = FixedMedia;
        Disks[i].BiosFound = TRUE;
        Disks[i].BytesPerSector = 512;
        Disks[i].SectorAlignment = 2048;
        Disks[i].SectorCount.QuadPart = SECTORS(200000);
        Disks[i].DiskStyle = Style;
        Disks[i].GptMaxEntries = 128;
        InitializeListHead(&Disks[i].PrimaryPartListHead);
        InitializeListHead(&Disks[i].LogicalPartListHead);
        InsertTailList(&List.DiskListHead, &Disks[i].ListEntry);
    }
}

static PPARTENTRY
Add(
    _In_ ULONG Disk,
    _In_ BOOLEAN IsPartitioned,
    _In_ BOOLEAN HasVolume,
    _In_ ULONG SizeInMB)
{
    PPARTENTRY Part = &Parts[PartCount];

    Part->DiskEntry = &Disks[Disk];
    Part->IsPartitioned = IsPartitioned;
    Part->SectorCount.QuadPart = SECTORS(SizeInMB);
    Part->Volume = HasVolume ? &Volumes[PartCount] : NULL;
    InsertTailList(&Disks[Disk].PrimaryPartListHead, &Part->ListEntry);
    ++PartCount;
    return Part;
}

/* As the library reads them: only EFI system and basic data partitions have a volume */
static PPARTENTRY
AddGpt(
    _In_ ULONG Disk,
    _In_ GPT_PARTITION_ROLE Role,
    _In_ ULONG SizeInMB)
{
    PPARTENTRY Part = Add(Disk, Role != FREE_SPACE, Role == GptRoleEsp || Role == GptRoleBasicData, SizeInMB);

    if (Role == FREE_SPACE)
        return Part;
    if (Role == GptRoleOther)
        Part->GptType.Data1 = 0x12345678;
    else
        GptGetTypeGuid(Role, &Part->GptType);
    Part->PartitionType = Role == GptRoleEsp ? PARTITION_FAT32 :
                          Role == GptRoleBasicData ? PARTITION_IFS : PARTITION_GPT_OTHER;
    return Part;
}

/* Type 0 is free space */
static PPARTENTRY
AddMbr(
    _In_ ULONG Disk,
    _In_ UCHAR Type,
    _In_ BOOLEAN HasVolume,
    _In_ ULONG SizeInMB)
{
    PPARTENTRY Part = Add(Disk, Type != 0, HasVolume, SizeInMB);
    Part->PartitionType = Type;
    return Part;
}

static PPARTENTRY
MakeLogical(
    _In_ PPARTENTRY Part)
{
    Part->LogicalPartition = TRUE;
    RemoveEntryList(&Part->ListEntry);
    InsertTailList(&Part->DiskEntry->LogicalPartListHead, &Part->ListEntry);
    return Part;
}

#define CHECK(MinSize, Expected) \
do { \
    PPARTENTRY Found = FindPreferredFreeSpace(&List, MinSize, SourcePath); \
    ok(Found == (Expected), "%lu MB: got entry %d, expected %d\n", (ULONG)(MinSize), \
       Found ? (int)(Found - Parts) : -1, (Expected) ? (int)((PPARTENTRY)(Expected) - Parts) : -1); \
} while (0)

#define CHECK_REFUSAL(Part, Expected) \
do { \
    int Refusal = (int)GetUefiInstallRefusal(Part); \
    ok(Refusal == (int)(Expected), "entry %d: got %d, expected %d\n", (int)((Part) - Parts), Refusal, (int)(Expected)); \
} while (0)

static void
Test_Gpt(void)
{
    PPARTENTRY Esp, Msr, Data, Recovery, Small, Free;

    /* A disk of another system: the free space behind it, never the EFI system partition in front */
    NewList(TRUE, PARTITION_STYLE_GPT);
    Esp = AddGpt(0, GptRoleEsp, 20000);
    Msr = AddGpt(0, GptRoleMsr, 20000);
    Small = AddGpt(0, FREE_SPACE, 15000);
    Data = AddGpt(0, GptRoleBasicData, 50000);
    Recovery = AddGpt(0, GptRoleRecovery, 20000);
    Free = AddGpt(0, FREE_SPACE, 40000);
    CHECK(10000, Free);
    CHECK_REFUSAL(Esp, UEFI_INSTALL_SPECIAL_PARTITION);
    CHECK_REFUSAL(Msr, UEFI_INSTALL_SPECIAL_PARTITION);
    CHECK_REFUSAL(Recovery, UEFI_INSTALL_SPECIAL_PARTITION);
    CHECK_REFUSAL(Data, UEFI_INSTALL_OK);
    CHECK_REFUSAL(Small, UEFI_INSTALL_OK);
    CHECK_REFUSAL(Free, UEFI_INSTALL_OK);

    /* No free space is large enough: nothing, not the data partition either */
    CHECK(45000, NULL);

    /* The largest space of the disk wins over the first one */
    Small->SectorCount.QuadPart = SECTORS(39000);
    CHECK(10000, Free);
    Small->SectorCount.QuadPart = SECTORS(41000);
    CHECK(10000, Small);

    /* Another disk is used only if this one has no room, however large its space is */
    Free = AddGpt(1, FREE_SPACE, 100000);
    CHECK(10000, Small);
    CHECK(50000, Free);
    Disks[1].MediaType = RemovableMedia;
    CHECK(50000, NULL);

    /* A disk without free space */
    NewList(TRUE, PARTITION_STYLE_GPT);
    Esp = AddGpt(0, GptRoleEsp, 50000);
    AddGpt(0, GptRoleMsr, 50000);
    AddGpt(0, GptRoleRecovery, 50000);
    AddGpt(0, GptRoleOther, 50000);
    CHECK(0, NULL);
    CHECK(10000, NULL);

    /* The refusal does not depend on the kind of disk or firmware */
    Disks[0].MediaType = RemovableMedia;
    CHECK_REFUSAL(Esp, UEFI_INSTALL_SPECIAL_PARTITION);
    Disks[0].MediaType = FixedMedia;
    List.IsUefi = FALSE;
    CHECK_REFUSAL(Esp, UEFI_INSTALL_SPECIAL_PARTITION);

    /* A disk with sectors that Setup does not handle */
    NewList(TRUE, PARTITION_STYLE_GPT);
    AddGpt(0, FREE_SPACE, 100000);
    Disks[0].BytesPerSector = 2048;
    CHECK(0, NULL);

    /* A blank disk: room for the EFI system and the reserved partition (216 MB) is needed too */
    NewList(TRUE, PARTITION_STYLE_GPT);
    Free = AddGpt(0, FREE_SPACE, 10215);
    CHECK(10000, NULL);
    Free->SectorCount.QuadPart = SECTORS(10216);
    CHECK(10000, Free);
}

static void
Test_Mbr(void)
{
    PPARTENTRY Esp, Recovery, Data, Free, Logical;
    ULONG i;

    NewList(FALSE, PARTITION_STYLE_MBR);
    Esp = AddMbr(0, PARTITION_MBR_ESP, FALSE, 20000);
    Recovery = AddMbr(0, PARTITION_MBR_RECOVERY, FALSE, 20000);
    AddMbr(0, 0x83, TRUE, 50000);
    Data = AddMbr(1, PARTITION_IFS, TRUE, 50000);
    CHECK_REFUSAL(Esp, UEFI_INSTALL_SPECIAL_PARTITION);
    CHECK_REFUSAL(Recovery, UEFI_INSTALL_SPECIAL_PARTITION);
    CHECK_REFUSAL(Data, UEFI_INSTALL_OK);
    CHECK(10000, NULL);
    Free = AddMbr(1, 0, FALSE, 30000);
    CHECK(10000, Free);
    CHECK(40000, NULL);

    /* The space behind four partitions cannot be used */
    NewList(FALSE, PARTITION_STYLE_MBR);
    for (i = 0; i < 4; ++i)
        AddMbr(0, PARTITION_IFS, TRUE, 20000);
    AddMbr(0, 0, FALSE, 100000);
    CHECK(10000, NULL);

    /* Space in an extended partition comes after any other */
    NewList(FALSE, PARTITION_STYLE_MBR);
    Disks[0].ExtendedPartition = AddMbr(0, PARTITION_EXTENDED, FALSE, 60000);
    Logical = MakeLogical(AddMbr(0, 0, FALSE, 60000));
    CHECK(10000, Logical);
    Free = AddMbr(0, 0, FALSE, 40000);
    CHECK(10000, Free);
    CHECK(50000, Logical);

    /* A UEFI computer does not start from an MBR disk that holds partitions */
    NewList(TRUE, PARTITION_STYLE_MBR);
    AddMbr(0, PARTITION_IFS, TRUE, 50000);
    AddMbr(0, 0, FALSE, 50000);
    CHECK(10000, NULL);
    Free = AddMbr(1, 0, FALSE, 20000);
    CHECK(10000, Free);
}

static void
Test_Disks(void)
{
    PPARTENTRY First, Second;
    VOLENTRY* Volume;

    /* A disk that the firmware does not know comes after one that it knows */
    NewList(FALSE, PARTITION_STYLE_MBR);
    First = AddMbr(0, 0, FALSE, 50000);
    AddMbr(1, PARTITION_IFS, TRUE, 50000);
    Second = AddMbr(1, 0, FALSE, 30000);
    CHECK(10000, First);
    Disks[0].BiosFound = FALSE;
    CHECK(10000, Second);
    CHECK(40000, First);
    Disks[1].BiosFound = FALSE;
    CHECK(10000, First);
    Disks[0].BiosFound = Disks[1].BiosFound = TRUE;

    /* The disk that Setup runs from is left out, by whichever name the path has */
    SourcePath = L"\\Device\\Harddisk0\\Partition1\\amd64";
    CHECK(10000, Second);
    SourcePath = L"\\device\\harddisk1\\partition1\\amd64";
    CHECK(10000, First);
    CHECK(60000, NULL);
    SourcePath = L"\\Device\\Harddisk01\\Partition1";
    CHECK(10000, First);
    SourcePath = L"\\Device\\Harddisk00\\Partition1";
    CHECK(10000, First);

    AddMbr(0, PARTITION_IFS, TRUE, 20000);
    Volume = Parts[PartCount - 1].Volume;
    wcscpy(Volume->Info.DeviceName, L"\\Device\\HarddiskVolume1");
    SourcePath = L"\\Device\\HarddiskVolume1\\amd64";
    CHECK(10000, Second);
    SourcePath = L"\\Device\\HarddiskVolume12\\amd64";
    CHECK(10000, First);
    SourcePath = NULL;
    CHECK(10000, First);
}

#define CHECK_CREATE(Part, SizeInMB, Type, Expected) \
do { \
    int Error = (int)PartitionCreateChecks(Part, (ULONGLONG)(SizeInMB) * 1024 * 1024, Type); \
    ok(Error == (int)(Expected), "%lu MB: got %d, expected %d\n", (ULONG)(SizeInMB), Error, (int)(Expected)); \
} while (0)

/* The table of an MBR disk describes the first 2^32 sectors: 2097152 MB here */
static void
Test_MbrLimit(void)
{
    PPARTENTRY Data, Free, Behind, Other;

    /* A 4 TB disk: the free space reaches over the limit */
    NewList(FALSE, PARTITION_STYLE_MBR);
    Data = AddMbr(0, PARTITION_IFS, TRUE, 1000000);
    Data->StartSector.QuadPart = SECTORS(1);
    Free = AddMbr(0, 0, FALSE, 3000000);
    Free->StartSector.QuadPart = SECTORS(1000001);
    CHECK(10000, NULL);
    CHECK_CREATE(Free, 0, 0, ERROR_BEYOND_MBR_LIMIT);
    CHECK_CREATE(Free, 0, PARTITION_EXTENDED, ERROR_BEYOND_MBR_LIMIT);
    CHECK_CREATE(Free, 1097152, 0, ERROR_BEYOND_MBR_LIMIT);
    CHECK_CREATE(Free, 1097151, 0, NOT_AN_ERROR);
    CHECK_CREATE(Free, 1097151, PARTITION_EXTENDED, NOT_AN_ERROR);
    CHECK_CREATE(Free, 1, 0, NOT_AN_ERROR);
    ok(FindFreeSpaceOnDisk(&List, 0, 20000) == Free, "A smaller partition fits into this space\n");
    ok(FindFreeSpaceOnDisk(&List, 0, 1097152) == NULL, "No partition of this size fits below the limit\n");

    /* Space that ends at the limit is used, space that starts there is not */
    Free->SectorCount.QuadPart = SECTORS(1097151);
    Behind = AddMbr(0, 0, FALSE, 1900000);
    Behind->StartSector.QuadPart = SECTORS(2097152);
    CHECK(10000, Free);
    CHECK_CREATE(Free, 0, 0, NOT_AN_ERROR);
    CHECK_CREATE(Behind, 0, 0, ERROR_BEYOND_MBR_LIMIT);
    CHECK_CREATE(Behind, 1, 0, ERROR_BEYOND_MBR_LIMIT);

    /* The next disk is taken instead */
    Free->IsPartitioned = TRUE;
    Free->PartitionType = PARTITION_IFS;
    CHECK(10000, NULL);
    Other = AddMbr(1, 0, FALSE, 20000);
    CHECK(10000, Other);

    /* The limit is a number of sectors */
    Disks[0].BytesPerSector = 4096;
    CHECK_CREATE(Behind, 1, 0, ERROR_BEYOND_MBR_LIMIT);
    Behind->StartSector.QuadPart = SECTORS(1000001);
    CHECK_CREATE(Behind, 8 * 1000000, 0, NOT_AN_ERROR);

    /* Not for a GPT disk, nor for a blank disk that becomes one */
    NewList(TRUE, PARTITION_STYLE_GPT);
    Free = AddGpt(0, FREE_SPACE, 4000000);
    CHECK(10000, Free);
    CHECK_CREATE(Free, 0, 0, NOT_AN_ERROR);
    NewList(TRUE, PARTITION_STYLE_MBR);
    Free = AddMbr(0, 0, FALSE, 4000000);
    CHECK(10000, Free);
    CHECK_CREATE(Free, 0, 0, NOT_AN_ERROR);

    /* But for one that stays an MBR disk */
    Disks[0].MediaType = RemovableMedia;
    CHECK_CREATE(Free, 0, 0, ERROR_BEYOND_MBR_LIMIT);
}

START_TEST(PreferredPartition)
{
    /* No disk at all */
    NewList(TRUE, PARTITION_STYLE_GPT);
    CHECK(0, NULL);
    InitializeListHead(&List.DiskListHead);
    CHECK(0, NULL);

    Test_Gpt();
    Test_Mbr();
    Test_Disks();
    Test_MbrLimit();
}
