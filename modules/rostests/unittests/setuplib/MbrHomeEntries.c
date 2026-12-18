/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the boot entries of an MBR disk that name their partition by number only:
 *              ArcPathPartitionNumber and EntryNamesHomePartition
 */

#include "precomp.h"

#include <utils/osdetect.h>

/*
 * An installation made on disk 0, partition 1 has the entry multi(0)disk(0)rdisk(0)partition(1)\ReactOS in the
 * freeldr.ini of its partition. When that disk is used as disk 1 behind another disk, the entry still says rdisk(0)
 * but its partition number is still the number of the partition that holds the freeldr.ini: such an entry names the
 * installation on its own partition whatever rdisk(N) says.
 */

static void
TestNumber(PCWSTR Path, ULONG Expected)
{
    ULONG Number = ArcPathPartitionNumber(Path);

    ok(Number == Expected, "ArcPathPartitionNumber('%S') = %lu, expected %lu\n", Path, Number, Expected);
}

static void
TestHome(PCWSTR Path, ULONG Home, BOOLEAN Expected, PCWSTR ExpectedTail)
{
    PCWSTR Tail = (PCWSTR)(ULONG_PTR)1;
    BOOLEAN Result = EntryNamesHomePartition(Path, Home, &Tail);

    ok(Result == Expected, "EntryNamesHomePartition('%S', %lu) = %d, expected %d\n", Path, Home, Result, Expected);
    if (Expected && Result)
        ok(Tail && !_wcsicmp(Tail, ExpectedTail), "tail of '%S' is '%S', expected '%S'\n", Path, Tail ? Tail : L"(null)",
           ExpectedTail);
    else
        ok(Tail == NULL, "no tail expected for '%S', got %p\n", Path, Tail);
}

static void
TestOwner5(BOOLEAN Holds, BOOLEAN IsHome, BOOLEAN Claimed, BOOLEAN Home, BOOLEAN HomeNamed, ENTRY_OWNER Expected,
           const char *Case)
{
    ENTRY_OWNER Owner = ChooseEntryOwner(Holds, IsHome, Claimed, Home, HomeNamed);

    ok(Owner == Expected, "%s: owner %d, expected %d\n", Case, Owner, Expected);
}

/*
 * RV2-ARC-3: the system partition of an update. A store on a formatted primary partition with a file system that takes
 * a boot sector is the system partition; one on a logical partition or another file system is not (NULL: the caller falls
 * back to the choice of a new installation); an installation that no store listed uses its own partition.
 */
static void
TestUpdateSystemPartition(void)
{
    static NTOS_INSTALLATION Install;
    static VOLENTRY Store;
    static PARTENTRY StorePart, InstallPart;

    RtlZeroMemory(&Install, sizeof(Install));
    RtlZeroMemory(&Store, sizeof(Store));
    RtlZeroMemory(&StorePart, sizeof(StorePart));
    RtlZeroMemory(&InstallPart, sizeof(InstallPart));
    Store.PartEntry = &StorePart;
    Store.FormatState = Formatted;
    wcscpy(Store.Info.FileSystem, L"NTFS");

    ok(GetUpdateSystemPartition(&Install, &InstallPart) == &InstallPart, "no store recorded: the installation's own partition\n");
    ok(GetUpdateSystemPartition(NULL, &InstallPart) == &InstallPart, "no installation: the install partition\n");

    Install.StoreVolume = &Store;
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == &StorePart, "formatted primary NTFS store: the store's partition\n");
    wcscpy(Store.Info.FileSystem, L"FAT32");
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == &StorePart, "FAT32 store\n");
    wcscpy(Store.Info.FileSystem, L"BTRFS");
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == &StorePart, "BTRFS store\n");
    wcscpy(Store.Info.FileSystem, L"EXT2");
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == NULL, "a file system that takes no boot sector: NULL\n");
    wcscpy(Store.Info.FileSystem, L"NTFS");
    StorePart.LogicalPartition = TRUE;
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == NULL, "logical partition: NULL\n");
    StorePart.LogicalPartition = FALSE;
    Store.New = TRUE;
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == NULL, "new partition: NULL\n");
    Store.New = FALSE;
    Store.FormatState = Unformatted;
    ok(GetUpdateSystemPartition(&Install, &InstallPart) == NULL, "unformatted partition: NULL\n");
}

/* the store does not name its home installation by position yet (the first four facts of the original table) */
static void
TestOwner(BOOLEAN Holds, BOOLEAN IsHome, BOOLEAN Claimed, BOOLEAN Home, ENTRY_OWNER Expected, const char *Case)
{
    TestOwner5(Holds, IsHome, Claimed, Home, FALSE, Expected, Case);
}

START_TEST(MbrHomeEntries)
{
    TestUpdateSystemPartition();

    /*
     * RV2-ARC-1. L1: the store of disk 0 lists A (home, by position), B and C; C also has a store of its own, so the
     * position of C's entry is "claimed". The store already names its home installation A by position, so C's entry
     * is not A's: it is C's by position. L2: the same for B with a stale self-entry on disk 1.
     */
    TestOwner5(TRUE, FALSE, TRUE, TRUE, TRUE, EntryOwnerPosition, "L1: C listed by the store of A, C has its own store");
    TestOwner5(TRUE, FALSE, TRUE, TRUE, TRUE, EntryOwnerPosition, "L2: B listed by disk 0's store, stale store on disk 1");
    /* scenario C of the first job: the store of Y has only the stale self-entry (position = X, claimed): home */
    TestOwner5(TRUE, FALSE, TRUE, TRUE, FALSE, EntryOwnerHome, "stale self-entry of a moved disk, nothing else in its store");
    /* the position names nothing and the store already names home by another entry: nothing */
    TestOwner5(FALSE, FALSE, FALSE, TRUE, TRUE, EntryOwnerNone, "entry that names nothing, home named already");
    TestOwner5(FALSE, FALSE, FALSE, TRUE, FALSE, EntryOwnerHome, "entry that names nothing, home not named yet");
    TestOwner5(TRUE, TRUE, FALSE, TRUE, TRUE, EntryOwnerPosition, "the entry that names home by position");

    /*
     * Which installation an entry names: the position wins unless it names nothing or an installation that another
     * store claims for itself. RV-ARC-1: the default second-disk installation has its entry rdisk(1)partition(1) in the
     * store of disk 0 (which also has partition number 1): it must stay on disk 1, not become disk 0's installation.
     */
    TestOwner(TRUE, FALSE, FALSE, TRUE, EntryOwnerPosition, "default second-disk entry in the store of disk 0");
    TestOwner(TRUE, FALSE, FALSE, FALSE, EntryOwnerPosition, "position holds, home does not");
    TestOwner(TRUE, TRUE, FALSE, TRUE, EntryOwnerPosition, "entry right where it says, in its own store");
    TestOwner(TRUE, TRUE, TRUE, TRUE, EntryOwnerPosition, "the position is the home partition itself");
    TestOwner(TRUE, FALSE, TRUE, TRUE, EntryOwnerHome, "two disks installed in turn: position taken by another store");
    TestOwner(TRUE, FALSE, TRUE, FALSE, EntryOwnerNone, "position claimed elsewhere, nothing at home");
    TestOwner(FALSE, FALSE, FALSE, TRUE, EntryOwnerHome, "disk moved behind another one");
    TestOwner(FALSE, FALSE, FALSE, FALSE, EntryOwnerNone, "nothing anywhere");

    /* RV-ARC-3: a "partition(" inside the path after the ARC name does not move the number */
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(1)\\partition(2)\\ReactOS", 1);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\partition(2)\\ReactOS", 1, TRUE, L"\\partition(2)\\ReactOS");
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\partition(2)\\ReactOS", 2, FALSE, NULL);

    /*
     * RV3-ARC-1: the path after the ARC name tells two installations of one partition apart (\ReactOS, \Nitro): the
     * entries of a moved disk with two installations keep their own tails, and an entry that names one of them by
     * position does not take the other's entry away.
     */
    {
        PCWSTR Tail;

        Tail = ArcPathTail(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS");
        ok(Tail && !_wcsicmp(Tail, L"\\ReactOS"), "tail of the first entry: %S\n", Tail ? Tail : L"(null)");
        Tail = ArcPathTail(L"multi(0)disk(0)rdisk(1)partition(1)\\Nitro");
        ok(Tail && !_wcsicmp(Tail, L"\\Nitro"), "tail of the entry added by an update: %S\n", Tail ? Tail : L"(null)");
        Tail = ArcPathTail(L"multi(0)disk(0)rdisk(0)partition(1)\\partition(2)\\ReactOS");
        ok(Tail && !_wcsicmp(Tail, L"\\partition(2)\\ReactOS"), "tail with partition( inside: %S\n", Tail ? Tail : L"(null)");
        ok(ArcPathTail(L"multi(0)disk(0)rdisk(0)partition(1)") == NULL, "no path: NULL\n");
        ok(ArcPathTail(L"multi(0)disk(0)rdisk(0)partition(1)\\") == NULL, "only a backslash: NULL\n");
        ok(ArcPathTail(L"multi(0)disk(0)rdisk(0)\\ReactOS") == NULL, "no partition: NULL\n");
    }

    /* normalized tails: trailing backslashes and one pair of enclosing quotes do not count; the case is the set's */
    {
        WCHAR T[MAX_PATH];
        NAMED_TAILS Set;
        WCHAR Name[16];
        ULONG i;

        ok(ArcPathNormalizedTail(L"multi(0)disk(0)rdisk(2)partition(1)\\ReactOS\\", T, ARRAYSIZE(T)) &&
           !wcscmp(T, L"\\ReactOS"), "trailing backslash: %S\n", T);
        ok(ArcPathNormalizedTail(L"multi(0)disk(0)rdisk(2)partition(1)\\ReactOS\\\\", T, ARRAYSIZE(T)) &&
           !wcscmp(T, L"\\ReactOS"), "two trailing backslashes: %S\n", T);
        ok(ArcPathNormalizedTail(L"\"multi(0)disk(0)rdisk(2)partition(1)\\ReactOS\"", T, ARRAYSIZE(T)) &&
           !wcscmp(T, L"\\ReactOS"), "enclosing quotes: %S\n", T);
        ok(ArcPathNormalizedTail(L"\"multi(0)disk(0)rdisk(2)partition(1)\\ReactOS\\\"", T, ARRAYSIZE(T)) &&
           !wcscmp(T, L"\\ReactOS"), "quotes and backslash: %S\n", T);
        ok(ArcPathNormalizedTail(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS", T, ARRAYSIZE(T)) &&
           !wcscmp(T, L"\\ReactOS"), "plain: %S\n", T);
        ok(!ArcPathNormalizedTail(L"multi(0)disk(0)rdisk(0)partition(1)\\\\", T, ARRAYSIZE(T)),
           "only backslashes: no path\n");
        ok(!ArcPathNormalizedTail(L"multi(0)disk(0)rdisk(0)partition(1)", T, ARRAYSIZE(T)), "no path\n");

        NamedTailsInit(&Set);
        ok(!NamedTailsContains(&Set, L"\\ReactOS"), "empty set names nothing\n");
        NamedTailsAdd(&Set, L"\\ReactOS");
        NamedTailsAdd(&Set, L"\\REACTOS");
        ok(Set.Count == 1, "same path in another case is one path: %lu\n", Set.Count);
        ok(NamedTailsContains(&Set, L"\\reactos"), "found in another case\n");
        ok(!NamedTailsContains(&Set, L"\\Nitro"), "another path is not in the set\n");

        /* the 8th distinct path still fits, the 9th overflows: every path counts as named from then on */
        NamedTailsInit(&Set);
        for (i = 0; i < MAX_NAMED_TAILS; ++i)
        {
            Name[0] = L'\\'; Name[1] = L'P'; Name[2] = (WCHAR)(L'0' + i); Name[3] = UNICODE_NULL;
            NamedTailsAdd(&Set, Name);
        }
        ok(Set.Count == MAX_NAMED_TAILS && !Set.Overflow, "eight paths fit\n");
        ok(!NamedTailsContains(&Set, L"\\P9"), "eight paths: a ninth is not named\n");
        NamedTailsAdd(&Set, L"\\P8");
        ok(Set.Overflow, "the 9th distinct path overflows\n");
        ok(NamedTailsContains(&Set, L"\\P8"), "9th path is named\n");
        ok(NamedTailsContains(&Set, L"\\Other"), "after overflow any path is named\n");
        ok(NamedTailsContains(&Set, L"\\P0"), "after overflow a recorded path is named\n");
    }

    /* the partition number of a path */
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS", 1);
    TestNumber(L"multi(0)disk(0)rdisk(1)partition(1)\\ReactOS", 1);
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(2)\\Windows", 2);
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(10)\\ReactOS", 10);
    TestNumber(L"MULTI(0)DISK(0)RDISK(0)PARTITION(3)\\ReactOS", 3);
    TestNumber(L"multi(0)disk(0)rdisk(0)partition()\\ReactOS", 0);
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(x)\\ReactOS", 0);
    TestNumber(L"multi(0)disk(0)rdisk(0)partition(2", 0);
    TestNumber(L"multi(0)disk(0)rdisk(0)\\ReactOS", 0);
    TestNumber(L"\\Device\\Harddisk0\\Partition1\\ReactOS", 0);
    TestNumber(L"", 0);

    /* an entry names the partition that holds its boot store, with a path after it */
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS", 1, TRUE, L"\\ReactOS");
    TestHome(L"multi(0)disk(0)rdisk(5)partition(1)\\ReactOS", 1, TRUE, L"\\ReactOS");   /* the disk moved: rdisk is stale */
    TestHome(L"multi(0)disk(0)rdisk(0)partition(2)\\Windows\\", 2, TRUE, L"\\Windows\\");
    TestHome(L"multi(0)disk(0)rdisk(0)partition(10)\\ReactOS", 10, TRUE, L"\\ReactOS");

    /* another partition number: it names another partition, the position is all there is to go by */
    TestHome(L"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS", 1, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS", 10, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(10)\\ReactOS", 1, FALSE, NULL);

    /* nothing to look at: no number, no path, number 0 */
    TestHome(L"multi(0)disk(0)rdisk(0)\\ReactOS", 1, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)", 1, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\", 1, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(1)\\ReactOS", 0, FALSE, NULL);
    TestHome(L"multi(0)disk(0)rdisk(0)partition(0)\\ReactOS", 0, FALSE, NULL);
}
