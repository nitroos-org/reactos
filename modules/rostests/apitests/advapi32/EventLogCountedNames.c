/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The event log service opens logs, registers sources and backs up logs by counted names
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include "EventLogNamesRpc.h"

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((LONG)0xC000000DL)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((LONG)0xC0000022L)
#endif

/* Builds the NT path of a file in the temporary directory; returns its length in bytes */
static USHORT
TempNtPath(PWSTR Path, SIZE_T Characters, PCWSTR Name)
{
    WCHAR Dos[MAX_PATH];

    if (!GetTempPathW(_countof(Dos), Dos))
        return 0;
    if (FAILED(StringCchPrintfW(Path, Characters, L"\\??\\%s%s", Dos, Name)))
        return 0;
    return (USHORT)(wcslen(Path) * sizeof(WCHAR));
}

START_TEST(EventLogCountedNames)
{
    static const WCHAR System[] = L"System";
    static const CHAR SystemA[] = "System";
    static const WCHAR Source[] = L"K18CountedNamesSource";
    static const WCHAR Security[] = L"Security";
    WCHAR Backup[MAX_PATH + 8];
    CHAR BackupA[MAX_PATH + 8];
    PVOID Handle, BackupHandle;
    ULONG Oldest, Count, OldestB, CountB;
    USHORT BackupLength;
    LONG Status;

    /* A log by name, W and A */
    Status = ElnOpenW(FALSE, System, sizeof(System) - sizeof(WCHAR), sizeof(System), &Handle);
    ok(Status == 0, "OpenELW(System): 0x%lx\n", Status);
    Status = ElnRecords(Handle, &Oldest, &Count);
    ok(Status == 0, "Records of System: 0x%lx\n", Status);

    {
        PVOID HandleA;
        ULONG OldestA, CountA;

        Status = ElnOpenA(FALSE, SystemA, sizeof(SystemA) - 1, sizeof(SystemA), &HandleA);
        ok(Status == 0, "OpenELA(System): 0x%lx\n", Status);
        Status = ElnRecords(HandleA, &OldestA, &CountA);
        ok(Status == 0, "Records of System (A): 0x%lx\n", Status);
        ok(OldestA == Oldest, "Oldest record %lu (A) against %lu (W)\n", OldestA, Oldest);
        ElnClose(FALSE, &HandleA);
    }

    /* A source by name */
    {
        PVOID SourceHandle;

        Status = ElnOpenW(TRUE, Source, sizeof(Source) - sizeof(WCHAR), sizeof(Source), &SourceHandle);
        ok(Status == 0, "RegisterEventSourceW: 0x%lx\n", Status);
        ElnClose(TRUE, &SourceHandle);
    }

    /* "Security" cannot be registered as a source, also with more characters in the buffer than the length */
    {
        static const WCHAR SecurityMore[] = L"SecurityMore";
        PVOID SourceHandle;

        Status = ElnOpenW(TRUE, Security, sizeof(Security) - sizeof(WCHAR), sizeof(Security), &SourceHandle);
        ok(Status == STATUS_ACCESS_DENIED, "RegisterEventSourceW(Security): 0x%lx\n", Status);
        ElnClose(TRUE, &SourceHandle);
        Status = ElnOpenW(TRUE, SecurityMore, sizeof(Security) - sizeof(WCHAR), sizeof(SecurityMore), &SourceHandle);
        ok(Status == STATUS_ACCESS_DENIED, "RegisterEventSourceW(Security, longer buffer): 0x%lx\n", Status);
        ElnClose(TRUE, &SourceHandle);
    }

    /* A backup by file name, then the backup opened by the same name, W and A */
    BackupLength = TempNtPath(Backup, _countof(Backup), L"k18elcn.evt");
    if (BackupLength)
    {
        Status = ElnBackupW(Handle, Backup, BackupLength, BackupLength + sizeof(WCHAR));
        ok(Status == 0, "BackupELFW: 0x%lx\n", Status);
        Status = ElnOpenBackupW(Backup, BackupLength, BackupLength + sizeof(WCHAR), &BackupHandle);
        ok(Status == 0, "OpenBELW: 0x%lx\n", Status);
        Status = ElnRecords(BackupHandle, &OldestB, &CountB);
        ok(Status == 0, "Records of the backup: 0x%lx\n", Status);
        ok(CountB >= Count, "The backup has %lu records, the log had %lu\n", CountB, Count);
        ElnClose(FALSE, &BackupHandle);

        WideCharToMultiByte(CP_ACP, 0, Backup, -1, BackupA, sizeof(BackupA), NULL, NULL);
        Status = ElnOpenBackupA(BackupA, (USHORT)strlen(BackupA), (USHORT)strlen(BackupA) + 1, &BackupHandle);
        ok(Status == 0, "OpenBELA: 0x%lx\n", Status);
        ElnClose(FALSE, &BackupHandle);
        DeleteFileW(Backup + 4);
    }
    else
    {
        skip("No temporary path\n");
    }

    /*
     * A UTF-16 name whose length is not a whole number of characters is refused. The status Windows returns
     * is not measured (VERIFY ON ORACLE).
     */
    {
        PVOID OddHandle;

        Status = ElnOpenW(FALSE, System, sizeof(System) - sizeof(WCHAR) - 1, sizeof(System), &OddHandle);
        ok(Status == STATUS_INVALID_PARAMETER, "OpenELW with an odd length: 0x%lx\n", Status);
        ElnClose(FALSE, &OddHandle);
    }

    ElnClose(FALSE, &Handle);
}
