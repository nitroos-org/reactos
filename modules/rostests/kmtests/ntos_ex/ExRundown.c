/*
 * PROJECT:     ReactOS kernel tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Rundown protection tests: the wait returns only after every holder has released
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

#define RUNDOWN_TAG 'nuRK'

/* How long a waiter that must block is given to return anyway */
#define RUNDOWN_BLOCK_CHECK_MS  300
/* How long a waiter that must return is given to do so */
#define RUNDOWN_RETURN_MS       5000

#define RUNDOWN_RELATIVE_TIMEOUT(Milliseconds) (-((LONGLONG)(Milliseconds) * 10 * 1000))

typedef struct RUNDOWN_WAITER
{
    BOOLEAN CacheAware;
    PEX_RUNDOWN_REF RunRef;
    PEX_RUNDOWN_REF_CACHE_AWARE RunRefCacheAware;
    KEVENT DoneEvent;
} RUNDOWN_WAITER, *PRUNDOWN_WAITER;

static
VOID
NTAPI
RundownWaiterThread(
    _In_ PVOID Context)
{
    PRUNDOWN_WAITER Waiter = Context;

    if (Waiter->CacheAware)
        ExWaitForRundownProtectionReleaseCacheAware(Waiter->RunRefCacheAware);
    else
        ExWaitForRundownProtectionRelease(Waiter->RunRef);

    KeSetEvent(&Waiter->DoneEvent, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
RundownWaitDone(
    _In_ PRUNDOWN_WAITER Waiter,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = RUNDOWN_RELATIVE_TIMEOUT(Milliseconds);
    return KeWaitForSingleObject(&Waiter->DoneEvent, Executive, KernelMode, FALSE, &Timeout);
}

/*
 * Holds the cache-aware rundown Holders times, starts a waiter, checks that
 * the waiter is still blocked after each release but the last, and that it
 * returns after the last.  Returns FALSE if the waiter returned while a holder
 * was still out: the rundown then still points at the waiter's finished
 * frame, so the caller must neither release nor free it.
 */
static
BOOLEAN
TestCacheAwareWait(
    _In_ PEX_RUNDOWN_REF_CACHE_AWARE RunRefCacheAware,
    _In_ ULONG Holders,
    _In_ PCSTR Kind)
{
    RUNDOWN_WAITER Waiter;
    PKTHREAD Thread;
    NTSTATUS Status;
    ULONG Held;

    for (Held = 0; Held < Holders; ++Held)
    {
        if (!ExAcquireRundownProtectionCacheAware(RunRefCacheAware))
        {
            ok(FALSE, "%s: acquire %lu failed\n", Kind, Held + 1);
            break;
        }
    }

    Waiter.CacheAware = TRUE;
    Waiter.RunRef = NULL;
    Waiter.RunRefCacheAware = RunRefCacheAware;
    KeInitializeEvent(&Waiter.DoneEvent, NotificationEvent, FALSE);

    Thread = KmtStartThread(RundownWaiterThread, &Waiter);
    if (Thread == NULL)
    {
        ok(FALSE, "%s: no waiter thread\n", Kind);
        while (Held--)
            ExReleaseRundownProtectionCacheAware(RunRefCacheAware);
        return TRUE;
    }

    while (Held != 0)
    {
        Status = RundownWaitDone(&Waiter, RUNDOWN_BLOCK_CHECK_MS);
        ok_eq_hex(Status, STATUS_TIMEOUT);
        if (Status != STATUS_TIMEOUT)
        {
            trace("%s: the wait returned with %lu of %lu holders still out\n", Kind, Held, Holders);
            KmtFinishThread(Thread, NULL);
            return FALSE;
        }

        ExReleaseRundownProtectionCacheAware(RunRefCacheAware);
        --Held;
    }

    Status = RundownWaitDone(&Waiter, RUNDOWN_RETURN_MS);
    ok_eq_hex(Status, STATUS_SUCCESS);
    KmtFinishThread(Thread, NULL);

    /* Run down: no new holder is let in */
    ok_bool_false(ExAcquireRundownProtectionCacheAware(RunRefCacheAware),
                  "acquire after the rundown returned");
    return TRUE;
}

static
VOID
TestCacheAwareAllocated(
    _In_ ULONG Holders)
{
    PEX_RUNDOWN_REF_CACHE_AWARE RunRefCacheAware;
    RUNDOWN_WAITER Waiter;
    PKTHREAD Thread;
    NTSTATUS Status;

    RunRefCacheAware = ExAllocateCacheAwareRundownProtection(NonPagedPool, RUNDOWN_TAG);
    ok(RunRefCacheAware != NULL, "ExAllocateCacheAwareRundownProtection failed\n");
    if (RunRefCacheAware == NULL)
        return;

    if (!TestCacheAwareWait(RunRefCacheAware, Holders, "allocated"))
        return;

    /* Usable again after a re-initialisation; a wait with no holder returns at once */
    ExReInitializeRundownProtectionCacheAware(RunRefCacheAware);
    ok_bool_true(ExAcquireRundownProtectionCacheAware(RunRefCacheAware),
                 "acquire after re-initialisation");
    ExReleaseRundownProtectionCacheAware(RunRefCacheAware);

    Waiter.CacheAware = TRUE;
    Waiter.RunRef = NULL;
    Waiter.RunRefCacheAware = RunRefCacheAware;
    KeInitializeEvent(&Waiter.DoneEvent, NotificationEvent, FALSE);
    Thread = KmtStartThread(RundownWaiterThread, &Waiter);
    if (Thread != NULL)
    {
        Status = RundownWaitDone(&Waiter, RUNDOWN_RETURN_MS);
        ok_eq_hex(Status, STATUS_SUCCESS);
        KmtFinishThread(Thread, NULL);
    }

    ExFreeCacheAwareRundownProtection(RunRefCacheAware);
}

static
VOID
TestCacheAwareCallerBuffer(VOID)
{
    SIZE_T Size;
    PEX_RUNDOWN_REF_CACHE_AWARE RunRefCacheAware;

    /* The layout a driver uses when it keeps the rundown inside its own extension */
    Size = ExSizeOfRundownProtectionCacheAware();
    ok(Size > sizeof(EX_RUNDOWN_REF_CACHE_AWARE), "size %lu\n", (ULONG)Size);

    RunRefCacheAware = ExAllocatePoolWithTag(NonPagedPool, Size, RUNDOWN_TAG);
    ok(RunRefCacheAware != NULL, "no pool\n");
    if (RunRefCacheAware == NULL)
        return;

    ExInitializeRundownProtectionCacheAware(RunRefCacheAware, Size);
    if (!TestCacheAwareWait(RunRefCacheAware, 1, "caller buffer"))
        return;

    ExFreePoolWithTag(RunRefCacheAware, RUNDOWN_TAG);
}

static
VOID
TestPlainWait(VOID)
{
    EX_RUNDOWN_REF RunRef;
    RUNDOWN_WAITER Waiter;
    PKTHREAD Thread;
    NTSTATUS Status;

    ExInitializeRundownProtection(&RunRef);
    ok_bool_true(ExAcquireRundownProtection(&RunRef), "acquire");

    Waiter.CacheAware = FALSE;
    Waiter.RunRef = &RunRef;
    Waiter.RunRefCacheAware = NULL;
    KeInitializeEvent(&Waiter.DoneEvent, NotificationEvent, FALSE);

    Thread = KmtStartThread(RundownWaiterThread, &Waiter);
    if (Thread == NULL)
    {
        ExReleaseRundownProtection(&RunRef);
        return;
    }

    Status = RundownWaitDone(&Waiter, RUNDOWN_BLOCK_CHECK_MS);
    ok_eq_hex(Status, STATUS_TIMEOUT);
    if (Status != STATUS_TIMEOUT)
    {
        /* Same as above: the rundown still points at a finished frame */
        KmtFinishThread(Thread, NULL);
        return;
    }

    ExReleaseRundownProtection(&RunRef);
    Status = RundownWaitDone(&Waiter, RUNDOWN_RETURN_MS);
    ok_eq_hex(Status, STATUS_SUCCESS);
    KmtFinishThread(Thread, NULL);

    ok_bool_false(ExAcquireRundownProtection(&RunRef), "acquire after the rundown returned");
}

START_TEST(ExRundown)
{
    TestPlainWait();
    TestCacheAwareAllocated(1);
    TestCacheAwareAllocated(3);
    TestCacheAwareCallerBuffer();
}
