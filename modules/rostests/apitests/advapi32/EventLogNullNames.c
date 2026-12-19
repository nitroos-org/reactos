/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The event log service refuses a name without a buffer for its length
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include "EventLogNamesRpc.h"

/* The status Windows returns for these names is not measured (VERIFY ON ORACLE) */
START_TEST(EventLogNullNames)
{
    static const WCHAR System[] = L"System";
    PVOID Handle, Other;
    ULONG Oldest, Count;
    LONG Status;

    Status = ElnOpenW(FALSE, System, sizeof(System) - sizeof(WCHAR), sizeof(System), &Handle);
    ok(Status == 0, "OpenELW(System): 0x%lx\n", Status);
    if (Status != 0)
        return;

    Status = ElnOpenW(FALSE, NULL, 12, 14, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "OpenELW: 0x%lx\n", Status);
    ElnClose(FALSE, &Other);
    Status = ElnOpenW(TRUE, NULL, 12, 14, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "RegisterEventSourceW: 0x%lx\n", Status);
    ElnClose(TRUE, &Other);
    Status = ElnOpenBackupW(NULL, 12, 14, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "OpenBELW: 0x%lx\n", Status);
    ElnClose(FALSE, &Other);
    Status = ElnBackupW(Handle, NULL, 12, 14);
    ok(Status == STATUS_INVALID_PARAMETER, "BackupELFW: 0x%lx\n", Status);

    Status = ElnOpenA(FALSE, NULL, 6, 7, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "OpenELA: 0x%lx\n", Status);
    ElnClose(FALSE, &Other);
    Status = ElnOpenA(TRUE, NULL, 6, 7, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "RegisterEventSourceA: 0x%lx\n", Status);
    ElnClose(TRUE, &Other);
    Status = ElnOpenBackupA(NULL, 6, 7, &Other);
    ok(Status == STATUS_INVALID_PARAMETER, "OpenBELA: 0x%lx\n", Status);
    ElnClose(FALSE, &Other);
    Status = ElnBackupA(Handle, NULL, 6, 7);
    ok(Status == STATUS_INVALID_PARAMETER, "BackupELFA: 0x%lx\n", Status);
    Status = ElnClearA(Handle, NULL, 6, 7);
    ok(Status == STATUS_INVALID_PARAMETER, "ClearELFA: 0x%lx\n", Status);

    /* The service still answers */
    Status = ElnRecords(Handle, &Oldest, &Count);
    ok(Status == 0, "Records of System: 0x%lx\n", Status);
    ElnClose(FALSE, &Handle);
    Status = ElnOpenW(FALSE, System, sizeof(System) - sizeof(WCHAR), sizeof(System), &Handle);
    ok(Status == 0, "OpenELW(System) at the end: 0x%lx\n", Status);
    ElnClose(FALSE, &Handle);
}
