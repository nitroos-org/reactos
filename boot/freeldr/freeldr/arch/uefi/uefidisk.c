/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Disk Access Functions
 * COPYRIGHT:   Copyright 2022-2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <uefildr.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(DISK);

#define TAG_HW_RESOURCE_LIST    'lRwH'
#define TAG_HW_DISK_CONTEXT     'cDwH'
#define FIRST_BIOS_DISK 0x80
#define FIRST_PARTITION 1

/* Maximum block size we support (8KB) - filters out flash devices */
#define MAX_SUPPORTED_BLOCK_SIZE 8192

#include "disk/part_gpt.h"

typedef struct tagDISKCONTEXT
{
    UCHAR DriveNumber;
    ULONG SectorSize;
    ULONGLONG SectorOffset;
    ULONGLONG SectorCount;
    ULONGLONG SectorNumber;
} DISKCONTEXT;

typedef struct _INTERNAL_UEFI_DISK
{
    EFI_HANDLE Handle;
    ULONG UefiHandleIndex;
    UCHAR ArcDriveNumber;
    BOOLEAN IsThisTheBootDrive;
    CHAR DiskIdentifier[20];
} INTERNAL_UEFI_DISK, *PINTERNAL_UEFI_DISK;

/* GLOBALS *******************************************************************/

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;
extern EFI_HANDLE PublicBootHandle; /* Freeldr itself */

/* Made to match BIOS */
PVOID DiskReadBuffer;
static PVOID DiskReadBufferRaw;
static ULONG DiskReadBufferAlignment;
static BOOLEAN DiskReadBufferFromPool;
static BOOLEAN DiskReadBufferFallbackPool = FALSE;
static UCHAR PcBiosDiskCount;

UCHAR FrldrBootDrive;
ULONG FrldrBootPartition;
SIZE_T DiskReadBufferSize;

/* UEFI-specific */
static ULONG UefiBootRootIndex = 0;
static ULONG PublicBootArcDisk = 0;
static INTERNAL_UEFI_DISK* InternalUefiDisk = NULL;
static EFI_GUID BlockIoGuid = BLOCK_IO_PROTOCOL;

/* Size of the buffer that reads go through when the caller's memory cannot be read into directly,
   and the most that one direct read asks the firmware for */
#define UEFI_DISK_READ_BUFFER_SIZE  0x40000
#define UEFI_DISK_DIRECT_READ_SIZE  0x100000

/* What the devices have taken so far: the most bytes one command asks for (halved when a read fails, down to
   one page), and whether reads into the caller's memory work at all (see UefiDiskRead) */
static ULONG UefiMaxRequest = UEFI_DISK_DIRECT_READ_SIZE;
static BOOLEAN UefiNoDirectRead = FALSE;
static EFI_HANDLE* handles = NULL;
static ULONG HandleCount = 0;

/* FUNCTIONS *****************************************************************/

/* For disk.c!DiskError() */
PCSTR
DiskGetErrorCodeString(
    _In_ ULONG ErrorCode)
{
    return NULL;
}

static
BOOLEAN
UefiIsAlignedPointer(
    IN PVOID Pointer,
    IN ULONG Alignment)
{
    ULONG_PTR Value;

    if (Alignment <= 1)
        return TRUE;

    Value = (ULONG_PTR)Pointer;
    return ((Value & (Alignment - 1)) == 0);
}

static
BOOLEAN
UefiEnsureDiskReadBufferAligned(
    IN ULONG Alignment)
{
    ULONG RequiredAlignment = (Alignment == 0) ? 1 : Alignment;
    EFI_STATUS Status;

    if (DiskReadBuffer != NULL && DiskReadBufferAlignment >= RequiredAlignment &&
        UefiIsAlignedPointer(DiskReadBuffer, RequiredAlignment))
    {
        return TRUE;
    }

    DiskReadBufferAlignment = RequiredAlignment;

    if (DiskReadBufferRaw != NULL && DiskReadBufferFromPool)
    {
        if (DiskReadBufferFallbackPool)
        {
            MmFreeMemory(DiskReadBufferRaw);
        }
        else
        {
            GlobalSystemTable->BootServices->FreePool(DiskReadBufferRaw);
        }
        
        DiskReadBufferRaw = NULL;
        DiskReadBuffer = NULL;
        DiskReadBufferFromPool = FALSE;
        DiskReadBufferFallbackPool = FALSE;
    }

    Status = GlobalSystemTable->BootServices->AllocatePool(EfiLoaderData,
                                                           DiskReadBufferSize + RequiredAlignment,
                                                           (void**)&DiskReadBufferRaw);
    if (EFI_ERROR(Status) || DiskReadBufferRaw == NULL)
    {
        /* This can sometimes happen on Mac firmware and probably happens on other EFI 1.x devices as well. */
        WARN("Failed to allocate aligned disk read buffer using AllocatePool, trying MmAllocateMemoryWithType (buffer size = 0x%X, alignment %lu)\n",
             DiskReadBufferSize, RequiredAlignment);
        DiskReadBufferRaw = MmAllocateMemoryWithType(DiskReadBufferSize + RequiredAlignment,
                                                     LoaderFirmwareTemporary);
        if (DiskReadBufferRaw == NULL)
        {
            /* That failed too */
            ERR("Failed to allocate aligned disk read buffer (buffer size = 0x%X, alignment %lu)\n",
                DiskReadBufferSize, RequiredAlignment);
            return FALSE;
        }
        
        DiskReadBufferFallbackPool = TRUE;
    }
    
    DiskReadBufferFromPool = TRUE;

    DiskReadBuffer = (PVOID)ALIGN_UP_POINTER_BY(DiskReadBufferRaw, RequiredAlignment);
    if (!UefiIsAlignedPointer(DiskReadBuffer, RequiredAlignment))
    {
        ERR("Aligned disk read buffer is not properly aligned (align %lu)\n", RequiredAlignment);
        return FALSE;
    }

    return TRUE;
}

/* GPT Support Functions *****************************************************/

// Defined in part_gpt.c
extern BOOLEAN
DiskReadGptHeader(
    _In_ UCHAR DriveNumber,
    _Out_ PGPT_TABLE_HEADER GptHeader);

static
BOOLEAN
UefiGetBootPartitionEntry(
    _In_ UCHAR DriveNumber,
    _Out_opt_ PPARTITION_INFORMATION PartitionEntry,
    _Out_ PULONG BootPartition)
{
    ULONG PartitionNum;
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BootBlockIo;
    EFI_STATUS Status;
    ULONG BlockSize;
    ULONGLONG BootPartitionSize;
    PARTITION_INFORMATION TempPartitionEntry;

    TRACE("UefiGetBootPartitionEntry: DriveNumber: %d\n", DriveNumber - FIRST_BIOS_DISK);

    if (DriveNumber < FIRST_BIOS_DISK)
        return FALSE;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    if (ArcDriveIndex >= PcBiosDiskCount || handles == NULL || UefiBootRootIndex >= HandleCount)
        return FALSE;

    /* Get the boot handle's Block I/O protocol to determine partition offset/size */
    Status = GlobalSystemTable->BootServices->HandleProtocol(
        handles[UefiBootRootIndex],
        &BlockIoGuid,
        (VOID**)&BootBlockIo);

    if (EFI_ERROR(Status) || BootBlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for boot handle\n");
        return FALSE;
    }

    /* For logical partitions, UEFI Block I/O protocol starts at block 0.
     * We need to find which partition it corresponds to by comparing sizes. */
    BootPartitionSize = BootBlockIo->Media->LastBlock + 1;

    TRACE("Boot partition: Size=%llu blocks, BlockSize=%lu\n",
          BootPartitionSize, BootBlockIo->Media->BlockSize);

    /* If boot handle is the root device itself (not a logical partition) */
    if (!BootBlockIo->Media->LogicalPartition)
    {
        TRACE("Boot handle is root device, using partition 0\n");
        *BootPartition = 0;
        if (PartitionEntry)
        {
            // RtlZeroMemory(PartitionEntry, sizeof(*PartitionEntry));
            /* Represent the whole disk */
            PartitionEntry->StartingOffset.QuadPart  = 0ULL;
            PartitionEntry->PartitionLength.QuadPart = (BootPartitionSize * BootBlockIo->Media->BlockSize);
            PartitionEntry->HiddenSectors = 0;
            PartitionEntry->PartitionNumber = *BootPartition;
            PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
            PartitionEntry->BootIndicator = TRUE;
            PartitionEntry->RecognizedPartition = TRUE;
            PartitionEntry->RewritePartition = FALSE;
        }
        return TRUE;
    }

    /* Boot handle is a logical partition - find matching partition entry.
     * Try to detect GPT first by reading the GPT header. */
    GPT_TABLE_HEADER GptHeader;
    BOOLEAN IsGpt = DiskReadGptHeader(DriveNumber, &GptHeader);
    if (IsGpt)
    {
        /* For GPT, iterate through GPT partition entries */
        GPT_PARTITION_ENTRY GptEntry;
        EFI_BLOCK_IO* RootBlockIo;
        ULONG EntriesPerBlock;
        ULONG UsedIndex = 0;
        ULONG SizeMatches = 0;
        EFI_STATUS Status;
        EFI_GUID UnusedGuid = EFI_PART_TYPE_UNUSED_GUID;
        EFI_GUID SystemGuid = EFI_PART_TYPE_EFI_SYSTEM_PART_GUID;

        Status = GlobalSystemTable->BootServices->HandleProtocol(
            InternalUefiDisk[ArcDriveIndex].Handle,
            &BlockIoGuid,
            (VOID**)&RootBlockIo);

        if (EFI_ERROR(Status) || RootBlockIo == NULL)
            return FALSE;

        BlockSize = RootBlockIo->Media->BlockSize;
        /* DiskReadGptHeader accepted the header: the entry size is 128 and the count is bounded.
         * The block must hold at least one entry and fit the read buffer. */
        if (BlockSize < GptHeader.SizeOfPartitionEntry || BlockSize > DiskReadBufferSize)
            return FALSE;
        EntriesPerBlock = BlockSize / GptHeader.SizeOfPartitionEntry;

        /* Iterate through GPT partition entries */
        for (ULONG i = 0; i < GptHeader.NumberOfPartitionEntries; i++)
        {
            ULONGLONG EntryLba = GptHeader.PartitionEntryLba + (i / EntriesPerBlock);
            ULONG EntryOffset = (i % EntriesPerBlock) * GptHeader.SizeOfPartitionEntry;

            /* Read the block containing the partition entry (one read for each block, not for each entry) */
            if (EntryOffset == 0)
            {
                Status = RootBlockIo->ReadBlocks(
                    RootBlockIo,
                    RootBlockIo->Media->MediaId,
                    EntryLba,
                    BlockSize,
                    DiskReadBuffer);

                /* A block that cannot be read: the numbers of the used entries behind it would be wrong */
                if (EFI_ERROR(Status))
                    return FALSE;
            }

            /* Extract partition entry */
            RtlCopyMemory(&GptEntry, (PUCHAR)DiskReadBuffer + EntryOffset, sizeof(GptEntry));

            /* Skip unused partitions: they have no number (partitions are numbered over the used
             * entries in table order, as the kernel does, see DiskGetGptPartitionEntry) */
            if (RtlEqualMemory(&GptEntry.PartitionTypeGuid, &UnusedGuid, sizeof(UnusedGuid)))
                continue;
            UsedIndex++;

            /* Skip entries outside of the usable range: their size would wrap around */
            if (!GptCheckEntry(&GptHeader, &GptEntry))
                continue;

            /* Calculate partition size in blocks */
            ULONGLONG PartitionSizeBlocks = GptEntry.EndingLba - GptEntry.StartingLba + 1;

            TRACE("GPT Partition %lu: StartLba=%llu, EndLba=%llu, SizeBlocks=%llu\n",
                  UsedIndex, GptEntry.StartingLba, GptEntry.EndingLba, PartitionSizeBlocks);

            /*
             * Last resort (the boot handle has no usable device path node, see UefiSetBootpath):
             * match by size (within 1 block tolerance for rounding). Two partitions of that size are
             * a guess between two partitions, and the loader reads its configuration from the result:
             * the first one is remembered, a second one makes the answer refused.
             */
            if (PartitionSizeBlocks == BootPartitionSize ||
                (PartitionSizeBlocks > 0 &&
                 (PartitionSizeBlocks - 1 <= BootPartitionSize && 
                  BootPartitionSize <= PartitionSizeBlocks + 1)))
            {
                TRACE("Found matching GPT partition %lu: Size matches (%llu blocks)\n",
                      UsedIndex, BootPartitionSize);

                if (SizeMatches++ != 0)
                {
                    ERR("More than one partition of the boot partition's size: cannot tell which one this loader was started from\n");
                    return FALSE;
                }

                *BootPartition = UsedIndex; /* GPT partitions are 1-indexed, counted over the used entries */

                /* Convert GPT entry to standard-style entry */
                if (PartitionEntry)
                {
                    PartitionEntry->StartingOffset.QuadPart  = (GptEntry.StartingLba * BlockSize);
                    PartitionEntry->PartitionLength.QuadPart = ((ULONGLONG)PartitionSizeBlocks * BlockSize);
                    PartitionEntry->HiddenSectors = 0;
                    PartitionEntry->PartitionNumber = *BootPartition;
                    PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
                    PartitionEntry->BootIndicator = RtlEqualMemory(&GptEntry.PartitionTypeGuid, &SystemGuid, sizeof(SystemGuid));
                    PartitionEntry->RecognizedPartition = TRUE;
                    PartitionEntry->RewritePartition = FALSE;
                }
            }
        }

        if (SizeMatches == 1)
            return TRUE;
    }
    else
    {
        /* MBR partition matching (last resort, by size: the first match stands, a second one refuses the answer) */

        BOOLEAN SizeMatched = FALSE;
        PARTITION_INFORMATION MbrEntry = {0};

        BlockSize = BootBlockIo->Media->BlockSize;

        PartitionNum = FIRST_PARTITION;
        while (DiskGetPartitionEntry(DriveNumber, BlockSize, PartitionNum, &TempPartitionEntry))
        {
            /* Convert partition size to UEFI blocks */
            ULONGLONG PartitionSizeBlocks = TempPartitionEntry.PartitionLength.QuadPart / BlockSize;
            ULONGLONG StartingLba = TempPartitionEntry.StartingOffset.QuadPart / BlockSize;
            ULONGLONG EndingLba = StartingLba + PartitionSizeBlocks - 1;

            TRACE("Partition %lu: StartLba=%llu, EndLba=%llu, SizeBlocks=%llu\n",
                  PartitionNum, StartingLba, EndingLba, PartitionSizeBlocks);

            /* Match partition by size (within 1 block tolerance for rounding) */
            if (PartitionSizeBlocks == BootPartitionSize ||
                (PartitionSizeBlocks > 0 &&
                 (PartitionSizeBlocks - 1 <= BootPartitionSize && 
                  BootPartitionSize <= PartitionSizeBlocks + 1)))
            {
                TRACE("Found matching partition %lu: Size matches (%llu blocks)\n",
                      PartitionNum, BootPartitionSize);

                if (SizeMatched)
                {
                    ERR("More than one partition of the boot partition's size: cannot tell which one this loader was started from\n");
                    return FALSE;
                }
                SizeMatched = TRUE;
                *BootPartition = PartitionNum;
                RtlCopyMemory(&MbrEntry, &TempPartitionEntry, sizeof(MbrEntry));
            }

            PartitionNum++;
        }

        if (SizeMatched)
        {
            if (PartitionEntry)
                RtlCopyMemory(PartitionEntry, &MbrEntry, sizeof(*PartitionEntry));
            return TRUE;
        }
    }

    /* If we couldn't find a match, check if it's a CD-ROM (special case) */
    if (BootBlockIo->Media->RemovableMedia && BootBlockIo->Media->BlockSize == 2048)
    {
        TRACE("Boot device is CD-ROM, using partition 0xFF\n");
        *BootPartition = 0xFF;
        if (PartitionEntry)
        {
            // RtlZeroMemory(PartitionEntry, sizeof(*PartitionEntry));
            /* Represent the whole disk */
            PartitionEntry->StartingOffset.QuadPart  = 0ULL;
            PartitionEntry->PartitionLength.QuadPart = (BootPartitionSize * BootBlockIo->Media->BlockSize);
            PartitionEntry->HiddenSectors = 0;
            PartitionEntry->PartitionNumber = *BootPartition;
            PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
            PartitionEntry->BootIndicator = TRUE;
            PartitionEntry->RecognizedPartition = TRUE;
            PartitionEntry->RewritePartition = FALSE;
        }
        return TRUE;
    }

    /* Fallback: if we can't determine, use partition 1 */
    ERR("Could not determine boot partition, using partition 1 as fallback\n");
    PartitionNum = FIRST_PARTITION;
    if (DiskGetPartitionEntry(DriveNumber, BootBlockIo->Media->BlockSize,
                              PartitionNum, &TempPartitionEntry))
    {
        *BootPartition = PartitionNum;
        if (PartitionEntry)
            RtlCopyMemory(PartitionEntry, &TempPartitionEntry, sizeof(*PartitionEntry));
        return TRUE;
    }

    return FALSE;
}

static
ARC_STATUS
UefiDiskClose(ULONG FileId)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    FrLdrTempFree(Context, TAG_HW_DISK_CONTEXT);
    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskGetFileInformation(ULONG FileId, FILEINFORMATION *Information)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    RtlZeroMemory(Information, sizeof(*Information));

    /*
     * The ARC specification mentions that for partitions, StartingAddress and
     * EndingAddress are the start and end positions of the partition in terms
     * of byte offsets from the start of the disk.
     * CurrentAddress is the current offset into (i.e. relative to) the partition.
     */
    Information->StartingAddress.QuadPart = Context->SectorOffset * Context->SectorSize;
    Information->EndingAddress.QuadPart   = (Context->SectorOffset + Context->SectorCount) * Context->SectorSize;
    Information->CurrentAddress.QuadPart  = Context->SectorNumber * Context->SectorSize;

    Information->Type = DiskPeripheral; /* No floppy for you for now... */

    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskOpen(CHAR *Path, OPENMODE OpenMode, ULONG *FileId)
{
    DISKCONTEXT* Context;
    UCHAR DriveNumber;
    ULONG DrivePartition, SectorSize;
    ULONGLONG SectorOffset;
    ULONGLONG SectorCount;
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;

    TRACE("UefiDiskOpen: File ID: %p, Path: %s\n", FileId, Path);

    if (DiskReadBufferSize == 0)
    {
        ERR("DiskOpen(): DiskReadBufferSize is 0, something is wrong.\n");
        ASSERT(FALSE);
        return ENOMEM;
    }

    if (!DissectArcPath(Path, NULL, &DriveNumber, &DrivePartition))
        return EINVAL;

    TRACE("Opening disk: DriveNumber: %d, DrivePartition: %d\n", DriveNumber, DrivePartition);

    if (DriveNumber < FIRST_BIOS_DISK)
        return EINVAL;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
        return EINVAL;

    /* Get Block I/O protocol for this drive */
    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for drive %d\n", DriveNumber);
        return EINVAL;
    }

    /* Check media is present */
    if (!BlockIo->Media->MediaPresent)
    {
        ERR("Media not present for drive %d\n", DriveNumber);
        return ENXIO;
    }

#if 0
    GEOMETRY Geometry;
    if (!MachDiskGetDriveGeometry(DriveNumber, &Geometry))
        return EIO;
#endif
    SectorSize = BlockIo->Media->BlockSize;

    if (DrivePartition != 0xff && DrivePartition != 0)
    {
        PARTITION_INFORMATION PartitionEntry;
        if (!DiskGetPartitionEntry(DriveNumber, SectorSize, DrivePartition, &PartitionEntry))
            return EIO;

        SectorOffset = PartitionEntry.StartingOffset.QuadPart / SectorSize;
        SectorCount = PartitionEntry.PartitionLength.QuadPart / SectorSize;
    }
    else
    {
        SectorOffset = 0;
        SectorCount = BlockIo->Media->LastBlock + 1; // Geometry.Sectors;
    }

    Context = FrLdrTempAlloc(sizeof(DISKCONTEXT), TAG_HW_DISK_CONTEXT);
    if (!Context)
        return ENOMEM;

    Context->DriveNumber = DriveNumber;
    Context->SectorSize = SectorSize;
    Context->SectorOffset = SectorOffset;
    Context->SectorCount = SectorCount;
    Context->SectorNumber = 0;
    FsSetDeviceSpecific(*FileId, Context);

    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskRead(ULONG FileId, VOID *Buffer, ULONG N, ULONG *Count)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    UCHAR* Ptr = (UCHAR*)Buffer;
    ULONG Length, TotalSectors, MaxSectors, ReadSectors;
    ULONGLONG SectorOffset;
    BOOLEAN ret;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;
    ULONG ArcDriveIndex;

    ASSERT(DiskReadBufferSize > 0);

    TotalSectors = (N + Context->SectorSize - 1) / Context->SectorSize;
    MaxSectors   = DiskReadBufferSize / Context->SectorSize;
    SectorOffset = Context->SectorOffset + Context->SectorNumber;

    // If MaxSectors is 0, this will lead to infinite loop.
    // In release builds assertions are disabled, however we also have sanity checks in DiskOpen()
    ASSERT(MaxSectors > 0);

    if (MaxSectors == 0)
    {
        ERR("MaxSectors is 0, cannot read\n");
        *Count = 0;
        return EIO;
    }

    ArcDriveIndex = Context->DriveNumber - FIRST_BIOS_DISK;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
    {
        ERR("Invalid drive number %d\n", Context->DriveNumber);
        *Count = 0;
        return EINVAL;
    }

    /* Get Block I/O protocol */
    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol\n");
        *Count = 0;
        return EIO;
    }

    if (!UefiEnsureDiskReadBufferAligned(BlockIo->Media->IoAlign))
    {
        ERR("Failed to align disk read buffer\n");
        *Count = 0;
        return EIO;
    }

    ret = TRUE;

    while (TotalSectors)
    {
        /* The most blocks one command may ask for now (see UefiMaxRequest) */
        ULONG MaxRun = max(1, UefiMaxRequest / Context->SectorSize);
        BOOLEAN Direct = (!UefiNoDirectRead &&
                          N >= Context->SectorSize &&
                          UefiIsAlignedPointer(Ptr, (BlockIo->Media->IoAlign == 0) ? 1 : BlockIo->Media->IoAlign));

        if (Direct)
        {
            /* Whole blocks into memory the firmware may write to: no copy, one command for the run */
            ReadSectors = min(N / Context->SectorSize, MaxRun);
            Length = ReadSectors * Context->SectorSize;

            Status = BlockIo->ReadBlocks(
                BlockIo,
                BlockIo->Media->MediaId,
                SectorOffset,
                Length,
                Ptr);
        }
        else
        {
            ReadSectors = min(TotalSectors, min(MaxSectors, MaxRun));

            Status = BlockIo->ReadBlocks(
                BlockIo,
                BlockIo->Media->MediaId,
                SectorOffset,
                ReadSectors * Context->SectorSize,
                DiskReadBuffer);

            if (!EFI_ERROR(Status))
            {
                Length = ReadSectors * Context->SectorSize;
                Length = min(Length, N);

                RtlCopyMemory(Ptr, DiskReadBuffer, Length);
            }
        }

        if (EFI_ERROR(Status))
        {
            /*
             * Not every device driver takes the large requests: the virtio-scsi driver of OVMF answers a request
             * of 1 MB (or one into memory it cannot map for the device) with EFI_DEVICE_ERROR, and the system
             * could not load its kernel. Ask for less, down to one page, and read through the bounce buffer
             * when even that is refused into the caller's memory; remember what worked for the next read.
             * Only a failure of the smallest request through the bounce buffer is a failure of the read.
             */
            if (UefiMaxRequest > EFI_PAGE_SIZE)
            {
                UefiMaxRequest = max(UefiMaxRequest / 2, EFI_PAGE_SIZE);
                WARN("ReadBlocks failed (0x%lx), requests are limited to 0x%lx bytes now\n", (ULONG)Status, UefiMaxRequest);
                continue;
            }
            if (Direct)
            {
                UefiNoDirectRead = TRUE;
                WARN("ReadBlocks failed (0x%lx) into the caller's memory, reading through the buffer now\n", (ULONG)Status);
                continue;
            }
            ERR("ReadBlocks failed: Status = 0x%lx\n", (ULONG)Status);
            ret = FALSE;
            break;
        }

        Ptr += Length;
        N -= Length;
        SectorOffset += ReadSectors;
        TotalSectors -= ReadSectors;
    }

    *Count = (ULONG)((ULONG_PTR)Ptr - (ULONG_PTR)Buffer);
    Context->SectorNumber = SectorOffset - Context->SectorOffset;

    return (ret ? ESUCCESS : EIO);
}

static
ARC_STATUS
UefiDiskSeek(ULONG FileId, LARGE_INTEGER *Position, SEEKMODE SeekMode)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    LARGE_INTEGER NewPosition = *Position;

    switch (SeekMode)
    {
        case SeekAbsolute:
            break;
        case SeekRelative:
            NewPosition.QuadPart += (Context->SectorNumber * Context->SectorSize);
            break;
        default:
            ASSERT(FALSE);
            return EINVAL;
    }

    if (NewPosition.QuadPart & (Context->SectorSize - 1))
        return EINVAL;

    /* Convert in number of sectors */
    NewPosition.QuadPart /= Context->SectorSize;

    /* HACK: CDROMs may have a SectorCount of 0 */
    if (Context->SectorCount != 0 && NewPosition.QuadPart >= Context->SectorCount)
        return EINVAL;

    Context->SectorNumber = NewPosition.QuadPart;
    return ESUCCESS;
}

static const DEVVTBL UefiDiskVtbl =
{
    UefiDiskClose,
    UefiDiskGetFileInformation,
    UefiDiskOpen,
    UefiDiskRead,
    UefiDiskSeek,
};

static VOID
GetHarddiskInformation(
    _In_ UCHAR DriveNumber)
{
    static const CHAR Hex[] = "0123456789abcdef";

    ARC_STATUS Status;
    ULONG Checksum, Signature;
    BOOLEAN ValidPartitionTable;
    ULONG ArcDriveIndex;
    PCHAR Identifier;
    CHAR DiskName[64];

    ASSERT(InternalUefiDisk);

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    if (ArcDriveIndex >= 32)
        return;

    Identifier = InternalUefiDisk[ArcDriveIndex].DiskIdentifier;

    RtlStringCbPrintfA(DiskName, sizeof(DiskName),
                       "multi(0)disk(0)rdisk(%u)",
                       ArcDriveIndex);

    DiskReportError(FALSE);
    Status = DiskInitialize(DriveNumber, DiskName, DiskPeripheral, &UefiDiskVtbl,
                            &Checksum, &Signature, &ValidPartitionTable);
    DiskReportError(TRUE);

    if (Status != ESUCCESS)
    {
        /* The disk failed to be initialized, use a default identifier */
        RtlStringCbPrintfA(Identifier, 20, "BIOSDISK%u", ArcDriveIndex + 1);
        return;
    }

    /* Where the firmware found the disk: the device path of its Block I/O handle, for the kernel to tell disks that
     * have the same contents apart (ARC_DISK_POSITION) */
    {
        EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
        EFI_DEVICE_PATH_PROTOCOL* Path = NULL;
        EFI_DEVICE_PATH_PROTOCOL* Node;
        ULONG Length = 0;

        if (!EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(InternalUefiDisk[ArcDriveIndex].Handle,
                                                                       &DevicePathGuid, (VOID**)&Path)) && Path)
        {
            for (Node = Path; !IsDevicePathEnd(Node); Node = NextDevicePathNode(Node))
            {
                if (DevicePathNodeLength(Node) < sizeof(EFI_DEVICE_PATH_PROTOCOL) ||
                    Length + DevicePathNodeLength(Node) + sizeof(EFI_DEVICE_PATH_PROTOCOL) > ARC_DISK_POSITION_DATA)
                {
                    Length = 0;
                    break;
                }
                Length += DevicePathNodeLength(Node);
            }
            /* the end node is part of the path, so the kernel can tell where it ends */
            if (Length != 0 && Length + sizeof(EFI_DEVICE_PATH_PROTOCOL) <= ARC_DISK_POSITION_DATA)
            {
                UCHAR Copy[ARC_DISK_POSITION_DATA];

                RtlCopyMemory(Copy, Path, Length);
                RtlCopyMemory(&Copy[Length], Node, sizeof(EFI_DEVICE_PATH_PROTOCOL));
                SetLastReactOSArcDiskPosition(ARC_DISK_POSITION_UEFI, DriveNumber, 0, Copy,
                                              Length + sizeof(EFI_DEVICE_PATH_PROTOCOL));
            }
        }
    }

    /* Convert checksum and signature to identifier string */
    Identifier[0] = Hex[(Checksum >> 28) & 0x0F];
    Identifier[1] = Hex[(Checksum >> 24) & 0x0F];
    Identifier[2] = Hex[(Checksum >> 20) & 0x0F];
    Identifier[3] = Hex[(Checksum >> 16) & 0x0F];
    Identifier[4] = Hex[(Checksum >> 12) & 0x0F];
    Identifier[5] = Hex[(Checksum >> 8) & 0x0F];
    Identifier[6] = Hex[(Checksum >> 4) & 0x0F];
    Identifier[7] = Hex[Checksum & 0x0F];
    Identifier[8] = '-';
    Identifier[9] = Hex[(Signature >> 28) & 0x0F];
    Identifier[10] = Hex[(Signature >> 24) & 0x0F];
    Identifier[11] = Hex[(Signature >> 20) & 0x0F];
    Identifier[12] = Hex[(Signature >> 16) & 0x0F];
    Identifier[13] = Hex[(Signature >> 12) & 0x0F];
    Identifier[14] = Hex[(Signature >> 8) & 0x0F];
    Identifier[15] = Hex[(Signature >> 4) & 0x0F];
    Identifier[16] = Hex[Signature & 0x0F];
    Identifier[17] = '-';
    Identifier[18] = (ValidPartitionTable ? 'A' : 'X');
    Identifier[19] = ANSI_NULL;
    TRACE("Identifier: %s\n", Identifier);
}

/*
 * TRUE if the device path of the Parent handle is a prefix of the one of
 * the Child handle, i.e. the child is a partition of the parent disk.
 */
static
BOOLEAN
UefiHandleIsParentOf(
    _In_ EFI_HANDLE Parent,
    _In_ EFI_HANDLE Child)
{
    EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
    EFI_DEVICE_PATH_PROTOCOL* ParentPath = NULL;
    EFI_DEVICE_PATH_PROTOCOL* ChildPath = NULL;

    if (Parent == Child)
        return FALSE;
    if (EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Parent, &DevicePathGuid, (VOID**)&ParentPath)) ||
        EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Child, &DevicePathGuid, (VOID**)&ChildPath)) ||
        !ParentPath || !ChildPath)
    {
        return FALSE;
    }

    for (; !IsDevicePathEnd(ParentPath); ParentPath = NextDevicePathNode(ParentPath),
                                         ChildPath = NextDevicePathNode(ChildPath))
    {
        if (IsDevicePathEnd(ChildPath))
            return FALSE;
        if (DevicePathNodeLength(ParentPath) < sizeof(EFI_DEVICE_PATH_PROTOCOL) ||
            DevicePathNodeLength(ParentPath) != DevicePathNodeLength(ChildPath) ||
            !RtlEqualMemory(ParentPath, ChildPath, DevicePathNodeLength(ParentPath)))
        {
            return FALSE;
        }
    }
    /* The child has more nodes than the parent: a media (partition) node */
    return !IsDevicePathEnd(ChildPath);
}

/*
 * Make every device the firmware has a driver for show up as a Block I/O handle.
 *
 * Firmware that starts a boot option connects only the devices on the path of that option (OVMF does this when
 * the virtual machine gives a boot order, for instance a CD-ROM first): the other disks have no Block I/O
 * protocol yet and LocateHandle does not see them. The loader then knew only the disc it was started from:
 * Setup, started from it, found no firmware disk for the blank hard disk, wrote a scsi() ARC name for the
 * system partition that this loader cannot open, and the first start of the installed system stopped with
 * "Could not load SYSTEM.ALT hive!". The firmware's own boot manager does the same walk when it has to
 * (EfiBootManagerConnectAll): connect every handle recursively until the number of handles stops growing
 * (a connected controller can add child handles, a disk its partitions). Errors are ignored: a handle that
 * has no driver, or whose driver refuses, is not a disk the loader can use anyway.
 */
static
VOID
UefiConnectAllDevices(VOID)
{
    EFI_BOOT_SERVICES* BootServices = GlobalSystemTable->BootServices;
    EFI_HANDLE* HandleList = NULL;
    UINTN Count, Previous = 0, Index, Round;

    for (Round = 0; Round < 4; Round++)
    {
        Count = 0;
        HandleList = NULL;
        if (EFI_ERROR(BootServices->LocateHandleBuffer(AllHandles, NULL, NULL, &Count, &HandleList)) ||
            HandleList == NULL)
        {
            return;
        }

        /* Nothing new since the last walk: everything that can be connected is */
        if (Count == Previous)
        {
            BootServices->FreePool(HandleList);
            return;
        }
        Previous = Count;

        for (Index = 0; Index < Count; Index++)
            BootServices->ConnectController(HandleList[Index], NULL, NULL, TRUE);

        BootServices->FreePool(HandleList);
    }
}

static
VOID
UefiSetupBlockDevices(VOID)
{
    ULONG BlockDeviceIndex;
    ULONG Pass;
    ULONG SystemHandleCount;
    EFI_STATUS Status;
    ULONG i;
    UINTN HandleSize = 0;
    EFI_BLOCK_IO* BlockIo;

    PcBiosDiskCount = 0;
    UefiBootRootIndex = 0;

    /* Step 0: the disks the firmware did not connect because they are not on the boot path */
    UefiConnectAllDevices();

    /* Step 1: Get the size needed for handles buffer - no matter how it fails we're good */
    Status = GlobalSystemTable->BootServices->LocateHandle(
        ByProtocol,
        &BlockIoGuid,
        NULL,
        &HandleSize,
        NULL);

    if (HandleSize == 0)
    {
        ERR("Failed to get handle buffer size: Status = 0x%lx\n", (ULONG)Status);
        return;
    }

    SystemHandleCount = HandleSize / sizeof(EFI_HANDLE);
    if (SystemHandleCount == 0)
    {
        ERR("No block devices found\n");
        return;
    }

    /* Step 2: Allocate buffer for handles */
    handles = MmAllocateMemoryWithType(HandleSize, LoaderFirmwareTemporary);
    if (handles == NULL)
    {
        ERR("Failed to allocate memory for handles\n");
        return;
    }

    /* Step 3: Get actual handles */
    Status = GlobalSystemTable->BootServices->LocateHandle(
        ByProtocol,
        &BlockIoGuid,
        NULL,
        &HandleSize,
        handles);

    if (EFI_ERROR(Status))
    {
        ERR("Failed to locate block device handles: Status = 0x%lx\n", (ULONG)Status);
        return;
    }

    HandleCount = SystemHandleCount;

    /* Step 4: Allocate internal disk structure */
    InternalUefiDisk = MmAllocateMemoryWithType(
        sizeof(INTERNAL_UEFI_DISK) * SystemHandleCount,
        LoaderFirmwareTemporary);

    if (InternalUefiDisk == NULL)
    {
        ERR("Failed to allocate memory for internal disk structure\n");
        return;
    }

    RtlZeroMemory(InternalUefiDisk, sizeof(INTERNAL_UEFI_DISK) * SystemHandleCount);

    /* Step 5: Find boot handle and determine if it's a root device or partition */
    UefiBootRootIndex = 0;
    for (i = 0; i < SystemHandleCount; i++)
    {
        if (handles[i] == PublicBootHandle)
        {
            UefiBootRootIndex = i;
            TRACE("Found boot handle at index %lu\n", i);

            /* Check if boot handle is a root device or partition */
            Status = GlobalSystemTable->BootServices->HandleProtocol(
                handles[i],
                &BlockIoGuid,
                (VOID**)&BlockIo);

            if (!EFI_ERROR(Status) && BlockIo != NULL)
            {
                TRACE("Boot handle: LogicalPartition=%s, RemovableMedia=%s, BlockSize=%lu\n",
                    BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
                    BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE",
                    BlockIo->Media->BlockSize);
            }
            break;
        }
    }

    /*
     * Step 6: Enumerate root block devices (skip logical partitions).
     * Hard disks are numbered first and optical drives after them, so that
     * the rdisk() number of a hard disk (it ends up in freeldr.ini and in the
     * hardware tree) does not change when a CD-ROM is attached or removed.
     */
    BlockDeviceIndex = 0;
    for (Pass = 0; Pass < 2 * SystemHandleCount; Pass++)
    {
        BOOLEAN WantOptical = (Pass >= SystemHandleCount);
        i = Pass % SystemHandleCount;

        Status = GlobalSystemTable->BootServices->HandleProtocol(
            handles[i],
            &BlockIoGuid,
            (VOID**)&BlockIo);

        if (EFI_ERROR(Status))
        {
            TRACE("HandleProtocol failed for handle %lu: Status = 0x%lx\n", i, (ULONG)Status);
            continue;
        }

        if (BlockIo == NULL)
        {
            TRACE("BlockIo is NULL for handle %lu\n", i);
            continue;
        }

        if (!BlockIo->Media->MediaPresent)
        {
            TRACE("Media not present for handle %lu\n", i);
            continue;
        }

        if (BlockIo->Media->BlockSize == 0)
        {
            TRACE("Invalid block size (0) for handle %lu\n", i);
            continue;
        }

        /* Filter out devices with unusually large block sizes (flash devices) */
        if (BlockIo->Media->BlockSize > MAX_SUPPORTED_BLOCK_SIZE)
        {
            TRACE("Block size too large (%lu) for handle %lu, skipping\n",
                BlockIo->Media->BlockSize, i);
            continue;
        }

        /* Logical partitions are handled separately by partition scanning */
        if (BlockIo->Media->LogicalPartition)
        {
            /* If boot handle is a logical partition, we need to find its parent root device */
            /* For now, we'll handle this after enumeration by matching handles */
            TRACE("Skipping logical partition handle %lu\n", i);
            continue;
        }

        /* Optical drives (2048-byte blocks) take the second pass */
        if ((BlockIo->Media->RemovableMedia && BlockIo->Media->BlockSize == 2048) != WantOptical)
            continue;

        /* This is a root block device */
        TRACE("Found root block device at index %lu: BlockSize=%lu, LastBlock=%llu\n",
            i, BlockIo->Media->BlockSize, BlockIo->Media->LastBlock);

        InternalUefiDisk[BlockDeviceIndex].ArcDriveNumber = BlockDeviceIndex;
        InternalUefiDisk[BlockDeviceIndex].UefiHandleIndex = i;
        InternalUefiDisk[BlockDeviceIndex].Handle = handles[i];
        InternalUefiDisk[BlockDeviceIndex].IsThisTheBootDrive = FALSE;

        /* Check if this root device contains the boot partition */
        /* If boot handle is a logical partition, we need to find which root device it belongs to */
        /* For now, if boot handle index matches, mark it as boot device */
        if (i == UefiBootRootIndex)
        {
            InternalUefiDisk[BlockDeviceIndex].IsThisTheBootDrive = TRUE;
            PublicBootArcDisk = BlockDeviceIndex;
            TRACE("Boot device is at ARC drive index %lu (root device)\n", BlockDeviceIndex);
        }

        /* Increment PcBiosDiskCount BEFORE calling GetHarddiskInformation
         * so that UefiDiskReadLogicalSectors can validate the drive number */
        PcBiosDiskCount = BlockDeviceIndex + 1;

        TRACE("Calling GetHarddiskInformation for drive %d (BlockDeviceIndex=%lu)\n",
            BlockDeviceIndex + FIRST_BIOS_DISK, BlockDeviceIndex);
        if (!UefiEnsureDiskReadBufferAligned(BlockIo->Media->IoAlign))
        {
            ERR("Failed to align disk read buffer for drive %d\n", BlockDeviceIndex + FIRST_BIOS_DISK);
            return;
        }

        GetHarddiskInformation(BlockDeviceIndex + FIRST_BIOS_DISK);
        BlockDeviceIndex++;
    }

    /* Step 7: If boot handle was a logical partition, find its parent root device */
    if (UefiBootRootIndex < HandleCount)
    {
        Status = GlobalSystemTable->BootServices->HandleProtocol(
            handles[UefiBootRootIndex],
            &BlockIoGuid,
            (VOID**)&BlockIo);

        if (!EFI_ERROR(Status) && BlockIo != NULL && BlockIo->Media->LogicalPartition)
        {
            TRACE("Boot handle is a logical partition, searching for parent root device\n");
            TRACE("Boot partition: BlockSize=%lu, RemovableMedia=%s\n",
                BlockIo->Media->BlockSize,
                BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");

            /* Find the root device that matches the boot partition's characteristics */
            /* For CD-ROMs: match BlockSize=2048 and RemovableMedia=TRUE */
            /* For hard disks: match BlockSize and find the root device before this partition */
            BOOLEAN FoundBootDevice = FALSE;

            /* A hard disk partition belongs to the root device whose device path starts its own */
            if (!(BlockIo->Media->BlockSize == 2048 && BlockIo->Media->RemovableMedia))
            {
                for (i = 0; i < BlockDeviceIndex; i++)
                {
                    if (UefiHandleIsParentOf(InternalUefiDisk[i].Handle, handles[UefiBootRootIndex]))
                    {
                        PublicBootArcDisk = i;
                        InternalUefiDisk[i].IsThisTheBootDrive = TRUE;
                        FoundBootDevice = TRUE;
                        TRACE("Boot partition belongs to the root device at ARC drive index %lu\n", i);
                        break;
                    }
                }
            }

            for (i = 0; i < BlockDeviceIndex && !FoundBootDevice; i++)
            {
                EFI_BLOCK_IO* RootBlockIo;
                Status = GlobalSystemTable->BootServices->HandleProtocol(
                    InternalUefiDisk[i].Handle,
                    &BlockIoGuid,
                    (VOID**)&RootBlockIo);

                if (EFI_ERROR(Status) || RootBlockIo == NULL)
                    continue;

                /* For CD-ROM: match BlockSize=2048 and RemovableMedia */
                if (BlockIo->Media->BlockSize == 2048 && BlockIo->Media->RemovableMedia)
                {
                    if (RootBlockIo->Media->BlockSize == 2048 && 
                        RootBlockIo->Media->RemovableMedia &&
                        !RootBlockIo->Media->LogicalPartition)
                    {
                        PublicBootArcDisk = i;
                        InternalUefiDisk[i].IsThisTheBootDrive = TRUE;
                        FoundBootDevice = TRUE;
                        TRACE("Found CD-ROM boot device at ARC drive index %lu\n", i);
                        break;
                    }
                }
                /* For hard disk partitions: the root device should be before the partition handle */
                else if (InternalUefiDisk[i].UefiHandleIndex < UefiBootRootIndex)
                {
                    /* Check if this root device is likely the parent */
                    if (RootBlockIo->Media->BlockSize == BlockIo->Media->BlockSize &&
                        !RootBlockIo->Media->LogicalPartition)
                    {
                        /* This might be the parent, but we need to be more certain */
                        /* For now, use the last root device before the boot handle */
                        PublicBootArcDisk = i;
                        InternalUefiDisk[i].IsThisTheBootDrive = TRUE;
                        FoundBootDevice = TRUE;
                        TRACE("Found potential hard disk boot device at ARC drive index %lu\n", i);
                    }
                }
            }

            if (!FoundBootDevice && PcBiosDiskCount > 0)
            {
                PublicBootArcDisk = 0;
                InternalUefiDisk[0].IsThisTheBootDrive = TRUE;
                TRACE("Could not determine boot device, assuming first drive\n");
            }
        }
    }

    TRACE("Found %lu root block devices\n", PcBiosDiskCount);
}

static
BOOLEAN
UefiSetBootpath(VOID)
{
    EFI_BLOCK_IO* BootBlockIo = NULL;
    EFI_STATUS Status;
    ULONG ArcDriveIndex;

    TRACE("UefiSetBootpath: Setting up boot path\n");

    if (UefiBootRootIndex >= HandleCount || handles == NULL)
    {
        ERR("Invalid boot root index\n");
        return FALSE;
    }

    ArcDriveIndex = PublicBootArcDisk;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
    {
        ERR("Invalid boot arc disk index\n");
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        handles[UefiBootRootIndex],
        &BlockIoGuid,
        (VOID**)&BootBlockIo);

    if (EFI_ERROR(Status) || BootBlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for boot handle\n");
        return FALSE;
    }

    FrldrBootDrive = (FIRST_BIOS_DISK + ArcDriveIndex);

    /* Check if booting from CD-ROM by checking the boot handle properties.
     * CD-ROMs have BlockSize=2048 and RemovableMedia=TRUE. */
    if (BootBlockIo->Media->RemovableMedia == TRUE && BootBlockIo->Media->BlockSize == 2048)
    {
        /* Boot Partition 0xFF is the magic value that indicates booting from CD-ROM */
        FrldrBootPartition = 0xFF;
        RtlStringCbPrintfA(FrLdrBootPath, sizeof(FrLdrBootPath),
                           "multi(0)disk(0)cdrom(%u)", ArcDriveIndex);
        TRACE("Boot path set to CD-ROM: %s\n", FrLdrBootPath);
    }
    else
    {
        ULONG BootPartition;

        /* This is a hard disk */
        /* If boot handle is a logical partition, we need to determine which partition number */
        if (BootBlockIo->Media->LogicalPartition)
        {
            EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
            EFI_DEVICE_PATH_PROTOCOL *DevicePath = NULL;
            EFI_DEVICE_PATH_PROTOCOL *Node;
            HARDDRIVE_DEVICE_PATH HdNode;
            BOOLEAN HaveNode = FALSE;
            BOOLEAN Found = FALSE;

            Status = GlobalSystemTable->BootServices->HandleProtocol(
                handles[UefiBootRootIndex],
                &DevicePathGuid,
                (VOID**)&DevicePath);

            if (!EFI_ERROR(Status) && (DevicePath != NULL))
            {
                /* Walk the device path looking for the Hard Drive node */
                for (Node = DevicePath; !IsDevicePathEnd(Node); Node = NextDevicePathNode(Node))
                {
                    if (DevicePathNodeLength(Node) < sizeof(EFI_DEVICE_PATH_PROTOCOL))
                        break; /* Malformed path */

                    if ((DevicePathType(Node) == MEDIA_DEVICE_PATH) &&
                        (DevicePathSubType(Node) == MEDIA_HARDDRIVE_DP) &&
                        (DevicePathNodeLength(Node) >= sizeof(HdNode)))
                    {
                        RtlCopyMemory(&HdNode, Node, sizeof(HdNode)); /* the node need not be aligned */
                        HaveNode = TRUE;
                        break;
                    }
                }
            }

            if (HaveNode)
            {
                /*
                 * The node names the partition the firmware started us from by the unique GUID of its
                 * GPT entry, its start and its size. Its PartitionNumber is the table SLOT (the position
                 * in the entry array, UEFI 2.10 section 10.3.5.1), which is not the number the loader
                 * and the kernel give the partition (numbered over the used entries): the slot is used
                 * only to find the entry. For an MBR disk the number is the one of the node.
                 */
                if (HdNode.MBRType == MBR_TYPE_EFI_PARTITION_TABLE_HEADER &&
                    HdNode.SignatureType == SIGNATURE_TYPE_GUID &&
                    GptFindBootPartition(FrldrBootDrive, HdNode.Signature,
                                         HdNode.PartitionStart, HdNode.PartitionSize, &BootPartition))
                {
                    Found = TRUE;
                }
                else if (HdNode.MBRType == MBR_TYPE_PCAT)
                {
                    BootPartition = HdNode.PartitionNumber;
                    Found = TRUE;
                }
                else
                {
                    WARN("Boot partition not found in the table by its device path node, trying its size\n");
                }
            }

            /* Last resort: no usable node, or one that names nothing in the table: compare sizes */
            if (!Found && UefiGetBootPartitionEntry(FrldrBootDrive, NULL, &BootPartition))
                Found = TRUE;

            if (!Found)
            {
                ERR("Cannot tell which partition this loader was started from\n");
                return FALSE;
            }

            TRACE("Boot handle is a logical partition, using partition %lu\n", BootPartition);
        }
        else
        {
            /* Boot handle is the root device itself */
            if (!UefiGetBootPartitionEntry(FrldrBootDrive, NULL, &BootPartition))
            {
                ERR("Failed to get boot partition entry\n");
                return FALSE;
            }
        }

        RtlStringCbPrintfA(FrLdrBootPath, sizeof(FrLdrBootPath),
                           "multi(0)disk(0)rdisk(%u)partition(%lu)",
                           ArcDriveIndex, BootPartition);
        TRACE("Boot path set to hard disk: %s\n", FrLdrBootPath);
    }

    return TRUE;
}

BOOLEAN
UefiInitializeBootDevices(VOID)
{
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;
    ULONG ArcDriveIndex;

    /* The firmware is asked for one block run per call and every call costs a command on the device:
       the bounce buffer is large, one page only if memory for more cannot be had */
    DiskReadBufferSize = UEFI_DISK_READ_BUFFER_SIZE;
    DiskReadBuffer = NULL;
    DiskReadBufferRaw = NULL;
    DiskReadBufferAlignment = 1;
    DiskReadBufferFromPool = FALSE;
    if (!UefiEnsureDiskReadBufferAligned(1))
    {
        DiskReadBufferSize = EFI_PAGE_SIZE;
        if (!UefiEnsureDiskReadBufferAligned(1))
        {
            ERR("Failed to allocate disk read buffer\n");
            return FALSE;
        }
    }

    UefiSetupBlockDevices();

    if (PcBiosDiskCount == 0)
    {
        ERR("No block devices found\n");
        return FALSE;
    }

    if (!UefiSetBootpath())
    {
        ERR("Failed to set boot path\n");
        return FALSE;
    }

    /* Handle CD-ROM boot device registration */
    ArcDriveIndex = PublicBootArcDisk;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
    {
        ERR("Invalid boot arc disk index\n");
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol\n");
        return FALSE;
    }

    if (BlockIo->Media->RemovableMedia == TRUE && BlockIo->Media->BlockSize == 2048)
    {
        ARC_STATUS Status;

        DiskReportError(FALSE);
        Status = DiskInitialize(FrldrBootDrive, FrLdrBootPath, CdromController,
                                &UefiDiskVtbl, NULL, NULL, NULL);
        DiskReportError(TRUE);

        if (Status == ESUCCESS)
            TRACE("Registered CD-ROM boot device: 0x%02X\n", FrldrBootDrive);
        else
            ERR("CD-ROM boot device 0x%02X failed\n", FrldrBootDrive);
    }

    return TRUE;
}

UCHAR
UefiGetFloppyCount(VOID)
{
    /* No floppy support in UEFI */
    return 0;
}

BOOLEAN
UefiDiskReadLogicalSectors(
    IN UCHAR DriveNumber,
    IN ULONGLONG SectorNumber,
    IN ULONG SectorCount,
    OUT PVOID Buffer)
{
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;
    ULONG BlockSize;
    ULONG IoAlign;

    if (DriveNumber < FIRST_BIOS_DISK)
        return FALSE;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;

    if (InternalUefiDisk == NULL)
    {
        ERR("InternalUefiDisk not initialized\n");
        return FALSE;
    }

    if (ArcDriveIndex >= 32)
    {
        ERR("Drive index out of bounds: %d (ArcDriveIndex=%lu)\n", DriveNumber, ArcDriveIndex);
        return FALSE;
    }

    /* Allow access during initialization: check if handle is set up.
     * During initialization, Handle is set before GetHarddiskInformation is called. */
    if (InternalUefiDisk[ArcDriveIndex].Handle == NULL)
    {
        ERR("Invalid drive number: %d (ArcDriveIndex=%lu, PcBiosDiskCount=%lu, Handle=NULL)\n", 
            DriveNumber, ArcDriveIndex, PcBiosDiskCount);
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for drive %d\n", DriveNumber);
        return FALSE;
    }

    if (!BlockIo->Media->MediaPresent)
    {
        ERR("Media not present for drive %d\n", DriveNumber);
        return FALSE;
    }

    BlockSize = BlockIo->Media->BlockSize;
    IoAlign = BlockIo->Media->IoAlign;

    if (!UefiEnsureDiskReadBufferAligned(IoAlign))
    {
        ERR("Failed to align disk read buffer for drive %d\n", DriveNumber);
        return FALSE;
    }

    if (!UefiIsAlignedPointer(Buffer, (IoAlign == 0) ? 1 : IoAlign))
    {
        ULONG TotalSectors = SectorCount;
        ULONG MaxSectors = DiskReadBufferSize / BlockSize;
        ULONGLONG CurrentSector = SectorNumber;
        PUCHAR OutPtr = (PUCHAR)Buffer;

        if (MaxSectors == 0)
        {
            ERR("DiskReadBufferSize too small for block size %lu\n", BlockSize);
            return FALSE;
        }

        while (TotalSectors)
        {
            ULONG ReadSectors = min(TotalSectors, MaxSectors);
            UINTN ReadSize = ReadSectors * BlockSize;

            Status = BlockIo->ReadBlocks(
                BlockIo,
                BlockIo->Media->MediaId,
                CurrentSector,
                ReadSize,
                DiskReadBuffer);

            if (EFI_ERROR(Status))
            {
                ERR("ReadBlocks failed: DriveNumber=%d, SectorNumber=%llu, SectorCount=%lu, Status=0x%lx\n",
                    DriveNumber, CurrentSector, ReadSectors, (ULONG)Status);
                ERR("ReadBlocks details: BlockSize=%lu, IoAlign=%lu, Buffer=%p, DiskReadBuffer=%p, MediaId=0x%lx\n",
                    BlockSize, IoAlign, Buffer, DiskReadBuffer, (ULONG)BlockIo->Media->MediaId);
                ERR("ReadBlocks media: LastBlock=%llu, LogicalPartition=%s, RemovableMedia=%s\n",
                    BlockIo->Media->LastBlock,
                    BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
                    BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");
                return FALSE;
            }

            RtlCopyMemory(OutPtr, DiskReadBuffer, ReadSize);
            OutPtr += ReadSize;
            CurrentSector += ReadSectors;
            TotalSectors -= ReadSectors;
        }

        return TRUE;
    }

    Status = BlockIo->ReadBlocks(
        BlockIo,
        BlockIo->Media->MediaId,
        SectorNumber,
        SectorCount * BlockSize,
        Buffer);

    if (EFI_ERROR(Status))
    {
        ERR("ReadBlocks failed: DriveNumber=%d, SectorNumber=%llu, SectorCount=%lu, Status=0x%lx\n",
            DriveNumber, SectorNumber, SectorCount, (ULONG)Status);
        ERR("ReadBlocks details: BlockSize=%lu, IoAlign=%lu, Buffer=%p, DiskReadBuffer=%p, MediaId=0x%lx\n",
            BlockSize, IoAlign, Buffer, DiskReadBuffer, (ULONG)BlockIo->Media->MediaId);
        ERR("ReadBlocks media: LastBlock=%llu, LogicalPartition=%s, RemovableMedia=%s\n",
            BlockIo->Media->LastBlock,
            BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
            BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");
        return FALSE;
    }

    return TRUE;
}

BOOLEAN
UefiDiskGetDriveGeometry(UCHAR DriveNumber, PGEOMETRY Geometry)
{
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;

    if (DriveNumber < FIRST_BIOS_DISK)
        return FALSE;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;

    if (InternalUefiDisk == NULL)
    {
        ERR("InternalUefiDisk not initialized\n");
        return FALSE;
    }

    if (ArcDriveIndex >= 32 || InternalUefiDisk[ArcDriveIndex].Handle == NULL)
    {
        ERR("Invalid drive number: %d\n", DriveNumber);
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for drive %d\n", DriveNumber);
        return FALSE;
    }

    if (!BlockIo->Media->MediaPresent)
    {
        ERR("Media not present for drive %d\n", DriveNumber);
        return FALSE;
    }

    Geometry->Cylinders = 1; /* Not relevant for UEFI Block I/O protocol */
    Geometry->Heads = 1;     /* Not relevant for UEFI Block I/O protocol */
    Geometry->SectorsPerTrack = (ULONG)(BlockIo->Media->LastBlock + 1);
    Geometry->BytesPerSector = BlockIo->Media->BlockSize;
    Geometry->Sectors = BlockIo->Media->LastBlock + 1;

    return TRUE;
}

/*
 * The hard disks are numbered first (see UefiSetupBlockDevices): this is
 * their number, for the DiskPeripheral keys of the hardware tree, and the
 * 'checksum-signature' identifier of each (the same as on the BIOS machines).
 */
ULONG
UefiGetHarddiskCount(VOID)
{
    ULONG Count;
    EFI_BLOCK_IO* BlockIo;

    if (InternalUefiDisk == NULL)
        return 0;

    for (Count = 0; Count < PcBiosDiskCount && Count < 32; Count++)
    {
        if (EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(
                InternalUefiDisk[Count].Handle, &BlockIoGuid, (VOID**)&BlockIo)) || !BlockIo)
            break;
        if (BlockIo->Media->RemovableMedia && BlockIo->Media->BlockSize == 2048)
            break; /* The optical drives follow the hard disks */
    }
    return Count;
}

PCSTR
UefiGetHarddiskIdentifier(ULONG Index)
{
    return InternalUefiDisk[Index].DiskIdentifier;
}

ULONG
UefiDiskGetCacheableBlockCount(UCHAR DriveNumber)
{
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;

    if (DriveNumber < FIRST_BIOS_DISK)
        return 0;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;

    if (InternalUefiDisk == NULL)
    {
        ERR("InternalUefiDisk not initialized\n");
        return 0;
    }

    if (ArcDriveIndex >= 32 || InternalUefiDisk[ArcDriveIndex].Handle == NULL)
    {
        ERR("Invalid drive number: %d\n", DriveNumber);
        return 0;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for drive %d\n", DriveNumber);
        return 0;
    }

    if (!BlockIo->Media->MediaPresent)
    {
        ERR("Media not present for drive %d\n", DriveNumber);
        return 0;
    }

    return (ULONG)(BlockIo->Media->LastBlock + 1);
}

/* SYSTEM PARTITION BY GUID **************************************************/

/*
 * A boot entry of freeldr.ini that was written by Setup on a UEFI computer names its system partition twice:
 * by position, in SystemPath (multi(0)disk(0)rdisk(R)partition(N)\ReactOS, the name the kernel is given), and by
 * what a change of the partition table does not move, in three more keys of the entry:
 *
 *   SystemPathPartitionGuid  = {unique GUID of the GPT entry of the system partition}
 *   SystemPathDiskGuid       = {GUID of the disk's GPT header}
 *   SystemPathPartitionRange = <first LBA>-<last LBA>      (decimal, in blocks of the disk)
 *   SystemPathPartitionPosition = multi(0)disk(0)rdisk(R)partition(N)   (the position SystemPath had when the
 *                              keys were written; a SystemPath that names another position was edited alone
 *                              and the keys are not used for it)
 *
 * UefiResolveSystemPath turns the name by position into the one that is right at this boot; the rules are
 * in GptResolveSystemPartition (disk/part_gpt.c). TRUE: go on with BootPath (rewritten if the entry has the
 * GUID key); FALSE: do not boot, Message says which partition is missing.
 */
BOOLEAN
UefiResolveSystemPath(
    _In_ ULONG Argc,
    _In_ PCHAR Argv[],
    _Inout_ PCHAR BootPath,
    _In_ SIZE_T BootPathSize,
    _Out_writes_(MessageSize) PCHAR Message,
    _In_ SIZE_T MessageSize)
{
    PCSTR PartText, Rest, Position;
    UCHAR StoredDrive;
    ULONG StoredNumber;
    CHAR NewPath[MAX_PATH];
    GPT_SYSPATH_STATUS Status;

    if (Message && MessageSize)
        *Message = ANSI_NULL;

    PartText = GetArgumentValue(Argc, Argv, "SystemPathPartitionGuid");
    if (PartText == NULL || *PartText == ANSI_NULL)
        return TRUE; /* not GUID-named: every install written before the key existed, and every BIOS install */

    /* The name by position: the rest of the path is kept, and the position is the fallback */
    if (!DissectArcPath(BootPath, &Rest, &StoredDrive, &StoredNumber) ||
        StoredDrive < FIRST_BIOS_DISK || StoredNumber == 0)
    {
        /* Not a hard disk partition path (a ram disk, a CD): there is no partition to look for */
        WARN("SystemPath '%s' is not a hard disk partition path, SystemPathPartitionGuid ignored\n", BootPath);
        return TRUE;
    }

    /*
     * The keys belong to the position that Setup recorded in SystemPathPartitionPosition. A SystemPath that
     * names another position was edited on its own (a copied section): the keys are those of the entry it
     * was copied from, so the path is what the entry says, and it is used as it is. An entry without the
     * key (written before it existed) keeps being resolved by the GUID.
     */
    Position = GetArgumentValue(Argc, Argv, "SystemPathPartitionPosition");
    if (Position != NULL && *Position != ANSI_NULL)
    {
        SIZE_T PositionLength = Rest - BootPath;

        if (strlen(Position) != PositionLength || _strnicmp(Position, BootPath, PositionLength) != 0)
        {
            WARN("SystemPath '%s' is not at the recorded position '%s', SystemPathPartitionGuid ignored\n",
                 BootPath, Position);
            return TRUE;
        }
    }

    if (!GptResolveSystemPartition(UefiGetHarddiskCount(), PublicBootArcDisk,
                                   StoredDrive - FIRST_BIOS_DISK, StoredNumber, Rest,
                                   PartText,
                                   GetArgumentValue(Argc, Argv, "SystemPathDiskGuid"),
                                   GetArgumentValue(Argc, Argv, "SystemPathPartitionRange"),
                                   NewPath, sizeof(NewPath), Message, MessageSize, &Status))
        return FALSE;

    if (strlen(NewPath) >= BootPathSize)
    {
        ERR("The system path '%s' is too long\n", NewPath);
        return FALSE;
    }
    TRACE("System partition: '%s' -> '%s'\n", BootPath, NewPath);
    RtlStringCbCopyA(BootPath, BootPathSize, NewPath);
    return TRUE;
}
