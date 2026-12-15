/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The wait of a user-address page fault for a free page while the memory managers reclaim pages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A fault on a user address that cannot get a page waits for the balancer, and gives up with STATUS_NO_MEMORY when
 * the wait exceeds a bound. The bound counts from the last page reclaimed: while the memory managers reclaim pages the
 * fault goes on waiting; it gives up once the bound passed with nothing reclaimed, and in any case once a total
 * ceiling, counted from its first attempt, has passed. MmDbgTestFaultWaitBound retries an out-of-memory fault on a
 * user address as MmAccessFault does, with a short bound and ceiling of its own and a reclaim count of its own (what
 * the pager really does meanwhile is not seen), and reports in milliseconds how long the fault went on waiting.
 * Debug builds only (the hook is a -dbg export); about 17 s.
 */

#include <kmt_test.h>

typedef ULONG (NTAPI *PMM_DBG_TEST_FAULT_WAIT)(ULONG Milliseconds, BOOLEAN Reclaim, ULONG BoundMilliseconds,
                                               ULONG CeilingMilliseconds);

#define TEST_BOUND    3000
#define TEST_CEILING  6000
#define TEST_RUN      8000

START_TEST(MmFaultWait)
{
    PMM_DBG_TEST_FAULT_WAIT pMmDbgTestFaultWaitBound;
    ULONG Waited;

    pMmDbgTestFaultWaitBound = KmtGetSystemRoutineAddress(L"MmDbgTestFaultWaitBound");
    if (skip(pMmDbgTestFaultWaitBound != NULL, "MmDbgTestFaultWaitBound unavailable\n"))
        return;

    /* Pages are reclaimed all the time and the ceiling is the real one: the fault waits the whole run */
    Waited = pMmDbgTestFaultWaitBound(TEST_RUN, TRUE, TEST_BOUND, 0);
    ok(Waited >= TEST_RUN, "A fault that waits while pages are reclaimed gave up after %lu ms (bound %u ms)\n",
       Waited, TEST_BOUND);

    /* Nothing is reclaimed: the fault gives up once the bound has passed, before the end of the run */
    Waited = pMmDbgTestFaultWaitBound(TEST_RUN, FALSE, TEST_BOUND, 0);
    ok(Waited >= TEST_BOUND && Waited < TEST_RUN, "A fault with nothing reclaimed waited %lu ms, expected %u to %u\n",
       Waited, TEST_BOUND, TEST_RUN - 1);
    trace("fault with nothing reclaimed gave up after %lu ms\n", Waited);

    /* Pages are reclaimed all the time but the total ceiling passes: the fault gives up then */
    Waited = pMmDbgTestFaultWaitBound(TEST_RUN, TRUE, TEST_BOUND, TEST_CEILING);
    ok(Waited >= TEST_CEILING && Waited < TEST_RUN, "A fault past its total ceiling waited %lu ms, expected %u to %u\n",
       Waited, TEST_CEILING, TEST_RUN - 1);
    trace("fault past the ceiling gave up after %lu ms\n", Waited);
}
