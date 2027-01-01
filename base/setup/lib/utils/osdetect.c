/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NT 5.x family (MS Windows <= 2003, and ReactOS)
 *              operating systems detection code.
 * COPYRIGHT:   Copyright 2017-2024 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

#include "ntverrsrc.h"
// #include "arcname.h"
#include "bldrsup.h"
#include "filesup.h"
#include "genlist.h"
#include "partlist.h"
#include "arcname.h"
#include "osdetect.h"

#include <ndk/ldrtypes.h>
#include <ndk/ldrfuncs.h>
#include <pseh/pseh2.h>
#include <reactos/buildno.h>

#define RESOURCE_TYPE_RCDATA    10  // RT_RCDATA, psdk/winuser.h

#define NDEBUG
#include <debug.h>


/* GLOBALS ******************************************************************/

/* Language-independent Vendor strings */
static const PCWSTR KnownVendors[] = { VENDOR_REACTOS, VENDOR_MICROSOFT };

/* The architecture of the system that this Setup installs */
#if defined(_M_AMD64)
#define SETUP_IMAGE_MACHINE IMAGE_FILE_MACHINE_AMD64
#elif defined(_M_IX86)
#define SETUP_IMAGE_MACHINE IMAGE_FILE_MACHINE_I386
#elif defined(_M_ARM64)
#define SETUP_IMAGE_MACHINE IMAGE_FILE_MACHINE_ARM64
#else
#define SETUP_IMAGE_MACHINE IMAGE_FILE_MACHINE_ARMNT
#endif


/* FUNCTIONS ****************************************************************/

static PNTOS_INSTALLATION
FindExistingNTOSInstall(
    IN PGENERIC_LIST List,
    IN PCWSTR SystemRootArcPath OPTIONAL,
    IN PUNICODE_STRING SystemRootNtPath OPTIONAL // or PCWSTR ?
    );

static BOOLEAN
IsUsableUpdateSystemPartition(
    _In_ PVOLENTRY Store);

static BOOLEAN
IsUpgradableInstallation(
    _In_ PUNICODE_STRING SystemRootPath);

struct _ENUM_INSTALLS_DATA;
static BOOLEAN
TailNamedByPosition(
    _In_ struct _ENUM_INSTALLS_DATA* Data,
    _In_ PCWSTR ArcPath);

struct _ENUM_INSTALLS_DATA;
static BOOLEAN
HomePartitionEntryPath(
    _In_ struct _ENUM_INSTALLS_DATA* Data,
    _In_ PCWSTR ArcPath,
    _Out_writes_(cchPath) PWSTR NtPath,
    _In_ SIZE_T cchPath);

static BOOLEAN
PositionOnHomePartition(
    _In_ struct _ENUM_INSTALLS_DATA* Data,
    _In_ PCWSTR NtPath);

static BOOLEAN
PositionClaimedByOwnStore(
    _In_ struct _ENUM_INSTALLS_DATA* Data,
    _In_ PCWSTR NtPath);

static PNTOS_INSTALLATION
AddNTOSInstallation(
    _In_ PGENERIC_LIST List,
    _In_ PCWSTR InstallationName,
    _In_ USHORT Machine,
    _In_ PCWSTR VendorName,
    _In_ PCWSTR SystemRootArcPath,
    _In_ PUNICODE_STRING SystemRootNtPath, // or PCWSTR ?
    _In_ PCWSTR PathComponent,    // Pointer inside SystemRootNtPath buffer
    _In_ ULONG DiskNumber,
    _In_ ULONG PartitionNumber);

typedef struct _ENUM_INSTALLS_DATA
{
    _Inout_ PGENERIC_LIST List;
    _In_ PPARTLIST PartList;
    _In_opt_ PVOID BootStoreHandle;     /* the store being enumerated, to read the keys of an entry */
    _In_opt_ PVOLENTRY Volume;          /* the volume that holds the store (its home partition) */
    /* The paths (after the ARC name) of the installations on the home partition that an entry of this store already
     * names by position: another entry with such a path is not the home installation's entry */
    NAMED_TAILS HomeNamed;
} ENUM_INSTALLS_DATA, *PENUM_INSTALLS_DATA;

// PENUM_BOOT_ENTRIES_ROUTINE
static NTSTATUS
NTAPI
EnumerateInstallations(
    IN BOOT_STORE_TYPE Type,
    IN PBOOT_STORE_ENTRY BootEntry,
    IN PVOID Parameter OPTIONAL)
{
    PENUM_INSTALLS_DATA Data = (PENUM_INSTALLS_DATA)Parameter;
    PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
    PNTOS_INSTALLATION NtOsInstall;

    ULONG DiskNumber = 0, PartitionNumber = 0;
    PCWSTR PathComponent = NULL;
    PCWSTR EntryGuid;       /* the entry's SystemPathPartitionGuid, if it has one */
    PCWSTR ArcPathKey;      /* what tells this installation from another in the list */
    PCWSTR PathTail;

    UNICODE_STRING SystemRootPath;
    WCHAR SystemRoot[MAX_PATH];

    USHORT Machine;
    UNICODE_STRING VendorName;
    WCHAR VendorNameBuffer[MAX_PATH];


    /* We have a boot entry */

    /* Check for supported boot type "Windows2003" */
    if (BootEntry->OsOptionsLength < sizeof(NTOS_OPTIONS) ||
        RtlCompareMemory(&BootEntry->OsOptions /* Signature */,
                         NTOS_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) !=
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature))
    {
        /* This is not a ReactOS entry */
        // DPRINT("    An installation '%S' of unsupported type '%S'\n",
               // BootEntry->FriendlyName, BootEntry->Version ? BootEntry->Version : L"n/a");
        DPRINT("    An installation '%S' of unsupported type %lu\n",
               BootEntry->FriendlyName, BootEntry->OsOptionsLength);
        /* Continue the enumeration */
        return STATUS_SUCCESS;
    }

    /* BootType is Windows2003, now check OsLoadPath */
    if (!Options->OsLoadPath || !*Options->OsLoadPath)
    {
        /* Certainly not a ReactOS installation */
        DPRINT1("    A Win2k3 install '%S' without an ARC path?!\n", BootEntry->FriendlyName);
        /* Continue the enumeration */
        return STATUS_SUCCESS;
    }

    DPRINT("    Found a candidate Win2k3 install '%S' with ARC path '%S'\n",
           BootEntry->FriendlyName, Options->OsLoadPath);
    // DPRINT("    Found a Win2k3 install '%S' with ARC path '%S'\n",
           // BootEntry->FriendlyName, Options->OsLoadPath);

    // TODO: Normalize the ARC path.

    /*
     * A UEFI boot entry may name its system partition by the unique GUID of its GPT entry
     * (SystemPathPartitionGuid): that identifies the partition whatever its position in the
     * partition table is now, where the number in the ARC path is only the position at the
     * time the entry was written. The partition is found by the GUID; an entry whose GUID
     * names no partition of this computer belongs to a partition that is gone.
     */
    EntryGuid = (Type == FreeLdr && BootEntry->BootEntryKey)
                    ? FreeLdrGetEntryPartitionGuid(Data->BootStoreHandle, (PCWSTR)BootEntry->BootEntryKey)
                    : NULL;
    if (EntryGuid)
    {
        UNICODE_STRING GuidString;
        GUID PartitionGuid;
        PPARTENTRY GuidPartEntry = NULL;

        RtlInitUnicodeString(&GuidString, EntryGuid);
        if (NT_SUCCESS(RtlGUIDFromString(&GuidString, &PartitionGuid)))
            GuidPartEntry = FindPartitionByGptId(Data->PartList, &PartitionGuid);
        if (!GuidPartEntry)
        {
            DPRINT1("The partition %S of the boot entry '%S' is not on this computer, skip the installation.\n",
                    EntryGuid, BootEntry->FriendlyName);
            /* Continue the enumeration */
            return STATUS_SUCCESS;
        }

        /* The rest of the path (after the partition) is kept; the NT path of the partition is the one of now */
        PathTail = wcschr(Options->OsLoadPath, OBJ_NAME_PATH_SEPARATOR);
        if (!NT_SUCCESS(RtlStringCchPrintfW(SystemRoot, ARRAYSIZE(SystemRoot), L"%s%s",
                                            GuidPartEntry->DeviceName, PathTail ? PathTail : L"")))
        {
            return STATUS_SUCCESS;
        }
        RtlInitUnicodeString(&SystemRootPath, SystemRoot);
        /* The stored position is not the identity: installations are told apart by their NT path */
        ArcPathKey = SystemRoot;

        DPRINT("The partition %S of the boot entry '%S' is at '%wZ' now (path says '%S')\n",
               EntryGuid, BootEntry->FriendlyName, &SystemRootPath, Options->OsLoadPath);
    }
    else
    {
        WCHAR PositionPath[MAX_PATH], HomePath[MAX_PATH];
        BOOLEAN PositionHolds = FALSE, PositionIsHome = FALSE, PositionClaimed = FALSE, HomeHolds;
        UNICODE_STRING PositionNtPath;
        ENTRY_OWNER Owner;

        /*
         * Convert the ARC path into an NT path, from which we will deduce the
         * real disk & partition on which the candidate installation resides,
         * as well as verifying whether it is indeed an NTOS installation.
         */
        RtlInitEmptyUnicodeString(&PositionNtPath, PositionPath, sizeof(PositionPath));
        if (ArcPathToNtPath(&PositionNtPath, Options->OsLoadPath, Data->PartList))
        {
            /* a closing quote and trailing backslashes do not belong to the path */
            SIZE_T Len = PositionNtPath.Length / sizeof(WCHAR);
            if (Len && PositionPath[Len - 1] == L'"' && Options->OsLoadPath[0] == L'"')
                --Len;
            while (Len > 1 && PositionPath[Len - 1] == OBJ_NAME_PATH_SEPARATOR)
                --Len;
            PositionPath[Len] = UNICODE_NULL;
            PositionNtPath.Length = (USHORT)(Len * sizeof(WCHAR));
            RtlInitEmptyUnicodeString(&VendorName, VendorNameBuffer, sizeof(VendorNameBuffer));
            PositionHolds = IsValidNTOSInstallation(&PositionNtPath, &Machine, &VendorName);
            if (PositionHolds)
            {
                PositionIsHome = PositionOnHomePartition(Data, PositionPath);
                if (!PositionIsHome)
                    PositionClaimed = PositionClaimedByOwnStore(Data, PositionPath);
            }
        }
        else
        {
            DPRINT1("ArcPathToNtPath(%S) failed\n", Options->OsLoadPath);
        }

        /*
         * An entry of an MBR disk without an identity of its partition (made before there were any) names the
         * partition number of the partition that holds this boot store: with the position it says it names an
         * installation that another boot store already claims for itself, or none, it is the installation on the
         * partition that holds this store (a disk moved behind another one keeps its partition numbers).
         */
        HomeHolds = HomePartitionEntryPath(Data, Options->OsLoadPath, HomePath, ARRAYSIZE(HomePath));

        /* the home installation AT THIS ENTRY'S PATH is already named by an entry of the store that says where it is */
        Owner = ChooseEntryOwner(PositionHolds, PositionIsHome, PositionClaimed, HomeHolds,
                                 TailNamedByPosition(Data, Options->OsLoadPath));
        if (Owner == EntryOwnerNone)
        {
            DPRINT1("The boot entry '%S' (path '%S') names no installation, skip it.\n",
                    BootEntry->FriendlyName, Options->OsLoadPath);
            /* Continue the enumeration */
            return STATUS_SUCCESS;
        }
        if (FAILED(RtlStringCchCopyW(SystemRoot, ARRAYSIZE(SystemRoot),
                                     Owner == EntryOwnerHome ? HomePath : PositionPath)))
            return STATUS_SUCCESS;
        RtlInitUnicodeString(&SystemRootPath, SystemRoot);
        /* Installations are told apart by their NT path, not by the position two disks may share */
        ArcPathKey = SystemRoot;

        DPRINT("The boot entry '%S' (path says '%S') is the installation at '%wZ' (%s)\n",
               BootEntry->FriendlyName, Options->OsLoadPath, &SystemRootPath,
               Owner == EntryOwnerHome ? "its own partition" : "by position");
    }

    /*
     * Check whether we already have an installation with this NT path.
     * If this is the case, stop there.
     */
    NtOsInstall = FindExistingNTOSInstall(Data->List, NULL /*Options->OsLoadPath*/, &SystemRootPath);
    if (NtOsInstall)
    {
        DPRINT1("    An NTOS installation with name \"%S\" from vendor \"%S\" already exists in SystemRoot '%wZ'\n",
                NtOsInstall->InstallationName, NtOsInstall->VendorName, &NtOsInstall->SystemNtPath);
        /* Continue the enumeration */
        return STATUS_SUCCESS;
    }

    DPRINT("EnumerateInstallations: SystemRootPath: '%wZ'\n", &SystemRootPath);

    /* Check if this is a valid NTOS installation; stop there if it isn't one */
    RtlInitEmptyUnicodeString(&VendorName, VendorNameBuffer, sizeof(VendorNameBuffer));
    if (!IsValidNTOSInstallation(&SystemRootPath, &Machine, &VendorName))
    {
        /* Continue the enumeration */
        return STATUS_SUCCESS;
    }

    DPRINT("Found a valid NTOS installation in SystemRoot ARC path '%S', NT path '%wZ'\n",
           Options->OsLoadPath, &SystemRootPath);

    /* Only an installation that this Setup may write to is offered */
    if (!IsUpgradableInstallation(&SystemRootPath))
    {
        /* Continue the enumeration */
        return STATUS_SUCCESS;
    }

    /* From the NT path, compute the disk, partition and path components */
    if (NtPathToDiskPartComponents(SystemRootPath.Buffer, &DiskNumber, &PartitionNumber, &PathComponent))
    {
        DPRINT("SystemRootPath = '%wZ' points to disk #%d, partition #%d, path '%S'\n",
               &SystemRootPath, DiskNumber, PartitionNumber, PathComponent);
    }
    else
    {
        DPRINT1("NtPathToDiskPartComponents(%wZ) failed\n", &SystemRootPath);
    }

    /* Add the discovered NTOS installation into the list */
    NtOsInstall = AddNTOSInstallation(Data->List,
                                      BootEntry->FriendlyName,
                                      Machine,
                                      VendorName.Buffer, // FIXME: What if it's not NULL-terminated?
                                      ArcPathKey,
                                      &SystemRootPath, PathComponent,
                                      DiskNumber, PartitionNumber);
    if (NtOsInstall)
    {
        /* Retrieve the volume corresponding to the disk and partition numbers */
        PPARTENTRY PartEntry = SelectPartition(Data->PartList, DiskNumber, PartitionNumber);
        if (!PartEntry)
        {
            DPRINT1("SelectPartition(disk #%d, partition #%d) failed\n",
                    DiskNumber, PartitionNumber);
        }
        NtOsInstall->Volume = (PartEntry ? PartEntry->Volume : NULL);
        /* The volume whose boot store lists it: the update puts the boot files there (see the Setups) */
        if (!NtOsInstall->StoreVolume)
            NtOsInstall->StoreVolume = Data->Volume;
    }

    /* Continue the enumeration */
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Finds the first occurrence of a sub-string 'strSearch' inside 'str',
 * using case-insensitive comparisons.
 **/
PCWSTR
NTAPI
FindSubStrI(
    _In_ PCWSTR str,
    _In_ PCWSTR strSearch)
{
    PCWSTR cp = str;
    PCWSTR s1, s2;

    if (!*strSearch)
        return str;

    while (*cp)
    {
        s1 = cp;
        s2 = strSearch;

        while (*s1 && *s2 && (towupper(*s1) == towupper(*s2)))
            ++s1, ++s2;

        if (!*s2)
            return cp;

        ++cp;
    }

    return NULL;
}

PCWSTR
NTAPI
ArcPathTail(
    _In_ PCWSTR ArcPath)
{
    PCWSTR p = FindSubStrI(ArcPath, L"partition(");

    p = p ? wcschr(p, OBJ_NAME_PATH_SEPARATOR) : NULL;
    return (p && p[1]) ? p : NULL;
}

BOOLEAN
NTAPI
ArcPathNormalizedTail(
    _In_ PCWSTR ArcPath,
    _Out_writes_(cchTail) PWSTR Tail,
    _In_ SIZE_T cchTail)
{
    PCWSTR Raw = ArcPathTail(ArcPath);
    SIZE_T Length;

    if (cchTail)
        *Tail = UNICODE_NULL;
    if (!Raw || FAILED(RtlStringCchCopyW(Tail, cchTail, Raw)))
        return FALSE;
    Length = wcslen(Tail);
    /* the closing quote of a quoted ARC path */
    if (ArcPath[0] == L'"' && Length && Tail[Length - 1] == L'"')
        Tail[--Length] = UNICODE_NULL;
    /* trailing backslashes, but not the one that starts the path */
    while (Length > 1 && Tail[Length - 1] == OBJ_NAME_PATH_SEPARATOR)
        Tail[--Length] = UNICODE_NULL;
    return Length > 1;
}

VOID
NTAPI
NamedTailsInit(
    _Out_ PNAMED_TAILS Set)
{
    Set->Count = 0;
    Set->Overflow = FALSE;
}

VOID
NTAPI
NamedTailsAdd(
    _Inout_ PNAMED_TAILS Set,
    _In_ PCWSTR Tail)
{
    if (NamedTailsContains(Set, Tail))
        return;
    if (Set->Count >= MAX_NAMED_TAILS)
    {
        /* One path more than the set holds: from now on every path counts as named */
        Set->Overflow = TRUE;
        return;
    }
    if (SUCCEEDED(RtlStringCchCopyW(Set->Tails[Set->Count], MAX_PATH, Tail)))
        Set->Count++;
    else
        Set->Overflow = TRUE;
}

BOOLEAN
NTAPI
NamedTailsContains(
    _In_ PNAMED_TAILS Set,
    _In_ PCWSTR Tail)
{
    ULONG i;

    if (Set->Overflow)
        return TRUE;
    for (i = 0; i < Set->Count; ++i)
    {
        if (!_wcsicmp(Set->Tails[i], Tail))
            return TRUE;
    }
    return FALSE;
}

/* An entry of this store with the path of ArcPath (normalized) already names the home installation by position */
static BOOLEAN
TailNamedByPosition(
    _In_ PENUM_INSTALLS_DATA Data,
    _In_ PCWSTR ArcPath)
{
    WCHAR Tail[MAX_PATH];

    if (Data->HomeNamed.Overflow)
        return TRUE;
    if (!ArcPathNormalizedTail(ArcPath, Tail, ARRAYSIZE(Tail)))
        return FALSE;
    return NamedTailsContains(&Data->HomeNamed, Tail);
}

ULONG
NTAPI
ArcPathPartitionNumber(
    _In_ PCWSTR ArcPath)
{
    static const WCHAR Key[] = L"partition(";
    PCWSTR p = FindSubStrI(ArcPath, Key);
    PWSTR End;
    ULONG Number;

    if (!p)
        return 0;
    p += ARRAYSIZE(Key) - 1;
    Number = wcstoul(p, &End, 10);
    return (End != p && *End == L')') ? Number : 0;
}

BOOLEAN
NTAPI
EntryNamesHomePartition(
    _In_ PCWSTR ArcPath,
    _In_ ULONG HomePartitionNumber,
    _Out_ PCWSTR* Tail)
{
    PCWSTR p;

    *Tail = NULL;
    if (!HomePartitionNumber || ArcPathPartitionNumber(ArcPath) != HomePartitionNumber)
        return FALSE;
    /* The path after the ARC name: the first backslash after "partition(" */
    p = FindSubStrI(ArcPath, L"partition(");
    p = p ? wcschr(p, OBJ_NAME_PATH_SEPARATOR) : NULL;
    if (!p || !p[1])
        return FALSE;
    *Tail = p;
    return TRUE;
}

/*
 * The NT path of the installation that the entry with this ARC path names by the partition number of the partition
 * holding the boot store (see EntryNamesHomePartition), when that partition is on an MBR disk and holds an
 * installation at the path (a valid system root); FALSE otherwise.
 */
static BOOLEAN
HomePartitionEntryPath(
    _In_ PENUM_INSTALLS_DATA Data,
    _In_ PCWSTR ArcPath,
    _Out_writes_(cchPath) PWSTR NtPath,
    _In_ SIZE_T cchPath)
{
    PPARTENTRY PartEntry;
    PCWSTR RawTail;
    WCHAR Tail[MAX_PATH];
    UNICODE_STRING SystemRootPath;
    USHORT Machine;
    UNICODE_STRING VendorName;
    WCHAR VendorNameBuffer[MAX_PATH];

    if (!Data->Volume || !Data->Volume->PartEntry)
        return FALSE;
    PartEntry = Data->Volume->PartEntry;
    if (PartEntry->DiskEntry->DiskStyle != PARTITION_STYLE_MBR ||
        !EntryNamesHomePartition(ArcPath, PartEntry->PartitionNumber, &RawTail) ||
        !ArcPathNormalizedTail(ArcPath, Tail, ARRAYSIZE(Tail)))
        return FALSE;
    if (FAILED(RtlStringCchPrintfW(NtPath, cchPath, L"%s%s", PartEntry->DeviceName, Tail)))
        return FALSE;
    RtlInitUnicodeString(&SystemRootPath, NtPath);
    RtlInitEmptyUnicodeString(&VendorName, VendorNameBuffer, sizeof(VendorNameBuffer));
    return IsValidNTOSInstallation(&SystemRootPath, &Machine, &VendorName);
}

PPARTENTRY
NTAPI
GetUpdateSystemPartition(
    _In_opt_ PNTOS_INSTALLATION Installation,
    _In_ PPARTENTRY InstallPartition)
{
    PVOLENTRY Store = Installation ? Installation->StoreVolume : NULL;

    /* No boot store listed it (found some other way): its own partition */
    if (!Store)
        return InstallPartition;
    /* The partition of the store that the machine boots through, when it can take the boot files; if more
     * than one store lists the installation, it is the first one in disk order (the lowest disk), which is
     * the BIOS boot disk when the machine boots the first disk (Setup cannot know the firmware's choice) */
    if (IsUsableUpdateSystemPartition(Store))
        return Store->PartEntry;
    /* The store is on a partition that cannot take a boot sector (logical, other file system): the caller
     * falls back to the choice of a new installation */
    return NULL;
}

ENTRY_OWNER
NTAPI
ChooseEntryOwner(
    _In_ BOOLEAN PositionHolds,
    _In_ BOOLEAN PositionIsHome,
    _In_ BOOLEAN PositionClaimed,
    _In_ BOOLEAN HomeHolds,
    _In_ BOOLEAN HomeNamedByPosition)
{
    /* The home installation is already named by an entry of this store that says where it is: another entry
     * of the same store is not its entry either, it names what its position names (a store that lists an
     * installation which also has a store of its own, or a stale self-entry on another disk) */
    BOOLEAN HomeAllowed = HomeHolds && !HomeNamedByPosition;

    if (PositionHolds && (PositionIsHome || !PositionClaimed))
        return EntryOwnerPosition;
    if (HomeAllowed)
        return EntryOwnerHome;
    /* The position names an installation that another store claims, and the home installation is already named
     * by another entry of this store: this entry lists that installation from the outside (a cross-disk entry) */
    if (PositionHolds && HomeHolds)
        return EntryOwnerPosition;
    return EntryOwnerNone;
}

// PENUM_BOOT_ENTRIES_ROUTINE: does an entry of this store name the home installation by its position?
static NTSTATUS
NTAPI
NamesHomeByPositionEntry(
    IN BOOT_STORE_TYPE Type,
    IN PBOOT_STORE_ENTRY BootEntry,
    IN PVOID Parameter OPTIONAL)
{
    PENUM_INSTALLS_DATA Data = (PENUM_INSTALLS_DATA)Parameter;
    PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
    WCHAR PositionPath[MAX_PATH];
    UNICODE_STRING NtPath;
    UNICODE_STRING VendorName;
    WCHAR VendorNameBuffer[MAX_PATH];
    USHORT Machine;

    if (BootEntry->OsOptionsLength < sizeof(NTOS_OPTIONS) ||
        RtlCompareMemory(&BootEntry->OsOptions, NTOS_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) != RTL_FIELD_SIZE(NTOS_OPTIONS, Signature) ||
        !Options->OsLoadPath || !*Options->OsLoadPath)
    {
        return STATUS_SUCCESS;
    }
    RtlInitEmptyUnicodeString(&NtPath, PositionPath, sizeof(PositionPath));
    if (!ArcPathToNtPath(&NtPath, Options->OsLoadPath, Data->PartList) ||
        !PositionOnHomePartition(Data, PositionPath))
    {
        return STATUS_SUCCESS;
    }
    RtlInitEmptyUnicodeString(&VendorName, VendorNameBuffer, sizeof(VendorNameBuffer));
    if (IsValidNTOSInstallation(&NtPath, &Machine, &VendorName))
    {
        WCHAR Tail[MAX_PATH];

        if (ArcPathNormalizedTail(Options->OsLoadPath, Tail, ARRAYSIZE(Tail)))
            NamedTailsAdd(&Data->HomeNamed, Tail);
    }
    return STATUS_SUCCESS;
}

/*
 * Whether the partition that holds the boot store is an acceptable system partition for the boot files of an
 * update: a primary partition whose file system takes a boot sector (FAT, FAT32, NTFS, BTRFS), formatted.
 */
static BOOLEAN
IsUsableUpdateSystemPartition(
    _In_ PVOLENTRY Store)
{
    PCWSTR Fs;

    if (!Store || !Store->PartEntry || Store->New || Store->FormatState != Formatted ||
        Store->PartEntry->LogicalPartition)
    {
        return FALSE;
    }
    Fs = Store->Info.FileSystem;
    return !_wcsicmp(Fs, L"FAT") || !_wcsicmp(Fs, L"FAT32") || !_wcsicmp(Fs, L"NTFS") || !_wcsicmp(Fs, L"BTRFS");
}

/* NtPath is on the partition with the device name DeviceName: DeviceName, then a backslash */
static BOOLEAN
NtPathOnDevice(
    _In_ PCWSTR NtPath,
    _In_ PCWSTR DeviceName)
{
    SIZE_T Length = wcslen(DeviceName);

    return Length && !_wcsnicmp(NtPath, DeviceName, Length) && NtPath[Length] == OBJ_NAME_PATH_SEPARATOR;
}

static BOOLEAN
PositionOnHomePartition(
    _In_ PENUM_INSTALLS_DATA Data,
    _In_ PCWSTR NtPath)
{
    return Data->Volume && Data->Volume->PartEntry && NtPathOnDevice(NtPath, Data->Volume->PartEntry->DeviceName);
}

typedef struct _SELF_CLAIM_DATA
{
    PPARTENTRY PartEntry;   /* the partition whose boot store is read */
    PCWSTR Tail;            /* the path after the partition that is asked for */
    BOOLEAN Found;
} SELF_CLAIM_DATA, *PSELF_CLAIM_DATA;

// PENUM_BOOT_ENTRIES_ROUTINE
static NTSTATUS
NTAPI
SelfClaimEntry(
    IN BOOT_STORE_TYPE Type,
    IN PBOOT_STORE_ENTRY BootEntry,
    IN PVOID Parameter OPTIONAL)
{
    PSELF_CLAIM_DATA Claim = (PSELF_CLAIM_DATA)Parameter;
    PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
    PCWSTR RawTail;
    WCHAR Tail[MAX_PATH];

    if (BootEntry->OsOptionsLength < sizeof(NTOS_OPTIONS) ||
        RtlCompareMemory(&BootEntry->OsOptions, NTOS_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) != RTL_FIELD_SIZE(NTOS_OPTIONS, Signature) ||
        !Options->OsLoadPath || !*Options->OsLoadPath)
    {
        return STATUS_SUCCESS;
    }
    if (EntryNamesHomePartition(Options->OsLoadPath, Claim->PartEntry->PartitionNumber, &RawTail) &&
        ArcPathNormalizedTail(Options->OsLoadPath, Tail, ARRAYSIZE(Tail)) &&
        !_wcsicmp(Tail, Claim->Tail))
    {
        Claim->Found = TRUE;
        return STATUS_NO_MORE_ENTRIES;
    }
    return STATUS_SUCCESS;
}

/*
 * The position of an entry names an installation on another partition (not the one that holds the entry's boot
 * store): the installation is "claimed" when the boot store of THAT partition lists it for itself, i.e. has an
 * entry with that partition's own number and the same path. An installation that no store of its own lists
 * (the default second-disk installation: its entry is in the store of the system partition of disk 0) is not.
 */
static BOOLEAN
PositionClaimedByOwnStore(
    _In_ PENUM_INSTALLS_DATA Data,
    _In_ PCWSTR NtPath)
{
    ULONG DiskNumber, PartitionNumber;
    PCWSTR PathComponent;
    PPARTENTRY PartEntry;
    SELF_CLAIM_DATA Claim;
    WCHAR RootBuffer[RTL_NUMBER_OF_FIELD(VOLINFO, DeviceName) + 1];
    UNICODE_STRING RootPath;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE RootHandle;
    BOOT_STORE_TYPE Type;
    PVOID BootStoreHandle;
    ULONG Version;

    if (!NtPathToDiskPartComponents(NtPath, &DiskNumber, &PartitionNumber, &PathComponent))
        return FALSE;
    PartEntry = SelectPartition(Data->PartList, DiskNumber, PartitionNumber);
    if (!PartEntry || !PartEntry->Volume || PartEntry->Volume->New ||
        PartEntry->Volume->FormatState != Formatted ||
        PartEntry->DiskEntry->DiskStyle != PARTITION_STYLE_MBR ||
        (Data->Volume && PartEntry == Data->Volume->PartEntry) ||
        !NtPathOnDevice(NtPath, PartEntry->DeviceName))
    {
        return FALSE;
    }

    Claim.PartEntry = PartEntry;
    Claim.Tail = NtPath + wcslen(PartEntry->DeviceName);
    Claim.Found = FALSE;

    if (FAILED(RtlStringCchPrintfW(RootBuffer, ARRAYSIZE(RootBuffer), L"%s\\", PartEntry->Volume->Info.DeviceName)))
        return FALSE;
    RtlInitUnicodeString(&RootPath, RootBuffer);
    InitializeObjectAttributes(&ObjectAttributes, &RootPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenFile(&RootHandle, FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE, &ObjectAttributes,
                               &IoStatusBlock, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE)))
    {
        return FALSE;
    }
    for (Type = FreeLdr; Type < BldrTypeMax && !Claim.Found; ++Type)
    {
        if (!NT_SUCCESS(FindBootStore(RootHandle, Type, &Version)))
            continue;
        if (!NT_SUCCESS(OpenBootStoreByHandle(&BootStoreHandle, RootHandle, Type, BS_OpenExisting, BS_ReadAccess)))
            continue;
        EnumerateBootStoreEntries(BootStoreHandle, SelfClaimEntry, &Claim);
        CloseBootStore(BootStoreHandle);
    }
    NtClose(RootHandle);
    return Claim.Found;
}

static BOOLEAN
CheckForValidPEAndVendor(
    IN HANDLE RootDirectory OPTIONAL,
    IN PCWSTR PathNameToFile,
    OUT PUSHORT Machine,
    OUT PUNICODE_STRING VendorName)
{
    BOOLEAN Success = FALSE;
    NTSTATUS Status;
    HANDLE FileHandle, SectionHandle;
    // SIZE_T ViewSize;
    PVOID ViewBase;
    PIMAGE_NT_HEADERS NtHeader;
    PVOID VersionBuffer = NULL; // Read-only
    ULONG VersionSize = 0;
    PVOID pvData = NULL;
    PCWSTR Vendor = NULL;
    UINT BufLen = 0;

    if (VendorName->MaximumLength < sizeof(UNICODE_NULL))
        return FALSE;

    *VendorName->Buffer = UNICODE_NULL;
    VendorName->Length = 0;

    Status = OpenAndMapFile(RootDirectory, PathNameToFile,
                            &FileHandle, NULL,
                            &SectionHandle, &ViewBase, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open and map file '%S', Status 0x%08lx\n", PathNameToFile, Status);
        return FALSE; // Status;
    }

    /* Make sure it's a valid NT PE file */
    NtHeader = RtlImageNtHeader(ViewBase);
    if (!NtHeader)
    {
        DPRINT1("File '%S' does not seem to be a valid NT PE file, bail out\n", PathNameToFile);
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto UnmapCloseFile;
    }

    /* Retrieve the target architecture of this PE module */
    *Machine = NtHeader->FileHeader.Machine;

    /*
     * Search for a valid executable version and vendor.
     * NOTE: The module is loaded as a data file, it should be marked as such.
     */
    Status = NtGetVersionResource((PVOID)((ULONG_PTR)ViewBase | 1), &VersionBuffer, &VersionSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to get version resource for file '%S', Status 0x%08lx\n", PathNameToFile, Status);
        goto UnmapCloseFile;
    }

    /* The resource is read only within its size; the translation needs its first language and code page */
    Status = NtVerQueryValue(VersionBuffer, VersionSize, L"\\VarFileInfo\\Translation", &pvData, &BufLen);
    if (NT_SUCCESS(Status) && (!pvData || BufLen < sizeof(ULONG)))
        Status = STATUS_NOT_FOUND;
    if (NT_SUCCESS(Status))
    {
        USHORT wCodePage = 0, wLangID = 0;
        WCHAR FileInfo[MAX_PATH];

        wCodePage = LOWORD(*(ULONG*)pvData);
        wLangID   = HIWORD(*(ULONG*)pvData);

        RtlStringCchPrintfW(FileInfo, ARRAYSIZE(FileInfo),
                            L"StringFileInfo\\%04X%04X\\CompanyName",
                            wCodePage, wLangID);

        /* The company name must be a text: its length then counts the characters inside its node, which is all
           the copy reads (a value of the binary type, whose length counts bytes, is not taken) */
        Status = NtVerQueryText(VersionBuffer, VersionSize, FileInfo, &Vendor, &BufLen);

        /* Fixup the Status in case the text is empty */
        if (NT_SUCCESS(Status) && !Vendor)
            Status = STATUS_NOT_FOUND;

        if (NT_SUCCESS(Status))
        {
            /* BufLen includes the NULL terminator count */
            DPRINT("Found version vendor: \"%.*S\" for file '%S'\n", (int)BufLen, Vendor, PathNameToFile);

            RtlStringCbCopyNW(VendorName->Buffer, VendorName->MaximumLength,
                              Vendor, BufLen * sizeof(WCHAR));
            VendorName->Length = (USHORT)wcslen(VendorName->Buffer) * sizeof(WCHAR);

            Success = TRUE;
        }
    }

    if (!NT_SUCCESS(Status))
        DPRINT("No version vendor found for file '%S'\n", PathNameToFile);

UnmapCloseFile:
    /* Finally, unmap and close the file */
    UnMapAndCloseFile(FileHandle, SectionHandle, ViewBase);

    return Success;
}

//
// TODO: Instead of returning TRUE/FALSE, it would be nice to return
// a flag indicating:
// - whether the installation is actually valid;
// - if it's broken or not (aka. needs for repair, or just upgrading).
//
static BOOLEAN
IsValidNTOSInstallationByHandle(
    IN HANDLE SystemRootDirectory,
    OUT PUSHORT Machine OPTIONAL,
    OUT PUNICODE_STRING VendorName OPTIONAL)
{
    BOOLEAN Success = FALSE;
    BOOLEAN OurKernel = FALSE;
    PCWSTR PathName;
    USHORT i;
    USHORT LocalMachine;
    UNICODE_STRING LocalVendorName;
    WCHAR VendorNameBuffer[MAX_PATH];

    /* Check for VendorName validity */
    if (VendorName->MaximumLength < sizeof(UNICODE_NULL))
    {
        /* Don't use it, invalidate the pointer */
        VendorName = NULL;
    }
    else
    {
        /* Zero it out */
        *VendorName->Buffer = UNICODE_NULL;
        VendorName->Length = 0;
    }

    /* Check for the existence of \SystemRoot\System32 */
    PathName = L"System32\\";
    if (!DoesDirExist(SystemRootDirectory, PathName))
    {
        // DPRINT1("Failed to open directory '%S', Status 0x%08lx\n", PathName, Status);
        return FALSE;
    }

    /* Check for the existence of \SystemRoot\System32\drivers */
    PathName = L"System32\\drivers\\";
    if (!DoesDirExist(SystemRootDirectory, PathName))
    {
        // DPRINT1("Failed to open directory '%S', Status 0x%08lx\n", PathName, Status);
        return FALSE;
    }

    /* Check for the existence of \SystemRoot\System32\config */
    PathName = L"System32\\config\\";
    if (!DoesDirExist(SystemRootDirectory, PathName))
    {
        // DPRINT1("Failed to open directory '%S', Status 0x%08lx\n", PathName, Status);
        return FALSE;
    }

#if 0
    /*
     * Check for the existence of SYSTEM and SOFTWARE hives in \SystemRoot\System32\config
     * (but we don't check here whether they are actually valid).
     */
    PathName = L"System32\\config\\SYSTEM";
    if (!DoesFileExist(SystemRootDirectory, PathName))
    {
        // DPRINT1("Failed to open file '%S', Status 0x%08lx\n", PathName, Status);
        return FALSE;
    }
    PathName = L"System32\\config\\SOFTWARE";
    if (!DoesFileExist(SystemRootDirectory, PathName))
    {
        // DPRINT1("Failed to open file '%S', Status 0x%08lx\n", PathName, Status);
        return FALSE;
    }
#endif

    RtlInitEmptyUnicodeString(&LocalVendorName, VendorNameBuffer, sizeof(VendorNameBuffer));

    /* Check for the existence of \SystemRoot\System32\ntoskrnl.exe and retrieves its vendor name */
    PathName = L"System32\\ntoskrnl.exe";
    Success = CheckForValidPEAndVendor(SystemRootDirectory, PathName, &LocalMachine, &LocalVendorName);
    if (!Success)
        DPRINT1("Kernel executable '%S' is either not a PE file, or does not have any vendor?\n", PathName);

    /*
     * The kernel gives the OS its flavour. If we failed due to the absence of
     * ntoskrnl.exe this might be due to the fact this particular installation
     * uses a custom kernel that has a different name, overridden in the boot
     * parameters. We then rely on the existence of ntdll.dll, which cannot be
     * renamed on a valid NT system.
     */
    if (Success)
    {
        OurKernel = !!FindSubStrI(LocalVendorName.Buffer, VENDOR_REACTOS);

        for (i = 0; i < ARRAYSIZE(KnownVendors); ++i)
        {
            Success = !!FindSubStrI(LocalVendorName.Buffer, KnownVendors[i]);
            if (Success)
            {
                /* We have found a correct vendor combination */
                DPRINT("IsValidNTOSInstallation: We've got an NTOS installation from %S !\n", KnownVendors[i]);
                break;
            }
        }

        /* Return the target architecture */
        if (Machine)
        {
            /* Copy the value and invalidate the pointer */
            *Machine = LocalMachine;
            Machine = NULL;
        }

        /* Return the vendor name */
        if (VendorName)
        {
            /* Copy the string and invalidate the pointer */
            RtlCopyUnicodeString(VendorName, &LocalVendorName);
            VendorName = NULL;
        }
    }

    /* OPTIONAL: Check for the existence of \SystemRoot\System32\ntkrnlpa.exe */

    /* Check for the existence of \SystemRoot\System32\ntdll.dll and retrieves its vendor name */
    PathName = L"System32\\ntdll.dll";
    Success = CheckForValidPEAndVendor(SystemRootDirectory, PathName, &LocalMachine, &LocalVendorName);
    if (!Success)
        DPRINT1("User-mode DLL '%S' is either not a PE file, or does not have any vendor?\n", PathName);

    if (Success)
    {
        for (i = 0; i < ARRAYSIZE(KnownVendors); ++i)
        {
            if (!!FindSubStrI(LocalVendorName.Buffer, KnownVendors[i]))
            {
                /* We have found a correct vendor combination */
                DPRINT("IsValidNTOSInstallation: The user-mode DLL '%S' is from %S\n", PathName, KnownVendors[i]);
                break;
            }
        }

        /* Return the target architecture if not already obtained */
        if (Machine)
        {
            /* Copy the value and invalidate the pointer */
            *Machine = LocalMachine;
            Machine = NULL;
        }

        /* Return the vendor name if not already obtained */
        if (VendorName)
        {
            /* Copy the string and invalidate the pointer */
            RtlCopyUnicodeString(VendorName, &LocalVendorName);
            VendorName = NULL;
        }
    }

    /*
     * An update that was interrupted can leave ntdll.dll cut short; our own
     * kernel is then enough to offer the installation for repair.
     */
    return Success || OurKernel;
}

BOOLEAN
IsValidNTOSInstallation(
    IN PUNICODE_STRING SystemRootPath,
    OUT PUSHORT Machine,
    OUT PUNICODE_STRING VendorName OPTIONAL)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE SystemRootDirectory;
    BOOLEAN Success;

    /* Open SystemRootPath */
    InitializeObjectAttributes(&ObjectAttributes,
                               SystemRootPath,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&SystemRootDirectory,
                        FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open SystemRoot '%wZ', Status 0x%08lx\n", SystemRootPath, Status);
        return FALSE;
    }

    Success = IsValidNTOSInstallationByHandle(SystemRootDirectory,
                                              Machine, VendorName);

    /* Done! */
    NtClose(SystemRootDirectory);
    return Success;
}

/* "YYYY.MM", optionally followed by "-N" or ".N": three numbers that order the releases. FALSE for anything else */
static BOOLEAN
ParseRelease(
    _In_ PCSTR Release,
    _Out_writes_(3) PULONG Numbers)
{
    ULONG i, Digits;

    Numbers[0] = Numbers[1] = Numbers[2] = 0;
    for (i = 0; i < 3; ++i)
    {
        for (Digits = 0; *Release >= '0' && *Release <= '9' && Digits < 6; ++Release, ++Digits)
            Numbers[i] = Numbers[i] * 10 + (*Release - '0');
        if (Digits == 0 || (i == 0 && Digits != 4))
            return FALSE;
        if (i == 0)
        {
            if (*Release++ != '.')
                return FALSE;
        }
        else if (i == 1)
        {
            if (*Release != '-' && *Release != '.')
                break;
            ++Release;
        }
    }
    return TRUE;
}

UPGRADE_TARGET
NTAPI
CheckUpgradeTarget(
    _In_ const NTOS_IMAGE_FACTS* Kernel,
    _In_ const NTOS_IMAGE_FACTS* NtDll,
    _In_ PCSTR InstalledRelease,
    _In_ USHORT SetupMachine,
    _In_ PCSTR MediumRelease)
{
    const NTOS_IMAGE_FACTS* Images[2] = { Kernel, NtDll };
    ULONG Installed[3], Medium[3];
    BOOLEAN Ours = FALSE;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Images); ++i)
    {
        if (!Images[i]->Vendor || !*Images[i]->Vendor)
            continue;
        if (!FindSubStrI(Images[i]->Vendor, VENDOR_REACTOS))
            return UpgradeTargetForeign;
        Ours = TRUE;
    }
    if (!Ours)
        return UpgradeTargetForeign;

    for (i = 0; i < ARRAYSIZE(Images); ++i)
    {
        if (Images[i]->Machine && Images[i]->Machine != SetupMachine)
            return UpgradeTargetOtherArchitecture;
    }

    if (ParseRelease(InstalledRelease, Installed) && ParseRelease(MediumRelease, Medium))
    {
        for (i = 0; i < ARRAYSIZE(Installed); ++i)
        {
            if (Installed[i] != Medium[i])
                return (Installed[i] > Medium[i]) ? UpgradeTargetNewer : UpgradeTargetAllowed;
        }
    }

    return UpgradeTargetAllowed;
}

/* The release of an installation: the NITRO_RELEASE resource of its winver.exe, empty when there is none */
VOID
ReadInstalledRelease(
    _In_ HANDLE SystemRootDirectory,
    _Out_writes_(Size) PSTR Release,
    _In_ ULONG Size)
{
    NTSTATUS Status;
    HANDLE FileHandle, SectionHandle;
    PVOID ViewBase, Data = NULL;
    ULONG FileSize = 0, Length = 0;
    LDR_RESOURCE_INFO ResourceInfo;
    PIMAGE_RESOURCE_DATA_ENTRY DataEntry;

    *Release = ANSI_NULL;

    Status = OpenAndMapFile(SystemRootDirectory, L"System32\\winver.exe",
                            &FileHandle, &FileSize,
                            &SectionHandle, &ViewBase, FALSE);
    if (!NT_SUCCESS(Status))
        return;

    /* A page of the file that cannot be read raises an exception: the installation then names no release */
    _SEH2_TRY
    {
        if (RtlImageNtHeader(ViewBase))
        {
            ResourceInfo.Type = RESOURCE_TYPE_RCDATA;
            ResourceInfo.Name = (ULONG_PTR)L"NITRO_RELEASE";
            ResourceInfo.Language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);

            /* The image is mapped as a data file */
            Status = LdrFindResource_U((PVOID)((ULONG_PTR)ViewBase | 1), &ResourceInfo,
                                       RESOURCE_DATA_LEVEL, &DataEntry);
            if (NT_SUCCESS(Status))
                Status = LdrAccessResource((PVOID)((ULONG_PTR)ViewBase | 1), DataEntry, &Data, &Length);

            /* The resource is read only within the file */
            if (NT_SUCCESS(Status) &&
                (ULONG_PTR)Data >= (ULONG_PTR)ViewBase &&
                (ULONG_PTR)Data - (ULONG_PTR)ViewBase < FileSize)
            {
                Length = min(Length, FileSize - (ULONG)((ULONG_PTR)Data - (ULONG_PTR)ViewBase));
                Length = min(Length, Size - 1);
                RtlCopyMemory(Release, Data, Length);
                Release[Length] = ANSI_NULL;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("winver.exe cannot be read (0x%lx)\n", _SEH2_GetExceptionCode());
        *Release = ANSI_NULL;
    }
    _SEH2_END;

    UnMapAndCloseFile(FileHandle, SectionHandle, ViewBase);
}

static BOOLEAN
IsUpgradableInstallation(
    _In_ PUNICODE_STRING SystemRootPath)
{
    static const PCWSTR Files[] = { L"System32\\ntoskrnl.exe", L"System32\\ntdll.dll" };
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE SystemRootDirectory;
    NTOS_IMAGE_FACTS Facts[ARRAYSIZE(Files)];
    WCHAR Vendors[ARRAYSIZE(Files)][MAX_PATH];
    CHAR Release[32];
    UPGRADE_TARGET Verdict;
    ULONG i;

    InitializeObjectAttributes(&ObjectAttributes,
                               SystemRootPath,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&SystemRootDirectory,
                        FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return FALSE;

    for (i = 0; i < ARRAYSIZE(Files); ++i)
    {
        UNICODE_STRING Vendor;

        RtlInitEmptyUnicodeString(&Vendor, Vendors[i], sizeof(Vendors[i]));
        Facts[i].Machine = 0;
        CheckForValidPEAndVendor(SystemRootDirectory, Files[i], &Facts[i].Machine, &Vendor);
        Vendors[i][ARRAYSIZE(Vendors[i]) - 1] = UNICODE_NULL;
        Facts[i].Vendor = Vendors[i];
    }
    ReadInstalledRelease(SystemRootDirectory, Release, sizeof(Release));
    NtClose(SystemRootDirectory);

    Verdict = CheckUpgradeTarget(&Facts[0], &Facts[1], Release, SETUP_IMAGE_MACHINE, NITRO_VERSION_STR);
    if (Verdict != UpgradeTargetAllowed)
    {
        DPRINT1("The installation '%wZ' is not offered for an update (%s; kernel '%S' 0x%x, ntdll '%S' 0x%x, release '%s')\n",
                SystemRootPath,
                (Verdict == UpgradeTargetForeign) ? "another system" :
                (Verdict == UpgradeTargetOtherArchitecture) ? "another architecture" : "a later release",
                Facts[0].Vendor, Facts[0].Machine, Facts[1].Vendor, Facts[1].Machine, Release);
        return FALSE;
    }

    return TRUE;
}

#ifndef NDEBUG
static VOID
DumpNTOSInstalls(
    IN PGENERIC_LIST List)
{
    PGENERIC_LIST_ENTRY Entry;
    PNTOS_INSTALLATION NtOsInstall;
    ULONG NtOsInstallsCount = GetNumberOfListEntries(List);

    DPRINT("There %s %d installation%s detected:\n",
           NtOsInstallsCount >= 2 ? "are" : "is",
           NtOsInstallsCount,
           NtOsInstallsCount >= 2 ? "s" : "");

    for (Entry = GetFirstListEntry(List); Entry; Entry = GetNextListEntry(Entry))
    {
        NtOsInstall = (PNTOS_INSTALLATION)GetListEntryData(Entry);

        DPRINT("    On disk #%d, partition #%d: Installation \"%S\" in SystemRoot '%wZ'\n",
               NtOsInstall->DiskNumber, NtOsInstall->PartitionNumber,
               NtOsInstall->InstallationName, &NtOsInstall->SystemNtPath);
    }

    DPRINT("Done.\n");
}
#endif

static PNTOS_INSTALLATION
FindExistingNTOSInstall(
    IN PGENERIC_LIST List,
    IN PCWSTR SystemRootArcPath OPTIONAL,
    IN PUNICODE_STRING SystemRootNtPath OPTIONAL // or PCWSTR ?
    )
{
    PGENERIC_LIST_ENTRY Entry;
    PNTOS_INSTALLATION NtOsInstall;
    UNICODE_STRING SystemArcPath;

    /*
     * We search either via ARC path or NT path.
     * If both pointers are NULL then we fail straight away.
     */
    if (!SystemRootArcPath && !SystemRootNtPath)
        return NULL;

    RtlInitUnicodeString(&SystemArcPath, SystemRootArcPath);

    for (Entry = GetFirstListEntry(List); Entry; Entry = GetNextListEntry(Entry))
    {
        NtOsInstall = (PNTOS_INSTALLATION)GetListEntryData(Entry);

        /*
         * Note that if both ARC paths are equal, then the corresponding
         * NT paths must be the same. However, two ARC paths may be different
         * but resolve into the same NT path.
         */
        if ( (SystemRootArcPath &&
              RtlEqualUnicodeString(&NtOsInstall->SystemArcPath,
                                    &SystemArcPath, TRUE)) ||
             (SystemRootNtPath  &&
              RtlEqualUnicodeString(&NtOsInstall->SystemNtPath,
                                    SystemRootNtPath, TRUE)) )
        {
            /* Found it! */
            return NtOsInstall;
        }
    }

    return NULL;
}

static PNTOS_INSTALLATION
AddNTOSInstallation(
    _In_ PGENERIC_LIST List,
    _In_ PCWSTR InstallationName,
    _In_ USHORT Machine,
    _In_ PCWSTR VendorName,
    _In_ PCWSTR SystemRootArcPath,
    _In_ PUNICODE_STRING SystemRootNtPath, // or PCWSTR ?
    _In_ PCWSTR PathComponent,    // Pointer inside SystemRootNtPath buffer
    _In_ ULONG DiskNumber,
    _In_ ULONG PartitionNumber)
{
    PNTOS_INSTALLATION NtOsInstall;
    SIZE_T ArcPathLength, NtPathLength;

    /* Is there already any installation with these settings? */
    NtOsInstall = FindExistingNTOSInstall(List, SystemRootArcPath, SystemRootNtPath);
    if (NtOsInstall)
    {
        DPRINT1("An NTOS installation with name \"%S\" from vendor \"%S\" already exists on disk #%d, partition #%d, in SystemRoot '%wZ'\n",
                NtOsInstall->InstallationName, NtOsInstall->VendorName,
                NtOsInstall->DiskNumber, NtOsInstall->PartitionNumber, &NtOsInstall->SystemNtPath);
        //
        // NOTE: We may use its "IsDefault" attribute, and only keep the entries that have IsDefault == TRUE...
        // Setting IsDefault to TRUE would imply searching for the "Default" entry in the loader configuration file.
        //
        return NtOsInstall;
    }

    ArcPathLength = (wcslen(SystemRootArcPath) + 1) * sizeof(WCHAR);
    // NtPathLength  = ROUND_UP(SystemRootNtPath->Length + sizeof(UNICODE_NULL), sizeof(WCHAR));
    NtPathLength  = SystemRootNtPath->Length + sizeof(UNICODE_NULL);

    /* None was found, so add a new one */
    NtOsInstall = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                  sizeof(*NtOsInstall) +
                                  ArcPathLength + NtPathLength);
    if (!NtOsInstall)
        return NULL;

    NtOsInstall->DiskNumber = DiskNumber;
    NtOsInstall->PartitionNumber = PartitionNumber;
    NtOsInstall->Machine = Machine;

    RtlInitEmptyUnicodeString(&NtOsInstall->SystemArcPath,
                              (PWCHAR)(NtOsInstall + 1),
                              ArcPathLength);
    RtlCopyMemory(NtOsInstall->SystemArcPath.Buffer, SystemRootArcPath, ArcPathLength);
    NtOsInstall->SystemArcPath.Length = ArcPathLength - sizeof(UNICODE_NULL);

    RtlInitEmptyUnicodeString(&NtOsInstall->SystemNtPath,
                              (PWCHAR)((ULONG_PTR)(NtOsInstall + 1) + ArcPathLength),
                              NtPathLength);
    RtlCopyUnicodeString(&NtOsInstall->SystemNtPath, SystemRootNtPath);
    NtOsInstall->PathComponent = NtOsInstall->SystemNtPath.Buffer +
                                    (PathComponent - SystemRootNtPath->Buffer);

    RtlStringCchCopyW(NtOsInstall->InstallationName,
                      ARRAYSIZE(NtOsInstall->InstallationName),
                      InstallationName);

    RtlStringCchCopyW(NtOsInstall->VendorName,
                      ARRAYSIZE(NtOsInstall->VendorName),
                      VendorName);

    AppendGenericListEntry(List, NtOsInstall, FALSE);

    return NtOsInstall;
}

/*
 * Boot entries of a UEFI computer that were written without the GUID keys (an installation made before they
 * existed) name their partition only by the position in the ARC path, and the position is out of date once the
 * partition table has changed. Here Setup works out which partition such an entry names by what it can still
 * verify, before it changes anything on a disk:
 *  1. the partition at the stored position holds an installation at the path of the entry: that one;
 *  2. otherwise the one partition that holds an installation at that path (after the "partition(N)") and is not
 *     named by another entry; two candidates, or none, leave the entry unidentified (its partition is gone).
 * The answers are registered (FreeLdrAddPendingIdentity) and written as the GUID keys when the boot store is
 * written. An entry that stays unidentified is never reused for another installation.
 */
VOID
NTAPI
ResolveKeylessPaths(
    _In_ ULONG PathCount,
    _Inout_updates_(PathCount) PKEYLESS_PATH Paths,
    _In_ ULONG PartCount,
    _Inout_updates_(PartCount) PKEYLESS_PART Parts,
    _In_ PKEYLESS_HOLDS_ROUTINE Holds)
{
    LONG Candidate[MAX_KEYLESS_PATHS];
    ULONG CandidateCount[MAX_KEYLESS_PATHS];
    ULONG i, j, k;

    if (PathCount > MAX_KEYLESS_PATHS)
        PathCount = MAX_KEYLESS_PATHS;

    /* 1. The partition at the stored position holds an installation at the path of the entry */
    for (i = 0; i < PathCount; ++i)
    {
        LONG Stored = Paths[i].Stored;

        Paths[i].Found = -1;
        if (Stored < 0 || (ULONG)Stored >= PartCount)
            continue;
        if (!Parts[Stored].Usable || Parts[Stored].Claimed ||
            !Holds(Parts[Stored].Context, Paths[i].Tail))
            continue;
        Paths[i].Found = Stored;
        Parts[Stored].Claimed = TRUE;
    }

    /* 2. Not there: the one unclaimed partition that holds an installation at that path */
    for (i = 0; i < PathCount; ++i)
    {
        Candidate[i] = -1;
        CandidateCount[i] = 0;
        if (Paths[i].Found >= 0)
            continue;
        for (k = 0; k < PartCount; ++k)
        {
            if (!Parts[k].Usable || Parts[k].Claimed || !Holds(Parts[k].Context, Paths[i].Tail))
                continue;
            Candidate[i] = k;
            CandidateCount[i]++;
        }
    }
    for (i = 0; i < PathCount; ++i)
    {
        BOOLEAN Shared = FALSE;

        if (Candidate[i] < 0 || CandidateCount[i] != 1)
            continue;
        /* Two entries that would take the same partition: neither is identified */
        for (j = 0; j < PathCount; ++j)
        {
            if (j != i && Candidate[j] == Candidate[i] && CandidateCount[j] == 1)
                Shared = TRUE;
        }
        if (!Shared)
            Paths[i].Found = Candidate[i];
    }
}

typedef struct _KEYLESS_ENTRIES_DATA
{
    PPARTLIST PartList;
    PVOID BootStoreHandle;
    ULONG PartCount;
    PKEYLESS_PART Parts;
    PPARTENTRY *PartEntries;
    ULONG PathCount;
    WCHAR ArcPath[MAX_KEYLESS_PATHS][MAX_PATH];
} KEYLESS_ENTRIES_DATA, *PKEYLESS_ENTRIES_DATA;

static LONG
PartitionIndex(
    _In_ PKEYLESS_ENTRIES_DATA Data,
    _In_ PPARTENTRY PartEntry)
{
    ULONG i;

    for (i = 0; i < Data->PartCount; ++i)
    {
        if (Data->PartEntries[i] == PartEntry)
            return i;
    }
    return -1;
}

static BOOLEAN
SamePath(
    _In_ PCWSTR Path1,
    _In_ PCWSTR Path2)
{
    SIZE_T Length1 = wcslen(Path1), Length2 = wcslen(Path2);

    if (Length1 >= 2 && Path1[0] == L'"' && Path1[Length1 - 1] == L'"')
        Path1++, Length1 -= 2;
    if (Length2 >= 2 && Path2[0] == L'"' && Path2[Length2 - 1] == L'"')
        Path2++, Length2 -= 2;
    return (Length1 == Length2) && (_wcsnicmp(Path1, Path2, Length1) == 0);
}

/* A partition that can hold an installation Setup identifies: GPT, partitioned, a volume that was there before */
static BOOLEAN
IsCandidatePartition(
    _In_ PPARTENTRY PartEntry)
{
    return PartEntry->IsPartitioned &&
           PartEntry->DiskEntry->DiskStyle == PARTITION_STYLE_GPT &&
           PartEntry->Volume && !PartEntry->Volume->New &&
           PartEntry->Volume->FormatState == Formatted;
}

// PKEYLESS_HOLDS_ROUTINE
static BOOLEAN
NTAPI
HoldsInstallation(
    _In_ PVOID Context,
    _In_ PCWSTR PathTail)
{
    PPARTENTRY PartEntry = (PPARTENTRY)Context;
    WCHAR Path[MAX_PATH];
    UNICODE_STRING SystemRootPath;
    USHORT Machine;
    UNICODE_STRING VendorName;
    WCHAR VendorNameBuffer[MAX_PATH];

    if (FAILED(RtlStringCchPrintfW(Path, ARRAYSIZE(Path), L"%s%s", PartEntry->DeviceName, PathTail)))
        return FALSE;
    RtlInitUnicodeString(&SystemRootPath, Path);
    RtlInitEmptyUnicodeString(&VendorName, VendorNameBuffer, sizeof(VendorNameBuffer));
    return IsValidNTOSInstallation(&SystemRootPath, &Machine, &VendorName);
}

// PENUM_BOOT_ENTRIES_ROUTINE
static NTSTATUS
NTAPI
CollectKeylessEntries(
    IN BOOT_STORE_TYPE Type,
    IN PBOOT_STORE_ENTRY BootEntry,
    IN PVOID Parameter OPTIONAL)
{
    PKEYLESS_ENTRIES_DATA Data = (PKEYLESS_ENTRIES_DATA)Parameter;
    PNTOS_OPTIONS Options = (PNTOS_OPTIONS)&BootEntry->OsOptions;
    PCWSTR EntryGuid;
    ULONG i;

    if (Type != FreeLdr || !BootEntry->BootEntryKey ||
        BootEntry->OsOptionsLength < sizeof(NTOS_OPTIONS) ||
        RtlCompareMemory(&BootEntry->OsOptions, NTOS_OPTIONS_SIGNATURE,
                         RTL_FIELD_SIZE(NTOS_OPTIONS, Signature)) != RTL_FIELD_SIZE(NTOS_OPTIONS, Signature) ||
        !Options->OsLoadPath || !*Options->OsLoadPath)
    {
        return STATUS_SUCCESS;
    }

    EntryGuid = FreeLdrGetEntryPartitionGuid(Data->BootStoreHandle, (PCWSTR)BootEntry->BootEntryKey);
    if (EntryGuid)
    {
        /* Named already: the partition is taken */
        UNICODE_STRING GuidString;
        GUID PartitionGuid;
        LONG Index = -1;

        RtlInitUnicodeString(&GuidString, EntryGuid);
        if (NT_SUCCESS(RtlGUIDFromString(&GuidString, &PartitionGuid)))
            Index = PartitionIndex(Data, FindPartitionByGptId(Data->PartList, &PartitionGuid));
        if (Index >= 0)
            Data->Parts[Index].Claimed = TRUE;
        return STATUS_SUCCESS;
    }

    /* Only paths that name a partition can be identified */
    if (!FindSubStrI(Options->OsLoadPath, L"partition("))
        return STATUS_SUCCESS;
    for (i = 0; i < Data->PathCount; ++i)
    {
        if (SamePath(Data->ArcPath[i], Options->OsLoadPath))
            return STATUS_SUCCESS;
    }
    if (Data->PathCount < MAX_KEYLESS_PATHS &&
        SUCCEEDED(RtlStringCchCopyW(Data->ArcPath[Data->PathCount], MAX_PATH, Options->OsLoadPath)))
    {
        Data->PathCount++;
    }
    return STATUS_SUCCESS;
}

static VOID
IdentifyKeylessEntries(
    _In_ PPARTLIST PartList,
    _In_ PVOID BootStoreHandle)
{
    PKEYLESS_ENTRIES_DATA Data;
    PPARTENTRY PartEntry;
    KEYLESS_PATH Paths[MAX_KEYLESS_PATHS];
    ULONG i;

    Data = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, sizeof(*Data));
    if (!Data)
        return;
    Data->PartList = PartList;
    Data->BootStoreHandle = BootStoreHandle;

    for (PartEntry = GetNextPartition(PartList, NULL); PartEntry; PartEntry = GetNextPartition(PartList, PartEntry))
        Data->PartCount++;
    Data->Parts = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                  Data->PartCount * (sizeof(KEYLESS_PART) + sizeof(PPARTENTRY)));
    if (!Data->Parts)
        goto Quit;
    Data->PartEntries = (PPARTENTRY*)(Data->Parts + Data->PartCount);
    for (i = 0, PartEntry = GetNextPartition(PartList, NULL); PartEntry;
         PartEntry = GetNextPartition(PartList, PartEntry), ++i)
    {
        Data->PartEntries[i] = PartEntry;
        Data->Parts[i].Usable = IsCandidatePartition(PartEntry);
        Data->Parts[i].Context = PartEntry;
    }

    EnumerateBootStoreEntries(BootStoreHandle, CollectKeylessEntries, Data);

    for (i = 0; i < Data->PathCount; ++i)
    {
        WCHAR NtBuffer[MAX_PATH];
        UNICODE_STRING NtPath;
        ULONG DiskNumber, PartitionNumber;
        PCWSTR PathComponent;

        Paths[i].Tail = wcschr(Data->ArcPath[i], OBJ_NAME_PATH_SEPARATOR);
        Paths[i].Stored = -1;
        Paths[i].Found = -1;
        RtlInitEmptyUnicodeString(&NtPath, NtBuffer, sizeof(NtBuffer));
        if (ArcPathToNtPath(&NtPath, Data->ArcPath[i], PartList) &&
            NtPathToDiskPartComponents(NtPath.Buffer, &DiskNumber, &PartitionNumber, &PathComponent))
        {
            PartEntry = SelectPartition(PartList, DiskNumber, PartitionNumber);
            if (PartEntry)
                Paths[i].Stored = PartitionIndex(Data, PartEntry);
        }
        if (!Paths[i].Tail)
            Paths[i].Tail = L"";    /* no installation holds an empty path */
    }
    ResolveKeylessPaths(Data->PathCount, Paths, Data->PartCount, Data->Parts, HoldsInstallation);

    for (i = 0; i < Data->PathCount; ++i)
    {
        if (Paths[i].Found < 0)
        {
            DPRINT1("The boot entries of '%S' name no partition by GUID and none could be identified\n",
                    Data->ArcPath[i]);
            continue;
        }
        PartEntry = Data->PartEntries[Paths[i].Found];
        DPRINT1("The boot entries of '%S' belong to %S\n", Data->ArcPath[i], PartEntry->DeviceName);
        FreeLdrAddPendingIdentity(Data->ArcPath[i], &PartEntry->GptId, &PartEntry->DiskEntry->GptDiskId,
                                  PartEntry->StartSector.QuadPart,
                                  PartEntry->StartSector.QuadPart + PartEntry->SectorCount.QuadPart - 1);
    }

Quit:
    if (Data->Parts)
        RtlFreeHeap(ProcessHeap, 0, Data->Parts);
    RtlFreeHeap(ProcessHeap, 0, Data);
}

static VOID
FindNTOSInstallations(
    _Inout_ PGENERIC_LIST List,
    _In_ PPARTLIST PartList,
    _In_ PVOLENTRY Volume)
{
    NTSTATUS Status;
    HANDLE VolumeRootDirHandle;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    UNICODE_STRING VolumeRootPath;
    BOOT_STORE_TYPE Type;
    PVOID BootStoreHandle;
    ENUM_INSTALLS_DATA Data;
    ULONG Version;
    WCHAR PathBuffer[RTL_NUMBER_OF_FIELD(VOLINFO, DeviceName) + 1];

    /* Set VolumeRootPath */
    RtlStringCchPrintfW(PathBuffer, _countof(PathBuffer),
                        L"%s\\", Volume->Info.DeviceName);
    RtlInitUnicodeString(&VolumeRootPath, PathBuffer);
    DPRINT("FindNTOSInstallations(%wZ)\n", &VolumeRootPath);

    /* Open the volume */
    InitializeObjectAttributes(&ObjectAttributes,
                               &VolumeRootPath,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtOpenFile(&VolumeRootDirHandle,
                        FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open volume '%wZ', Status 0x%08lx\n", &VolumeRootPath, Status);
        return;
    }

    Data.List = List;
    Data.PartList = PartList;
    Data.Volume = Volume;

    /* Try to see whether we recognize some NT boot loaders */
    for (Type = FreeLdr; Type < BldrTypeMax; ++Type)
    {
        Status = FindBootStore(VolumeRootDirHandle, Type, &Version);
        if (!NT_SUCCESS(Status))
        {
            /* The loader does not exist, continue with another one */
            DPRINT("Loader type '%d' does not exist, or an error happened (Status 0x%08lx), continue with another one...\n",
                   Type, Status);
            continue;
        }

        /* The loader exists, try to enumerate its boot entries */
        DPRINT("Analyze the OS installations for loader type '%d' in Volume %wZ (Disk #%d, Partition #%d)\n",
               Type, &VolumeRootPath,
               Volume->PartEntry->DiskEntry->DiskNumber,
               Volume->PartEntry->PartitionNumber);

        Status = OpenBootStoreByHandle(&BootStoreHandle, VolumeRootDirHandle, Type,
                                       BS_OpenExisting, BS_ReadAccess);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Could not open the NTOS boot store of type '%d' (Status 0x%08lx), continue with another one...\n",
                    Type, Status);
            continue;
        }
        Data.BootStoreHandle = BootStoreHandle;
        /* A first pass over the store: does an entry of it name the installation on its own partition by position? */
        NamedTailsInit(&Data.HomeNamed);
        if (Volume->PartEntry && Volume->PartEntry->DiskEntry->DiskStyle == PARTITION_STYLE_MBR)
            EnumerateBootStoreEntries(BootStoreHandle, NamesHomeByPositionEntry, &Data);
        EnumerateBootStoreEntries(BootStoreHandle, EnumerateInstallations, &Data);
        Data.BootStoreHandle = NULL;

        /* UEFI: entries of installations made before the GUID keys existed (see IdentifyKeylessEntries) */
        if (Type == FreeLdr && Volume->PartEntry &&
            Volume->PartEntry->DiskEntry->DiskStyle == PARTITION_STYLE_GPT)
        {
            IdentifyKeylessEntries(PartList, BootStoreHandle);
        }
        CloseBootStore(BootStoreHandle);
    }

    /* Close the volume */
    NtClose(VolumeRootDirHandle);
}

/**
 * @brief
 * Create a list of available NT OS installations on the computer,
 * by searching for recognized ones on each recognized storage volume.
 **/
// EnumerateNTOSInstallations
PGENERIC_LIST
NTAPI
CreateNTOSInstallationsList(
    _In_ PPARTLIST PartList)
{
    PGENERIC_LIST List;
    PLIST_ENTRY Entry;
    PVOLENTRY Volume;
    BOOLEAN CheckVolume;

    List = CreateGenericList();
    if (!List)
        return NULL;

    /* What an earlier search found about boot entries without GUID keys is out of date now */
    FreeLdrForgetPendingIdentities();

    /* Loop each available volume */
    for (Entry = PartList->VolumesList.Flink;
         Entry != &PartList->VolumesList;
         Entry = Entry->Flink)
    {
        Volume = CONTAINING_RECORD(Entry, VOLENTRY, ListEntry);
        /* Valid OS installations can be found only on basic volumes */
        if (!Volume->PartEntry) // TODO: In the future: (!Volume->IsSimpleVolume)
            continue;

        CheckVolume = (!Volume->New && (Volume->FormatState == Formatted));

#ifndef NDEBUG
        {
        PPARTENTRY PartEntry = Volume->PartEntry;
        ASSERT(PartEntry->Volume == Volume);
        DPRINT("Volume %S (%c%c) on Disk #%d, Partition #%d (%s), "
               "index %d - Type 0x%02x, IsVolNew = %s, FormatState = %lu -- Should I check it? %s\n",
               Volume->Info.DeviceName,
               !Volume->Info.DriveLetter ? '-' : (CHAR)Volume->Info.DriveLetter,
               !Volume->Info.DriveLetter ? '-' : ':',
               PartEntry->DiskEntry->DiskNumber,
               PartEntry->PartitionNumber,
               PartEntry->LogicalPartition ? "Logical" : "Primary",
               PartEntry->PartitionIndex,
               PartEntry->PartitionType,
               Volume->New ? "Yes" : "No",
               Volume->FormatState,
               CheckVolume ? "YES!" : "NO!");
        }
#endif

        if (CheckVolume)
            FindNTOSInstallations(List, PartList, Volume);
    }

#ifndef NDEBUG
    /**** Debugging: List all the collected installations ****/
    DumpNTOSInstalls(List);
#endif

    return List;
}

/* EOF */
