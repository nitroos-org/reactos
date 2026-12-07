/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A request to the other processors from a thread that changes processor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A TLB flush or another request to every processor is sent below SYNCH_LEVEL,
 * where the sending thread can move to another processor at any instruction. If
 * it moves while the processor it left has claimed a debugger freeze and the
 * others are not frozen yet, the request must still reach every processor: it
 * must not take that freeze for one of its own sender and skip the others (a
 * Debug kernel asserts in KiIpiSendRequest then). KeDbgTestIpiProcessorChange
 * (Debug kernels only) produces that sequence and reports which processors ran
 * the request.
 */

#include <kmt_test.h>

typedef NTSTATUS (NTAPI *PKE_DBG_TEST_IPI_PROCESSOR_CHANGE)(PKAFFINITY RanOn, PKAFFINITY Expected);

START_TEST(KeIpiProcessorChange)
{
    PKE_DBG_TEST_IPI_PROCESSOR_CHANGE pKeDbgTestIpiProcessorChange;
    KAFFINITY RanOn, Expected;
    NTSTATUS Status;
    ULONG i;

    pKeDbgTestIpiProcessorChange = KmtGetSystemRoutineAddress(L"KeDbgTestIpiProcessorChange");
    if (skip(pKeDbgTestIpiProcessorChange != NULL, "KeDbgTestIpiProcessorChange unavailable (not a Debug kernel)\n"))
        return;
    if (skip(KeNumberProcessors >= 2, "Needs two processors, have %lu\n", (ULONG)KeNumberProcessors))
        return;

    for (i = 0; i < 3; i++)
    {
        RanOn = Expected = 0;
        Status = pKeDbgTestIpiProcessorChange(&RanOn, &Expected);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok(Expected != 0, "No processor expected\n");
        ok(RanOn == Expected, "Round %lu: the request ran on 0x%Ix, every active processor is 0x%Ix\n",
           i, RanOn, Expected);
    }
}
