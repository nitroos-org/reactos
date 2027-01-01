/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NT 5.x family (MS Windows <= 2003, and ReactOS)
 *              operating systems detection code.
 * COPYRIGHT:   Copyright 2017-2024 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
 */

#pragma once

/* Language-independent Vendor strings */
#define VENDOR_REACTOS      L"ReactOS"
#define VENDOR_MICROSOFT    L"Microsoft"

typedef struct _NTOS_INSTALLATION
{
    LIST_ENTRY ListEntry;
// BOOLEAN IsDefault;   // TRUE / FALSE whether this installation is marked as "default" in its corresponding loader configuration file.
    USHORT Machine;                 // Target architecture of the NTOS installation
    UNICODE_STRING SystemArcPath;   // Normalized ARC path ("ArcSystemRoot")
    UNICODE_STRING SystemNtPath;    // Corresponding NT path ("NtSystemRoot")
    PCWSTR PathComponent;           // Pointer inside SystemNtPath.Buffer
    ULONG DiskNumber;
    ULONG PartitionNumber;
    PVOLENTRY Volume; // PVOLINFO
    PVOLENTRY StoreVolume;          // The volume whose boot store (freeldr.ini) holds the entry this was found by
    WCHAR InstallationName[MAX_PATH];
    WCHAR VendorName[MAX_PATH];
    // CHAR Data[ANYSIZE_ARRAY];
} NTOS_INSTALLATION, *PNTOS_INSTALLATION;

/*
 * Boot entries written without GUID keys name their partition by its position only. ResolveKeylessPaths
 * decides which partition each distinct path of such entries belongs to (see osdetect.c); the answer is
 * Found: an index into Parts, or -1 when it could not be told. Holds(Context, Tail) tells whether the
 * partition holds an installation at the path Tail (starting with a backslash).
 */
#define MAX_KEYLESS_PATHS   8

typedef struct _KEYLESS_PART
{
    BOOLEAN Usable;     // could hold an installation (a GPT partition with a volume that was there before)
    BOOLEAN Claimed;    // an entry with GUID keys names it already
    PVOID Context;
} KEYLESS_PART, *PKEYLESS_PART;

typedef struct _KEYLESS_PATH
{
    PCWSTR Tail;        // the path after "partition(N)"
    LONG Stored;        // the partition at the stored position (index into Parts), or -1
    LONG Found;         // out
} KEYLESS_PATH, *PKEYLESS_PATH;

typedef BOOLEAN (NTAPI *PKEYLESS_HOLDS_ROUTINE)(_In_ PVOID Context, _In_ PCWSTR Tail);

VOID
NTAPI
ResolveKeylessPaths(
    _In_ ULONG PathCount,
    _Inout_updates_(PathCount) PKEYLESS_PATH Paths,
    _In_ ULONG PartCount,
    _Inout_updates_(PartCount) PKEYLESS_PART Parts,
    _In_ PKEYLESS_HOLDS_ROUTINE Holds);

/*
 * A boot entry of an MBR disk that carries no identity of its partition (an installation made before there were
 * any) names it by its position only: multi(0)disk(0)rdisk(N)partition(M)\path. The position is the one of the
 * time of the installation; after the disk was moved (another disk 0 in front of it) it names another disk.
 * The partition number M is the number of the partition on its own disk, which a move does not change: an entry
 * whose M is the number of the partition that holds the boot store (freeldr.ini) lists the installation on
 * that same partition, the boot store being written to the system partition of the installation.
 *
 * ArcPathPartitionNumber: the M of "partition(M)" in an ARC path, or 0 when the path has none.
 * EntryNamesHomePartition: the path names the partition number HomePartitionNumber and has a path after it
 * (the Tail, starting with a backslash, returned in *Tail).
 */
/* The path after the ARC name of the entry (starting with a backslash), or NULL when there is none */
PCWSTR
NTAPI
ArcPathTail(
    _In_ PCWSTR ArcPath);

/*
 * The same, normalized for comparing: one pair of enclosing quotes of the ARC path taken off (a quoted SystemPath
 * is tolerated by the boot store code) and trailing backslashes removed. Returns FALSE when no path is left.
 */
BOOLEAN
NTAPI
ArcPathNormalizedTail(
    _In_ PCWSTR ArcPath,
    _Out_writes_(cchTail) PWSTR Tail,
    _In_ SIZE_T cchTail);

/*
 * The paths (normalized tails) that the entries of one boot store name by position on the store's own partition.
 * More distinct paths than the set holds: the set overflows and from then on answers "named" for every path (the
 * safe direction: an entry may then be left out of the list, but is never given to the wrong installation).
 */
#define MAX_NAMED_TAILS 8

typedef struct _NAMED_TAILS
{
    ULONG Count;
    BOOLEAN Overflow;
    WCHAR Tails[MAX_NAMED_TAILS][MAX_PATH];
} NAMED_TAILS, *PNAMED_TAILS;

VOID
NTAPI
NamedTailsInit(
    _Out_ PNAMED_TAILS Set);

VOID
NTAPI
NamedTailsAdd(
    _Inout_ PNAMED_TAILS Set,
    _In_ PCWSTR Tail);

BOOLEAN
NTAPI
NamedTailsContains(
    _In_ PNAMED_TAILS Set,
    _In_ PCWSTR Tail);

ULONG
NTAPI
ArcPathPartitionNumber(
    _In_ PCWSTR ArcPath);

BOOLEAN
NTAPI
EntryNamesHomePartition(
    _In_ PCWSTR ArcPath,
    _In_ ULONG HomePartitionNumber,
    _Out_ PCWSTR* Tail);

/*
 * Which installation a boot entry of an MBR disk without identity names, from five facts the caller has found:
 *  PositionHolds   the position the path says (rdisk/partition) holds an installation at the path
 *  PositionIsHome  ... and that is the partition that holds the boot store the entry is in
 *  PositionClaimed ... and that is another partition whose OWN boot store lists the installation on it
 *  HomeHolds       the partition that holds the boot store has an installation at the path and its number is the
 *                  partition number of the entry (EntryNamesHomePartition)
 *  HomeNamedByPosition  another entry of the SAME boot store with the SAME path (after the ARC name) already names
 *                  the installation on the home partition by its position (then this entry is not the home
 *                  installation's, whatever its position's store says); an entry with another path is not
 *                  affected: a disk with two installations (\ReactOS, \Nitro) keeps both after one is updated
 * The position wins (the default second-disk installation has its entry in the boot store of disk 0 and says
 * rdisk(1)); the home partition is taken only where the position names nothing, or names an installation that
 * another store already claims for itself (two disks installed one after the other have the same path), and
 * the store does not already name its home installation by position.
 */
typedef enum _ENTRY_OWNER
{
    EntryOwnerNone = 0,
    EntryOwnerPosition,
    EntryOwnerHome
} ENTRY_OWNER;

ENTRY_OWNER
NTAPI
ChooseEntryOwner(
    _In_ BOOLEAN PositionHolds,
    _In_ BOOLEAN PositionIsHome,
    _In_ BOOLEAN PositionClaimed,
    _In_ BOOLEAN HomeHolds,
    _In_ BOOLEAN HomeNamedByPosition);

/*
 * The system partition of an update or repair of the installation Installation (installed on InstallPartition): the
 * partition whose boot store listed it (the system partition the machine boots through: disk 0's for the default
 * second-disk installation, its own for an installation with its own store), when that is a formatted partition;
 * otherwise the installation's own partition. No partition is created.
 */
PPARTENTRY
NTAPI
GetUpdateSystemPartition(
    _In_opt_ PNTOS_INSTALLATION Installation,
    _In_ PPARTENTRY InstallPartition);

/*
 * Whether the directory SystemRootPath (an NT path) holds an NT installation: its system directories with a
 * kernel or an ntdll.dll that names its company. Our own kernel is enough when ntdll.dll cannot be read.
 */
BOOLEAN
IsValidNTOSInstallation(
    IN PUNICODE_STRING SystemRootPath,
    OUT PUSHORT Machine,
    OUT PUNICODE_STRING VendorName OPTIONAL);

/*
 * Whether an installation that a boot store lists may be updated or repaired by this Setup. It is ours when the
 * kernel and ntdll.dll name ReactOS as their company (one of them may be unreadable, none may name another one),
 * is of the processor architecture of this Setup, and is not of a later release than this medium. The release of
 * an installation is the NITRO_RELEASE resource of its winver.exe; an installation without one, and a development
 * build on either side, are not ordered and pass.
 */
typedef struct _NTOS_IMAGE_FACTS
{
    USHORT Machine;     /* 0: not readable as an image */
    PCWSTR Vendor;      /* the company name of the version resource, NULL or empty: none */
} NTOS_IMAGE_FACTS, *PNTOS_IMAGE_FACTS;

typedef enum _UPGRADE_TARGET
{
    UpgradeTargetAllowed = 0,
    UpgradeTargetForeign,
    UpgradeTargetOtherArchitecture,
    UpgradeTargetNewer
} UPGRADE_TARGET;

UPGRADE_TARGET
NTAPI
CheckUpgradeTarget(
    _In_ const NTOS_IMAGE_FACTS* Kernel,
    _In_ const NTOS_IMAGE_FACTS* NtDll,
    _In_ PCSTR InstalledRelease,
    _In_ USHORT SetupMachine,
    _In_ PCSTR MediumRelease);

/* The release of an installation: the NITRO_RELEASE resource of its winver.exe, empty when there is none */
VOID
ReadInstalledRelease(
    _In_ HANDLE SystemRootDirectory,
    _Out_writes_(Size) PSTR Release,
    _In_ ULONG Size);

// EnumerateNTOSInstallations
PGENERIC_LIST
NTAPI
CreateNTOSInstallationsList(
    _In_ PPARTLIST PartList);

PCWSTR
NTAPI
FindSubStrI(
    _In_ PCWSTR str,
    _In_ PCWSTR strSearch);

/* EOF */
