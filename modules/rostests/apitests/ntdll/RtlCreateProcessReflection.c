/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for RtlCreateProcessReflection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

NTSYSAPI NTSTATUS NTAPI RtlCreateProcessReflection(HANDLE, ULONG, PVOID, PVOID, HANDLE, PVOID);

START_TEST(RtlCreateProcessReflection)
{
    NTSTATUS Status;

    /* Flag checks come first, as on Windows 10 */
    Status = RtlCreateProcessReflection(NtCurrentProcess(), 1, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);
    Status = RtlCreateProcessReflection(NtCurrentProcess(), 8, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_5);

    /* Handle checks: no process object is cloned here, the clone itself is not provided */
    Status = RtlCreateProcessReflection(NULL, 0, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = RtlCreateProcessReflection((HANDLE)(LONG_PTR)-2, 0, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_OBJECT_TYPE_MISMATCH);

    /* A valid request is refused with the status for a service not provided, no clone is created */
    Status = RtlCreateProcessReflection(NtCurrentProcess(), 0, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_NOT_SUPPORTED);
}
