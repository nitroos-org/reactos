/*
 * COPYRIGHT:       See COPYING in the top directory
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/mm/mmfault.c
 * PURPOSE:         Kernel memory management functions
 * PROGRAMMERS:     David Welch (welch@cwcom.net)
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#include <cache/section/newmm.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include "ARM3/miarm.h"

extern MM_AVL_TABLE MiRosKernelVadRoot;

/* PRIVATE FUNCTIONS **********************************************************/

/*
 * The page fault count of a process (PageFaultCount of GetProcessMemoryInfo, VM_COUNTERS and
 * SYSTEM_PROCESS_INFORMATION): one per fault on an address of the current user address space.
 * A guard page fault that grew a user stack is not counted: the access is retried and the
 * demand zero fault that maps the page is the one that counts, so stack growth counts one fault
 * per page, as Windows reports it. The page table pages a fault creates are counted where they
 * are created (MmArmAccessFault).
 */
FORCEINLINE
VOID
MiCountProcessPageFault(
    _In_ PVOID Address,
    _In_ NTSTATUS Status)
{
    if ((Address <= MM_HIGHEST_USER_ADDRESS) && (Status != STATUS_PAGE_FAULT_GUARD_PAGE))
        InterlockedIncrement((PLONG)&PsGetCurrentProcess()->Vm.PageFaultCount);
}

NTSTATUS
NTAPI
MmpAccessFault(KPROCESSOR_MODE Mode,
               ULONG_PTR Address,
               BOOLEAN FromMdl,
               ULONG FaultCode)
{
    PMMSUPPORT AddressSpace;
    MEMORY_AREA* MemoryArea;
    NTSTATUS Status;

    DPRINT("MmAccessFault(Mode %d, Address %x)\n", Mode, Address);

    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
    {
        DPRINT1("Page fault at high IRQL was %u\n", KeGetCurrentIrql());
        return(STATUS_UNSUCCESSFUL);
    }

    /* Instruction fetch and the page is present.
       This means the page is NX and we cannot do anything to "fix" it. */
    if (MI_IS_INSTRUCTION_FETCH(FaultCode))
    {
        DPRINT1("Page fault instruction fetch at %p\n", Address);
        return STATUS_ACCESS_VIOLATION;
    }

    /*
     * Find the memory area for the faulting address
     */
    if (Address >= (ULONG_PTR)MmSystemRangeStart)
    {
        /*
         * Check permissions
         */
        if (Mode != KernelMode)
        {
            DPRINT1("MmAccessFault(Mode %d, Address %x)\n", Mode, Address);
            return(STATUS_ACCESS_VIOLATION);
        }
        AddressSpace = MmGetKernelAddressSpace();
    }
    else
    {
        AddressSpace = &PsGetCurrentProcess()->Vm;
    }

    if (!FromMdl)
    {
        MmLockAddressSpace(AddressSpace);
    }
    do
    {
        MemoryArea = MmLocateMemoryAreaByAddress(AddressSpace, (PVOID)Address);
        if (MemoryArea == NULL || MemoryArea->DeleteInProgress)
        {
            if (!FromMdl)
            {
                MmUnlockAddressSpace(AddressSpace);
            }
            return (STATUS_ACCESS_VIOLATION);
        }

        switch (MemoryArea->Type)
        {
        case MEMORY_AREA_SECTION_VIEW:
            Status = MmAccessFaultSectionView(AddressSpace,
                                              MemoryArea,
                                              (PVOID)Address,
                                              !FromMdl);
            break;
#ifdef NEWCC
        case MEMORY_AREA_CACHE:
            // This code locks for itself to keep from having to break a lock
            // passed in.
            if (!FromMdl)
                MmUnlockAddressSpace(AddressSpace);
            Status = MmAccessFaultCacheSection(Mode, Address, FromMdl);
            if (!FromMdl)
                MmLockAddressSpace(AddressSpace);
            break;
#endif
        default:
            Status = STATUS_ACCESS_VIOLATION;
            break;
        }
    }
    while (Status == STATUS_MM_RESTART_OPERATION);

    DPRINT("Completed page fault handling\n");
    if (!FromMdl)
    {
        MmUnlockAddressSpace(AddressSpace);
    }
    return(Status);
}

/*
 * A fault found all page-table holds of the process taken (MmHoldPageTable, STATUS_RETRY); it holds none itself.
 * Called with the address space lock, returns with it.
 *
 * A fault of user mode code holds nothing another thread may need: it waits a moment without the lock and starts
 * over, until a holder is done. Any other fault (kernel code on a user buffer, which may hold what the holders wait
 * for; a critical process; a thread that keeps a lock the balancer needs) does not loop here: it fails with
 * STATUS_NO_MEMORY after one such moment, and MmAccessFault decides whether it is retried (MiRetryOutOfMemoryFault).
 */
static
NTSTATUS
MiBackOffPageTableHold(
    _In_ PMMSUPPORT AddressSpace,
    _In_ KPROCESSOR_MODE Mode,
    _In_ BOOLEAN FromMdl)
{
    LARGE_INTEGER Delay;
    BOOLEAN CanWait;

#if DBG
    InterlockedIncrement((PLONG)&PsGetCurrentProcess()->MmPageTableHoldBackOffs);
#endif

    /* The lock is the caller's: it cannot be given back here */
    if (FromMdl)
        return STATUS_NO_MEMORY;

    MmUnlockAddressSpace(AddressSpace);

    /* Asked without the lock, which would itself forbid the wait */
    CanWait = (Mode == UserMode) && MiCanFaultWaitForPages();

    Delay.QuadPart = -10 * 1000; /* 1 ms */
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);

    MmLockAddressSpace(AddressSpace);
    return CanWait ? STATUS_MM_RESTART_OPERATION : STATUS_NO_MEMORY;
}

NTSTATUS
NTAPI
MmNotPresentFault(KPROCESSOR_MODE Mode,
                  ULONG_PTR Address,
                  BOOLEAN FromMdl)
{
    PMMSUPPORT AddressSpace;
    MEMORY_AREA* MemoryArea;
    NTSTATUS Status;

    DPRINT("MmNotPresentFault(Mode %d, Address %x)\n", Mode, Address);

    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
    {
        DPRINT1("Page fault at high IRQL was %u, address %x\n", KeGetCurrentIrql(), Address);
        return(STATUS_UNSUCCESSFUL);
    }

    /*
     * Find the memory area for the faulting address
     */
    if (Address >= (ULONG_PTR)MmSystemRangeStart)
    {
        /*
         * Check permissions
         */
        if (Mode != KernelMode)
        {
            DPRINT1("Address: %x\n", Address);
            return(STATUS_ACCESS_VIOLATION);
        }
        AddressSpace = MmGetKernelAddressSpace();
    }
    else
    {
        AddressSpace = &PsGetCurrentProcess()->Vm;
    }

    if (!FromMdl)
    {
        MmLockAddressSpace(AddressSpace);
    }

    /*
     * Call the memory area specific fault handler
     */
    do
    {
        MemoryArea = MmLocateMemoryAreaByAddress(AddressSpace, (PVOID)Address);
        if (MemoryArea == NULL || MemoryArea->DeleteInProgress)
        {
            if (!FromMdl)
            {
                MmUnlockAddressSpace(AddressSpace);
            }
            return (STATUS_ACCESS_VIOLATION);
        }

        switch (MemoryArea->Type)
        {
        case MEMORY_AREA_SECTION_VIEW:
            Status = MmNotPresentFaultSectionView(AddressSpace,
                                                  MemoryArea,
                                                  (PVOID)Address,
                                                  !FromMdl);
            if (Status == STATUS_RETRY)
                Status = MiBackOffPageTableHold(AddressSpace, Mode, FromMdl);
            break;
#ifdef NEWCC
        case MEMORY_AREA_CACHE:
            // This code locks for itself to keep from having to break a lock
            // passed in.
            if (!FromMdl)
                MmUnlockAddressSpace(AddressSpace);
            Status = MmNotPresentFaultCacheSection(Mode, Address, FromMdl);
            if (!FromMdl)
                MmLockAddressSpace(AddressSpace);
            break;
#endif
        default:
            Status = STATUS_ACCESS_VIOLATION;
            break;
        }
    }
    while (Status == STATUS_MM_RESTART_OPERATION);

    DPRINT("Completed page fault handling\n");
    if (!FromMdl)
    {
        MmUnlockAddressSpace(AddressSpace);
    }
    return(Status);
}

extern BOOLEAN Mmi386MakeKernelPageTableGlobal(PVOID Address);

BOOLEAN
NTAPI
MmRebalanceMemoryConsumersAndWait(VOID);

/*
 * Out of pages: let the balancer run and report whether a real, progress-making
 * wait happened.
 *
 * A thread that holds its process's AddressCreationLock must not wait for the
 * balancer, which may itself need that lock to page out (CORE-20761). In that
 * state we can only nudge the balancer and briefly yield - a spin that
 * guarantees no progress. Return FALSE for that case so the caller can bound the
 * retries (see MiRetryOutOfMemoryFault); return TRUE when a genuine balancer
 * wait ran and the caller may retry freely.
 */
static
BOOLEAN
MiWaitForFreePages(VOID)
{
    static LARGE_INTEGER TinyTime = {{-1L, -1L}};

    if (PsGetCurrentProcess()->AddressCreationLock.Owner == KeGetCurrentThread())
    {
        MmRebalanceMemoryConsumers();
        KeDelayExecutionThread(KernelMode, FALSE, &TinyTime);
        return FALSE;
    }

    return MmRebalanceMemoryConsumersAndWait();
}

/*
 * Maximum number of consecutive out-of-memory fault retries allowed while the
 * faulting thread can only spin (it holds a lock the balancer may need, so no
 * wait can free memory). Past this many no-progress spins the fault fails with
 * STATUS_NO_MEMORY: the faulting operation then unwinds and releases its lock
 * instead of spinning forever and freezing every thread blocked behind it (T16,
 * defense-in-depth for the invariant "a lock holder's OOM wait is bounded").
 * The common recovery path - a thread that holds no such lock and waits for a
 * real balancer pass - is never capped, so success behaviour is unchanged.
 * Writable so the kernel-mode robustness test can drive the bound.
 */
ULONG MiMaxOomSpinRetries = 1024;

/*
 * The fault is over (resolved, failed or given up): a thread that waited once for read-ahead pages
 * (MiResolvePageFileFault) is done with that wait also when the retried fault never reached the read
 * (the page became valid or went to transition meanwhile, the page had gone, an early error). Without
 * this the stale flag made the thread's next, unrelated page-file read skip its one wait.
 */
FORCEINLINE
VOID
MiPagerEndOfFault(VOID)
{
    PETHREAD Thread = PsGetCurrentThread();

    if (Thread->PagerReadAheadWaited)
        Thread->PagerReadAheadWaited = 0;
}

/*
 * Longest a user thread waits for a fault on a user address to get a page
 * while the memory managers reclaim nothing (100 ns units). Each balancer pass
 * resets the no-progress count, so with nothing the balancer can free a thread
 * that cannot get a page would wait for ever. The time counts from the last
 * reclaim seen (MiFaultReclaimToken): while pages are trimmed, written to the
 * paging file, repurposed or freed, the system is paging, not out of memory,
 * and a fault that keeps losing the freed pages to other faulting threads goes
 * on waiting instead of failing. After this the fault fails with STATUS_NO_MEMORY, which the trap
 * handler turns into an in-page error exception in that process: it dies or
 * handles the error, the system goes on. A bugcheck is the alternative:
 * giving it the reserved pages starves page tables and lock holders (0x7A),
 * and exhaustion of the balancer's floor can bugcheck it (0x4D). Critical
 * processes and the System process are not bounded: failing them is fatal.
 */
#define MI_MAX_FAULT_WAIT (30LL * 10000000LL)

/*
 * Longest a user thread waits in total, from the first attempt of the fault, whatever is reclaimed meanwhile. The
 * reclaim counters also move without making a page usable for the waiter (a trimmed page faulted back, a file page
 * written back and still in use), so they alone can keep a fault waiting for ever; the cache path bounds its own
 * "since the last reclaim" wait the same way (two minutes, section.c).
 */
#define MI_MAX_FAULT_WAIT_TOTAL (120LL * 10000000LL)

/* The out-of-memory wait of one fault */
typedef struct _MI_FAULT_WAIT
{
    ULONG NoProgressSpins;  /* consecutive retries that could only spin (a lock the balancer needs is held) */
    LONGLONG FirstWait;     /* interrupt time of the first out-of-memory retry, 0 before it */
    LONGLONG LastReclaim;   /* interrupt time at which a reclaim was last seen */
    ULONG Reclaim;          /* the reclaim number seen then */
    LONGLONG Bound;         /* longest wait with nothing reclaimed */
    LONGLONG Ceiling;       /* longest wait in total */
    BOOLEAN TestOnly;       /* the reclaim number is TestReclaim alone (MmDbgTestFaultWaitBound) */
    ULONG TestReclaim;
} MI_FAULT_WAIT, *PMI_FAULT_WAIT;

FORCEINLINE
VOID
MiInitializeFaultWait(
    _Out_ PMI_FAULT_WAIT Wait)
{
    RtlZeroMemory(Wait, sizeof(*Wait));
    Wait->Bound = MI_MAX_FAULT_WAIT;
    Wait->Ceiling = MI_MAX_FAULT_WAIT_TOTAL;
}

/*
 * A number that changes whenever a memory manager reclaims pages: a page trimmed from a working set, written to the
 * paging file, repurposed from the standby list, freed by the legacy balancer, or reclaimed from a section view
 * (MiReclaimProgress). Wraps; only compared for change.
 */
FORCEINLINE
ULONG
MiFaultReclaimToken(
    _In_ PMI_FAULT_WAIT Wait)
{
    if (Wait->TestOnly)
        return Wait->TestReclaim;

    return *(volatile ULONG *)&MiPagerCounters.Trimmed +
           *(volatile ULONG *)&MiPagerCounters.Written +
           *(volatile ULONG *)&MiPagerCounters.Repurposed +
           *(volatile ULONG *)&MiPagerCounters.LegacyFreed +
           (ULONG)MiReclaimProgress;
}

/*
 * Decide how to handle STATUS_NO_MEMORY from a page fault. A real balancer wait
 * (progress possible) resets the no-progress counter and always retries, exactly
 * as the fault path always did. A no-progress spin (a lock we hold blocks the
 * balancer) is counted and bounded. A fault on a user address of a process that is
 * not critical gives up after Wait->Bound with nothing reclaimed, and after
 * Wait->Ceiling in total. Returns TRUE to retry the fault, FALSE to give up and
 * propagate STATUS_NO_MEMORY.
 */
static
BOOLEAN
MiRetryOutOfMemoryFault(PMI_FAULT_WAIT Wait, PVOID Address)
{
    BOOLEAN Bounded;
    LONGLONG Now;
    ULONG Progress;

    Bounded = ((ULONG_PTR)Address <= (ULONG_PTR)MM_HIGHEST_USER_ADDRESS) &&
              !MiIsCriticalProcess(PsGetCurrentProcess());
    if (Bounded)
    {
        Now = (LONGLONG)KeQueryInterruptTime();
        Progress = MiFaultReclaimToken(Wait);
        if (Wait->FirstWait == 0)
        {
            Wait->FirstWait = Now;
            Wait->LastReclaim = Now;
            Wait->Reclaim = Progress;
        }
        else if (Progress != Wait->Reclaim)
        {
            /* Pages were reclaimed since the last retry: the bound counts from now */
            Wait->LastReclaim = Now;
            Wait->Reclaim = Progress;
        }

        if (((Now - Wait->LastReclaim) > Wait->Bound) || ((Now - Wait->FirstWait) > Wait->Ceiling))
        {
            DPRINT1("MM: fault at %p in %.16s waited %I64d s for memory (%I64d s with nothing reclaimed), failing it\n",
                    Address, PsGetCurrentProcess()->ImageFileName, (Now - Wait->FirstWait) / 10000000LL,
                    (Now - Wait->LastReclaim) / 10000000LL);
            return FALSE;
        }
    }

    if (MiWaitForFreePages())
    {
        Wait->NoProgressSpins = 0;

        /* A balancer pass that freed nothing returns at once: do not spin through the pass until the bound */
        if (Bounded && (MmAvailablePages < 256))
        {
            LARGE_INTEGER Delay;

            Delay.QuadPart = -10 * 10000;
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
        return TRUE;
    }

    return (++Wait->NoProgressSpins < MiMaxOomSpinRetries);
}

#if DBG
/*
 * Robustness test hook (T16). Drives the out-of-memory fault retry bound exactly
 * as MmAccessFault does, while this thread owns its process AddressCreationLock -
 * the no-progress, lock-held state the bound guards. SimulatedMax temporarily
 * overrides the live cap (so a single build can show both the unbounded pre-fix
 * spin and the bounded one); Ceiling caps the test's own loop so an unbounded
 * case cannot hang the machine. Returns the number of retries performed: with the
 * cap active this equals the cap (bounded, below Ceiling); with the cap disabled
 * it equals Ceiling (would otherwise spin forever). The guarded mutex is always
 * released before returning, so repeated calls prove the lock is never held
 * across the bound.
 *
 * Debug/test only (T61): compiled out of Release, and its export in ntoskrnl.spec
 * is -dbg, so shipped kernels carry neither the code nor the export.
 */
ULONG
NTAPI
MmDbgTestOomRetryBound(IN ULONG SimulatedMax,
                       IN ULONG Ceiling)
{
    ULONG SavedMax = MiMaxOomSpinRetries;
    MI_FAULT_WAIT Wait;
    ULONG Iterations = 0;
    PMMSUPPORT AddressSpace = &PsGetCurrentProcess()->Vm;
    BOOLEAN KeepGoing;

    MiInitializeFaultWait(&Wait);
    MiMaxOomSpinRetries = SimulatedMax;

    MmLockAddressSpace(AddressSpace);
    ASSERT(PsGetCurrentProcess()->AddressCreationLock.Owner == KeGetCurrentThread());

    do
    {
        KeepGoing = MiRetryOutOfMemoryFault(&Wait, (PVOID)MmSystemRangeStart);
        Iterations++;
    }
    while (KeepGoing && (Iterations < Ceiling));

    MmUnlockAddressSpace(AddressSpace);
    ASSERT(PsGetCurrentProcess()->AddressCreationLock.Owner != KeGetCurrentThread());

    MiMaxOomSpinRetries = SavedMax;
    return Iterations;
}

/*
 * Test hook for the wait bound of a user-address fault. Retries an out-of-memory fault on a user address exactly as
 * MmAccessFault does, for at most Milliseconds, and returns the milliseconds it went on. The bound with nothing
 * reclaimed and the total ceiling of this one wait are BoundMilliseconds and CeilingMilliseconds (0: the real ones),
 * so the test runs in seconds; nothing outside this call changes. The reclaim number of the wait is the test's own:
 * with Reclaim set every retry counts one reclaimed page, without it nothing is reclaimed (what the pager really does
 * meanwhile is not seen). Debug only, like MmDbgTestOomRetryBound; the export is -dbg.
 */
ULONG
NTAPI
MmDbgTestFaultWaitBound(IN ULONG Milliseconds,
                        IN BOOLEAN Reclaim,
                        IN ULONG BoundMilliseconds,
                        IN ULONG CeilingMilliseconds)
{
    MI_FAULT_WAIT Wait;
    LONGLONG Start = (LONGLONG)KeQueryInterruptTime();
    LONGLONG Elapsed;

    MiInitializeFaultWait(&Wait);
    Wait.TestOnly = TRUE;
    if (BoundMilliseconds != 0)
        Wait.Bound = (LONGLONG)BoundMilliseconds * 10000LL;
    if (CeilingMilliseconds != 0)
        Wait.Ceiling = (LONGLONG)CeilingMilliseconds * 10000LL;

    for (;;)
    {
        if (Reclaim)
            Wait.TestReclaim++;
        Elapsed = (LONGLONG)KeQueryInterruptTime() - Start;
        if (Elapsed >= (LONGLONG)Milliseconds * 10000LL)
            break;
        if (!MiRetryOutOfMemoryFault(&Wait, (PVOID)MM_LOWEST_USER_ADDRESS))
        {
            Elapsed = (LONGLONG)KeQueryInterruptTime() - Start;
            break;
        }
    }
    return (ULONG)(Elapsed / 10000LL);
}
#endif /* DBG */

NTSTATUS
NTAPI
MmAccessFault(IN ULONG FaultCode,
              IN PVOID Address,
              IN KPROCESSOR_MODE Mode,
              IN PVOID TrapInformation)
{
    PMMVAD Vad = NULL;
    NTSTATUS Status;
    BOOLEAN IsArm3Fault = FALSE;
    MI_FAULT_WAIT Wait;

    MiInitializeFaultWait(&Wait);

    /* One fault: a retry through Again is the same fault */
    MI_PRCB_COUNT_ADD(MmPageFaultCount, 1);

    /* Before any lock: the fault may come from DISPATCH_LEVEL or above. User mode keeps its access violation. */
    if (MmSpecialPoolEnabled && (Mode == KernelMode) && ((ULONG_PTR)Address >= (ULONG_PTR)MmSystemRangeStart))
    {
        MmCheckSpecialPoolFault(FaultCode, Address, TrapInformation);
    }

Again:
    Vad = NULL;
    IsArm3Fault = FALSE;

    /* Cute little hack for ROS */
    if ((ULONG_PTR)Address >= (ULONG_PTR)MmSystemRangeStart)
    {
#ifdef _M_IX86
        /* Check for an invalid page directory in kernel mode */
        if (Mmi386MakeKernelPageTableGlobal(Address))
        {
            /* All is well with the world */
            return STATUS_SUCCESS;
        }
#endif
    }

    /* Handle shared user page / page table, which don't have a VAD / MemoryArea */
    if ((PAGE_ALIGN(Address) == (PVOID)MM_SHARED_USER_DATA_VA) ||
        MI_IS_PAGE_TABLE_ADDRESS(Address))
    {
        /* This is an ARM3 fault */
        DPRINT("ARM3 fault %p\n", Address);
        Status = MmArmAccessFault(FaultCode, Address, Mode, TrapInformation);
        goto Arm3Done;
    }

#if DBG
    /*
     * A kernel mode fault at IRQL > APC_LEVEL cannot take the working set locks below and cannot be resolved:
     * Windows bugchecks IRQL_NOT_LESS_OR_EQUAL. Release builds keep today's path (catchable exception).
     */
    if ((Mode == KernelMode) && (KeGetCurrentIrql() > APC_LEVEL))
    {
        if ((ULONG_PTR)Address <= (ULONG_PTR)MM_HIGHEST_USER_ADDRESS)
        {
            /* User address: nothing can make it valid at this IRQL */
            if (!MmIsAddressValid(Address))
                MiBugCheckFaultAtRaisedIrql(FaultCode, Address, TrapInformation);
        }
        else
        {
            /* System address: ARM3 checks the page table entries without a lock and bugchecks if invalid */
            Status = MmArmAccessFault(FaultCode, Address, Mode, TrapInformation);
            goto Arm3Done;
        }
    }
#endif

    /* Is there a ReactOS address space yet? */
    if (MmGetKernelAddressSpace())
    {
        if (Address > MM_HIGHEST_USER_ADDRESS)
        {
            /* Check if this is an ARM3 memory area */
            MiLockWorkingSetShared(PsGetCurrentThread(), &MmSystemCacheWs);
            Vad = MiLocateVad(&MiRosKernelVadRoot, Address);

            if ((Vad != NULL) && !MI_IS_ROSMM_VAD(Vad))
            {
                IsArm3Fault = TRUE;
            }

            MiUnlockWorkingSetShared(PsGetCurrentThread(), &MmSystemCacheWs);
        }
        else
        {
            /* Could this be a VAD fault from user-mode? */
            MiLockProcessWorkingSetShared(PsGetCurrentProcess(), PsGetCurrentThread());
            Vad = MiLocateVad(&PsGetCurrentProcess()->VadRoot, Address);

            if ((Vad != NULL) && !MI_IS_ROSMM_VAD(Vad))
            {
                IsArm3Fault = TRUE;
            }

            MiUnlockProcessWorkingSetShared(PsGetCurrentProcess(), PsGetCurrentThread());
        }
    }

    /* Is this an ARM3 VAD, or is there no address space yet? */
    if (IsArm3Fault ||
        ((Vad == NULL) &&
         ((ULONG_PTR)Address >= (ULONG_PTR)MmPagedPoolStart) &&
         ((ULONG_PTR)Address < (ULONG_PTR)MmPagedPoolEnd)) ||
        (!MmGetKernelAddressSpace()))
    {
        /* This is an ARM3 fault */
        DPRINT("ARM3 fault %p\n", Vad);
        Status = MmArmAccessFault(FaultCode, Address, Mode, TrapInformation);
        goto Arm3Done;
    }

    /*
     * User mode touched an address without a VAD that is not mapped: every ReactOS memory area has a VAD in the
     * same tree, so MmNotPresentFault would find none under the address space lock and fail with an access
     * violation. Fail here instead: threads that fault on such addresses (the null pointer checks of managed
     * runtimes, for one) then do not queue on that lock. A VAD inserted meanwhile is a race the caller had anyway.
     */
    if ((Mode == UserMode) &&
        (Vad == NULL) &&
        ((ULONG_PTR)Address <= (ULONG_PTR)MM_HIGHEST_USER_ADDRESS) &&
        MI_IS_NOT_PRESENT_FAULT(FaultCode))
    {
        MiPagerEndOfFault();
        MiCountProcessPageFault(Address, STATUS_ACCESS_VIOLATION);
        return STATUS_ACCESS_VIOLATION;
    }

    /* Keep same old ReactOS Behaviour */
    if (!MI_IS_NOT_PRESENT_FAULT(FaultCode))
    {
        /* Call access fault */
        Status = MmpAccessFault(Mode, (ULONG_PTR)Address, TrapInformation ? FALSE : TRUE, FaultCode);
    }
    else if ((Mode == UserMode) && (Address <= MM_HIGHEST_USER_ADDRESS) &&
             MiUserFaultMustLeavePages() && MiCanFaultWaitForPages())
    {
        /*
         * A fault of user mode code on a page of a section (a mapped file, an image, shared memory) takes a
         * page frame as well. Below the reserve it waits for the balancer like a demand zero fault
         * (MiResolveDemandZeroFault), before the address space lock. The reserve is what the requests that
         * cannot wait take their pages from (pool, the stack of a thread, the structures of win32k): without
         * it, processes that map files take every free page between two balancer passes, and a new process
         * fails to start (0xC0000142: its first call into win32k cannot get its stack or its thread
         * information). A fault of kernel code on a user buffer does not wait: the file system that reads
         * it may hold what the balancer or the lazy writer needs. Retried below.
         */
        MmRebalanceMemoryConsumers();
        Status = STATUS_NO_MEMORY;
    }
    else
    {
        /* Call not present */
        Status = MmNotPresentFault(Mode, (ULONG_PTR)Address, TrapInformation ? FALSE : TRUE);
    }

    if (Status == STATUS_NO_MEMORY)
    {
        if (MiRetryOutOfMemoryFault(&Wait, Address))
            goto Again;
    }

    MiPagerEndOfFault();
    MiCountProcessPageFault(Address, Status);
    return Status;

Arm3Done:
    /*
     * Out of pages: wait for the balancer, then start over. The mapping may
     * have changed meanwhile, also to one the other memory manager owns.
     */
    if (Status == STATUS_NO_MEMORY)
    {
        if (MiRetryOutOfMemoryFault(&Wait, Address))
            goto Again;
        MiPagerEndOfFault();
        MiCountProcessPageFault(Address, Status);
        return Status;
    }

    /* The address became a ReactOS Mm view after the choice above */
    if (Status == STATUS_MM_RESTART_OPERATION)
        goto Again;

    MiPagerEndOfFault();
    MiCountProcessPageFault(Address, Status);
    return Status;
}

