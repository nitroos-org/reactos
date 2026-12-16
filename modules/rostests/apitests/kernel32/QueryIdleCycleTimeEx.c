/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for QueryIdleProcessorCycleTimeEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * For processor group 0 the call is compared with QueryIdleProcessorCycleTime in the same process. What Windows
 * answers for a NULL length and for a group that does not exist is not measured yet (VERIFY ON ORACLE): the row
 * only records it and requires that such a call does not report data.
 */

#include "precomp.h"

#define MAX_CPUS 64
#define UNTOUCHED 0x5555555555555555ULL

static BOOL (WINAPI *pQueryIdle)(PULONG, PULONG64);
static BOOL (WINAPI *pQueryIdleEx)(USHORT, PULONG, PULONG64);

START_TEST(QueryIdleCycleTimeEx)
{
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    SYSTEM_INFO SystemInfo;
    ULONG64 Plain[MAX_CPUS], Times[MAX_CPUS + 2];
    ULONG Processors, Expected, Length, i;
    DWORD Error;
    BOOL Success;

    pQueryIdle = (PVOID)GetProcAddress(hKernel32, "QueryIdleProcessorCycleTime");
    pQueryIdleEx = (PVOID)GetProcAddress(hKernel32, "QueryIdleProcessorCycleTimeEx");
    if (!pQueryIdle || !pQueryIdleEx)
    {
        skip("QueryIdleProcessorCycleTime[Ex] is not available\n");
        return;
    }

    GetSystemInfo(&SystemInfo);
    Processors = SystemInfo.dwNumberOfProcessors;
    if (Processors > MAX_CPUS)
    {
        skip("%lu processors\n", Processors);
        return;
    }
    Expected = Processors * sizeof(ULONG64);

    /* The size that is needed, without a buffer */
    Length = 0;
    SetLastError(0xdeadbeef);
    Success = pQueryIdleEx(0, &Length, NULL);
    Error = GetLastError();
    ok(Success, "Success = %d, error %lu\n", Success, Error);
    ok(Length == Expected, "Length = %lu, expected %lu\n", Length, Expected);

    /* A buffer that is too small for any processor */
    memset(Times, 0x55, sizeof(Times));
    Length = 0;
    SetLastError(0xdeadbeef);
    Success = pQueryIdleEx(0, &Length, Times);
    Error = GetLastError();
    ok(!Success, "Success = %d\n", Success);
    ok(Error == ERROR_INSUFFICIENT_BUFFER, "Error = %lu\n", Error);
    ok(Length == Expected, "Length = %lu, expected %lu\n", Length, Expected);
    ok(Times[0] == UNTOUCHED, "Times[0] = 0x%I64x\n", Times[0]);

    /* A buffer that is too small for all processors, same answer as the call without a group */
    if (Processors > 1)
    {
        memset(Times, 0x55, sizeof(Times));
        Length = Expected - 1;
        SetLastError(0xdeadbeef);
        Success = pQueryIdleEx(0, &Length, Times);
        Error = GetLastError();
        ok(!Success, "Success = %d\n", Success);
        ok(Error == ERROR_BAD_LENGTH, "Error = %lu\n", Error);
        ok(Length == Expected, "Length = %lu, expected %lu\n", Length, Expected);
        ok(Times[Processors - 1] == UNTOUCHED, "Times[%lu] = 0x%I64x\n", Processors - 1, Times[Processors - 1]);
    }

    /* Group 0 against the call without a group: same number of entries, and the values do not go back */
    memset(Plain, 0x55, sizeof(Plain));
    Length = Expected;
    Success = pQueryIdle(&Length, Plain);
    ok(Success, "QueryIdleProcessorCycleTime failed, error %lu\n", GetLastError());
    ok(Length == Expected, "Length = %lu, expected %lu\n", Length, Expected);

    Sleep(100);

    memset(Times, 0x55, sizeof(Times));
    Length = sizeof(Times);
    SetLastError(0xdeadbeef);
    Success = pQueryIdleEx(0, &Length, Times);
    ok(Success, "Success = %d, error %lu\n", Success, GetLastError());
    ok(Length == Expected, "Length = %lu, expected %lu\n", Length, Expected);
    ok(Times[Processors] == UNTOUCHED, "Times[%lu] = 0x%I64x\n", Processors, Times[Processors]);
    for (i = 0; i < Processors; i++)
    {
        ok(Times[i] != UNTOUCHED && Times[i] != 0, "Times[%lu] = 0x%I64x\n", i, Times[i]);
        ok(Times[i] >= Plain[i], "Times[%lu] = %I64u < %I64u\n", i, Times[i], Plain[i]);
    }

    /* A NULL length */
    _SEH2_TRY
    {
        SetLastError(0xdeadbeef);
        Success = pQueryIdleEx(0, NULL, Times);
        Error = GetLastError();
        trace("NULL length: Success = %d, error %lu\n", Success, Error);
        ok(!Success, "NULL length reported data\n");
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        trace("NULL length: exception 0x%lx\n", _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* A group that does not exist */
    memset(Times, 0x55, sizeof(Times));
    Length = sizeof(Times);
    SetLastError(0xdeadbeef);
    Success = pQueryIdleEx(1, &Length, Times);
    Error = GetLastError();
    trace("group 1: Success = %d, error %lu, length %lu\n", Success, Error, Length);
    ok(!Success, "Group 1 reported data\n");
    ok(Times[0] == UNTOUCHED, "Times[0] = 0x%I64x\n", Times[0]);

    memset(Times, 0x55, sizeof(Times));
    Length = sizeof(Times);
    SetLastError(0xdeadbeef);
    Success = pQueryIdleEx(0xFFFF, &Length, Times);
    Error = GetLastError();
    trace("group 0xFFFF: Success = %d, error %lu, length %lu\n", Success, Error, Length);
    ok(!Success, "Group 0xFFFF reported data\n");
    ok(Times[0] == UNTOUCHED, "Times[0] = 0x%I64x\n", Times[0]);
}
