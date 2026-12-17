/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Memory Management Functions
 * COPYRIGHT:   Copyright 2022 Justin Miller <justinmiller100@gmail.com>
 */

/* INCLUDES ******************************************************************/

#include <uefildr.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(WARNING);

#define NEXT_MEMORY_DESCRIPTOR(Descriptor, DescriptorSize) \
    (EFI_MEMORY_DESCRIPTOR*)((char*)(Descriptor) + (DescriptorSize))
#define EXIT_STACK_SIZE 0x1000
#define UNUSED_MAX_DESCRIPTOR_COUNT 10000

ULONG
AddMemoryDescriptor(
    _Inout_ PFREELDR_MEMORY_DESCRIPTOR List,
    _In_ ULONG MaxCount,
    _In_ PFN_NUMBER BasePage,
    _In_ PFN_NUMBER PageCount,
    _In_ TYPE_OF_MEMORY MemoryType);

/* GLOBALS *******************************************************************/

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;

/* The framebuffer of the firmware's GOP (uefivid.c), 0 without one */
extern ULONG_PTR VramAddress;
extern ULONG VramSize;

EFI_MEMORY_DESCRIPTOR* EfiMemoryMap = NULL;
UINT32 FreeldrDescCount;
PVOID OsLoaderBase;
SIZE_T OsLoaderSize;
EFI_HANDLE PublicBootHandle;
PVOID ExitStack;
PVOID EndofExitStack;

void _exituefi(VOID);

/* FUNCTIONS *****************************************************************/

static
VOID
PUEFI_LoadMemoryMap(
    _Out_ UINTN*  LocMapKey,
    _Out_ UINTN*  LocMapSize,
    _Out_ UINTN*  LocDescriptorSize,
    _Out_ UINT32* LocDescriptorVersion)
{
    EFI_STATUS Status;
    UINTN AllocationSize = 0;
    ULONG Count = 0;

    Status = GlobalSystemTable->BootServices->GetMemoryMap(LocMapSize,
                                                           EfiMemoryMap,
                                                           LocMapKey,
                                                           LocDescriptorSize,
                                                           LocDescriptorVersion);

    /* Reallocate and retrieve again the needed memory map size (since memory
     * allocated by AllocatePool() counts in the map), until it's OK. */
    while (Status != EFI_SUCCESS)
    {
        /* Reallocate the memory map buffer */
        if (EfiMemoryMap)
            GlobalSystemTable->BootServices->FreePool(EfiMemoryMap);

        /* If MapSize never reports the correct size after the first time, increment */
        AllocationSize = *LocMapSize + (*LocDescriptorSize * Count);
        GlobalSystemTable->BootServices->AllocatePool(EfiLoaderData, AllocationSize,
                                                      (VOID**)&EfiMemoryMap);
        Status = GlobalSystemTable->BootServices->GetMemoryMap(LocMapSize,
                                                               EfiMemoryMap,
                                                               LocMapKey,
                                                               LocDescriptorSize,
                                                               LocDescriptorVersion);
        Count++;
    }
}

static
VOID
UefiSetMemory(
    _Inout_ PFREELDR_MEMORY_DESCRIPTOR MemoryMap,
    _In_ ULONG_PTR BaseAddress,
    _In_ PFN_COUNT SizeInPages,
    _In_ TYPE_OF_MEMORY MemoryType)
{
    ULONG_PTR BasePage, PageCount;

    BasePage = BaseAddress / EFI_PAGE_SIZE;
    PageCount = SizeInPages;

    /* Add the memory descriptor */
    FreeldrDescCount = AddMemoryDescriptor(MemoryMap,
                                           UNUSED_MAX_DESCRIPTOR_COUNT,
                                           BasePage,
                                           PageCount,
                                           MemoryType);
}

/*
 * The framebuffer that the firmware handed over (GOP) is not memory the kernel may use. Firmware that allocates its
 * framebuffer from free or boot services memory lists those pages as such: the part of a range that overlaps the
 * framebuffer is described as permanent firmware memory instead. A framebuffer in a reserved or I/O range is not
 * in the list at all (see the caller) and stays out of it.
 */
static
VOID
UefiSetMemoryExceptFramebuffer(
    _Inout_ PFREELDR_MEMORY_DESCRIPTOR MemoryMap,
    _In_ ULONG_PTR BaseAddress,
    _In_ PFN_COUNT SizeInPages,
    _In_ TYPE_OF_MEMORY MemoryType)
{
    ULONG_PTR Start, End, FbStart, FbEnd, OverlapStart, OverlapEnd;

    if (((MemoryType != LoaderFree) && (MemoryType != LoaderFirmwareTemporary)) ||
        (VramAddress == 0) || (VramSize == 0))
    {
        UefiSetMemory(MemoryMap, BaseAddress, SizeInPages, MemoryType);
        return;
    }

    Start = BaseAddress / EFI_PAGE_SIZE;
    End = Start + SizeInPages;
    FbStart = VramAddress / EFI_PAGE_SIZE;
    FbEnd = (VramAddress + VramSize + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE;

    if ((FbStart >= End) || (FbEnd <= Start))
    {
        UefiSetMemory(MemoryMap, BaseAddress, SizeInPages, MemoryType);
        return;
    }

    OverlapStart = (Start > FbStart) ? Start : FbStart;
    OverlapEnd = (End < FbEnd) ? End : FbEnd;

    if (Start < OverlapStart)
        UefiSetMemory(MemoryMap, Start * EFI_PAGE_SIZE, (PFN_COUNT)(OverlapStart - Start), MemoryType);
    UefiSetMemory(MemoryMap, OverlapStart * EFI_PAGE_SIZE, (PFN_COUNT)(OverlapEnd - OverlapStart), LoaderFirmwarePermanent);
    if (OverlapEnd < End)
        UefiSetMemory(MemoryMap, OverlapEnd * EFI_PAGE_SIZE, (PFN_COUNT)(End - OverlapEnd), MemoryType);
}

#ifdef _M_AMD64
/*
 * The 64 KiB at 8 MiB + 64 KiB are the start-up scratch memory of OVMF (its SEC/PEI temporary RAM). OVMF builds have
 * been seen to read a word of this range after a warm reset before they initialise it, while their memory map lists
 * the page as free; newer builds reserve that page themselves. So the parts of the range that the map lists as free
 * or boot services memory are handed on as permanent firmware memory: neither the loader nor the kernel uses them.
 */
#define UEFI_FIRMWARE_SCRATCH_BASE 0x810000
#define UEFI_FIRMWARE_SCRATCH_SIZE 0x10000

static
VOID
UefiKeepOutOfFirmwareScratch(
    _Inout_ PFREELDR_MEMORY_DESCRIPTOR MemoryMap,
    _In_ ULONG_PTR BaseAddress,
    _In_ PFN_COUNT SizeInPages)
{
    ULONG_PTR Start, End, OverlapStart, OverlapEnd;

    Start = BaseAddress / EFI_PAGE_SIZE;
    End = Start + SizeInPages;
    OverlapStart = UEFI_FIRMWARE_SCRATCH_BASE / EFI_PAGE_SIZE;
    OverlapEnd = (UEFI_FIRMWARE_SCRATCH_BASE + UEFI_FIRMWARE_SCRATCH_SIZE) / EFI_PAGE_SIZE;

    if (OverlapStart < Start)
        OverlapStart = Start;
    if (OverlapEnd > End)
        OverlapEnd = End;
    if (OverlapStart >= OverlapEnd)
        return;

    UefiSetMemory(MemoryMap, OverlapStart * EFI_PAGE_SIZE, (PFN_COUNT)(OverlapEnd - OverlapStart), LoaderFirmwarePermanent);
}
#endif

static
TYPE_OF_MEMORY
UefiConvertToFreeldrDesc(EFI_MEMORY_TYPE EfiMemoryType)
{
    switch (EfiMemoryType)
    {
        case EfiReservedMemoryType:
            return LoaderReserve;
        case EfiLoaderCode:
            return LoaderLoadedProgram;
        case EfiLoaderData:
            return LoaderLoadedProgram;
        case EfiBootServicesCode:
            return LoaderFirmwareTemporary;
        case EfiBootServicesData:
            return LoaderFirmwareTemporary;
        case EfiRuntimeServicesCode:
            return LoaderFirmwarePermanent;
        case EfiRuntimeServicesData:
            return LoaderFirmwarePermanent;
        case EfiConventionalMemory:
            return LoaderFree;
        case EfiUnusableMemory:
            return LoaderBad;
        case EfiACPIReclaimMemory:
            return LoaderSpecialMemory;
        case EfiACPIMemoryNVS:
            return LoaderSpecialMemory;
        case EfiMemoryMappedIO:
            return LoaderReserve;
        case EfiMemoryMappedIOPortSpace:
            return LoaderReserve;
        default:
            break;
    }
    return LoaderReserve;
}

PFREELDR_MEMORY_DESCRIPTOR
UefiMemGetMemoryMap(ULONG *MemoryMapSize)
{
    EFI_LOADED_IMAGE_PROTOCOL *LoadedImage;
    UINT32 DescriptorVersion;
    SIZE_T FreeldrMemMapSize;
    UINTN DescriptorSize;
    EFI_STATUS Status;
    UINTN MapSize;
    UINTN MapKey;
    UINT32 Index;

    EFI_GUID EfiLoadedImageProtocol = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    PFREELDR_MEMORY_DESCRIPTOR FreeldrMem = NULL;
    EFI_MEMORY_DESCRIPTOR* MapEntry = NULL;
    UINT32 EntryCount = 0;
    FreeldrDescCount = 0;

    Status = GlobalSystemTable->BootServices->HandleProtocol(GlobalImageHandle,
                                                             &EfiLoadedImageProtocol,
                                                             (VOID**)&LoadedImage);
    if (Status != EFI_SUCCESS)
    {
        TRACE("Failed to find LoadedImageHandle with status: %d\n", Status);
        UiMessageBoxCritical("Unable to initialize memory manager.");
        return NULL;
    }
    OsLoaderBase = LoadedImage->ImageBase;
    OsLoaderSize = LoadedImage->ImageSize;
    PublicBootHandle = LoadedImage->DeviceHandle;
    EfiMemoryMap = NULL;

    TRACE("UefiMemGetMemoryMap: Gather memory map\n");
    PUEFI_LoadMemoryMap(&MapKey,
                        &MapSize,
                        &DescriptorSize,
                        &DescriptorVersion);

    TRACE("Value of MapKey: %d\n", MapKey);
    TRACE("Value of MapSize: %d\n", MapSize);
    TRACE("Value of DescriptorSize: %d\n", DescriptorSize);
    TRACE("Value of DescriptorVersion: %d\n", DescriptorVersion);

    EntryCount = (MapSize / DescriptorSize);

    /* Room for the two extra ranges when the firmware scratch range is cut out of the middle of a free range */
    FreeldrMemMapSize = (sizeof(FREELDR_MEMORY_DESCRIPTOR) * (EntryCount + 2));
    Status = GlobalSystemTable->BootServices->AllocatePool(EfiLoaderData,
                                                           FreeldrMemMapSize,
                                                           (void**)&FreeldrMem);
    if (Status != EFI_SUCCESS)
    {
        TRACE("Failed to allocate pool with status %d\n", Status);
        UiMessageBoxCritical("Unable to initialize memory manager.");
        return NULL;
    }

    RtlZeroMemory(FreeldrMem, FreeldrMemMapSize);
    MapEntry = EfiMemoryMap;
	for (Index = 0; Index < EntryCount; ++Index)
    {
        TYPE_OF_MEMORY MemoryType = UefiConvertToFreeldrDesc(MapEntry->Type);
        if (MemoryType == LoaderFree)
        {
            Status = GlobalSystemTable->BootServices->AllocatePages(AllocateAddress,
                                                                    EfiLoaderData,
                                                                    MapEntry->NumberOfPages,
                                                                    &MapEntry->PhysicalStart);
            if (Status != EFI_SUCCESS)
            {
                /* We failed to reserve the page, so change its type */
                MemoryType = LoaderFirmwareTemporary;
            }
        }

        /* We really don't want to touch these reserved spots at all */
        if (MemoryType != LoaderReserve)
        {
            UefiSetMemoryExceptFramebuffer(FreeldrMem,
                                           MapEntry->PhysicalStart,
                                           MapEntry->NumberOfPages,
                                           MemoryType);
#ifdef _M_AMD64
            if ((MemoryType == LoaderFree) || (MemoryType == LoaderFirmwareTemporary))
            {
                UefiKeepOutOfFirmwareScratch(FreeldrMem,
                                             MapEntry->PhysicalStart,
                                             (PFN_COUNT)MapEntry->NumberOfPages);
            }
#endif
        }

        MapEntry = NEXT_MEMORY_DESCRIPTOR(MapEntry, DescriptorSize);
    }

    /* Windows expects the first page to be reserved, otherwise it asserts.
     * However it can be just a free page on some UEFI systems. */
    UefiSetMemory(FreeldrMem, 0x000000, 1, LoaderFirmwarePermanent);
    *MemoryMapSize = FreeldrDescCount;
    return FreeldrMem;
}

VOID
UefiExitBootServices(VOID)
{
    UINTN MapKey;
    UINTN MapSize;
    EFI_STATUS Status;
    UINTN DescriptorSize;
    UINT32 DescriptorVersion;

    TRACE("Attempting to exit bootsevices\n");
    PUEFI_LoadMemoryMap(&MapKey,
                        &MapSize,
                        &DescriptorSize,
                        &DescriptorVersion);

    Status = GlobalSystemTable->BootServices->ExitBootServices(GlobalImageHandle, MapKey);
    /* UEFI spec demands twice! */
    if (Status != EFI_SUCCESS)
        Status = GlobalSystemTable->BootServices->ExitBootServices(GlobalImageHandle, MapKey);

    if (Status != EFI_SUCCESS)
    {
        TRACE("Failed to exit boot services with status: %d\n", Status);
        FrLdrBugCheckWithMessage(EXIT_BOOTSERVICES_FAILURE,
                                 __FILE__,
                                 __LINE__,
                                 "Failed to exit boot services with status: %d",
                                 Status);
    }
    else
    {
        TRACE("Exited bootservices\n");
    }
}

VOID
UefiPrepareForReactOS(VOID)
{
    _exituefi();
}
