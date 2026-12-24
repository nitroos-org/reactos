/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for RtlMapSecurityErrorToNtStatus and ksecdd's MapSecurityError
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

NTSYSAPI NTSTATUS NTAPI RtlMapSecurityErrorToNtStatus(_In_ ULONG SecurityError);
/* ksecdd.sys */
NTSTATUS NTAPI MapSecurityError(_In_ LONG SecStatus);

START_TEST(RtlMapSecurityError)
{
    /* SEC_E_OK */
    ok_eq_hex(RtlMapSecurityErrorToNtStatus(0), STATUS_SUCCESS);
    ok_eq_hex(MapSecurityError(0), STATUS_SUCCESS);
}
