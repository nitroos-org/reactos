/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtConvertBetweenAuxiliaryCounterAndPerformanceCounter
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(NtConvertBetweenAuxiliaryCounterAndPerformanceCounter)
{
    NTSTATUS Status;
    ULONGLONG In = 1, Out = 0x55, Error = 0x55;

    /* There is no auxiliary counter on the machines measured (the frequency query is not implemented) */
    Status = NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(TRUE, &In, &Out, &Error);
    ok_ntstatus(Status, STATUS_NOT_SUPPORTED);
    Status = NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(FALSE, &In, &Out, NULL);
    ok_ntstatus(Status, STATUS_NOT_SUPPORTED);

    /* Bad pointers */
    Status = NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(TRUE, NULL, &Out, &Error);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    Status = NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(TRUE, &In, NULL, &Error);
    ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
}
