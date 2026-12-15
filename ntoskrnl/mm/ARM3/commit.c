/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     System-wide and per-process commit charge accounting
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* GLOBALS ********************************************************************/

/*
 * Pages below the commit limit that only kernel-tier charges (pool, kernel
 * stack growth) may use, so that user requests fail before the kernel does.
 */
SIZE_T MiCommitReserve;

/* Boot-time memory charged at initialisation that may still be freed (loader data, INIT code) */
static volatile SIZE_T MiBootCommitCharge;

/*
 * Commitment that paging files can back: the copy-on-write views of the
 * legacy Mm, whose private pages MmPageOutPhysicalAddress writes to a paging
 * file. ARM3 has no working set trimming and no modified page writer for
 * private pages and paging file backed sections: what it commits is backed
 * by RAM alone. Windows never commits more than its backing store, and
 * without a paging file it limits commitment to RAM; a paging file that
 * the memory cannot be written to is no backing store for it. So the commit
 * limit counts paging file space only up to this much: committing ARM3
 * memory beyond RAM would only defer the failure from the allocation, which
 * can report it, to a page fault, which cannot (bugcheck 0x7A when a page
 * table page cannot be had for an address space operation).
 */
static volatile SIZE_T MiPageableCommittedPages;

/*
 * P4 (NitroPager on, ARM3 paging file present): ARM3 private memory is paged
 * out by the pager's trimmer and modified page writer, so its commitment
 * (MiCommitUserPrivate) may use the paging files as on Windows: the limit for
 * it is RAM plus paging files. What it charges this way counts here and, while
 * the pager backs commitment, raises the ceiling of the commitments that stay
 * RAM-bound (sections and their views until P2, PEB/TEB, stacks, kernel) like
 * the legacy pageable commitment above, so those still never exceed what RAM
 * can hold. When no paging file can take the pages any more (the last one
 * retired for good), it raises nothing: everything committed is RAM-bound again.
 *
 * Only VADs marked PagerCommit charge here, for their whole CommitCharge, and
 * they give exactly that back (MI_IS_PAGER_COMMIT_VAD), so the count matches
 * what is charged. A return the count cannot match is an accounting defect: it
 * is reported and ignored (MiReturnPrivateCommitCredit).
 */
static volatile SIZE_T MiPrivatePageableCommit;

/*
 * Part of RAM that commitments other than the kernel's leave to memory that
 * is not charged and must stay resident to run at all: image code and data,
 * mapped files, the cache, page tables. These are what the balancer can
 * reclaim; with all of RAM charged to memory that cannot be paged there is
 * nothing left to reclaim and the pages run out in a page fault.
 */
static SIZE_T MiResidentHeadroom;

/* PRIVATE FUNCTIONS **********************************************************/

static
VOID
MiUpdatePeakCommitment(
    _In_ SIZE_T TotalCommittedPages)
{
    SIZE_T PeakCommitment = MmPeakCommitment;

    while ((TotalCommittedPages > PeakCommitment) &&
           (InterlockedCompareExchangeSizeT(&MmPeakCommitment,
                                            TotalCommittedPages,
                                            PeakCommitment) != PeakCommitment))
    {
        PeakCommitment = MmPeakCommitment;
    }
}

/* What RAM can back, Headroom left over, plus what paging files can back */
static
SIZE_T
MiGetBackedCeiling(
    _In_ SIZE_T Headroom)
{
    SIZE_T Backed = MmNumberOfPhysicalPages + MiPageableCommittedPages;

    /* Private commitment is backed by the paging files only while one takes its pages (P4) */
    if (MiPagerBacksCommit())
        Backed += *(volatile SIZE_T *)&MiPrivatePageableCommit;

    return (Backed > Headroom) ? (Backed - Headroom) : 0;
}

static
SIZE_T
MiGetCommitCeiling(
    _In_ SIZE_T Headroom)
{
    SIZE_T Limit = *(volatile SIZE_T *)&MmTotalCommitLimit;

    return min(Limit, MiGetBackedCeiling(Headroom));
}

/*
 * The commit limit: RAM less the resident headroom, plus the paging file
 * space that pageable commitment can use. User commitment is charged against
 * it (less the kernel reserve). Kernel charges may also use the headroom.
 * The system reports MiGetReportedCommitLimit() instead (RAM plus paging
 * files, as Windows does).
 */
SIZE_T
NTAPI
MiGetCommitLimit(VOID)
{
    return MiGetCommitCeiling(MiResidentHeadroom);
}

/*
 * The commit limit as the calling process can charge it: what NtQuerySystemInformation and the performance
 * counters report, so that the available commit (limit less charge) is what a private commitment of that
 * size gets. Windows reports the limit that binds; here it is the ceiling MiChargeCommit applies to private
 * user memory (less the resident headroom unless the process is critical, less the kernel reserve).
 */
SIZE_T
NTAPI
MiGetChargeableCommitLimit(VOID)
{
    SIZE_T Ceiling, Headroom;

    Headroom = MiIsCriticalProcess(PsGetCurrentProcess()) ? 0 : MiResidentHeadroom;
    if (MiPagerBacksCommit())
    {
        Ceiling = *(volatile SIZE_T *)&MmTotalCommitLimit;
        Ceiling = (Ceiling > Headroom) ? (Ceiling - Headroom) : 0;
    }
    else
    {
        Ceiling = MiGetCommitCeiling(Headroom);
    }

    return (Ceiling > MiCommitReserve) ? (Ceiling - MiCommitReserve) : 0;
}

CODE_SEG("INIT")
VOID
NTAPI
MiInitializeCommitLimit(VOID)
{
    SIZE_T Available, BootResident, RamPart;

    /*
     * The RAM part of the limit is all of physical memory, as Windows reports
     * it. What Mm cannot hand out any more at this point (the loader, the
     * kernel, the PFN database, initial nonpaged pool, a margin of 1024
     * pages) and was not charged already is resident for good: charge it now,
     * so that only the rest is left for commitments.
     */
    Available = MmAvailablePages;
    if (Available > 1024) Available -= 1024;
    BootResident = 0;
    if (MmNumberOfPhysicalPages > Available + MmTotalCommittedPages)
        BootResident = MmNumberOfPhysicalPages - Available - MmTotalCommittedPages;

    MmTotalCommitLimit = MmNumberOfPhysicalPages;
    MmTotalCommitLimitMaximum = MmNumberOfPhysicalPages;
    MiBootCommitCharge = BootResident;
    InterlockedExchangeAddSizeT(&MmTotalCommittedPages, BootResident);
    MiUpdatePeakCommitment(MmTotalCommittedPages);

    /* The reserve is a share of the memory commitments can actually have */
    RamPart = Available + MmTotalCommittedPages - BootResident;
    MiCommitReserve = RamPart / 64;
    if (MiCommitReserve < 1024) MiCommitReserve = 1024;
    if (MiCommitReserve > 8192) MiCommitReserve = 8192;

    /* An eighth of RAM, 16 MB to 1 GB, for what is resident but not charged */
    MiResidentHeadroom = MmNumberOfPhysicalPages / 8;
    if (MiResidentHeadroom < (16 * _1MB) / PAGE_SIZE) MiResidentHeadroom = (16 * _1MB) / PAGE_SIZE;
    if (MiResidentHeadroom > _1GB / PAGE_SIZE) MiResidentHeadroom = _1GB / PAGE_SIZE;

    DPRINT1("Commit limit %Iu pages (RAM), %Iu charged for boot-time memory, reserve %Iu pages, resident headroom %Iu pages\n",
            MmTotalCommitLimit, BootResident, MiCommitReserve, MiResidentHeadroom);
}

VOID
NTAPI
MiReturnBootCommit(
    _In_ SIZE_T Pages)
{
    SIZE_T Charged, Returned;

    /* Freed boot-time pages give back their part of the initial charge, never more */
    do
    {
        Charged = MiBootCommitCharge;
        Returned = min(Pages, Charged);
        if (Returned == 0)
            return;
    } while (InterlockedCompareExchangeSizeT(&MiBootCommitCharge, Charged - Returned, Charged) != Charged);

    MiReturnCommit(Returned);
}

BOOLEAN
NTAPI
MiChargeCommit(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier)
{
    SIZE_T OldCommitted, NewCommitted, Ceiling, Headroom;
    BOOLEAN PagerBacked;

    if (Pages == 0)
        return TRUE;

    /*
     * P4: a PagerCommit VAD always counts its charge as private (so its returns
     * match), but may use the paging files only while the pager can write it out
     */
    PagerBacked = (Tier == MiCommitUserPrivate) && MiPagerBacksCommit();

    /*
     * Critical tier: the System process and critical processes (csrss, lsass,
     * winlogon...) do not give up the resident headroom. When an application
     * fills the cap, these must still be able to allocate, or the system dies
     * (bugcheck 0xF4 when a critical process cannot continue). User charges
     * are taken attached to the target process (MiAllocateVirtualMemory
     * attaches before it charges), so this is the process being charged.
     */
    Headroom = MiResidentHeadroom;
    if ((Tier == MiCommitKernel) || MiIsCriticalProcess(PsGetCurrentProcess()))
        Headroom = 0;

    for (;;)
    {
        OldCommitted = *(volatile SIZE_T *)&MmTotalCommittedPages;
        NewCommitted = OldCommitted + Pages;
        if (NewCommitted < OldCommitted)
            return FALSE;

        /* Only pageable commitment may use the paging files beyond RAM */
        if (Tier == MiCommitUserPageable)
        {
            Ceiling = *(volatile SIZE_T *)&MmTotalCommitLimit;
        }
        else if (PagerBacked)
        {
            /*
             * RAM plus paging files, less the headroom RAM keeps for what is resident but
             * not charged (the pager pages private memory out to make room for it)
             */
            Ceiling = *(volatile SIZE_T *)&MmTotalCommitLimit;
            Ceiling = (Ceiling > Headroom) ? (Ceiling - Headroom) : 0;
        }
        else
        {
            Ceiling = MiGetCommitCeiling(Headroom);
        }
        if (Tier != MiCommitKernel)
            Ceiling = (Ceiling > MiCommitReserve) ? (Ceiling - MiCommitReserve) : 0;

        if (NewCommitted > Ceiling)
            return FALSE;

        if (InterlockedCompareExchangeSizeT(&MmTotalCommittedPages,
                                            NewCommitted,
                                            OldCommitted) == OldCommitted)
        {
            break;
        }
    }

    if (Tier == MiCommitUserPageable)
        InterlockedExchangeAddSizeT(&MiPageableCommittedPages, Pages);
    else if (Tier == MiCommitUserPrivate)
        InterlockedExchangeAddSizeT(&MiPrivatePageableCommit, Pages);

    MiUpdatePeakCommitment(NewCommitted);
    return TRUE;
}

SIZE_T
NTAPI
MiGetPageableCommittedPages(VOID)
{
    return *(volatile SIZE_T *)&MiPageableCommittedPages;
}

/* NitroPager on and a paging file that takes ARM3 slots: private commitment may use the paging files (P4) */
BOOLEAN
NTAPI
MiPagerBacksCommit(VOID)
{
    /* A cached flag: this is asked on every private charge, with the address space and working set locked */
    return (MiNitroPagerMode != 0) && MiPagerHasSlotFile();
}

SIZE_T
NTAPI
MiGetPrivatePageableCommit(VOID)
{
    return *(volatile SIZE_T *)&MiPrivatePageableCommit;
}

/*
 * Private commitment of a pageable VAD went back (decommit, release, process
 * exit): it leaves the pageable count. A return above the count is ignored.
 * The plain commitment is returned by the caller as before.
 */
VOID
NTAPI
MiReturnPrivateCommitCredit(
    _In_ SIZE_T Pages)
{
    SIZE_T Old, New;

    if (Pages == 0)
        return;

    /*
     * Every return matches a charge counted here before it, so it can never exceed
     * the count. One that does is an accounting defect: a negative count, or a VAD
     * CommitCharge (an unsigned bitfield) that wrapped below 0 and reads as a huge
     * one. Do not wipe the count with it (that would make every other tier
     * stricter for no reason): report it and leave the count alone.
     */
    if (((LONG_PTR)Pages < 0) || (Pages > *(volatile SIZE_T *)&MmTotalCommittedPages))
    {
        DPRINT1("MiReturnPrivateCommitCredit: return of %Iu pages ignored (count %Iu, committed %Iu)\n",
                Pages, MiPrivatePageableCommit, MmTotalCommittedPages);
        ASSERT(FALSE);
        return;
    }

    do
    {
        Old = *(volatile SIZE_T *)&MiPrivatePageableCommit;
        if (Pages > Old)
        {
            DPRINT1("MiReturnPrivateCommitCredit: return of %Iu pages ignored, only %Iu counted\n", Pages, Old);
            ASSERT(FALSE);
            return;
        }
        New = Old - Pages;
    } while (InterlockedCompareExchangeSizeT(&MiPrivatePageableCommit, New, Old) != Old);
}

BOOLEAN
NTAPI
MiIsCriticalProcess(
    _In_opt_ PEPROCESS Process)
{
    /* Before the first process exists, charges are the kernel's own */
    if ((Process == NULL) || (Process == PsIdleProcess) || (Process == PsInitialSystemProcess))
        return TRUE;

    return Process->BreakOnTermination != 0;
}

/* Return a charge taken with MiCommitUserPageable */
VOID
NTAPI
MiReturnPageableCommit(
    _In_ SIZE_T Pages)
{
    SIZE_T OldPageable;

    if (Pages == 0)
        return;

    OldPageable = InterlockedExchangeAddSizeT(&MiPageableCommittedPages, -(LONG_PTR)Pages);
    if (OldPageable < Pages)
    {
        DPRINT1("MiReturnPageableCommit: returning %Iu pages, only %Iu charged\n", Pages, OldPageable);
        ASSERT(FALSE);
        InterlockedExchangeAddSizeT(&MiPageableCommittedPages, Pages - OldPageable);
    }

    MiReturnCommit(Pages);
}

VOID
NTAPI
MiReturnCommit(
    _In_ SIZE_T Pages)
{
    SIZE_T OldCommitted;

    if (Pages == 0)
        return;

    OldCommitted = InterlockedExchangeAddSizeT(&MmTotalCommittedPages, -(LONG_PTR)Pages);
    if (OldCommitted < Pages)
    {
        /* More was returned than charged: put the difference back */
        DPRINT1("MiReturnCommit: returning %Iu pages, only %Iu charged\n", Pages, OldCommitted);
        ASSERT(FALSE);
        InterlockedExchangeAddSizeT(&MmTotalCommittedPages, Pages - OldCommitted);
    }
}

/*
 * A kernel-tier charge failed (pool, which returns NULL silently). Log it,
 * rate-limited to one line per 5 s plus a count of the suppressed ones, and
 * kick the paging file growth thread without waiting. Observability only: the
 * charge semantics are unchanged.
 */
VOID
NTAPI
MiReportKernelCommitFailure(
    _In_ SIZE_T Pages,
    _In_ PCSTR Site)
{
    static volatile LONG64 NextReport;
    static volatile LONG Suppressed;
    LONG64 Now, Next;
    SIZE_T Committed, Limit;

    Committed = MmTotalCommittedPages;
    Limit = MiGetCommitLimit();

    /* Room for this charge, were the limit raised; growth cannot raise it past RAM plus pageable commitment */
    if ((Committed + Pages > MmTotalCommitLimit) && (MmTotalCommitLimit < MiGetBackedCeiling(0)))
        MiRequestPagingFileGrowth(Committed + Pages - MmTotalCommitLimit);

    Now = (LONG64)KeQueryInterruptTime();
    Next = NextReport;
    if ((Now < Next) ||
        (InterlockedCompareExchange64(&NextReport, Now + 5 * 10000000LL, Next) != Next))
    {
        InterlockedIncrement(&Suppressed);
        return;
    }

    DPRINT1("MM: kernel commit charge failed at %s: %Iu pages, committed %Iu limit %Iu reserve %Iu (%ld similar suppressed)\n",
            Site, Pages, Committed, Limit, MiCommitReserve, InterlockedExchange(&Suppressed, 0));
}

BOOLEAN
NTAPI
MiWaitForCommitGrowth(
    _In_ SIZE_T Pages)
{
    return MiWaitForCommitGrowthEx(Pages, MiCommitUser);
}

BOOLEAN
NTAPI
MiWaitForCommitGrowthEx(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier)
{
    SIZE_T Ceiling, Committed, Headroom;

    /*
     * P4: private memory the pager can page out grows the paging files whenever the
     * limit (RAM plus paging files, less the headroom) is what binds, as on Windows
     */
    if ((Tier == MiCommitUserPrivate) && MiPagerBacksCommit())
    {
        Headroom = MiIsCriticalProcess(PsGetCurrentProcess()) ? 0 : MiResidentHeadroom;
        Ceiling = MmTotalCommitLimit;
        Ceiling = (Ceiling > Headroom + MiCommitReserve) ? (Ceiling - Headroom - MiCommitReserve) : 0;
        Committed = MmTotalCommittedPages;
        if (Committed + Pages <= Ceiling)
            return TRUE;
        return MiWaitForPagingFileGrowth(Committed + Pages - Ceiling);
    }

    /* Grow by what a user charge of this size lacks now, not by its size */
    Ceiling = MiGetCommitLimit();
    Ceiling = (Ceiling > MiCommitReserve) ? (Ceiling - MiCommitReserve) : 0;
    Committed = MmTotalCommittedPages;
    if (Committed + Pages <= Ceiling)
        return TRUE;

    /* RAM binds, not the paging files: growing them cannot make room for memory that cannot be paged */
    if (MmTotalCommitLimit >= MiGetBackedCeiling(MiResidentHeadroom))
        return FALSE;

    return MiWaitForPagingFileGrowth(Committed + Pages - Ceiling);
}

BOOLEAN
NTAPI
MiChargeCommitWithGrowth(
    _In_ SIZE_T Pages)
{
    return MiChargeCommitWithGrowthEx(Pages, MiCommitUser);
}

BOOLEAN
NTAPI
MiChargeCommitWithGrowthEx(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier)
{
    ULONG Round;

    if (MiChargeCommit(Pages, Tier))
        return TRUE;

    /*
     * Growth means waiting for file I/O in another thread. A caller that
     * holds a guarded or fast mutex may hold a lock that I/O needs. Every
     * successful growth is followed by another attempt.
     */
    for (Round = 0; Round < 4; Round++)
    {
        if (KeAreAllApcsDisabled() || !MiWaitForCommitGrowthEx(Pages, Tier))
            break;

        if (MiChargeCommit(Pages, Tier))
            return TRUE;
    }

    return FALSE;
}

/*
 * Job accounting. EJOB.CurrentJobMemoryUsed is the sum of CommitCharge of every process whose MmCommitJob
 * chain contains the job; the peaks are kept whether or not a limit is set. The counters are shared between
 * processes, each under its own address space lock, so they change only with interlocked operations.
 */
static
VOID
MiRaiseJobPeak(
    _Inout_ PULONG Peak,
    _In_ SIZE_T Value)
{
    ULONG Old, New;

    New = (Value > MAXULONG) ? MAXULONG : (ULONG)Value;
    Old = *Peak;
    while ((New > Old) &&
           (InterlockedCompareExchange((PLONG)Peak, (LONG)New, (LONG)Old) != (LONG)Old))
    {
        Old = *Peak;
    }
}

static
VOID
MiJobChargePages(
    _Inout_ PEJOB Job,
    _In_ SIZE_T Pages,
    _In_ SIZE_T ProcessCharge)
{
    ULONG Used;

    ASSERT(Pages <= MAXLONG);
    Used = (ULONG)(InterlockedExchangeAdd((PLONG)&Job->CurrentJobMemoryUsed, (LONG)Pages) + (LONG)Pages);
    MiRaiseJobPeak(&Job->PeakJobMemoryUsed, Used);
    MiRaiseJobPeak(&Job->PeakProcessMemoryUsed, ProcessCharge);
}

static
VOID
MiJobReturnPages(
    _Inout_ PEJOB Job,
    _In_ SIZE_T Pages)
{
    ULONG Old;

    ASSERT(Pages <= MAXLONG);
    Old = (ULONG)InterlockedExchangeAdd((PLONG)&Job->CurrentJobMemoryUsed, -(LONG)Pages);
    if (Old < Pages)
    {
        DPRINT1("MiJobReturnPages: job %p returns %Iu pages, only %lu charged\n", Job, Pages, Old);
        ASSERT(FALSE);
        InterlockedExchangeAdd((PLONG)&Job->CurrentJobMemoryUsed, (LONG)(Pages - Old));
    }
}

/* The charge and the peak of the process alone; the jobs are the caller's. Returns the new charge. */
static
SIZE_T
MiChargeProcessOnly(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    SIZE_T NewCharge, Peak;

    NewCharge = InterlockedExchangeAddSizeT(&Process->CommitCharge, Pages) + Pages;

    Peak = Process->CommitChargePeak;
    while ((NewCharge > Peak) &&
           (InterlockedCompareExchangeSizeT(&Process->CommitChargePeak, NewCharge, Peak) != Peak))
    {
        Peak = Process->CommitChargePeak;
    }

    return NewCharge;
}

VOID
NTAPI
MiAddProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    SIZE_T NewCharge;
    PEJOB Job;

    if (Pages == 0)
        return;

    MI_ASSERT_PROCESS_COMMIT_LOCKED(Process);

    NewCharge = MiChargeProcessOnly(Process, Pages);

    /* The chain starting at MmCommitJob cannot go away while the process is charged */
    for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
    {
        MiJobChargePages(Job, Pages, NewCharge);
    }
}

/*
 * Charge a job when its job memory limit allows it. A refused charge still reaches the peak of the job
 * (Windows 10, build 19045: the peak of a job that refused a commit shows the commit it refused).
 */
static
BOOLEAN
MiJobTryChargePages(
    _Inout_ PEJOB Job,
    _In_ SIZE_T Pages)
{
    ULONG Old, New;

    if (Pages > MAXLONG)
        return FALSE;

    for (;;)
    {
        Old = Job->CurrentJobMemoryUsed;
        New = Old + (ULONG)Pages;
        if ((New < Old) || ((Job->LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY) && (New > Job->JobMemoryLimit)))
        {
            MiRaiseJobPeak(&Job->PeakJobMemoryUsed, (New < Old) ? MAXULONG : New);
            return FALSE;
        }

        if (InterlockedCompareExchange((PLONG)&Job->CurrentJobMemoryUsed, (LONG)New, (LONG)Old) == (LONG)Old)
        {
            MiRaiseJobPeak(&Job->PeakJobMemoryUsed, New);
            return TRUE;
        }
    }
}

/*
 * Remember the job whose limit refused a charge, for the report once the Mm locks are dropped. The
 * reference keeps the job alive until then: the last one running PspDeleteJob would take locks that
 * must not be taken under the address space lock, so it is dropped by MiReportJobMemoryLimit.
 */
static
VOID
MiSetJobLimitHit(
    _Out_opt_ PMI_JOB_LIMIT_HIT Hit,
    _In_ PEJOB Job,
    _In_ ULONG Message)
{
    /* The first refusal of a call is the one reported */
    if ((Hit != NULL) && (Hit->Job == NULL))
    {
        ObReferenceObject(Job);
        Hit->Job = Job;
        Hit->Message = Message;
    }
}

VOID
NTAPI
MiReportJobMemoryLimit(
    _In_ PEPROCESS Process,
    _Inout_ PMI_JOB_LIMIT_HIT Hit)
{
    PEJOB Job = Hit->Job;

    if (Job == NULL)
        return;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Process->AddressCreationLock.Owner != KeGetCurrentThread());

    Hit->Job = NULL;
    PspReportJobMemoryLimit(Job, Hit->Message, Process);
    ObDereferenceObject(Job);
}

NTSTATUS
NTAPI
MiTryAddProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages,
    _Out_opt_ PMI_JOB_LIMIT_HIT Hit)
{
    PEJOB Job, Undo;
    SIZE_T Limit, NewCharge;

    /* A process in no job pays this one branch */
    if ((Process->MmCommitJob == NULL) || (Pages == 0))
    {
        MiAddProcessCommit(Process, Pages);
        return STATUS_SUCCESS;
    }

    MI_ASSERT_PROCESS_COMMIT_LOCKED(Process);

    /*
     * The process limit of every job of the chain applies to the whole commit of the process. Adds
     * for this process are serialized by the lock, so the charge cannot change under the check. It
     * comes first: when the process limit and a job limit are both exceeded, only the process limit
     * is reported (Windows 10, build 19045).
     */
    for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
    {
        if (!(Job->LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY))
            continue;

        Limit = Job->ProcessMemoryLimit;
        if ((Pages > Limit) || (Process->CommitCharge > Limit - Pages))
        {
            MiSetJobLimitHit(Hit, Job, JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT);
            return STATUS_COMMITMENT_LIMIT;
        }
    }

    /* Then the jobs, from the process's job up: a refusal gives back what the jobs below it took */
    for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
    {
        if (!MiJobTryChargePages(Job, Pages))
        {
            for (Undo = Process->MmCommitJob; Undo != Job; Undo = Undo->ParentJob)
                MiJobReturnPages(Undo, Pages);

            /*
             * The process peak of the jobs holds the commit the job limit refused (Windows 10, build 19045:
             * a process of 200 MB in a job limited to 128 MB, refused 1 MB, shows 206792 KB). A refusal by the
             * process limit above does not touch either peak.
             */
            for (Undo = Process->MmCommitJob; Undo != NULL; Undo = Undo->ParentJob)
                MiRaiseJobPeak(&Undo->PeakProcessMemoryUsed, Process->CommitCharge + Pages);

            MiSetJobLimitHit(Hit, Job, JOB_OBJECT_MSG_JOB_MEMORY_LIMIT);
            return STATUS_COMMITMENT_LIMIT;
        }
    }

    NewCharge = MiChargeProcessOnly(Process, Pages);
    for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
        MiRaiseJobPeak(&Job->PeakProcessMemoryUsed, NewCharge);

    return STATUS_SUCCESS;
}

VOID
NTAPI
MiSubtractProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    SIZE_T OldCharge, Removed;
    PEJOB Job;

    if (Pages == 0)
        return;

    MI_ASSERT_PROCESS_COMMIT_LOCKED(Process);

    OldCharge = InterlockedExchangeAddSizeT(&Process->CommitCharge, -(LONG_PTR)Pages);
    Removed = Pages;
    if (OldCharge < Pages)
    {
        DPRINT1("MiSubtractProcessCommit: process %p returns %Iu pages, only %Iu charged\n",
                Process, Pages, OldCharge);
        ASSERT(FALSE);
        InterlockedExchangeAddSizeT(&Process->CommitCharge, Pages - OldCharge);
        Removed = OldCharge;
    }

    for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
    {
        MiJobReturnPages(Job, Removed);
    }
}

static
BOOLEAN
MiJobIsInChain(
    _In_ PEJOB Chain,
    _In_ PEJOB Job)
{
    for (; Chain != NULL; Chain = Chain->ParentJob)
    {
        if (Chain == Job)
            return TRUE;
    }

    return FALSE;
}

VOID
NTAPI
MmAttachProcessCommitToJob(
    _Inout_ PEPROCESS Process,
    _In_ PEJOB Leaf)
{
    PEJOB Old, Job;
    SIZE_T Charge;

    KeAcquireGuardedMutex(&Process->AddressCreationLock);

    /* Nothing is accounted for a process whose address space is gone */
    if (Process->VmDeleted)
    {
        KeReleaseGuardedMutex(&Process->AddressCreationLock);
        return;
    }

    /* A process joins its first job with its whole commit. When it is nested deeper, only the jobs of the
       new chain that the old chain lacks take it over. */
    Old = Process->MmCommitJob;
    Charge = Process->CommitCharge;
    for (Job = Leaf; (Job != NULL) && !MiJobIsInChain(Old, Job); Job = Job->ParentJob)
    {
        /* Joining is never refused for memory: the commit the process has is counted whatever the limits */
        MiJobChargePages(Job, Charge, Charge);
    }

    Process->MmCommitJob = Leaf;
    KeReleaseGuardedMutex(&Process->AddressCreationLock);
}

VOID
NTAPI
MmDetachProcessCommitFromJob(
    _Inout_ PEPROCESS Process)
{
    PEJOB Job;
    SIZE_T Charge;

    /* Only a process that was attached has a chain, and attach and detach are serialized by the job locks
       the caller holds. A process that never joined a job may not even have an initialized lock. */
    if (Process->MmCommitJob == NULL)
        return;

    KeAcquireGuardedMutex(&Process->AddressCreationLock);
    Charge = Process->CommitCharge;
    if (Charge != 0)
    {
        for (Job = Process->MmCommitJob; Job != NULL; Job = Job->ParentJob)
        {
            MiJobReturnPages(Job, Charge);
        }
    }

    Process->MmCommitJob = NULL;
    KeReleaseGuardedMutex(&Process->AddressCreationLock);
}

VOID
NTAPI
MiReturnProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    MiSubtractProcessCommit(Process, Pages);
    MiReturnCommit(Pages);
}

/* EOF */
