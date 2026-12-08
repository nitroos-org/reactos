/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the keys that name the system partition of a freeldr.ini
 *              boot entry by GUID (FreeLdrRebaseEntriesInCache, FreeLdrMarkEntriesInCache)
 */

#include "precomp.h"

/* The heap of the INI cache; a DLL of its own sets it up, a test program that links the static library has to */
extern HANDLE ProcessHeap;

#define PART_A  L"{11111111-2222-4333-8444-555555555555}"
#define PART_B  L"{AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE}"
#define DISK_A  L"{99999999-8888-4777-8666-555555555555}"

static const char IniText[] =
    "[FREELOADER]\r\n"
    "DefaultOS=ReactOS\r\n"
    "TimeOut=0\r\n"
    "\r\n"
    "[Operating Systems]\r\n"
    "ReactOS=\"NitroOS\"\r\n"
    "ReactOS_Debug=\"NitroOS (Debug)\"\r\n"
    "ReactOS_1=\"NitroOS 1\"\r\n"
    "Ram=\"RAM disk\"\r\n"
    "Quoted=\"Quoted\"\r\n"
    "Plain=\"No keys\"\r\n"
    "\r\n"
    "[ReactOS]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=multi(0)disk(0)rdisk(0)partition(3)\\ReactOS\r\n"
    "Options=/FASTDETECT\r\n"
    "SystemPathPartitionGuid=" "{11111111-2222-4333-8444-555555555555}" "\r\n"
    "SystemPathDiskGuid=" "{99999999-8888-4777-8666-555555555555}" "\r\n"
    "SystemPathPartitionRange=2048-4095\r\n"
    "\r\n"
    "[ReactOS_Debug]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=multi(0)disk(0)rdisk(0)partition(3)\\ReactOS\r\n"
    "Options=/DEBUG\r\n"
    "SystemPathPartitionGuid=" "{11111111-2222-4333-8444-555555555555}" "\r\n"
    "\r\n"
    "[ReactOS_1]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=multi(0)disk(1)rdisk(0)partition(5)\\Other\r\n"
    "SystemPathPartitionGuid=" "{AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE}" "\r\n"
    "\r\n"
    "[Ram]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=ramdisk(0)\\ReactOS\r\n"
    "\r\n"
    "[Quoted]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=\"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS\"\r\n"
    "\r\n"
    "[Plain]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=multi(0)disk(0)rdisk(0)partition(3)\\ReactOS\r\n";

static PINICACHE
LoadIni(PINI_SECTION* OsSection)
{
    PINICACHE Cache = NULL;
    NTSTATUS Status;

    Status = IniCacheLoadFromMemory(&Cache, (PCHAR)IniText, sizeof(IniText) - 1, FALSE);
    ok(NT_SUCCESS(Status) && Cache, "IniCacheLoadFromMemory returned 0x%08lx\n", Status);
    *OsSection = Cache ? IniGetSection(Cache, L"Operating Systems") : NULL;
    ok(*OsSection != NULL, "no 'Operating Systems' section\n");
    return Cache;
}

static PCWSTR
Get(PINICACHE Cache, PCWSTR Section, PCWSTR Key)
{
    PCWSTR Data = NULL;
    PINI_SECTION Sec = IniGetSection(Cache, Section);

    if (Sec)
        IniGetKey(Sec, Key, &Data);
    return Data;
}

static ULONG
Count(PINICACHE Cache, PCWSTR Section, PCWSTR Key)
{
    PINI_SECTION Sec = IniGetSection(Cache, Section);
    PINICACHEITERATOR It;
    PCWSTR Name, Data;
    ULONG n = 0;

    if (!Sec)
        return 0;
    It = IniFindFirstValue(Sec, &Name, &Data);
    if (!It)
        return 0;
    do
    {
        if (_wcsicmp(Name, Key) == 0)
            n++;
    } while (IniFindNextValue(It, &Name, &Data));
    IniFindClose(It);
    return n;
}

static void
test_rebase(void)
{
    PINI_SECTION Os;
    PINICACHE Cache = LoadIni(&Os);
    PCWSTR Value;
    NTSTATUS Status;

    if (!Cache || !Os)
        return;

    /* The table changed: the partition with the GUID is now number 2 */
    Status = FreeLdrRebaseEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(1)partition(2)\\ReactOS", PART_A);
    ok(NT_SUCCESS(Status), "rebase returned 0x%08lx\n", Status);

    Value = Get(Cache, L"ReactOS", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(1)partition(2)\\ReactOS"), "entry with the GUID: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS_Debug", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(1)partition(2)\\ReactOS"), "second entry with the GUID: '%S'\n", Value);
    ok(Count(Cache, L"ReactOS", L"SystemPath") == 1, "SystemPath was added, not replaced\n");

    /* The entry of another partition keeps everything, also its own rest of the path */
    Value = Get(Cache, L"ReactOS_1", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(1)rdisk(0)partition(5)\\Other"), "entry of another GUID: '%S'\n", Value);
    /* An entry without the key, a RAM disk and a quoted path are not touched */
    Value = Get(Cache, L"Plain", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS"), "entry without the key: '%S'\n", Value);
    Value = Get(Cache, L"Ram", L"SystemPath");
    ok(Value && !wcscmp(Value, L"ramdisk(0)\\ReactOS"), "RAM disk entry: '%S'\n", Value);

    /* Other keys of the entry stay */
    Value = Get(Cache, L"ReactOS", L"Options");
    ok(Value && !wcscmp(Value, L"/FASTDETECT"), "Options: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS", L"SystemPathDiskGuid");
    ok(Value && !wcscmp(Value, DISK_A), "SystemPathDiskGuid: '%S'\n", Value);

    /* The GUID text may differ in case */
    Status = FreeLdrRebaseEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(4)\\ReactOS",
                                         L"{aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee}");
    ok(NT_SUCCESS(Status), "rebase returned 0x%08lx\n", Status);
    Value = Get(Cache, L"ReactOS_1", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(4)\\Other"), "case-insensitive GUID: '%S'\n", Value);

    /* Bad parameters */
    ok(FreeLdrRebaseEntriesInCache(Cache, Os, L"ramdisk(0)\\ReactOS", PART_A) == STATUS_INVALID_PARAMETER, "path without a partition\n");
    ok(FreeLdrRebaseEntriesInCache(NULL, Os, L"multi(0)disk(0)rdisk(0)partition(1)\\", PART_A) == STATUS_INVALID_PARAMETER, "no cache\n");

    IniCacheDestroy(Cache);
}

static void
test_mark(void)
{
    PINI_SECTION Os;
    PINICACHE Cache = LoadIni(&Os);
    PCWSTR Value;
    NTSTATUS Status;
    ULONG pass;

    if (!Cache || !Os)
        return;

    /* Twice: the keys are replaced, not added again */
    for (pass = 0; pass < 2; pass++)
    {
        Status = FreeLdrMarkEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS",
                                           PART_A, DISK_A, L"100-200");
        ok(NT_SUCCESS(Status), "mark returned 0x%08lx\n", Status);
    }

    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "GUID of the first entry: '%S'\n", Value);
    ok(Count(Cache, L"ReactOS", L"SystemPathPartitionGuid") == 1, "GUID key repeated\n");
    ok(Count(Cache, L"ReactOS", L"SystemPathDiskGuid") == 1, "disk GUID key repeated\n");
    ok(Count(Cache, L"ReactOS", L"SystemPathPartitionRange") == 1, "range key repeated\n");
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionRange");
    ok(Value && !wcscmp(Value, L"100-200"), "range: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS_Debug", L"SystemPathDiskGuid");
    ok(Value && !wcscmp(Value, DISK_A), "second entry with the path: '%S'\n", Value);
    Value = Get(Cache, L"Plain", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "third entry with the path: '%S'\n", Value);

    /* An entry that names another partition by its GUID is another installation's (its position is out of date
     * and equals the path of this one): a mark for a different partition leaves its keys as they are */
    Status = FreeLdrMarkEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS",
                                       PART_B, DISK_A, L"300-400");
    ok(NT_SUCCESS(Status), "mark for another partition returned 0x%08lx\n", Status);
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "GUID of the other installation's entry: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionRange");
    ok(Value && !wcscmp(Value, L"100-200"), "range of the other installation's entry: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS_Debug", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "GUID of the other installation's second entry: '%S'\n", Value);
    Value = Get(Cache, L"Plain", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "GUID of the other installation's third entry: '%S'\n", Value);
    ok(Count(Cache, L"ReactOS", L"SystemPathPartitionGuid") == 1, "GUID key repeated after the foreign mark\n");

    /* The accessor */
    Value = FreeLdrGetEntryPartitionGuidInCache(Cache, L"ReactOS_1");
    ok(Value && !wcscmp(Value, PART_B), "GUID accessor: '%S'\n", Value);
    ok(FreeLdrGetEntryPartitionGuidInCache(Cache, L"Ram") == NULL, "GUID accessor on an entry without one\n");
    ok(FreeLdrGetEntryPartitionGuidInCache(Cache, L"NoSuchSection") == NULL, "GUID accessor on no section\n");

    /* Other paths: nothing */
    ok(Get(Cache, L"Ram", L"SystemPathPartitionGuid") == NULL, "RAM disk entry got a key\n");
    ok(Get(Cache, L"Quoted", L"SystemPathPartitionGuid") == NULL, "entry of another path got a key\n");
    Value = Get(Cache, L"ReactOS_1", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_B), "entry of another path keeps its key: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS_1", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(1)rdisk(0)partition(5)\\Other"), "its path: '%S'\n", Value);

    /* A quoted SystemPath is the same path */
    Status = FreeLdrMarkEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS",
                                       PART_A, DISK_A, L"1-2");
    ok(NT_SUCCESS(Status), "mark returned 0x%08lx\n", Status);
    Value = Get(Cache, L"Quoted", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "quoted path: '%S'\n", Value);

    IniCacheDestroy(Cache);
}

/* MarkKeyless FALSE: an entry that names no partition is left alone, one of this partition gets its range updated */
static void
test_mark_not_keyless(void)
{
    PINI_SECTION Os;
    PINICACHE Cache = LoadIni(&Os);
    PCWSTR Value;
    NTSTATUS Status;

    if (!Cache || !Os)
        return;

    Status = FreeLdrMarkEntriesInCacheEx(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS",
                                         PART_A, DISK_A, L"100-200", FALSE);
    ok(NT_SUCCESS(Status), "mark (not keyless) returned 0x%08lx\n", Status);
    ok(Get(Cache, L"Plain", L"SystemPathPartitionGuid") == NULL, "the entry without a key got one\n");
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionRange");
    ok(Value && !wcscmp(Value, L"100-200"), "range of the entry with this GUID: '%S'\n", Value);

    Status = FreeLdrMarkEntriesInCacheEx(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS",
                                         PART_A, DISK_A, L"100-200", TRUE);
    ok(NT_SUCCESS(Status), "mark returned 0x%08lx\n", Status);
    Value = Get(Cache, L"Plain", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_A), "GUID after the keyless mark: '%S'\n", Value);

    ok(FreeLdrMarkEntryByNameInCache(Cache, L"Ram", PART_B, DISK_A, L"5-6") == STATUS_SUCCESS, "mark by name\n");
    Value = Get(Cache, L"Ram", L"SystemPathPartitionGuid");
    ok(Value && !wcscmp(Value, PART_B), "GUID after the mark by name: '%S'\n", Value);
    ok(FreeLdrMarkEntryByNameInCache(Cache, L"NoSuchSection", PART_B, DISK_A, L"5-6") == STATUS_OBJECT_NAME_NOT_FOUND,
       "mark by name of no section\n");

    IniCacheDestroy(Cache);
}

/* The key that ties the GUID keys to the position they were written for */
static void
test_position(void)
{
    PINI_SECTION Os, Sec;
    PINICACHE Cache = LoadIni(&Os);
    PCWSTR Value;
    NTSTATUS Status;

    if (!Cache || !Os)
        return;

    Status = FreeLdrMarkEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(3)\\ReactOS",
                                       PART_A, DISK_A, L"100-200");
    ok(NT_SUCCESS(Status), "mark returned 0x%08lx\n", Status);
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionPosition");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(3)"), "position of the first entry: '%S'\n", Value);
    ok(Count(Cache, L"ReactOS", L"SystemPathPartitionPosition") == 1, "position key repeated\n");
    Value = Get(Cache, L"Plain", L"SystemPathPartitionPosition");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(3)"), "position of the keyless entry: '%S'\n", Value);
    ok(Get(Cache, L"Ram", L"SystemPathPartitionPosition") == NULL, "RAM disk entry got a position\n");

    /* A section copied and edited on its own: only its path changes */
    Sec = IniGetSection(Cache, L"ReactOS_Debug");
    ok(Sec != NULL, "no ReactOS_Debug section\n");
    if (Sec)
        IniAddKey(Sec, L"SystemPath", L"multi(0)disk(0)rdisk(0)partition(6)\\ReactOS");
    ok(FreeLdrGetEntryPartitionGuidInCache(Cache, L"ReactOS_Debug") == NULL, "the edited entry still names a GUID\n");
    Value = FreeLdrGetEntryPartitionGuidInCache(Cache, L"ReactOS");
    ok(Value && !wcscmp(Value, PART_A), "the entry that was not edited: '%S'\n", Value);

    /* The partition moves: the entry that was not edited follows (and its position with it), the edited one stays */
    Status = FreeLdrRebaseEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS", PART_A);
    ok(NT_SUCCESS(Status), "rebase returned 0x%08lx\n", Status);
    Value = Get(Cache, L"ReactOS", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS"), "followed: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS", L"SystemPathPartitionPosition");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(2)"), "position after the move: '%S'\n", Value);
    ok(FreeLdrGetEntryPartitionGuidInCache(Cache, L"ReactOS") != NULL, "the followed entry lost its GUID\n");
    Value = Get(Cache, L"ReactOS_Debug", L"SystemPath");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(6)\\ReactOS"), "edited path: '%S'\n", Value);
    Value = Get(Cache, L"ReactOS_Debug", L"SystemPathPartitionPosition");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(3)"), "edited entry's position: '%S'\n", Value);

    /* An entry written before the key existed has none and keeps its GUID */
    ok(FreeLdrGetEntryPartitionGuidInCache(Cache, L"ReactOS_1") != NULL, "entry without a position lost its GUID\n");
    ok(Get(Cache, L"ReactOS_1", L"SystemPathPartitionPosition") == NULL, "entry of another GUID got a position\n");

    /* A quoted path: the position is recorded without the quote */
    Status = FreeLdrMarkEntriesInCache(Cache, Os, L"multi(0)disk(0)rdisk(0)partition(2)\\ReactOS", PART_B, DISK_A, L"1-2");
    ok(NT_SUCCESS(Status), "mark returned 0x%08lx\n", Status);
    Value = Get(Cache, L"Quoted", L"SystemPathPartitionPosition");
    ok(Value && !wcscmp(Value, L"multi(0)disk(0)rdisk(0)partition(2)"), "quoted path position: '%S'\n", Value);

    IniCacheDestroy(Cache);
}

START_TEST(BootEntryIdentity)
{
    ProcessHeap = RtlGetProcessHeap();

    test_rebase();
    test_mark();
    test_mark_not_keyless();
    test_position();
}
