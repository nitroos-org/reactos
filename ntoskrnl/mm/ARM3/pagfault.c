/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/pagfault.c
 * PURPOSE:         ARM Memory Manager Page Fault Handling
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

BOOLEAN
NTAPI
MmRebalanceMemoryConsumersAndWait(VOID);

/* GLOBALS ********************************************************************/

#define HYDRA_PROCESS (PEPROCESS)1
#if MI_TRACE_PFNS
BOOLEAN UserPdeFault = FALSE;
#endif

/* PRIVATE FUNCTIONS **********************************************************/

/*
 * Number of pages a user-mode stack guard region covers. On Windows x64 a
 * stack is created with three guard pages below its committed part, and a hit
 * on one of them commits that page and re-arms the three pages below it, so
 * code that probes its frame in 8 KB steps (dav1d, Firefox) does not skip the
 * guard. Windows x86 is not measured and keeps one page, and so does the
 * stack of a WoW64 guest thread, whose exception and callback code in wow64.dll
 * and wow64win.dll counts on a single guard page.
 */
#ifdef _M_AMD64
#define MI_USER_STACK_GUARD_PAGES 3
#else
#define MI_USER_STACK_GUARD_PAGES 1
#endif

/* MI_USER_STACK_END_PAGES: miarm.h */

/*
 * A page table page that a user fault creates counts as one more page fault of the process
 * (PageFaultCount), as Windows reports it: one extra fault per new page table when a region is
 * touched for the first time. The fault itself is counted by MmAccessFault.
 */
FORCEINLINE
VOID
MiCountPageTableFault(
    _In_ PEPROCESS Process,
    _In_ PVOID Address)
{
    if (Address <= MM_HIGHEST_USER_ADDRESS)
        InterlockedIncrement((PLONG)&Process->Vm.PageFaultCount);
}

/*
 * The stack bounds are in the TEB, which is user memory: its page may be inaccessible, and a guard page hit can
 * come from any access to user memory. These two read and write it inside an exception frame.
 */
static
DECLSPEC_NOINLINE
BOOLEAN
MiReadUserStackBounds(
    _In_ PETHREAD Thread,
    _In_ PVOID Address,
    _Out_ PVOID *StackBase,
    _Out_ PVOID *DeallocationStack,
    _Out_ PSIZE_T GuaranteedSize,
    _Out_ PBOOLEAN GuestStack)
{
    PTEB Teb = Thread->Tcb.Teb;
    BOOLEAN Success = TRUE;

    *GuestStack = FALSE;
    if (Teb == NULL) return FALSE;

    _SEH2_TRY
    {
        *StackBase = Teb->NtTib.StackBase;
        *DeallocationStack = Teb->DeallocationStack;
        *GuaranteedSize = Teb->GuaranteedStackBytes;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (Thread->ThreadsProcess->Wow64Process)
        {
            volatile TEB32 *GuestTeb = PS_GET_TEB32_FROM_TEB(Teb);
            ULONG GuestBase = GuestTeb->NtTib.StackBase;
            ULONG GuestDeallocation = GuestTeb->DeallocationStack;

            if ((ULONG_PTR)Address >= GuestDeallocation && (ULONG_PTR)Address < GuestBase)
            {
                *GuestStack = TRUE;
                *StackBase = UlongToPtr(GuestBase);
                *DeallocationStack = UlongToPtr(GuestDeallocation);
                *GuaranteedSize = GuestTeb->GuaranteedStackBytes;
            }
        }
#endif
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Success = FALSE;
    }
    _SEH2_END;

    return Success;
}

static
DECLSPEC_NOINLINE
VOID
MiWriteUserStackLimit(
    _In_ PETHREAD Thread,
    _In_ BOOLEAN GuestStack,
    _In_ PVOID StackLimit)
{
    PTEB Teb = Thread->Tcb.Teb;

    _SEH2_TRY
    {
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (GuestStack)
            PS_GET_TEB32_FROM_TEB(Teb)->NtTib.StackLimit = PtrToUlong(StackLimit);
        else
#endif
            Teb->NtTib.StackLimit = StackLimit;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* The thread keeps the old limit in its TEB */
        NOTHING;
    }
    _SEH2_END;
}

static
NTSTATUS
NTAPI
MiCheckForUserStackOverflow(IN PVOID Address,
                            IN PVOID TrapInformation)
{
    PETHREAD CurrentThread = PsGetCurrentThread();
    PVOID StackBase, DeallocationStack, NextStackAddress;
    SIZE_T GuaranteedSize, StackSize, RegionSize;
    PVOID GuardAddress, LowestGuard;
    ULONG GuardCount, GuardPages;
    BOOLEAN CommitFailed, GuestStack;
    NTSTATUS Status;

    /* Do we own the address space lock? */
    if (CurrentThread->AddressSpaceOwner == 1)
    {
        /* This isn't valid */
        DPRINT1("Process owns address space lock\n");
        ASSERT(KeAreAllApcsDisabled() == TRUE);
        return STATUS_GUARD_PAGE_VIOLATION;
    }

    /* Are we attached? */
    if (KeIsAttachedProcess())
    {
        /* This isn't valid */
        DPRINT1("Process is attached\n");
        return STATUS_GUARD_PAGE_VIOLATION;
    }

    /* Read the current settings; when the TEB cannot be read the stack is not known, and this is any guard page */
    if (!MiReadUserStackBounds(CurrentThread, Address, &StackBase, &DeallocationStack, &GuaranteedSize, &GuestStack))
    {
        DPRINT1("The TEB of the thread cannot be read\n");
        return STATUS_GUARD_PAGE_VIOLATION;
    }
    DPRINT("Handling guard page fault with Stacks Addresses 0x%p and 0x%p, guarantee: %lx\n",
            StackBase, DeallocationStack, GuaranteedSize);

    /* Does this faulting stack address actually exist in the stack? */
    if ((Address >= StackBase) || (Address < DeallocationStack))
    {
        /* That's odd... */
        DPRINT1("Faulting address outside of stack bounds. Address=%p, StackBase=%p, DeallocationStack=%p\n",
                Address, StackBase, DeallocationStack);
        return STATUS_GUARD_PAGE_VIOLATION;
    }

    /*
     * The guarantee is the stack space left to the handler when the
     * overflow is raised. The TEB is writable from user mode, so do not
     * let it exceed the stack reservation.
     */
    StackSize = (ULONG_PTR)StackBase - (ULONG_PTR)PAGE_ALIGN(DeallocationStack);
    GuaranteedSize = ROUND_TO_PAGES(min(GuaranteedSize, StackSize));

    /* This is where the stack will start now */
    NextStackAddress = (PVOID)((ULONG_PTR)PAGE_ALIGN(Address) - PAGE_SIZE);

    /* Is there room for the guard page, the guarantee and the last pages? */
    if (((ULONG_PTR)PAGE_ALIGN(Address) - (ULONG_PTR)PAGE_ALIGN(DeallocationStack)) <=
        (MI_USER_STACK_END_PAGES * PAGE_SIZE + GuaranteedSize))
    {
        /* There is not -- give the rest of the stack but its last page to the handler */
        DPRINT1("Close to our death...\n");

        /* Calculate the next memory address */
        NextStackAddress = (PVOID)((ULONG_PTR)PAGE_ALIGN(DeallocationStack) + PAGE_SIZE);

        /* Commit everything below the faulting page, which is committed already */
        if ((ULONG_PTR)PAGE_ALIGN(Address) > (ULONG_PTR)NextStackAddress)
        {
            RegionSize = (ULONG_PTR)PAGE_ALIGN(Address) - (ULONG_PTR)NextStackAddress;
            Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                             &NextStackAddress,
                                             0,
                                             &RegionSize,
                                             MEM_COMMIT,
                                             PAGE_READWRITE);
        }
        else
        {
            Status = STATUS_SUCCESS;
        }

        if (NT_SUCCESS(Status))
        {
            /* Success! */
            MiWriteUserStackLimit(CurrentThread, GuestStack, NextStackAddress);
        }
        else
        {
            DPRINT1("Failed to allocate memory\n");
        }

        return STATUS_STACK_OVERFLOW;
    }

    /*
     * A hit on any guard page, also one above the stack limit (a page below it
     * was hit first, the stack can be probed out of order), moves the limit to
     * the hit page and arms the pages below it again, as on Windows. The pages
     * between stay committed.
     */
    /* FIXME: FLG_DISABLE_STACK_EXTENSION (in the PEB, user memory) is not handled */

    /* Update the stack limit */
    MiWriteUserStackLimit(CurrentThread, GuestStack, (PVOID)((ULONG_PTR)NextStackAddress + PAGE_SIZE));

    /* Now move the guard page to the next page */
    RegionSize = PAGE_SIZE;
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                     &NextStackAddress,
                                     0,
                                     &RegionSize,
                                     MEM_COMMIT,
                                     PAGE_READWRITE | PAGE_GUARD);
    if ((NT_SUCCESS(Status) || (Status == STATUS_ALREADY_COMMITTED)))
    {
        /*
         * Arm the rest of the guard region below the first guard page. The
         * pages that must stay free for the guarantee and the last page are
         * not guarded, so a stack overflow is still raised from the same
         * place as with one guard page. The first page is armed already, and
         * if arming the others fails the stack just has a shorter region.
         */
        LowestGuard = (PVOID)((ULONG_PTR)PAGE_ALIGN(DeallocationStack) +
                              MI_USER_STACK_END_PAGES * PAGE_SIZE + GuaranteedSize);
        GuardPages = MI_USER_STACK_GUARD_PAGES;
        CommitFailed = FALSE;
        for (GuardCount = 1; GuardCount < GuardPages; GuardCount++)
        {
            GuardAddress = (PVOID)((ULONG_PTR)NextStackAddress - GuardCount * PAGE_SIZE);
            if (GuardAddress < LowestGuard) break;

            RegionSize = PAGE_SIZE;
            Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                             &GuardAddress,
                                             0,
                                             &RegionSize,
                                             MEM_COMMIT,
                                             PAGE_READWRITE | PAGE_GUARD);
            if (!NT_SUCCESS(Status) && (Status != STATUS_ALREADY_COMMITTED))
            {
                CommitFailed = TRUE;
                break;
            }
        }

        if (CommitFailed)
        {
            /*
             * The commit limit stops the guard region from being armed in full. The stack would run out of
             * committed pages at the next guard page, and the exception dispatch of the thread (the kernel
             * writes the context below the stack pointer, ntdll then runs the handlers there) needs committed
             * pages below it. So raise the overflow now, with the guard pages that are armed given to the
             * dispatch as ordinary stack: they are committed already and cost nothing more.
             */
            GuardAddress = (PVOID)((ULONG_PTR)NextStackAddress - (GuardCount - 1) * PAGE_SIZE);
            RegionSize = GuardCount * PAGE_SIZE;
            Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                             &GuardAddress,
                                             0,
                                             &RegionSize,
                                             MEM_COMMIT,
                                             PAGE_READWRITE);
            if (NT_SUCCESS(Status) || (Status == STATUS_ALREADY_COMMITTED))
            {
                MiWriteUserStackLimit(CurrentThread, GuestStack,
                                      (PVOID)((ULONG_PTR)NextStackAddress - (GuardCount - 1) * PAGE_SIZE));
            }
            DPRINT1("Guard region cannot be armed in full: stack overflow with %lu pages left\n", GuardCount);
            return STATUS_STACK_OVERFLOW;
        }

        /* We did it! */
        DPRINT("Guard page handled successfully for %p\n", Address);
        return STATUS_PAGE_FAULT_GUARD_PAGE;
    }

    /* Fail, we couldn't move the guard page. The commit limit is an ordinary
       condition (not even a page could be committed): the thread gets the
       stack overflow exception */
    DPRINT1("Guard page failure: %lx\n", Status);
    return STATUS_STACK_OVERFLOW;
}

FORCEINLINE
BOOLEAN
MiIsAccessAllowed(
    _In_ ULONG ProtectionMask,
    _In_ BOOLEAN Write,
    _In_ BOOLEAN Execute)
{
    #define _BYTE_MASK(Bit0, Bit1, Bit2, Bit3, Bit4, Bit5, Bit6, Bit7) \
        (Bit0) | ((Bit1) << 1) | ((Bit2) << 2) | ((Bit3) << 3) | \
        ((Bit4) << 4) | ((Bit5) << 5) | ((Bit6) << 6) | ((Bit7) << 7)
    static const UCHAR AccessAllowedMask[2][2] =
    {
        {   // Protect 0  1  2  3  4  5  6  7
            _BYTE_MASK(0, 1, 1, 1, 1, 1, 1, 1), // READ
            _BYTE_MASK(0, 0, 1, 1, 0, 0, 1, 1), // EXECUTE READ
        },
        {
            _BYTE_MASK(0, 0, 0, 0, 1, 1, 1, 1), // WRITE
            _BYTE_MASK(0, 0, 0, 0, 0, 0, 1, 1), // EXECUTE WRITE
        }
    };

    /* We want only the lower access bits */
    ProtectionMask &= MM_PROTECT_ACCESS;

    /* Look it up in the table */
    return (AccessAllowedMask[Write != 0][Execute != 0] >> ProtectionMask) & 1;
}

static
NTSTATUS
NTAPI
MiAccessCheck(IN PMMPTE PointerPte,
              IN BOOLEAN StoreInstruction,
              IN KPROCESSOR_MODE PreviousMode,
              IN ULONG_PTR ProtectionMask,
              IN PVOID TrapFrame,
              IN BOOLEAN LockHeld)
{
    MMPTE TempPte;

    /* Check for invalid user-mode access */
    if ((PreviousMode == UserMode) && (PointerPte > MiHighestUserPte))
    {
        return STATUS_ACCESS_VIOLATION;
    }

    /* Capture the PTE -- is it valid? */
    TempPte = *PointerPte;
    if (TempPte.u.Hard.Valid)
    {
        /* Was someone trying to write to it? */
        if (StoreInstruction)
        {
            /* Is it writable?*/
            if (MI_IS_PAGE_WRITEABLE(&TempPte) ||
                MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
            {
                /* Then there's nothing to worry about */
                return STATUS_SUCCESS;
            }

            /* Oops! This isn't allowed */
            return STATUS_ACCESS_VIOLATION;
        }

        /* Someone was trying to read from a valid PTE, that's fine too */
        return STATUS_SUCCESS;
    }

    /* Check if the protection on the page allows what is being attempted */
    if (!MiIsAccessAllowed(ProtectionMask, StoreInstruction, FALSE))
    {
        return STATUS_ACCESS_VIOLATION;
    }

    /* Check if this is a guard page */
    if ((ProtectionMask & MM_PROTECT_SPECIAL) == MM_GUARDPAGE)
    {
        ASSERT(ProtectionMask != MM_DECOMMIT);

        /* Attached processes can't expand their stack */
        if (KeIsAttachedProcess()) return STATUS_ACCESS_VIOLATION;

        /* A page of a pagefile-backed view keeps pointing to its prototype PTE: only the protection changes here,
           the caller updates the protection table of the view */
        ASSERT((TempPte.u.Soft.Prototype == 0) || (TempPte.u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED));

        /* Remove the guard page bit, and return a guard page violation */
        if (!TempPte.u.Soft.Prototype && TempPte.u.Soft.Transition)
        {
            /*
             * PTE-1: a transition PTE (a resident page made PAGE_GUARD) can become a
             * page-file PTE under the PFN lock alone (NitroPager repurpose), and the
             * frame then belongs to someone else. Read it again under the PFN lock and
             * change nothing but the protection, which is the same field in both forms.
             * The working set lock the caller holds keeps it from becoming valid.
             */
            KIRQL OldIrql = MiAcquirePfnLock();

            TempPte = *PointerPte;
            ASSERT(TempPte.u.Hard.Valid == 0);
            ASSERT(TempPte.u.Soft.Prototype == 0);
            TempPte.u.Soft.Protection = ProtectionMask & ~MM_GUARDPAGE;
            ASSERT(TempPte.u.Long != 0);
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            MiReleasePfnLock(OldIrql);
            return STATUS_GUARD_PAGE_VIOLATION;
        }

        TempPte.u.Soft.Protection = ProtectionMask & ~MM_GUARDPAGE;
        ASSERT(TempPte.u.Long != 0);
        MI_WRITE_INVALID_PTE(PointerPte, TempPte);
        return STATUS_GUARD_PAGE_VIOLATION;
    }

    /* Nothing to do */
    return STATUS_SUCCESS;
}

static
PMMPTE
NTAPI
MiCheckVirtualAddress(IN PVOID VirtualAddress,
                      OUT PULONG ProtectCode,
                      OUT PMMVAD *ProtoVad)
{
    PMMVAD Vad;
    PMMPTE PointerPte;

    /* No prototype/section support for now */
    *ProtoVad = NULL;

    /* User or kernel fault? */
    if (VirtualAddress <= MM_HIGHEST_USER_ADDRESS)
    {
        /* Special case for shared data */
        if (PAGE_ALIGN(VirtualAddress) == (PVOID)MM_SHARED_USER_DATA_VA)
        {
            /* It's a read-only page */
            *ProtectCode = MM_READONLY;
            return MmSharedUserDataPte;
        }

        /* Find the VAD, it might not exist if the address is bogus */
        Vad = MiLocateAddress(VirtualAddress);
        if (!Vad)
        {
            /* Bogus virtual address */
            *ProtectCode = MM_NOACCESS;
            return NULL;
        }

        /* ReactOS does not handle physical memory VADs yet */
        ASSERT(Vad->u.VadFlags.VadType != VadDevicePhysicalMemory);

        /* Check if it's a section, or just an allocation */
        if (Vad->u.VadFlags.PrivateMemory)
        {
            /* ReactOS does not handle AWE VADs yet */
            ASSERT(Vad->u.VadFlags.VadType != VadAwe);

            /* This must be a TEB/PEB VAD */
            if (Vad->u.VadFlags.MemCommit)
            {
                /* It's committed, so return the VAD protection */
                *ProtectCode = (ULONG)Vad->u.VadFlags.Protection;
            }
            else
            {
                /* It has not yet been committed, so return no access */
                *ProtectCode = MM_NOACCESS;
            }

            /* In both cases, return no PTE */
            return NULL;
        }
        else
        {
            /* ReactOS does not supoprt these VADs yet */
            ASSERT(Vad->u.VadFlags.VadType != VadImageMap);
            ASSERT(Vad->u2.VadFlags2.ExtendableFile == 0);

            /* Return the proto VAD */
            *ProtoVad = Vad;

            /* Get the prototype PTE for this page */
            PointerPte = (((ULONG_PTR)VirtualAddress >> PAGE_SHIFT) - Vad->StartingVpn) + Vad->FirstPrototypePte;
            ASSERT(PointerPte != NULL);
            ASSERT(PointerPte <= Vad->LastContiguousPte);

            /* Return the Prototype PTE and the protection this view gives the page */
            *ProtectCode = MiGetViewPageProtection(Vad, (ULONG_PTR)VirtualAddress >> PAGE_SHIFT, FALSE);
            return PointerPte;
        }
    }
    else if (MI_IS_PAGE_TABLE_ADDRESS(VirtualAddress))
    {
        /* This should never happen, as these addresses are handled by the double-maping */
        if (((PMMPTE)VirtualAddress >= MiAddressToPte(MmPagedPoolStart)) &&
            ((PMMPTE)VirtualAddress <= MmPagedPoolInfo.LastPteForPagedPool))
        {
            /* Fail such access */
            *ProtectCode = MM_NOACCESS;
            return NULL;
        }

        /* Return full access rights */
        *ProtectCode = MM_EXECUTE_READWRITE;
        return NULL;
    }
    else if (MI_IS_SESSION_ADDRESS(VirtualAddress))
    {
        /* ReactOS does not have an image list yet, so bail out to failure case */
        ASSERT(IsListEmpty(&MmSessionSpace->ImageList));
    }

    /* Default case -- failure */
    *ProtectCode = MM_NOACCESS;
    return NULL;
}

#if (_MI_PAGING_LEVELS == 2)
static
NTSTATUS
FASTCALL
MiCheckPdeForSessionSpace(IN PVOID Address)
{
    MMPTE TempPde;
    PMMPDE PointerPde;
    PVOID SessionAddress;
    ULONG Index;

    /* Is this a session PTE? */
    if (MI_IS_SESSION_PTE(Address))
    {
        /* Make sure the PDE for session space is valid */
        PointerPde = MiAddressToPde(MmSessionSpace);
        if (!PointerPde->u.Hard.Valid)
        {
            /* This means there's no valid session, bail out */
            DbgPrint("MiCheckPdeForSessionSpace: No current session for PTE %p\n",
                     Address);
            DbgBreakPoint();
            return STATUS_ACCESS_VIOLATION;
        }

        /* Now get the session-specific page table for this address */
        SessionAddress = MiPteToAddress(Address);
        PointerPde = MiAddressToPte(Address);
        if (PointerPde->u.Hard.Valid) return STATUS_WAIT_1;

        /* It's not valid, so find it in the page table array */
        Index = ((ULONG_PTR)SessionAddress - (ULONG_PTR)MmSessionBase) >> 22;
        TempPde.u.Long = MmSessionSpace->PageTables[Index].u.Long;
        if (TempPde.u.Hard.Valid)
        {
            /* The copy is valid, so swap it in */
            InterlockedExchange((PLONG)PointerPde, TempPde.u.Long);
            return STATUS_WAIT_1;
        }

        /* We don't seem to have allocated a page table for this address yet? */
        DbgPrint("MiCheckPdeForSessionSpace: No Session PDE for PTE %p, %p\n",
                 PointerPde->u.Long, SessionAddress);
        DbgBreakPoint();
        return STATUS_ACCESS_VIOLATION;
    }

    /* Is the address also a session address? If not, we're done */
    if (!MI_IS_SESSION_ADDRESS(Address)) return STATUS_SUCCESS;

    /* It is, so again get the PDE for session space */
    PointerPde = MiAddressToPde(MmSessionSpace);
    if (!PointerPde->u.Hard.Valid)
    {
        /* This means there's no valid session, bail out */
        DbgPrint("MiCheckPdeForSessionSpace: No current session for VA %p\n",
                    Address);
        DbgBreakPoint();
        return STATUS_ACCESS_VIOLATION;
    }

    /* Now get the PDE for the address itself */
    PointerPde = MiAddressToPde(Address);
    if (!PointerPde->u.Hard.Valid)
    {
        /* Do the swap, we should be good to go */
        Index = ((ULONG_PTR)Address - (ULONG_PTR)MmSessionBase) >> 22;
        PointerPde->u.Long = MmSessionSpace->PageTables[Index].u.Long;
        if (PointerPde->u.Hard.Valid) return STATUS_WAIT_1;

        /* We had not allocated a page table for this session address yet, fail! */
        DbgPrint("MiCheckPdeForSessionSpace: No Session PDE for VA %p, %p\n",
                 PointerPde->u.Long, Address);
        DbgBreakPoint();
        return STATUS_ACCESS_VIOLATION;
    }

    /* It's valid, so there's nothing to do */
    return STATUS_SUCCESS;
}

NTSTATUS
FASTCALL
MiCheckPdeForPagedPool(IN PVOID Address)
{
    PMMPDE PointerPde;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Check session PDE */
    if (MI_IS_SESSION_ADDRESS(Address)) return MiCheckPdeForSessionSpace(Address);
    if (MI_IS_SESSION_PTE(Address)) return MiCheckPdeForSessionSpace(Address);

    //
    // Check if this is a fault while trying to access the page table itself
    //
    if (MI_IS_SYSTEM_PAGE_TABLE_ADDRESS(Address))
    {
        //
        // Send a hint to the page fault handler that this is only a valid fault
        // if we already detected this was access within the page table range
        //
        PointerPde = (PMMPDE)MiAddressToPte(Address);
        Status = STATUS_WAIT_1;
    }
    else if (Address < MmSystemRangeStart)
    {
        //
        // This is totally illegal
        //
        return STATUS_ACCESS_VIOLATION;
    }
    else
    {
        //
        // Get the PDE for the address
        //
        PointerPde = MiAddressToPde(Address);
    }

    //
    // Check if it's not valid
    //
    if (PointerPde->u.Hard.Valid == 0)
    {
        //
        // Copy it from our double-mapped system page directory
        //
        InterlockedExchangePte(PointerPde,
                               MmSystemPagePtes[((ULONG_PTR)PointerPde & (SYSTEM_PD_SIZE - 1)) / sizeof(MMPTE)].u.Long);
    }

    //
    // Return status
    //
    return Status;
}
#else
NTSTATUS
FASTCALL
MiCheckPdeForPagedPool(IN PVOID Address)
{
    return STATUS_ACCESS_VIOLATION;
}
#endif

#if defined(_M_IX86) || defined(_M_AMD64)
/*
 * Per-processor mapping window for MiZeroPfn and MiCopyPfn: two system PTEs
 * per processor (slot 0: the page zeroed or the copy's destination, slot 1:
 * the copy's source), reserved by the processor on its first use.
 *
 * A slot is used only at DISPATCH_LEVEL, from its mapping to its unmapping,
 * so the thread cannot move to another processor and nothing else on the
 * processor can use the slot meanwhile: no DPC or thread runs before the
 * IRQL drops, and interrupt service routines never zero or copy pages. Only
 * the owning processor ever makes a slot valid, and it drops its own
 * translation (invlpg) as it unmaps it, so no processor holds a translation
 * of a slot that a later use could meet. The pages need no flush of the
 * other processors, as for the zero page thread's window (hypermap.c).
 *
 * The global system PTE path used before (and still used if a processor
 * cannot reserve its window) queues every release for a flush of all the
 * processors' TBs, one IPI round per 64 releases.
 */
static PMMPTE MiProcessorMappingPtes[MAXIMUM_PROCESSORS];

#define MI_MAPPING_SLOTS 2

/* Called at DISPATCH_LEVEL; NULL if the processor has no window */
static
PMMPTE
MiGetProcessorMappingPtes(VOID)
{
    ULONG Number = KeGetCurrentProcessorNumber();
    PMMPTE MappingPtes;

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);
    if (Number >= RTL_NUMBER_OF(MiProcessorMappingPtes))
        return NULL;

    MappingPtes = MiProcessorMappingPtes[Number];
    if (MappingPtes == NULL)
    {
        /* Free system PTEs carry no translation on any processor: a release
           reaches the free list only after the TB flush that covers it */
        MappingPtes = MiReserveSystemPtes(MI_MAPPING_SLOTS, SystemPteSpace);
        MiProcessorMappingPtes[Number] = MappingPtes;
    }
    return MappingPtes;
}
#endif

/* A valid kernel PTE for the page with the caching type it is used with */
static
MMPTE
MiMakeMappingPte(
    _In_ PFN_NUMBER PageFrameNumber,
    _In_ MI_PFN_CACHE_ATTRIBUTE CacheAttribute)
{
    MMPTE TempPte;

    TempPte = ValidKernelPte;
    TempPte.u.Hard.PageFrameNumber = PageFrameNumber;

    if (CacheAttribute == MiWriteCombined)
    {
        /* Write combining, no caching */
        MI_MAKE_PTE_WRITE_COMBINE(&TempPte);
    }
    else if (CacheAttribute == MiNonCached)
    {
        /* Disable caching */
        MI_MAKE_PTE_NON_CACHED(&TempPte);
    }
    return TempPte;
}

#if defined(_M_IX86) || defined(_M_AMD64)
FORCEINLINE
PVOID
MiMapProcessorSlot(
    _In_ PMMPTE SlotPte,
    _In_ MMPTE TempPte)
{
    PVOID Address = MiPteToAddress(SlotPte);

    MI_WRITE_VALID_PTE(SlotPte, TempPte);
#ifdef _X86PAE_
    /* The 8-byte PTE is written in two halves: drop a translation this
       processor may have fetched between them */
    KxFlushSingleCurrentTb(Address);
#endif
    return Address;
}

FORCEINLINE
VOID
MiUnmapProcessorSlot(
    _In_ PMMPTE SlotPte)
{
    MI_ERASE_PTE(SlotPte);
    KxFlushSingleCurrentTb(MiPteToAddress(SlotPte));
}
#endif

VOID
NTAPI
MiZeroPfn(IN PFN_NUMBER PageFrameNumber)
{
    PMMPTE ZeroPte;
    MMPTE TempPte;
    PMMPFN Pfn1;
    PVOID ZeroAddress;
#if defined(_M_IX86) || defined(_M_AMD64)
    KIRQL OldIrql;
#endif

    /* Get the PFN for this page */
    Pfn1 = MiGetPfnEntry(PageFrameNumber);
    ASSERT(Pfn1);

    /* Initialize the PTE for it, with the caching type the page is used with */
    TempPte = MiMakeMappingPte(PageFrameNumber, Pfn1->u3.e1.CacheAttribute);

#if defined(_M_IX86) || defined(_M_AMD64)
    /* Zero through this processor's window: no TB flush on the others */
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    ZeroPte = MiGetProcessorMappingPtes();
    if (ZeroPte != NULL)
    {
        ZeroAddress = MiMapProcessorSlot(&ZeroPte[0], TempPte);
        KeZeroPages(ZeroAddress, PAGE_SIZE);
        MiUnmapProcessorSlot(&ZeroPte[0]);
        KeLowerIrql(OldIrql);
        return;
    }
    KeLowerIrql(OldIrql);
#endif

    /* Grab a system PTE we can use to zero the page */
    ZeroPte = MiReserveSystemPtes(1, SystemPteSpace);
    ASSERT(ZeroPte);

    /* Make the system PTE valid with our PFN */
    MI_WRITE_VALID_PTE(ZeroPte, TempPte);

    /* Get the address it maps to, and zero it out */
    ZeroAddress = MiPteToAddress(ZeroPte);
    KeZeroPages(ZeroAddress, PAGE_SIZE);

    /* Now get rid of it */
    MiReleaseSystemPtes(ZeroPte, 1, SystemPteSpace);
}

VOID
NTAPI
MiCopyPfn(
    _In_ PFN_NUMBER DestPage,
    _In_ PFN_NUMBER SrcPage)
{
    PMMPTE SysPtes;
    MMPTE DestPte, SrcPte;
    PMMPFN DestPfn, SrcPfn;
    PVOID DestAddress;
    const VOID* SrcAddress;
#if defined(_M_IX86) || defined(_M_AMD64)
    KIRQL OldIrql;
#endif

    /* Get the PFNs */
    DestPfn = MiGetPfnEntry(DestPage);
    ASSERT(DestPfn);
    SrcPfn = MiGetPfnEntry(SrcPage);
    ASSERT(SrcPfn);

    /* Initialize the PTEs, with the caching type each page is used with */
    DestPte = MiMakeMappingPte(DestPage, DestPfn->u3.e1.CacheAttribute);
    SrcPte = MiMakeMappingPte(SrcPage, SrcPfn->u3.e1.CacheAttribute);

#if defined(_M_IX86) || defined(_M_AMD64)
    /* Copy through this processor's window: no TB flush on the others */
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    SysPtes = MiGetProcessorMappingPtes();
    if (SysPtes != NULL)
    {
        DestAddress = MiMapProcessorSlot(&SysPtes[0], DestPte);
        SrcAddress = MiMapProcessorSlot(&SysPtes[1], SrcPte);
        RtlCopyMemory(DestAddress, SrcAddress, PAGE_SIZE);
        MiUnmapProcessorSlot(&SysPtes[1]);
        MiUnmapProcessorSlot(&SysPtes[0]);
        KeLowerIrql(OldIrql);
        return;
    }
    KeLowerIrql(OldIrql);
#endif

    /* Grab 2 system PTEs */
    SysPtes = MiReserveSystemPtes(2, SystemPteSpace);
    ASSERT(SysPtes);

    /* Make the system PTEs valid with our PFNs */
    MI_WRITE_VALID_PTE(&SysPtes[0], DestPte);
    MI_WRITE_VALID_PTE(&SysPtes[1], SrcPte);

    /* Get the addresses and perform the copy */
    DestAddress = MiPteToAddress(&SysPtes[0]);
    SrcAddress = MiPteToAddress(&SysPtes[1]);
    RtlCopyMemory(DestAddress, SrcAddress, PAGE_SIZE);

    /* Now get rid of it */
    MiReleaseSystemPtes(SysPtes, 2, SystemPteSpace);
}

/*
 * Free pages that a demand-zero fault on a user address leaves to requests
 * that cannot wait for more: page tables brought in under an address space
 * lock (a view fault, NtAllocateVirtualMemory), pool, faults of threads that
 * own an address space lock. Windows does the same in
 * MiEnsureAvailablePageOrWait: below MM_HIGH_LIMIT an ordinary fault waits,
 * a privileged one may take the last pages. Without the band, a process that
 * keeps faulting in new pages takes every page the balancer frees, and a
 * lock holder, which may not wait for the balancer, runs out of its bounded
 * retries and fails a page table (bugcheck 0x7A) or a probe. Kept below the
 * balancer's own floor (MiMinimumAvailablePages, 256), so one balancer pass
 * lets the waiting fault go on.
 */
#define MI_DEMAND_ZERO_FAULT_RESERVE 128

/*
 * NitroPager (flag >= 1): a waitable user fault also leaves this many pages
 * to paging I/O (the writer's IRP, file system and miniport allocations,
 * completion work), on top of the band above, and counts the pages that can
 * really be handed out (free, zeroed, private standby). Start value, checked
 * by the soak's reserve low-water counter (design 3.7).
 */
#define MI_PAGER_PAGING_RESERVE 128

BOOLEAN
MiUserFaultMustLeavePages(VOID)
{
    /*
     * Without a paging file the pager frees nothing: the old test. NitroPagerDebug 0x800 (A/B tests of the
     * fault floor): the old test with the pager on as well
     */
    if ((MiNitroPagerMode == 0) || (MmNumberOfPagingFiles == 0) || (MiNitroPagerDebug & MI_PAGER_DEBUG_OLD_FAULT_FLOOR))
        return (MmAvailablePages < MI_DEMAND_ZERO_FAULT_RESERVE);
    C_ASSERT(MI_DEMAND_ZERO_FAULT_RESERVE + MI_PAGER_PAGING_RESERVE == MI_PAGER_WAITABLE_FLOOR);
    return (MiGetUsablePageCount() < MI_PAGER_WAITABLE_FLOOR);
}

BOOLEAN
MiCanFaultWaitForPages(VOID)
{
    /* Critical processes and the System process may take the last pages: they must not stall for an application */
    if (MiIsCriticalProcess(PsGetCurrentProcess()))
        return FALSE;

    /*
     * Same predicate as the wait itself (MmRebalanceMemoryConsumersAndWait):
     * a fault that cannot wait for the balancer must not be refused pages.
     * The fault's own working set lock is released when the fault returns
     * STATUS_NO_MEMORY, before the wait, so it does not count here.
     */
    return MiThreadCanWaitForBalancer(TRUE);
}

static
NTSTATUS
NTAPI
MiResolveDemandZeroFault(IN PVOID Address,
                         IN PMMPTE PointerPte,
                         IN ULONG Protection,
                         IN PEPROCESS Process,
                         IN KIRQL OldIrql)
{
    PFN_NUMBER PageFrameNumber = 0;
    MMPTE TempPte;
    BOOLEAN NeedZero = FALSE, HaveLock = FALSE;
    ULONG Color;
    PMMPFN Pfn1;
    DPRINT("ARM3 Demand Zero Page Fault Handler for address: %p in process: %p\n",
            Address,
            Process);

    /* Must currently only be called by paging path */
    if ((Process > HYDRA_PROCESS) && (OldIrql == MM_NOIRQL))
    {
        /* Sanity check */
        ASSERT(MI_IS_PAGE_TABLE_ADDRESS(PointerPte));

        /* No forking yet */
        ASSERT(Process->ForkInProgress == NULL);

        /* Get process color */
        Color = MI_GET_NEXT_PROCESS_COLOR(Process);
        ASSERT(Color != 0xFFFFFFFF);

        /* We'll need a zero page */
        NeedZero = TRUE;
    }
    else
    {
        /* Check if we need a zero page */
        NeedZero = (OldIrql != MM_NOIRQL);

        /* Session-backed image views must be zeroed */
        if ((Process == HYDRA_PROCESS) &&
            ((MI_IS_SESSION_IMAGE_ADDRESS(Address)) ||
             ((Address >= MiSessionViewStart) && (Address < MiSessionSpaceWs))))
        {
            NeedZero = TRUE;
        }

        /* Hardcode unknown color */
        Color = 0xFFFFFFFF;
    }

    /* Check if the PFN database should be acquired */
    if (OldIrql == MM_NOIRQL)
    {
        /* Acquire it and remember we should release it after */
        OldIrql = MiAcquirePfnLock();
        HaveLock = TRUE;

        /* A user page whose fault can wait leaves the last pages to those that cannot (MmAccessFault waits and retries) */
        if ((Address <= MM_HIGHEST_USER_ADDRESS) &&
            MiUserFaultMustLeavePages() &&
            MiCanFaultWaitForPages())
        {
            MiReleasePfnLock(OldIrql);
            return STATUS_NO_MEMORY;
        }
    }

    /* We either manually locked the PFN DB, or already came with it locked */
    MI_ASSERT_PFN_LOCK_HELD();
    ASSERT(PointerPte->u.Hard.Valid == 0);

    /* Assert we have enough pages */
    //ASSERT(MmAvailablePages >= 32);

#if MI_TRACE_PFNS
    if (UserPdeFault) MI_SET_USAGE(MI_USAGE_PAGE_TABLE);
    if (!UserPdeFault) MI_SET_USAGE(MI_USAGE_DEMAND_ZERO);
#endif
    if (Process == HYDRA_PROCESS) MI_SET_PROCESS2("Hydra");
    else if (Process) MI_SET_PROCESS2(Process->ImageFileName);
    else MI_SET_PROCESS2("Kernel Demand 0");

    /* Do we need a zero page? */
    if (Color != 0xFFFFFFFF)
    {
        /* Try to get one, if we couldn't grab a free page and zero it */
        PageFrameNumber = MiRemoveZeroPageSafe(Color);
        if (!PageFrameNumber)
        {
            /* We'll need a free page and zero it manually */
            PageFrameNumber = MiRemoveAnyPage(Color);
            NeedZero = TRUE;
        }
        else
        {
            /* Page guaranteed to be zero-filled */
            NeedZero = FALSE;
        }
    }
    else
    {
        /* Get a color, and see if we should grab a zero or non-zero page */
        Color = MI_GET_NEXT_COLOR();
        if (!NeedZero)
        {
            /* Process or system doesn't want a zero page, grab anything */
            PageFrameNumber = MiRemoveAnyPage(Color);
        }
        else
        {
            /* System wants a zero page, obtain one */
            PageFrameNumber = MiRemoveZeroPage(Color);
            /* No need to zero-fill it */
            NeedZero = FALSE;
        }
    }

    if (PageFrameNumber == 0)
    {
        MiReleasePfnLock(OldIrql);
        return STATUS_NO_MEMORY;
    }

    /* Initialize it */
    MiInitializePfn(PageFrameNumber, PointerPte, TRUE);

    /* Increment demand zero faults */
    KeGetCurrentPrcb()->MmDemandZeroCount++;

    /* Do we have the lock? */
    if (HaveLock)
    {
        /* Release it */
        MiReleasePfnLock(OldIrql);

        /* Update performance counters */
        if (Process > HYDRA_PROCESS) Process->NumberOfPrivatePages++;
    }

    /* A previous owner's write-back system PTE must be gone before the page is mapped another way */
    if (MI_PFN_ELEMENT(PageFrameNumber)->u3.e1.CacheAttribute != MiCached)
        MiFlushReleasedSystemPtesBeforeUncachedMapping();

    /* Zero the page if need be */
    if (NeedZero) MiZeroPfn(PageFrameNumber);

    /* Fault on user PDE, or fault on user PTE? */
    if (PointerPte <= MiHighestUserPte)
    {
        /* User fault, build a user PTE */
        MI_MAKE_HARDWARE_PTE_USER(&TempPte,
                                  PointerPte,
                                  Protection,
                                  PageFrameNumber);
    }
    else
    {
        /* This is a user-mode PDE, create a kernel PTE for it */
        MI_MAKE_HARDWARE_PTE(&TempPte,
                             PointerPte,
                             Protection,
                             PageFrameNumber);
    }

    /* Set it dirty if it's a writable page */
    if (MI_IS_PAGE_WRITEABLE(&TempPte)) MI_MAKE_DIRTY_PAGE(&TempPte);

    /* A page of a write watch allocation becomes valid armed */
    MiWriteWatchArmNewPte(Address, PointerPte, &TempPte);

    /* Write it */
    MI_WRITE_VALID_PTE(PointerPte, TempPte);

    /* Did we manually acquire the lock */
    if (HaveLock)
    {
        /* Get the PFN entry */
        Pfn1 = MI_PFN_ELEMENT(PageFrameNumber);

        /* Windows does these sanity checks */
        ASSERT(Pfn1->u1.Event == 0);
        ASSERT(Pfn1->u3.e1.PrototypePte == 0);
    }

    //
    // It's all good now
    //
    DPRINT("Demand zero page has now been paged in\n");
    return STATUS_PAGE_FAULT_DEMAND_ZERO;
}

static
NTSTATUS
NTAPI
MiCompleteProtoPteFault(IN BOOLEAN StoreInstruction,
                        IN PVOID Address,
                        IN PMMPTE PointerPte,
                        IN PMMPTE PointerProtoPte,
                        IN KIRQL OldIrql,
                        IN PMMPFN* LockedProtoPfn)
{
    MMPTE TempPte;
    PMMPTE OriginalPte, PageTablePte;
    ULONG_PTR Protection;
    PFN_NUMBER PageFrameIndex;
    PMMPFN Pfn1, Pfn2;
    BOOLEAN OriginalProtection, DirtyPage;

    /* Must be called with an valid prototype PTE, with the PFN lock held */
    MI_ASSERT_PFN_LOCK_HELD();
    ASSERT(PointerProtoPte->u.Hard.Valid == 1);

    /* Get the page */
    PageFrameIndex = PFN_FROM_PTE(PointerProtoPte);

    /* Get the PFN entry and set it as a prototype PTE */
    Pfn1 = MiGetPfnEntry(PageFrameIndex);
    Pfn1->u3.e1.PrototypePte = 1;

    /* Increment the share count for the page table */
    PageTablePte = MiAddressToPte(PointerPte);
    Pfn2 = MiGetPfnEntry(PageTablePte->u.Hard.PageFrameNumber);
    Pfn2->u2.ShareCount++;

    /* Check where we should be getting the protection information from */
    if (PointerPte->u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)
    {
        /* Get the protection from the PTE, there's no real Proto PTE data */
        Protection = PointerPte->u.Soft.Protection;

        /* Remember that we did not use the proto protection */
        OriginalProtection = FALSE;
    }
    else
    {
        /* Get the protection from the original PTE link */
        OriginalPte = &Pfn1->OriginalPte;
        Protection = OriginalPte->u.Soft.Protection;

        /* Remember that we used the original protection */
        OriginalProtection = TRUE;
    }

    /*
     * A write to a page this mapping cannot write does not dirty it: the PTE built below is read-only and the write
     * faults again on it. With the protection taken from the PTE this happens to a page of a pagefile-backed view
     * whose mapping a protection change removed (no access) and gave back read-only while a write that had faulted
     * on the earlier translation waited for the working set lock
     */
    if ((StoreInstruction) && !(Protection & MM_READWRITE))
    {
        /* Clear the flag */
        StoreInstruction = 0;
    }

    /* Check if this was a write on a non-COW page. The page of a pagefile-backed section has a demand-zero original
       PTE (that of the segment), the page of a mapped file one that points to the file */
    DirtyPage = FALSE;
    if ((StoreInstruction) && ((Protection & MM_WRITECOPY) != MM_WRITECOPY))
    {
        /* Then the page should be marked dirty */
        DirtyPage = TRUE;
    }

    /* Did we get a locked incoming PFN? */
    if (*LockedProtoPfn)
    {
        /* Drop a reference */
        ASSERT((*LockedProtoPfn)->u3.e2.ReferenceCount >= 1);
        MiDereferencePfnAndDropLockCount(*LockedProtoPfn);
        *LockedProtoPfn = NULL;
    }

    /* Release the PFN lock */
    MiReleasePfnLock(OldIrql);

    /* Remove special/caching bits */
    Protection &= ~MM_PROTECT_SPECIAL;

    /* Setup caching */
    if (Pfn1->u3.e1.CacheAttribute == MiWriteCombined)
    {
        /* Write combining, no caching */
        MI_MAKE_PTE_WRITE_COMBINE(&TempPte);
    }
    else if (Pfn1->u3.e1.CacheAttribute == MiNonCached)
    {
        /* Disable caching */
        MI_MAKE_PTE_NON_CACHED(&TempPte);
    }

    /* Check if this is a kernel or user address */
    if (Address < MmSystemRangeStart)
    {
        /* Build the user PTE */
        MI_MAKE_HARDWARE_PTE_USER(&TempPte, PointerPte, Protection, PageFrameIndex);
    }
    else
    {
        /* Build the kernel PTE */
        MI_MAKE_HARDWARE_PTE(&TempPte, PointerPte, Protection, PageFrameIndex);
    }

    /* Set the dirty flag if needed */
    if (DirtyPage) MI_MAKE_DIRTY_PAGE(&TempPte);

    /* Write the PTE */
    MI_WRITE_VALID_PTE(PointerPte, TempPte);

    /* Reset the protection if needed */
    if (OriginalProtection) Protection = MM_ZERO_ACCESS;

    /* Return success */
    ASSERT(PointerPte == MiAddressToPte(Address));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
MiResolvePageFileFault(_In_ BOOLEAN StoreInstruction,
                       _In_ PVOID FaultingAddress,
                       _In_ PMMPTE PointerPte,
                       _In_ PEPROCESS CurrentProcess,
                       _In_ BOOLEAN UserTrap,
                       _Inout_ KIRQL *OldIrql)
{
    PETHREAD Thread = PsGetCurrentThread();
    ULONG Color;
    PFN_NUMBER Page;
    NTSTATUS Status;
    MMPTE PageFilePte = *PointerPte, TempPte;
    PMMPFN Pfn1;
    PKEVENT Event;
    ULONG PageFileIndex = (ULONG)PageFilePte.u.Soft.PageFileLow;
    ULONG_PTR Slot = MI_PAGEFILE_PTE_SLOT(&PageFilePte);
    ULONG Protection = (ULONG)PageFilePte.u.Soft.Protection;
    ULONG Owner, Found = 0;
    BOOLEAN Resource;
    /* The pages of the read live in its MDL: one page array on the fault's stack, not two */
    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) UCHAR MdlBase[sizeof(MDL) + MI_PAGER_READ_CLUSTER_MAX * sizeof(PFN_NUMBER)];
    PMDL Mdl = (PMDL)MdlBase;
    PPFN_NUMBER Pages = MmGetMdlPfnArray(Mdl);
    ULONG Count = 1, i;
    BOOLEAN FaultInjected = FALSE, Retried = FALSE;

    /*
     * NitroPager P0: a private page that was paged out. The working set lock
     * is held across the read (no collided fault on a private PTE then);
     * the PFN lock is held on entry and on return.
     */
    ASSERT(CurrentProcess > HYDRA_PROCESS);
    ASSERT(*OldIrql != MM_NOIRQL);
    ASSERT(MiNitroPagerMode != 0);

    MI_SET_USAGE(MI_USAGE_PAGE_FILE);
    MI_SET_PROCESS(CurrentProcess);

    /* We must hold the PFN lock */
    MI_ASSERT_PFN_LOCK_HELD();

    /* Some sanity checks */
    ASSERT(MI_IS_PAGEFILE_PTE(&PageFilePte));
    ASSERT(MiIsUserPageTablePte(PointerPte));

    /* A fault that can wait leaves the last pages to those that cannot (MmAccessFault waits and retries) */
    if ((FaultingAddress <= MM_HIGHEST_USER_ADDRESS) &&
        MiUserFaultMustLeavePages() &&
        MiCanFaultWaitForPages())
    {
        return STATUS_NO_MEMORY;
    }

    /*
     * A user-mode fault whose next page would be read with it, but whose read-ahead the margin would cut,
     * gives its locks back and waits for a balancer pass first, as a fault below the floor does. A process
     * that pages a large working set back in holds the usable pages at the margin with its own faults,
     * and the balancer can trim it only while none of its faults holds its working set lock (the lock
     * stays held across the read): without the wait, nearly every read was a single page, and a paging
     * request costs about the same for one page as for a cluster. Once per page-file read of the thread
     * (the read clears the flag): the retry goes on with whatever it finds.
     */
    if (UserTrap &&
        !Thread->PagerReadAheadWaited &&
        !(MiNitroPagerDebug & (MI_PAGER_DEBUG_NO_READAHEAD | MI_PAGER_DEBUG_NO_FAULT_WAIT)) &&
        (MiGetUsablePageCount() <= MI_PAGER_READAHEAD_WAIT_PAGES) &&
        !MiIsPteOnPdeBoundary(PointerPte + 1) &&
        MI_IS_PAGEFILE_PTE(PointerPte + 1) &&
        ((ULONG)PointerPte[1].u.Soft.PageFileLow == PageFileIndex) &&
        (MI_PAGEFILE_PTE_SLOT(PointerPte + 1) == Slot + 1) &&
        MiCanFaultWaitForPages())
    {
        Thread->PagerReadAheadWaited = 1;
        MiPagerCounters.ReadAheadWaits++;
        return STATUS_NO_MEMORY;
    }

    /* The slot must hold this PTE's data: never return another owner's page, or an unwritten one */
    Owner = MiPagerOwnerTagForPte(PointerPte);
    if (MiPagerTakeInjection(MI_PAGER_INJECT_TAG_MISMATCH, FaultingAddress) ||
        !MiCheckPageFileSlotTag(PageFileIndex, Slot, Owner, &Found))
    {
        MiPagerSlotProblem(MI_PAGER_TAG_MISMATCH_READ, PageFileIndex, Slot, Owner, Found);
        return STATUS_IN_PAGE_ERROR;
    }

    /* Get any page, it will be overwritten */
    Color = MI_GET_NEXT_PROCESS_COLOR(CurrentProcess);
    Page = MiRemoveAnyPage(Color);
    if (Page == 0)
    {
        return STATUS_NO_MEMORY;
    }

    /* Initialize this PFN: OriginalPte keeps the page-file PTE, the clean copy */
    MiInitializePfn(Page, PointerPte, FALSE);
    ASSERT(MI_IS_PAGEFILE_PTE(&MI_PFN_ELEMENT(Page)->OriginalPte));

    /* Sets the PFN as being in IO operation */
    Pfn1 = MI_PFN_ELEMENT(Page);
    ASSERT(Pfn1->u3.e1.ReadInProgress == 0);
    ASSERT(Pfn1->u3.e1.WriteInProgress == 0);
    Pfn1->u1.Event = NULL;
    Pfn1->u3.e1.ReadInProgress = 1;

    /* We must write the PTE now as the PFN lock will be released while performing the IO operation */
    MI_MAKE_TRANSITION_PTE(&TempPte, Page, Protection);
    MI_WRITE_INVALID_PTE(PointerPte, TempPte);
    Pages[0] = Page;

    /*
     * Read-ahead: the following PTEs of this page table whose copies are the next slots of this paging
     * file, with this protection and their own owner tag, are read in the same request (the writer gives
     * a cluster of pages consecutive slots, so pages written together come back together). They get
     * transition PTEs and pages being read, as this one; the working set lock, held across the read,
     * keeps the process's other faults, trims and frees away from them. Only with pages to spare.
     */
    if (!(MiNitroPagerDebug & MI_PAGER_DEBUG_NO_READAHEAD))
    {
        PMMPTE NextPte = PointerPte + 1;
        MMPTE NextPagePte;
        PFN_NUMBER NextPage;
        PMMPFN NextPfn;

        /*
         * Each page read ahead keeps the floor: the usable pages (free, zeroed, private standby) never drop
         * below the waitable floor plus the margin for it, whatever other faults do at the same time (all
         * under the PFN lock), so the pages a process creation, a paging write (its IRP and MDL) or a
         * fault that cannot wait needs are never taken for read-ahead.
         */
        while ((Count < MI_PAGER_READ_CLUSTER_MAX) &&
               !MiIsPteOnPdeBoundary(NextPte) &&
               (MiGetUsablePageCount() > MI_PAGER_WAITABLE_FLOOR + MI_PAGER_READAHEAD_MARGIN))
        {
            NextPagePte = *NextPte;
            if (!MI_IS_PAGEFILE_PTE(&NextPagePte) ||
                ((ULONG)NextPagePte.u.Soft.PageFileLow != PageFileIndex) ||
                (MI_PAGEFILE_PTE_SLOT(&NextPagePte) != Slot + Count) ||
                ((ULONG)NextPagePte.u.Soft.Protection != Protection) ||
                !MiCheckPageFileSlotTag(PageFileIndex, Slot + Count, MiPagerOwnerTagForPte(NextPte), &Found))
            {
                break;
            }
            NextPage = MiRemoveAnyPage(MI_GET_NEXT_PROCESS_COLOR(CurrentProcess));
            if (NextPage == 0)
                break;
            MiInitializePfn(NextPage, NextPte, FALSE);
            NextPfn = MI_PFN_ELEMENT(NextPage);
            ASSERT(MI_IS_PAGEFILE_PTE(&NextPfn->OriginalPte));
            NextPfn->u1.Event = NULL;
            NextPfn->u3.e1.ReadInProgress = 1;
            MI_MAKE_TRANSITION_PTE(&TempPte, NextPage, Protection);
            MI_WRITE_INVALID_PTE(NextPte, TempPte);
            Pages[Count++] = NextPage;
            NextPte++;
        }
    }

    /* Release the PFN lock while we proceed */
    MiReleasePfnLock(*OldIrql);

    /* Do the paging IO (test errors on the faulting page stand for a bad slot of its own) */
    if (MiPagerTakeInjection(MI_PAGER_INJECT_READ_ERROR, FaultingAddress))
    {
        Status = STATUS_DEVICE_DATA_ERROR;
        FaultInjected = TRUE;
    }
    else if (MiPagerTakeInjection(MI_PAGER_INJECT_READ_RESOURCES, FaultingAddress))
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        MiPagingIoStart();
        if (Count == 1)
            Status = MiReadPageFile(Page, PageFileIndex, Slot + 1);
        else
        {
            /* Test: a bad slot among the pages read ahead fails the whole cluster read */
            Status = STATUS_SUCCESS;
            for (i = 1; i < Count; i++)
            {
                if (MiPagerTakeInjection(MI_PAGER_INJECT_READAHEAD_ERROR,
                                         MiPteToAddress(MI_PFN_ELEMENT(Pages[i])->PteAddress)))
                {
                    Status = STATUS_DEVICE_DATA_ERROR;
                }
            }
            if (NT_SUCCESS(Status))
            {
                MmInitializeMdl(Mdl, NULL, Count * PAGE_SIZE);
                Status = MiReadPageFileCluster(Mdl, PageFileIndex, Slot);
            }
        }
        MiPagingIoDone();
    }

    /* This thread read (or tried to): its next fault may wait for read-ahead pages again */
    Thread->PagerReadAheadWaited = 0;

    /* Lock the PFN database again */
    *OldIrql = MiAcquirePfnLock();

    /*
     * The pages read ahead: on success they are clean pages in transition, as a page the writer wrote
     * and trimmed, and go to standby (a later fault is a transition fault). On failure their PTEs name
     * their slots again and the pages go back. A fault that waited on one of them (none can, while this
     * fault holds the working set lock, but as for the faulting page) is told, and starts over.
     */
    for (i = 1; i < Count; i++)
    {
        PMMPFN NextPfn = MI_PFN_ELEMENT(Pages[i]);
        PMMPTE NextPte = NextPfn->PteAddress;

        ASSERT(NextPfn->u3.e1.ReadInProgress == 1);
        NextPfn->u3.e1.ReadInProgress = 0;
        Event = NextPfn->u1.Event;
        NextPfn->u1.Event = NULL;
        if (NT_SUCCESS(Status))
        {
            MiDecrementShareCount(NextPfn, Pages[i]);
        }
        else
        {
            MI_WRITE_INVALID_PTE(NextPte, NextPfn->OriginalPte);
            MI_MAKE_SOFTWARE_PTE(&NextPfn->OriginalPte, Protection);
            MiDecrementShareCount(MiGetPfnEntry(NextPfn->u4.PteFrame), NextPfn->u4.PteFrame);
            MI_SET_PFN_DELETED(NextPfn);
            MiDecrementShareCount(NextPfn, Pages[i]);
        }
        if (Event != NULL)
            KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
    }

    /*
     * A failed cluster read does not tell which slot is bad: the faulting page alone is read again, so a
     * bad slot of a page read ahead never becomes the faulting thread's in-page error (the pages read ahead
     * are paged in by their own faults). Not for a shortage, which the fault waits for and retries, not
     * for a paging file that went away (no read of it can succeed), nor for a test error on the faulting
     * page itself.
     */
    if (!NT_SUCCESS(Status) && (Count > 1) && !FaultInjected &&
        (Status != STATUS_INSUFFICIENT_RESOURCES) && (Status != STATUS_NO_MEMORY) &&
        (Status != STATUS_FILE_INVALID))
    {
        MiReleasePfnLock(*OldIrql);
        MiPagingIoStart();
        Status = MiReadPageFile(Page, PageFileIndex, Slot + 1);
        MiPagingIoDone();
        *OldIrql = MiAcquirePfnLock();
        MiPagerCounters.ReadAheadRetries++;
        Retried = TRUE;
    }

    /* Only a cluster read that brought its pages in counts as read-ahead */
    if (NT_SUCCESS(Status) && (Count > 1) && !Retried)
    {
        MiPagerCounters.InPageClusterReads++;
        MiPagerCounters.InPagePrefetched += Count - 1;
    }

    /* Nobody should have changed that while we were not looking */
    ASSERT(Pfn1->u3.e1.ReadInProgress == 1);
    ASSERT(Pfn1->u3.e1.WriteInProgress == 0);
    Pfn1->u3.e1.ReadInProgress = 0;

    if (!NT_SUCCESS(Status))
    {
        /*
         * The data stays in the slot: the PTE names it again, and the page
         * goes back without releasing it. A shortage (an IRP, pool) is waited
         * for and retried; a device error is the faulting thread's in-page
         * error. Faults that waited retry and do their own read.
         */
        Resource = (Status == STATUS_INSUFFICIENT_RESOURCES) || (Status == STATUS_NO_MEMORY);
        if (!Resource)
            Pfn1->u4.InPageError = 1;
        MI_WRITE_INVALID_PTE(PointerPte, PageFilePte);

        Event = Pfn1->u1.Event;
        Pfn1->u1.Event = NULL;
        if (Event != NULL)
            KeSetEvent(Event, IO_NO_INCREMENT, FALSE);

        /* The slot belongs to the PTE again, not to this page */
        MI_MAKE_SOFTWARE_PTE(&Pfn1->OriginalPte, Protection);
        MiDecrementShareCount(MiGetPfnEntry(Pfn1->u4.PteFrame), Pfn1->u4.PteFrame);
        MI_SET_PFN_DELETED(Pfn1);
        MiDecrementShareCount(Pfn1, Page);

        if (Resource)
        {
            MiPagerCounters.InPageResourceRetries++;
            return STATUS_NO_MEMORY;
        }
        MiPagerCounters.InPageErrors++;

        /* The trap handler raises STATUS_IN_PAGE_ERROR with this status, unless it is one it maps otherwise */
        if ((Status == STATUS_ACCESS_VIOLATION) ||
            (Status == STATUS_GUARD_PAGE_VIOLATION) ||
            (Status == STATUS_STACK_OVERFLOW))
        {
            Status = STATUS_IN_PAGE_ERROR;
        }
        return Status;
    }

    /* And the PTE can finally be valid */
    MI_MAKE_HARDWARE_PTE_USER(&TempPte, PointerPte, Protection, Page);
    if (StoreInstruction && MI_IS_PAGE_WRITEABLE(&TempPte))
    {
        /* Written at once: the copy is stale */
        MI_MAKE_DIRTY_PAGE(&TempPte);
        MiMarkPfnDirty(Pfn1);
    }
    else if (MI_IS_PAGE_WRITEABLE(&TempPte) && MiPagerSlotsScarce())
    {
        /* Slots are scarce: the copy goes now, with those of the pages read with it (a whole run comes free) */
        MiMarkPfnDirty(Pfn1);
        MiPagerCounters.CopiesDropped++;
    }
    MiWriteWatchArmNewPte(FaultingAddress, PointerPte, &TempPte);
    MI_WRITE_VALID_PTE(PointerPte, TempPte);
    MiPagerCounters.InPageReads++;

    /* Did someone start to wait on us while we proceeded ? */
    Event = Pfn1->u1.Event;
    Pfn1->u1.Event = NULL;
    if (Event != NULL)
    {
        /* Tell them we're done */
        KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
    }

    return STATUS_PAGE_FAULT_PAGING_FILE;
}

/*
 * A page taken back from the standby or modified list into use keeps its
 * OriginalPte, which MiUnlinkPageFromList clears: for a prototype page it
 * holds the protection its PTE gets when the page goes into transition
 * again.
 */
static
VOID
MiUnlinkPageFromListKeepOriginalPte(IN PMMPFN Pfn1)
{
    MMPTE OriginalPte = Pfn1->OriginalPte;

    /* A page that a lock (VirtualLock or an MDL) kept referenced is on no list */
    if (Pfn1->u3.e1.PageLocation == TransitionPage)
    {
        ASSERT(Pfn1->u3.e2.ReferenceCount != 0);
        return;
    }

    MiUnlinkPageFromList(Pfn1);
    Pfn1->OriginalPte = OriginalPte;
}

static
NTSTATUS
NTAPI
MiResolveTransitionFault(IN BOOLEAN StoreInstruction,
                         IN PVOID FaultingAddress,
                         IN PMMPTE PointerPte,
                         IN PEPROCESS CurrentProcess,
                         IN KIRQL OldIrql,
                         OUT PKEVENT **InPageBlock)
{
    PFN_NUMBER PageFrameIndex;
    PMMPFN Pfn1;
    MMPTE TempPte;
    PMMPTE PointerToPteForProtoPage;
    BOOLEAN WasStandby;
    DPRINT("Transition fault on 0x%p with PTE 0x%p in process %s\n",
            FaultingAddress, PointerPte, CurrentProcess->ImageFileName);

    /* Windowss does this check */
    ASSERT(*InPageBlock == NULL);

    /* ARM3 doesn't support this path */
    ASSERT(OldIrql != MM_NOIRQL);

    /* Capture the PTE, now under the PFN lock */
    TempPte = *PointerPte;
    if ((TempPte.u.Soft.Valid != 0) ||
        (TempPte.u.Soft.Prototype != 0) ||
        (TempPte.u.Soft.Transition == 0))
    {
        /*
         * PTE-1 (NitroPager): the page was repurposed after the caller read
         * the PTE, which is a page-file PTE now. The fault starts over.
         */
        ASSERT(MiNitroPagerMode != 0);
        ASSERT(MI_IS_PAGEFILE_PTE(&TempPte));
        return STATUS_SUCCESS;
    }

    /* Get the PFN and the PFN entry */
    PageFrameIndex = TempPte.u.Trans.PageFrameNumber;
    DPRINT("Transition PFN: %lx\n", PageFrameIndex);
    Pfn1 = MiGetPfnEntry(PageFrameIndex);

    /* One more transition fault! */
    InterlockedIncrement(&KeGetCurrentPrcb()->MmTransitionCount);

    /* A page whose read failed is never left behind a transition PTE (the PTE is restored first): start over */
    if (Pfn1->u4.InPageError != 0)
    {
        ASSERT(FALSE);
        return STATUS_SUCCESS;
    }

    /* See if we should wait before terminating the fault */
    if ((Pfn1->u3.e1.ReadInProgress == 1)
            || ((Pfn1->u3.e1.WriteInProgress == 1) && StoreInstruction))
    {
        DPRINT1("The page is currently in a page transition !\n");
        *InPageBlock = &Pfn1->u1.Event;
        if (PointerPte == Pfn1->PteAddress)
        {
            DPRINT1("And this if for this particular PTE.\n");
            /* The PTE will be made valid by the thread serving the fault */
            return STATUS_SUCCESS; // FIXME: Maybe something more descriptive
        }
    }

    /* This isn't an in-page error. The page is reused: no free page is needed */
    ASSERT(Pfn1->u4.InPageError == 0);
    WasStandby = (Pfn1->u3.e1.PageLocation == StandbyPageList);

    /* Was this a transition page in the valid list, or free/zero list? */
    if (Pfn1->u3.e1.PageLocation == ActiveAndValid)
    {
        /* All Windows does here is a bunch of sanity checks */
        DPRINT("Transition in active list\n");
        ASSERT(((Pfn1->PteAddress >= MiAddressToPte(MmPagedPoolStart)) &&
                (Pfn1->PteAddress <= MiAddressToPte(MmPagedPoolEnd))) ||
               MI_IS_PROTOTYPE_PTE_ADDRESS(Pfn1->PteAddress));
        ASSERT(Pfn1->u2.ShareCount != 0);
        ASSERT(Pfn1->u3.e2.ReferenceCount != 0);
    }
    else
    {
        /* Otherwise, the page is removed from its list */
        DPRINT("Transition page in free/zero list\n");
        MiUnlinkPageFromListKeepOriginalPte(Pfn1);
        MiReferenceUnusedPageAndBumpLockCount(Pfn1);
    }

    /* At this point, there should no longer be any in-page errors */
    ASSERT(Pfn1->u4.InPageError == 0);

    /* Check if this was a PFN with no more share references */
    if (Pfn1->u2.ShareCount == 0) MiDropLockCount(Pfn1);

    /* Bump the share count and make the page valid */
    Pfn1->u2.ShareCount++;
    Pfn1->u3.e1.PageLocation = ActiveAndValid;

    /* Prototype PTEs are in paged pool, which itself might be in transition */
    if (FaultingAddress >= MmSystemRangeStart)
    {
        /* Check if this is a paged pool PTE in transition state */
        PointerToPteForProtoPage = MiAddressToPte(PointerPte);
        TempPte = *PointerToPteForProtoPage;
        if ((TempPte.u.Hard.Valid == 0) && (TempPte.u.Soft.Transition == 1))
        {
            /* This isn't yet supported */
            DPRINT1("Double transition fault not yet supported\n");
            ASSERT(FALSE);
        }
    }

    /* Build the final PTE */
    ASSERT(PointerPte->u.Hard.Valid == 0);
    ASSERT(PointerPte->u.Trans.Prototype == 0);
    ASSERT(PointerPte->u.Trans.Transition == 1);

    /*
     * A private page reports the protection kept in its PFN once valid: take
     * the one its transition PTE has now, which NtProtectVirtualMemory or a
     * consumed guard page may have changed meanwhile
     */
    if (Pfn1->u3.e1.PrototypePte == 0)
    {
        Pfn1->OriginalPte.u.Soft.Protection = PointerPte->u.Trans.Protection;

        /* It also comes back with that protection's caching type, as on Server 2008 R2 */
        Pfn1->u3.e1.CacheAttribute = MiCacheAttributeFromProtection(PointerPte->u.Trans.Protection);
        if (Pfn1->u3.e1.CacheAttribute != MiCached)
            MiFlushReleasedSystemPtesBeforeUncachedMapping();
    }
    TempPte.u.Long = (PointerPte->u.Long & ~0xFFF) |
                     (MmProtectToPteMask[PointerPte->u.Trans.Protection]) |
                     MiDetermineUserGlobalPteMask(PointerPte);

    /*
     * NitroPager: a private user page back from standby gives up its clean copy while slots are scarce,
     * as a page read in by its own fault does (MiResolvePageFileFault): the pages read ahead with it
     * come back this way
     */
    if (WasStandby &&
        (Pfn1->u3.e1.PrototypePte == 0) &&
        (FaultingAddress <= MM_HIGHEST_USER_ADDRESS) &&
        MI_IS_PAGEFILE_PTE(&Pfn1->OriginalPte) &&
        MI_IS_PAGE_WRITEABLE(&TempPte) &&
        !MI_IS_PAGE_COPY_ON_WRITE(&TempPte) &&
        MiPagerSlotsScarce())
    {
        MiMarkPfnDirty(Pfn1);
        MiPagerCounters.CopiesDropped++;
    }

    /* Is the PTE writeable? */
    if ((Pfn1->u3.e1.Modified) &&
        MI_IS_PAGE_WRITEABLE(&TempPte) &&
        !MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
    {
        /* Make it dirty */
        MI_MAKE_DIRTY_PAGE(&TempPte);
    }
    else
    {
        /* Make it clean */
        MI_MAKE_CLEAN_PAGE(&TempPte);
    }

    /* A page of a write watch allocation becomes valid armed */
    MiWriteWatchArmNewPte(FaultingAddress, PointerPte, &TempPte);

    /* Write the valid PTE */
    MI_WRITE_VALID_PTE(PointerPte, TempPte);

    /* Return success */
    return STATUS_PAGE_FAULT_TRANSITION;
}

static
NTSTATUS
NTAPI
MiResolveProtoPteFault(IN BOOLEAN StoreInstruction,
                       IN PVOID Address,
                       IN PMMPTE PointerPte,
                       IN PMMPTE PointerProtoPte,
                       IN OUT PMMPFN *OutPfn,
                       OUT PVOID *PageFileData,
                       OUT PMMPTE PteValue,
                       IN PEPROCESS Process,
                       IN KIRQL OldIrql,
                       IN PVOID TrapInformation)
{
    MMPTE TempPte, PteContents;
    PMMPFN Pfn1;
    PFN_NUMBER PageFrameIndex;
    NTSTATUS Status;
    PKEVENT* InPageBlock = NULL;
    ULONG Protection;

    /* Must be called with an invalid, prototype PTE, with the PFN lock held */
    MI_ASSERT_PFN_LOCK_HELD();
    ASSERT(PointerPte->u.Hard.Valid == 0);
    ASSERT(PointerPte->u.Soft.Prototype == 1);

    /* Read the prototype PTE and check if it's valid */
    TempPte = *PointerProtoPte;
    if (TempPte.u.Hard.Valid == 1)
    {
        /* One more user of this mapped page */
        PageFrameIndex = PFN_FROM_PTE(&TempPte);
        Pfn1 = MiGetPfnEntry(PageFrameIndex);
        Pfn1->u2.ShareCount++;

        /* Call it a transition */
        InterlockedIncrement(&KeGetCurrentPrcb()->MmTransitionCount);

        /* Complete the prototype PTE fault -- this will release the PFN lock */
        return MiCompleteProtoPteFault(StoreInstruction,
                                       Address,
                                       PointerPte,
                                       PointerProtoPte,
                                       OldIrql,
                                       OutPfn);
    }

    /* Make sure there's some protection mask */
    if (TempPte.u.Long == 0)
    {
        /* Release the lock */
        DPRINT1("Access on reserved section?\n");
        MiReleasePfnLock(OldIrql);
        return STATUS_ACCESS_VIOLATION;
    }

    /* There is no such thing as a decommitted prototype PTE */
    ASSERT(TempPte.u.Long != MmDecommittedPte.u.Long);

    /* Check for access rights on the PTE proper */
    PteContents = *PointerPte;
    if (PteContents.u.Soft.PageFileHigh != MI_PTE_LOOKUP_NEEDED)
    {
        if (!PteContents.u.Proto.ReadOnly)
        {
            Protection = TempPte.u.Soft.Protection;
        }
        else
        {
            Protection = MM_READONLY;
        }
        /* Check for page acess in software */
        Status = MiAccessCheck(PointerProtoPte,
                               StoreInstruction,
                               KernelMode,
                               TempPte.u.Soft.Protection,
                               TrapInformation,
                               TRUE);
        ASSERT(Status == STATUS_SUCCESS);
    }
    else
    {
        Protection = PteContents.u.Soft.Protection;
    }

    /* Check for writing copy on write page */
    if (((Protection & MM_WRITECOPY) == MM_WRITECOPY) && StoreInstruction)
    {
        PFN_NUMBER PageFrameIndex, ProtoPageFrameIndex;
        ULONG Color;
        MI_PFN_CACHE_ATTRIBUTE CacheAttribute;

        /* Resolve the proto fault as if it was a read operation */
        Status = MiResolveProtoPteFault(FALSE,
                                        Address,
                                        PointerPte,
                                        PointerProtoPte,
                                        OutPfn,
                                        PageFileData,
                                        PteValue,
                                        Process,
                                        OldIrql,
                                        TrapInformation);

        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        /* Lock again the PFN lock, MiResolveProtoPteFault unlocked it */
        OldIrql = MiAcquirePfnLock();

        /* And re-read the proto PTE */
        TempPte = *PointerProtoPte;
        ASSERT(TempPte.u.Hard.Valid == 1);
        ProtoPageFrameIndex = PFN_FROM_PTE(&TempPte);

        MI_SET_USAGE(MI_USAGE_COW);
        MI_SET_PROCESS(Process);

        /* Get a new page for the private copy */
        if (Process > HYDRA_PROCESS)
            Color = MI_GET_NEXT_PROCESS_COLOR(Process);
        else
            Color = MI_GET_NEXT_COLOR();

        PageFrameIndex = MiRemoveAnyPage(Color);
        if (PageFrameIndex == 0)
        {
            MiReleasePfnLock(OldIrql);
            return STATUS_NO_MEMORY;
        }

        /* Copy through a mapping of the type the private copy is mapped with */
        Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
        CacheAttribute = MiCacheAttributeFromProtection(Protection);
        Pfn1->u3.e1.CacheAttribute = CacheAttribute;
        if (CacheAttribute != MiCached) MiFlushReleasedSystemPtesBeforeUncachedMapping();

        /* Perform the copy */
        MiCopyPfn(PageFrameIndex, ProtoPageFrameIndex);

        /* Drop everything MiResolveProtoPteFault referenced and use the copy. No
           processor may still use the shared page when the copy becomes writable,
           so this flushes the TB, with the PFN lock released for the wait */
        OldIrql = MiReplaceSharedPte(PointerPte, Address, Process, PointerProtoPte, PageFrameIndex, OldIrql);
        Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
        Pfn1->u3.e1.CacheAttribute = CacheAttribute;

        /* Fix the protection */
        Protection &= ~MM_WRITECOPY;
        Protection |= MM_READWRITE;
        if (Address < MmSystemRangeStart)
        {
            /* Build the user PTE */
            MI_MAKE_HARDWARE_PTE_USER(&PteContents, PointerPte, Protection, PageFrameIndex);
        }
        else
        {
            /* Build the kernel PTE */
            MI_MAKE_HARDWARE_PTE(&PteContents, PointerPte, Protection, PageFrameIndex);
        }

        /* And finally, write the valid PTE */
        MI_WRITE_VALID_PTE(PointerPte, PteContents);

        /* The caller expects us to release the PFN lock */
        MiReleasePfnLock(OldIrql);
        return Status;
    }

    /* Check for clone PTEs */
    if (PointerPte <= MiHighestUserPte) ASSERT(Process->CloneRoot == NULL);

    /* We don't support mapped files yet */
    ASSERT(TempPte.u.Soft.Prototype == 0);

    /* We might however have transition PTEs */
    if (TempPte.u.Soft.Transition == 1)
    {
        /* Resolve the transition fault */
        ASSERT(OldIrql != MM_NOIRQL);
        Status = MiResolveTransitionFault(StoreInstruction,
                                          Address,
                                          PointerProtoPte,
                                          Process,
                                          OldIrql,
                                          &InPageBlock);
        ASSERT(NT_SUCCESS(Status));
    }
    else
    {
        /* We also don't support paged out pages */
        ASSERT(TempPte.u.Soft.PageFileHigh == 0);

        /* Resolve the demand zero fault */
        Status = MiResolveDemandZeroFault(Address,
                                          PointerProtoPte,
                                          (ULONG)TempPte.u.Soft.Protection,
                                          Process,
                                          OldIrql);

        /* Out of pages: the PFN lock is released, let the caller wait and retry */
        if (!NT_SUCCESS(Status))
        {
            ASSERT(Status == STATUS_NO_MEMORY);
            return Status;
        }
#if MI_TRACE_PFNS
        /* Update debug info */
        if (TrapInformation)
            MiGetPfnEntry(PointerProtoPte->u.Hard.PageFrameNumber)->CallSite = (PVOID)KeGetTrapFramePc(TrapInformation);
        else
            MiGetPfnEntry(PointerProtoPte->u.Hard.PageFrameNumber)->CallSite = _ReturnAddress();
#endif
    }

    /* Complete the prototype PTE fault -- this will release the PFN lock */
    ASSERT(PointerPte->u.Hard.Valid == 0);
    return MiCompleteProtoPteFault(StoreInstruction,
                                   Address,
                                   PointerPte,
                                   PointerProtoPte,
                                   OldIrql,
                                   OutPfn);
}

NTSTATUS
NTAPI
MiDispatchFault(IN ULONG FaultCode,
                IN PVOID Address,
                IN PMMPTE PointerPte,
                IN PMMPTE PointerProtoPte,
                IN BOOLEAN Recursive,
                IN PEPROCESS Process,
                IN PVOID TrapInformation,
                IN PMMVAD Vad,
                IN KPROCESSOR_MODE Mode)
{
    MMPTE TempPte;
    KIRQL OldIrql, LockIrql;
    NTSTATUS Status;
    PMMPTE SuperProtoPte;
    PMMPFN Pfn1, OutPfn = NULL;
    PFN_NUMBER PageFrameIndex;
    PFN_COUNT PteCount, ProcessedPtes;
    DPRINT("ARM3 Page Fault Dispatcher for address: %p in process: %p\n",
             Address,
             Process);

    /* Make sure the addresses are ok */
    ASSERT(PointerPte == MiAddressToPte(Address));

    //
    // Make sure APCs are off and we're not at dispatch
    //
    OldIrql = KeGetCurrentIrql();
    ASSERT(OldIrql <= APC_LEVEL);
    ASSERT(KeAreAllApcsDisabled() == TRUE);

    //
    // Grab a copy of the PTE
    //
    TempPte = *PointerPte;

    /* Do we have a prototype PTE? */
    if (PointerProtoPte)
    {
        /* This should never happen */
        ASSERT(!MI_IS_PHYSICAL_ADDRESS(PointerProtoPte));

        /* Check if this is a kernel-mode address */
        SuperProtoPte = MiAddressToPte(PointerProtoPte);
        if (Address >= MmSystemRangeStart)
        {
            /* Lock the PFN database */
            LockIrql = MiAcquirePfnLock();

            /* Has the PTE been made valid yet? */
            if (!SuperProtoPte->u.Hard.Valid)
            {
                ASSERT(FALSE);
            }
            else if (PointerPte->u.Hard.Valid == 1)
            {
                ASSERT(FALSE);
            }

            /* Resolve the fault -- this will release the PFN lock */
            Status = MiResolveProtoPteFault(!MI_IS_NOT_PRESENT_FAULT(FaultCode),
                                            Address,
                                            PointerPte,
                                            PointerProtoPte,
                                            &OutPfn,
                                            NULL,
                                            NULL,
                                            Process,
                                            LockIrql,
                                            TrapInformation);
            ASSERT((Status == STATUS_SUCCESS) || (Status == STATUS_NO_MEMORY));

            /* Complete this as a transition fault */
            ASSERT(OldIrql == KeGetCurrentIrql());
            ASSERT(OldIrql <= APC_LEVEL);
            ASSERT(KeAreAllApcsDisabled() == TRUE);
            return Status;
        }
        else
        {
            /* We only handle the lookup path */
            ASSERT(PointerPte->u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED);

            /* Is there a non-image VAD? */
            if ((Vad) &&
                (Vad->u.VadFlags.VadType != VadImageMap) &&
                !(Vad->u2.VadFlags2.ExtendableFile))
            {
                /* One day, ReactOS will cluster faults */
                ASSERT(Address <= MM_HIGHEST_USER_ADDRESS);
                DPRINT("Should cluster fault, but won't\n");
            }

            /* Only one PTE to handle for now */
            PteCount = 1;
            ProcessedPtes = 0;

            /* Lock the PFN database */
            LockIrql = MiAcquirePfnLock();

            /* We only handle the valid path */
            ASSERT(SuperProtoPte->u.Hard.Valid == 1);

            /* Capture the PTE */
            TempPte = *PointerProtoPte;

            /* Loop to handle future case of clustered faults */
            while (TRUE)
            {
                /* For our current usage, this should be true */
                if (TempPte.u.Hard.Valid == 1)
                {
                    /* Bump the share count on the PTE */
                    PageFrameIndex = PFN_FROM_PTE(&TempPte);
                    Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
                    Pfn1->u2.ShareCount++;
                }
                else if ((TempPte.u.Soft.Prototype == 0) &&
                         (TempPte.u.Soft.Transition == 1))
                {
                    /* This is a standby page, bring it back from the cache */
                    PageFrameIndex = TempPte.u.Trans.PageFrameNumber;
                    DPRINT("oooh, shiny, a soft fault! 0x%lx\n", PageFrameIndex);
                    Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
                    ASSERT(Pfn1->u3.e1.PageLocation != ActiveAndValid);

                    /* Should not yet happen in ReactOS */
                    ASSERT(Pfn1->u3.e1.ReadInProgress == 0);
                    ASSERT(Pfn1->u4.InPageError == 0);

                    /* Get the page */
                    MiUnlinkPageFromListKeepOriginalPte(Pfn1);

                    /* Bump its reference count */
                    ASSERT(Pfn1->u2.ShareCount == 0);
                    InterlockedIncrement16((PSHORT)&Pfn1->u3.e2.ReferenceCount);
                    Pfn1->u2.ShareCount++;

                    /* Make it valid again */
                    /* This looks like another macro.... */
                    Pfn1->u3.e1.PageLocation = ActiveAndValid;
                    ASSERT(PointerProtoPte->u.Hard.Valid == 0);
                    ASSERT(PointerProtoPte->u.Trans.Prototype == 0);
                    ASSERT(PointerProtoPte->u.Trans.Transition == 1);
                    TempPte.u.Long = (PointerProtoPte->u.Long & ~0xFFF) |
                                     MmProtectToPteMask[PointerProtoPte->u.Trans.Protection];
                    TempPte.u.Hard.Valid = 1;
                    MI_MAKE_ACCESSED_PAGE(&TempPte);

                    /* Is the PTE writeable? */
                    if ((Pfn1->u3.e1.Modified) &&
                        MI_IS_PAGE_WRITEABLE(&TempPte) &&
                        !MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
                    {
                        /* Make it dirty */
                        MI_MAKE_DIRTY_PAGE(&TempPte);
                    }
                    else
                    {
                        /* Make it clean */
                        MI_MAKE_CLEAN_PAGE(&TempPte);
                    }

                    /* Write the valid PTE */
                    MI_WRITE_VALID_PTE(PointerProtoPte, TempPte);
                    ASSERT(PointerPte->u.Hard.Valid == 0);
                }
                else
                {
                    /* Page is invalid, get out of the loop */
                    break;
                }

                /* One more done, was it the last? */
                if (++ProcessedPtes == PteCount)
                {
                    /* Complete the fault */
                    MiCompleteProtoPteFault(!MI_IS_NOT_PRESENT_FAULT(FaultCode),
                                            Address,
                                            PointerPte,
                                            PointerProtoPte,
                                            LockIrql,
                                            &OutPfn);

                    /* THIS RELEASES THE PFN LOCK! */
                    break;
                }

                /* No clustered faults yet */
                ASSERT(FALSE);
            }

            /* Did we resolve the fault? */
            if (ProcessedPtes)
            {
                /* Bump the transition count */
                InterlockedExchangeAddSizeT(&KeGetCurrentPrcb()->MmTransitionCount, ProcessedPtes);
                ProcessedPtes--;

                /* Loop all the processing we did */
                ASSERT(ProcessedPtes == 0);

                /* Complete this as a transition fault */
                ASSERT(OldIrql == KeGetCurrentIrql());
                ASSERT(OldIrql <= APC_LEVEL);
                ASSERT(KeAreAllApcsDisabled() == TRUE);
                return STATUS_PAGE_FAULT_TRANSITION;
            }

            /* We did not -- PFN lock is still held, prepare to resolve prototype PTE fault */
            OutPfn = MI_PFN_ELEMENT(SuperProtoPte->u.Hard.PageFrameNumber);
            MiReferenceUsedPageAndBumpLockCount(OutPfn);
            ASSERT(OutPfn->u3.e2.ReferenceCount > 1);
            ASSERT(PointerPte->u.Hard.Valid == 0);

            /* Resolve the fault -- this will release the PFN lock */
            Status = MiResolveProtoPteFault(!MI_IS_NOT_PRESENT_FAULT(FaultCode),
                                            Address,
                                            PointerPte,
                                            PointerProtoPte,
                                            &OutPfn,
                                            NULL,
                                            NULL,
                                            Process,
                                            LockIrql,
                                            TrapInformation);
            //ASSERT(Status != STATUS_ISSUE_PAGING_IO);
            //ASSERT(Status != STATUS_REFAULT);
            //ASSERT(Status != STATUS_PTE_CHANGED);

            /* Did the routine clean out the PFN or should we? */
            if (OutPfn)
            {
                /* We had a locked PFN, so acquire the PFN lock to dereference it */
                ASSERT(PointerProtoPte != NULL);
                OldIrql = MiAcquirePfnLock();

                /* Dereference the locked PFN */
                MiDereferencePfnAndDropLockCount(OutPfn);
                ASSERT(OutPfn->u3.e2.ReferenceCount >= 1);

                /* And now release the lock */
                MiReleasePfnLock(OldIrql);
            }

            /* Complete this as a transition fault */
            ASSERT(OldIrql == KeGetCurrentIrql());
            ASSERT(OldIrql <= APC_LEVEL);
            ASSERT(KeAreAllApcsDisabled() == TRUE);
            return Status;
        }
    }

    /* Is this a transition PTE */
    if (TempPte.u.Soft.Transition)
    {
        PKEVENT* InPageBlock = NULL;
        PKEVENT PreviousPageEvent;
        KEVENT CurrentPageEvent;

        /* Lock the PFN database */
        LockIrql = MiAcquirePfnLock();

        /* Resolve */
        Status = MiResolveTransitionFault(!MI_IS_NOT_PRESENT_FAULT(FaultCode), Address, PointerPte, Process, LockIrql, &InPageBlock);

        ASSERT(NT_SUCCESS(Status));

        if (InPageBlock != NULL)
        {
            /* Another thread is reading or writing this page. Put us into the waiting queue. */
            KeInitializeEvent(&CurrentPageEvent, NotificationEvent, FALSE);
            PreviousPageEvent = *InPageBlock;
            *InPageBlock = &CurrentPageEvent;
        }

        /* And now release the lock and leave*/
        MiReleasePfnLock(LockIrql);

        if (InPageBlock != NULL)
        {
            KeWaitForSingleObject(&CurrentPageEvent, WrPageIn, KernelMode, FALSE, NULL);

            /* Let's the chain go on */
            if (PreviousPageEvent)
            {
                KeSetEvent(PreviousPageEvent, IO_NO_INCREMENT, FALSE);
            }
        }

        ASSERT(OldIrql == KeGetCurrentIrql());
        ASSERT(OldIrql <= APC_LEVEL);
        ASSERT(KeAreAllApcsDisabled() == TRUE);
        return Status;
    }

    /* Should we page the data back in ? */
    if (TempPte.u.Soft.PageFileHigh != 0)
    {
        /* Lock the PFN database */
        LockIrql = MiAcquirePfnLock();

        /* Resolve */
        Status = MiResolvePageFileFault(!MI_IS_NOT_PRESENT_FAULT(FaultCode), Address, PointerPte, Process,
                                        (Mode == UserMode), &LockIrql);

        /* And now release the lock and leave*/
        MiReleasePfnLock(LockIrql);

        ASSERT(OldIrql == KeGetCurrentIrql());
        ASSERT(OldIrql <= APC_LEVEL);
        ASSERT(KeAreAllApcsDisabled() == TRUE);
        return Status;
    }

    //
    // The PTE must be invalid but not completely empty. It must also not be a
    // prototype a transition or a paged-out PTE as those scenarii should've been handled above.
    // These are all Windows checks
    //
    ASSERT(TempPte.u.Hard.Valid == 0);
    ASSERT(TempPte.u.Soft.Prototype == 0);
    ASSERT(TempPte.u.Soft.Transition == 0);
    ASSERT(TempPte.u.Soft.PageFileHigh == 0);
    ASSERT(TempPte.u.Long != 0);

    //
    // If we got this far, the PTE can only be a demand zero PTE, which is what
    // we want. Go handle it!
    //
    Status = MiResolveDemandZeroFault(Address,
                                      PointerPte,
                                      (ULONG)TempPte.u.Soft.Protection,
                                      Process,
                                      MM_NOIRQL);
    ASSERT(KeAreAllApcsDisabled() == TRUE);
    if (NT_SUCCESS(Status))
    {
#if MI_TRACE_PFNS
        /* Update debug info */
        if (TrapInformation)
            MiGetPfnEntry(PointerPte->u.Hard.PageFrameNumber)->CallSite = (PVOID)KeGetTrapFramePc(TrapInformation);
        else
            MiGetPfnEntry(PointerPte->u.Hard.PageFrameNumber)->CallSite = _ReturnAddress();
#endif

        //
        // Make sure we're returning in a sane state and pass the status down
        //
        ASSERT(OldIrql == KeGetCurrentIrql());
        ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
        return Status;
    }

    //
    // Return status
    //
    return Status;
}

#if DBG
DECLSPEC_NORETURN
VOID
NTAPI
MiBugCheckFaultAtRaisedIrql(IN ULONG FaultCode,
                            IN PVOID Address,
                            IN PVOID TrapInformation)
{
    PKTRAP_FRAME TrapFrame = NULL;
    ULONG_PTR Pc = 0, Operation;
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    BOOLEAN InKernel;

    /* Some Mm callers pass a marker instead of a trap frame */
    if (TrapInformation && (TrapInformation != (PVOID)(ULONG_PTR)0xBADBADA3BADBADA3ULL))
        TrapFrame = TrapInformation;
    if (TrapFrame)
    {
#ifdef _M_IX86
        Pc = TrapFrame->Eip;
#elif defined(_M_AMD64)
        Pc = TrapFrame->Rip;
#endif
    }

    /* 0 = read, 1 = write, 8 = execute, as on Windows */
    if (MI_IS_WRITE_ACCESS(FaultCode)) Operation = 1;
    else if (MI_IS_INSTRUCTION_FETCH(FaultCode)) Operation = 8;
    else Operation = 0;

    /* A driver's code is named by DRIVER_IRQL_NOT_LESS_OR_EQUAL */
    if (Pc && KiPcToFileHeader((PVOID)Pc, &LdrEntry, TRUE, &InKernel))
    {
        KeBugCheckEx(DRIVER_IRQL_NOT_LESS_OR_EQUAL,
                     (ULONG_PTR)Address,
                     KeGetCurrentIrql(),
                     Operation,
                     Pc);
    }

    KeBugCheckEx(IRQL_NOT_LESS_OR_EQUAL,
                 (ULONG_PTR)Address,
                 KeGetCurrentIrql(),
                 Operation,
                 Pc);
}
#endif

NTSTATUS
NTAPI
MmArmAccessFault(IN ULONG FaultCode,
                 IN PVOID Address,
                 IN KPROCESSOR_MODE Mode,
                 IN PVOID TrapInformation)
{
    KIRQL OldIrql = KeGetCurrentIrql(), LockIrql;
    PMMPTE ProtoPte = NULL;
    PMMPTE PointerPte = MiAddressToPte(Address);
    PMMPDE PointerPde = MiAddressToPde(Address);
#if (_MI_PAGING_LEVELS >= 3)
    PMMPDE PointerPpe = MiAddressToPpe(Address);
#if (_MI_PAGING_LEVELS == 4)
    PMMPDE PointerPxe = MiAddressToPxe(Address);
#endif
#endif
    MMPTE TempPte;
    PETHREAD CurrentThread;
    PEPROCESS CurrentProcess;
    NTSTATUS Status;
    PMMSUPPORT WorkingSet;
    ULONG ProtectionCode;
    PMMVAD Vad = NULL;
    PFN_NUMBER PageFrameIndex;
    ULONG Color;
    BOOLEAN IsSessionAddress;
    BOOLEAN NeedZero;
    BOOLEAN WatchProcess = FALSE;
    PMMPFN Pfn1;
    DPRINT("ARM3 FAULT AT: %p\n", Address);

    /* Check for page fault on high IRQL */
    if (OldIrql > APC_LEVEL)
    {
#if (_MI_PAGING_LEVELS < 3)
        /* Could be a page table for paged pool, which we'll allow */
        if (MI_IS_SYSTEM_PAGE_TABLE_ADDRESS(Address)) MiSynchronizeSystemPde((PMMPDE)PointerPte);
        MiCheckPdeForPagedPool(Address);
#endif
        /* Check if any of the top-level pages are invalid */
        if (
#if (_MI_PAGING_LEVELS == 4)
            (PointerPxe->u.Hard.Valid == 0) ||
#endif
#if (_MI_PAGING_LEVELS >= 3)
            (PointerPpe->u.Hard.Valid == 0) ||
#endif
            (PointerPde->u.Hard.Valid == 0) ||
            (PointerPte->u.Hard.Valid == 0))
        {
            /* This fault is not valid, print out some debugging help */
            DbgPrint("MM:***PAGE FAULT AT IRQL > 1  Va %p, IRQL %lx\n",
                     Address,
                     OldIrql);
            if (TrapInformation)
            {
                PKTRAP_FRAME TrapFrame = TrapInformation;
#ifdef _M_IX86
                DbgPrint("MM:***EIP %p, EFL %p\n", TrapFrame->Eip, TrapFrame->EFlags);
                DbgPrint("MM:***EAX %p, ECX %p EDX %p\n", TrapFrame->Eax, TrapFrame->Ecx, TrapFrame->Edx);
                DbgPrint("MM:***EBX %p, ESI %p EDI %p\n", TrapFrame->Ebx, TrapFrame->Esi, TrapFrame->Edi);
#elif defined(_M_AMD64)
                DbgPrint("MM:***RIP %p, EFL %p\n", TrapFrame->Rip, TrapFrame->EFlags);
                DbgPrint("MM:***RAX %p, RCX %p RDX %p\n", TrapFrame->Rax, TrapFrame->Rcx, TrapFrame->Rdx);
                DbgPrint("MM:***RBX %p, RSI %p RDI %p\n", TrapFrame->Rbx, TrapFrame->Rsi, TrapFrame->Rdi);
#elif defined(_M_ARM)
                DbgPrint("MM:***PC %p\n", TrapFrame->Pc);
                DbgPrint("MM:***R0 %p, R1 %p R2 %p, R3 %p\n", TrapFrame->R0, TrapFrame->R1, TrapFrame->R2, TrapFrame->R3);
                DbgPrint("MM:***R11 %p, R12 %p SP %p, LR %p\n", TrapFrame->R11, TrapFrame->R12, TrapFrame->Sp, TrapFrame->Lr);
#endif
            }

#if DBG
            /* Windows bugchecks here. Release keeps the catchable exception for now: it hid a lock leak. */
            if (Mode == KernelMode)
                MiBugCheckFaultAtRaisedIrql(FaultCode, Address, TrapInformation);
#endif

            /* Tell the trap handler to fail */
            return STATUS_IN_PAGE_ERROR | 0x10000000;
        }

        /* Not yet implemented in ReactOS */
        ASSERT(MI_IS_PAGE_LARGE(PointerPde) == FALSE);
        ASSERT((!MI_IS_NOT_PRESENT_FAULT(FaultCode) && MI_IS_PAGE_COPY_ON_WRITE(PointerPte)) == FALSE);

        /* Check if this was a write */
        if (MI_IS_WRITE_ACCESS(FaultCode))
        {
            /* Was it to a read-only page? (device memory has no PFN entry) */
            Pfn1 = NULL;
            if (!(PointerPte->u.Long & PTE_READWRITE))
                Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
            if (!(PointerPte->u.Long & PTE_READWRITE) &&
                (!Pfn1 || !(Pfn1->OriginalPte.u.Soft.Protection & MM_READWRITE)))
            {
                /* Crash with distinguished bugcheck code */
                KeBugCheckEx(ATTEMPTED_WRITE_TO_READONLY_MEMORY,
                             (ULONG_PTR)Address,
                             PointerPte->u.Long,
                             (ULONG_PTR)TrapInformation,
                             10);
            }
        }

        /* An instruction fetch from a valid no-execute page faults again on
           every retry, so returning success would loop forever */
        if (MI_IS_INSTRUCTION_FETCH(FaultCode) &&
            !MI_IS_PAGE_EXECUTABLE(PointerPte))
        {
            KeBugCheckEx(ATTEMPTED_EXECUTE_OF_NOEXECUTE_MEMORY,
                         (ULONG_PTR)Address,
                         PointerPte->u.Long,
                         (ULONG_PTR)TrapInformation,
                         3);
        }

        /* Nothing is actually wrong */
        DPRINT1("Fault at IRQL %u is ok (%p)\n", OldIrql, Address);
        return STATUS_SUCCESS;
    }

    /* Check for kernel fault address */
    if (Address >= MmSystemRangeStart)
    {
        /* Bail out, if the fault came from user mode */
        if (Mode == UserMode) return STATUS_ACCESS_VIOLATION;

#if (_MI_PAGING_LEVELS == 2)
        if (MI_IS_SYSTEM_PAGE_TABLE_ADDRESS(Address)) MiSynchronizeSystemPde((PMMPDE)PointerPte);
        MiCheckPdeForPagedPool(Address);
#endif

        /* Check if the higher page table entries are invalid */
        if (
#if (_MI_PAGING_LEVELS == 4)
            /* AMD64 system, check if PXE is invalid */
            (PointerPxe->u.Hard.Valid == 0) ||
#endif
#if (_MI_PAGING_LEVELS >= 3)
            /* PAE/AMD64 system, check if PPE is invalid */
            (PointerPpe->u.Hard.Valid == 0) ||
#endif
            /* Always check if the PDE is valid */
            (PointerPde->u.Hard.Valid == 0))
        {
            /* PXE/PPE/PDE (still) not valid, kill the system */
            KeBugCheckEx(PAGE_FAULT_IN_NONPAGED_AREA,
                         (ULONG_PTR)Address,
                         FaultCode,
                         (ULONG_PTR)TrapInformation,
                         2);
        }

        /* Not handling session faults yet */
        IsSessionAddress = MI_IS_SESSION_ADDRESS(Address);

        /* The PDE is valid, so read the PTE */
        TempPte = *PointerPte;
        if (TempPte.u.Hard.Valid == 1)
        {
            /* Check if this was system space or session space */
            if (!IsSessionAddress)
            {
                /* Check if the PTE is still valid under PFN lock */
                OldIrql = MiAcquirePfnLock();
                TempPte = *PointerPte;
                if (TempPte.u.Hard.Valid)
                {
                    /* Check if this was a write */
                    if (MI_IS_WRITE_ACCESS(FaultCode))
                    {
                        /* Was it to a read-only page? (device memory has no PFN entry) */
                        Pfn1 = NULL;
                        if (!(PointerPte->u.Long & PTE_READWRITE))
                            Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(PointerPte));
                        if (!(PointerPte->u.Long & PTE_READWRITE) &&
                            (!Pfn1 || !(Pfn1->OriginalPte.u.Soft.Protection & MM_READWRITE)))
                        {
                            /* Crash with distinguished bugcheck code */
                            KeBugCheckEx(ATTEMPTED_WRITE_TO_READONLY_MEMORY,
                                         (ULONG_PTR)Address,
                                         PointerPte->u.Long,
                                         (ULONG_PTR)TrapInformation,
                                         11);
                        }
                    }

                    /* Check for execution of non-executable memory */
                    if (MI_IS_INSTRUCTION_FETCH(FaultCode) &&
                        !MI_IS_PAGE_EXECUTABLE(&TempPte))
                    {
                        KeBugCheckEx(ATTEMPTED_EXECUTE_OF_NOEXECUTE_MEMORY,
                                     (ULONG_PTR)Address,
                                     (ULONG_PTR)TempPte.u.Long,
                                     (ULONG_PTR)TrapInformation,
                                     1);
                    }
                }

                /* Release PFN lock and return all good */
                MiReleasePfnLock(OldIrql);
                return STATUS_SUCCESS;
            }
        }
#if (_MI_PAGING_LEVELS == 2)
        /* Check if this was a session PTE that needs to remap the session PDE */
        if (MI_IS_SESSION_PTE(Address))
        {
            /* Do the remapping */
            Status = MiCheckPdeForSessionSpace(Address);
            if (!NT_SUCCESS(Status))
            {
                /* It failed, this address is invalid */
                KeBugCheckEx(PAGE_FAULT_IN_NONPAGED_AREA,
                             (ULONG_PTR)Address,
                             FaultCode,
                             (ULONG_PTR)TrapInformation,
                             6);
            }
        }
#else

_WARN("Session space stuff is not implemented yet!")

#endif

        /* Check for a fault on the page table or hyperspace */
        if (MI_IS_PAGE_TABLE_OR_HYPER_ADDRESS(Address))
        {
#if (_MI_PAGING_LEVELS < 3)
            /* Windows does this check but I don't understand why -- it's done above! */
            ASSERT(MiCheckPdeForPagedPool(Address) != STATUS_WAIT_1);
#endif
            /* Handle this as a user mode fault */
            goto UserFault;
        }

        /* Get the current thread */
        CurrentThread = PsGetCurrentThread();

        /* What kind of address is this */
        if (!IsSessionAddress)
        {
            /* Use the system working set */
            WorkingSet = &MmSystemCacheWs;
            CurrentProcess = NULL;

            /* Make sure we don't have a recursive working set lock */
            if ((CurrentThread->OwnsProcessWorkingSetExclusive) ||
                (CurrentThread->OwnsProcessWorkingSetShared) ||
                (CurrentThread->OwnsSystemWorkingSetExclusive) ||
                (CurrentThread->OwnsSystemWorkingSetShared) ||
                (CurrentThread->OwnsSessionWorkingSetExclusive) ||
                (CurrentThread->OwnsSessionWorkingSetShared))
            {
                /* Fail */
                return STATUS_IN_PAGE_ERROR | 0x10000000;
            }
        }
        else
        {
            /* Use the session process and working set */
            CurrentProcess = HYDRA_PROCESS;
            WorkingSet = &MmSessionSpace->GlobalVirtualAddress->Vm;

            /* Make sure we don't have a recursive working set lock */
            if ((CurrentThread->OwnsSessionWorkingSetExclusive) ||
                (CurrentThread->OwnsSessionWorkingSetShared))
            {
                /* Fail */
                return STATUS_IN_PAGE_ERROR | 0x10000000;
            }
        }
        /* Acquire the working set lock */
        KeRaiseIrql(APC_LEVEL, &LockIrql);
        MiLockWorkingSet(CurrentThread, WorkingSet);

        /* Re-read PTE now that we own the lock */
        TempPte = *PointerPte;
        if (TempPte.u.Hard.Valid == 1)
        {
            /* Check if this was a write */
            if (MI_IS_WRITE_ACCESS(FaultCode))
            {
                /* Was it to a read-only page that is not copy on write? (device memory has no PFN entry) */
                Pfn1 = NULL;
                if (!(TempPte.u.Long & PTE_READWRITE))
                    Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(&TempPte));
                if (!(TempPte.u.Long & PTE_READWRITE) &&
                    (!Pfn1 || !(Pfn1->OriginalPte.u.Soft.Protection & MM_READWRITE)) &&
                    !MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
                {
                    /* Case not yet handled */
                    ASSERT(!IsSessionAddress);

                    /* Crash with distinguished bugcheck code */
                    KeBugCheckEx(ATTEMPTED_WRITE_TO_READONLY_MEMORY,
                                 (ULONG_PTR)Address,
                                 TempPte.u.Long,
                                 (ULONG_PTR)TrapInformation,
                                 12);
                }
            }

            /* Check for execution of non-executable memory */
            if (MI_IS_INSTRUCTION_FETCH(FaultCode) &&
                !MI_IS_PAGE_EXECUTABLE(&TempPte))
            {
                KeBugCheckEx(ATTEMPTED_EXECUTE_OF_NOEXECUTE_MEMORY,
                             (ULONG_PTR)Address,
                             (ULONG_PTR)TempPte.u.Long,
                             (ULONG_PTR)TrapInformation,
                             2);
            }

            /* Check for read-only write in session space */
            if ((IsSessionAddress) &&
                MI_IS_WRITE_ACCESS(FaultCode) &&
                !MI_IS_PAGE_WRITEABLE(&TempPte))
            {
                /* Sanity check */
                ASSERT(MI_IS_SESSION_IMAGE_ADDRESS(Address));

                /* Was this COW? */
                if (!MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
                {
                    /* Then this is not allowed */
                    KeBugCheckEx(ATTEMPTED_WRITE_TO_READONLY_MEMORY,
                                 (ULONG_PTR)Address,
                                 (ULONG_PTR)TempPte.u.Long,
                                 (ULONG_PTR)TrapInformation,
                                 13);
                }

                /* Otherwise, handle COW */
                ASSERT(FALSE);
            }

            /* Release the working set */
            MiUnlockWorkingSet(CurrentThread, WorkingSet);
            KeLowerIrql(LockIrql);

            /* Otherwise, the PDE was probably invalid, and all is good now */
            return STATUS_SUCCESS;
        }

        /* Check one kind of prototype PTE */
        if (TempPte.u.Soft.Prototype)
        {
            /* Make sure protected pool is on, and that this is a pool address */
            if ((MmProtectFreedNonPagedPool) &&
                (((Address >= MmNonPagedPoolStart) &&
                  (Address < (PVOID)((ULONG_PTR)MmNonPagedPoolStart +
                                     MmSizeOfNonPagedPoolInBytes))) ||
                 ((Address >= MmNonPagedPoolExpansionStart) &&
                  (Address < MmNonPagedPoolEnd))))
            {
                /* Bad boy, bad boy, whatcha gonna do, whatcha gonna do when ARM3 comes for you! */
                KeBugCheckEx(DRIVER_CAUGHT_MODIFYING_FREED_POOL,
                             (ULONG_PTR)Address,
                             FaultCode,
                             Mode,
                             4);
            }

            /* Get the prototype PTE! */
            ProtoPte = MiProtoPteToPte(&TempPte);

            /* Do we need to locate the prototype PTE in session space? */
            if ((IsSessionAddress) &&
                (TempPte.u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED))
            {
                /* Yep, go find it as well as the VAD for it */
                ProtoPte = MiCheckVirtualAddress(Address,
                                                 &ProtectionCode,
                                                 &Vad);
                ASSERT(ProtoPte != NULL);
            }
        }
        else
        {
            /* We don't implement transition PTEs */
            ASSERT(TempPte.u.Soft.Transition == 0);

            /* Check for no-access PTE */
            if (TempPte.u.Soft.Protection == MM_NOACCESS)
            {
                /* Bugcheck the system! */
                KeBugCheckEx(PAGE_FAULT_IN_NONPAGED_AREA,
                             (ULONG_PTR)Address,
                             FaultCode,
                             (ULONG_PTR)TrapInformation,
                             1);
            }

            /* Check for no protecton at all */
            if (TempPte.u.Soft.Protection == MM_ZERO_ACCESS)
            {
                /* Bugcheck the system! */
                KeBugCheckEx(PAGE_FAULT_IN_NONPAGED_AREA,
                             (ULONG_PTR)Address,
                             FaultCode,
                             (ULONG_PTR)TrapInformation,
                             0);
            }
        }

        /* Check for demand page */
        if (MI_IS_WRITE_ACCESS(FaultCode) &&
            !(ProtoPte) &&
            !(IsSessionAddress) &&
            !(TempPte.u.Hard.Valid))
        {
            /* Get the protection code */
            ASSERT(TempPte.u.Soft.Transition == 0);
            if (!(TempPte.u.Soft.Protection & MM_READWRITE))
            {
                /* Bugcheck the system! */
                KeBugCheckEx(ATTEMPTED_WRITE_TO_READONLY_MEMORY,
                             (ULONG_PTR)Address,
                             TempPte.u.Long,
                             (ULONG_PTR)TrapInformation,
                             14);
            }
        }

        /* Now do the real fault handling */
        Status = MiDispatchFault(FaultCode,
                                 Address,
                                 PointerPte,
                                 ProtoPte,
                                 FALSE,
                                 CurrentProcess,
                                 TrapInformation,
                                 NULL,
                                 Mode);

        /* Release the working set */
        ASSERT(KeAreAllApcsDisabled() == TRUE);
        MiUnlockWorkingSet(CurrentThread, WorkingSet);
        KeLowerIrql(LockIrql);

        /* We are done! STATUS_NO_MEMORY is retried by MmAccessFault */
        DPRINT("Fault resolved with status: %lx\n", Status);
        return Status;
    }

    /* This is a user fault */
UserFault:
    CurrentThread = PsGetCurrentThread();
    CurrentProcess = (PEPROCESS)CurrentThread->Tcb.ApcState.Process;

    /* The process has memory allocated with MEM_WRITE_WATCH: the faults in it are looked at (writewatch.c) */
    WatchProcess = (Address <= MM_HIGHEST_USER_ADDRESS) && MI_PROCESS_HAS_WRITE_WATCH(CurrentProcess);

    /* Lock the working set */
    MiLockProcessWorkingSet(CurrentProcess, CurrentThread);

    ProtectionCode = MM_INVALID_PROTECTION;

    /*
     * MmAccessFault chose ARM3 before this lock was taken. If another thread
     * has since replaced the mapping with a ReactOS Mm view, let it choose
     * again.
     */
    if (Address <= MM_HIGHEST_USER_ADDRESS)
    {
        PMMVAD CurrentVad = MiLocateAddress(Address);
        if ((CurrentVad != NULL) && MI_IS_ROSMM_VAD(CurrentVad))
        {
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return STATUS_MM_RESTART_OPERATION;
        }
    }

#if (_MI_PAGING_LEVELS == 4)
    /* Check if the PXE is valid */
    if (PointerPxe->u.Hard.Valid == 0)
    {
        /* Right now, we only handle scenarios where the PXE is totally empty */
        ASSERT(PointerPxe->u.Long == 0);

        /* This is only possible for user mode addresses! */
        ASSERT(PointerPte <= MiHighestUserPte);

        /* Check if we have a VAD */
        MiCheckVirtualAddress(Address, &ProtectionCode, &Vad);
        if (ProtectionCode == MM_NOACCESS)
        {
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return STATUS_ACCESS_VIOLATION;
        }

        /* Resolve a demand zero fault */
        Status = MiResolveDemandZeroFault(PointerPpe,
                                 PointerPxe,
                                 MM_EXECUTE_READWRITE,
                                 CurrentProcess,
                                 MM_NOIRQL);
        if (!NT_SUCCESS(Status))
        {
            goto ExitUser;
        }

        /* We should come back with a valid PXE */
        ASSERT(PointerPxe->u.Hard.Valid == 1);
        MiCountPageTableFault(CurrentProcess, Address);
    }
#endif

#if (_MI_PAGING_LEVELS >= 3)
    /* Check if the PPE is valid */
    if (PointerPpe->u.Hard.Valid == 0)
    {
        /* Right now, we only handle scenarios where the PPE is totally empty */
        ASSERT(PointerPpe->u.Long == 0);

        /* This is only possible for user mode addresses! */
        ASSERT(PointerPte <= MiHighestUserPte);

        /* Check if we have a VAD, unless we did this already */
        if (ProtectionCode == MM_INVALID_PROTECTION)
        {
            MiCheckVirtualAddress(Address, &ProtectionCode, &Vad);
        }

        if (ProtectionCode == MM_NOACCESS)
        {
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return STATUS_ACCESS_VIOLATION;
        }

        /* Resolve a demand zero fault */
        Status = MiResolveDemandZeroFault(PointerPde,
                                 PointerPpe,
                                 MM_EXECUTE_READWRITE,
                                 CurrentProcess,
                                 MM_NOIRQL);
        if (!NT_SUCCESS(Status))
        {
            goto ExitUser;
        }

        /* We should come back with a valid PPE */
        ASSERT(PointerPpe->u.Hard.Valid == 1);
        MiIncrementPageTableReferences(PointerPde);
        MiCountPageTableFault(CurrentProcess, Address);
    }
#endif

    /* Check if the PDE is invalid */
    if (PointerPde->u.Hard.Valid == 0)
    {
        /* Right now, we only handle scenarios where the PDE is totally empty */
        ASSERT(PointerPde->u.Long == 0);

        /* And go dispatch the fault on the PDE. This should handle the demand-zero */
#if MI_TRACE_PFNS
        UserPdeFault = TRUE;
#endif
        /* Check if we have a VAD, unless we did this already */
        if (ProtectionCode == MM_INVALID_PROTECTION)
        {
            MiCheckVirtualAddress(Address, &ProtectionCode, &Vad);
        }

        if (ProtectionCode == MM_NOACCESS)
        {
#if (_MI_PAGING_LEVELS == 2)
            /* Could be a page table for paged pool */
            MiCheckPdeForPagedPool(Address);
#endif
            /* Has the code above changed anything -- is this now a valid PTE? */
            Status = (PointerPde->u.Hard.Valid == 1) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;

            /* Either this was a bogus VA or we've fixed up a paged pool PDE */
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return Status;
        }

        /* Resolve a demand zero fault */
        Status = MiResolveDemandZeroFault(PointerPte,
                                 PointerPde,
                                 MM_EXECUTE_READWRITE,
                                 CurrentProcess,
                                 MM_NOIRQL);
        if (!NT_SUCCESS(Status))
        {
            goto ExitUser;
        }
        MiCountPageTableFault(CurrentProcess, Address);

#if _MI_PAGING_LEVELS >= 3
        MiIncrementPageTableReferences(PointerPte);
#endif

#if MI_TRACE_PFNS
        UserPdeFault = FALSE;
        /* Update debug info */
        if (TrapInformation)
            MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber)->CallSite = (PVOID)KeGetTrapFramePc(TrapInformation);
        else
            MiGetPfnEntry(PointerPde->u.Hard.PageFrameNumber)->CallSite = _ReturnAddress();
#endif
        /* We should come back with APCs enabled, and with a valid PDE */
        ASSERT(KeAreAllApcsDisabled() == TRUE);
        ASSERT(PointerPde->u.Hard.Valid == 1);
    }
    else
    {
        /* Not yet implemented in ReactOS */
        ASSERT(MI_IS_PAGE_LARGE(PointerPde) == FALSE);
    }

    /* Now capture the PTE. */
    TempPte = *PointerPte;

    /* Check if the PTE is valid */
    if (TempPte.u.Hard.Valid)
    {
        /* Check if this is a write on a readonly PTE */
        if (MI_IS_WRITE_ACCESS(FaultCode))
        {
            /* Is this a copy on write PTE? */
            if (MI_IS_PAGE_COPY_ON_WRITE(&TempPte))
            {
                PFN_NUMBER PageFrameIndex, OldPageFrameIndex;
                PMMPFN Pfn1;
                MI_PFN_CACHE_ATTRIBUTE CacheAttribute;

                LockIrql = MiAcquirePfnLock();

                MI_SET_USAGE(MI_USAGE_COW);
                MI_SET_PROCESS(CurrentProcess);

                /* Allocate a new page and copy it */
                PageFrameIndex = 0;
                if (MiGetUsablePageCount() != 0)
                    PageFrameIndex = MiRemoveAnyPage(MI_GET_NEXT_PROCESS_COLOR(CurrentProcess));
                if (PageFrameIndex == 0)
                {
                    MiReleasePfnLock(LockIrql);
                    Status = STATUS_NO_MEMORY;
                    goto ExitUser;
                }
                OldPageFrameIndex = PFN_FROM_PTE(&TempPte);

                /* The private copy keeps the type of the mapping it replaces; copy through a mapping of it */
                if (TempPte.u.Hard.CacheDisable)
                    CacheAttribute = MiNonCached;
#if defined(_M_IX86) || defined(_M_AMD64)
                else if (TempPte.u.Hard.WriteThrough && (KeFeatureBits & KF_PAT))
                    CacheAttribute = MiWriteCombined; /* PAT1 (MI_MAKE_PTE_WRITE_COMBINE); without the PAT it is WT */
#endif
                else
                    CacheAttribute = MiCached;
                MI_PFN_ELEMENT(PageFrameIndex)->u3.e1.CacheAttribute = CacheAttribute;
                if (CacheAttribute != MiCached) MiFlushReleasedSystemPtesBeforeUncachedMapping();

                MiCopyPfn(PageFrameIndex, OldPageFrameIndex);

                /* Dereference whatever this PTE is referencing */
                Pfn1 = MI_PFN_ELEMENT(OldPageFrameIndex);
                ASSERT(Pfn1->u3.e1.PrototypePte == 1);
                ASSERT(!MI_IS_PFN_DELETED(Pfn1));
                ProtoPte = Pfn1->PteAddress;

                /* And make a new shiny one with our page; the shared page goes only
                   after the TB flush, waited for with the PFN lock released */
                LockIrql = MiReplaceSharedPte(PointerPte, Address, CurrentProcess, ProtoPte, PageFrameIndex, LockIrql);
                MI_PFN_ELEMENT(PageFrameIndex)->u3.e1.CacheAttribute = CacheAttribute;
                TempPte.u.Hard.PageFrameNumber = PageFrameIndex;
                MI_MAKE_WRITE_PAGE(&TempPte);
                TempPte.u.Hard.CopyOnWrite = 0;

                MI_WRITE_VALID_PTE(PointerPte, TempPte);

                MiReleasePfnLock(LockIrql);

                /* Return the status */
                MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
                MI_PRCB_COUNT_ADD(MmCopyOnWriteCount, 1);
                return STATUS_PAGE_FAULT_COPY_ON_WRITE;
            }

            /* Is this a read-only PTE? */
            if (!MI_IS_PAGE_WRITEABLE(&TempPte))
            {
                /* The page of a write watch allocation is armed: this is the write that is watched for */
                if (WatchProcess && MiWriteWatchWriteFault(Address, PointerPte))
                {
                    MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
                    return STATUS_SUCCESS;
                }

                /* Return the status */
                MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
                return STATUS_ACCESS_VIOLATION;
            }
        }

#if _MI_HAS_NO_EXECUTE
        /* Check for execution of non-executable memory */
        if (MI_IS_INSTRUCTION_FETCH(FaultCode) &&
            !MI_IS_PAGE_EXECUTABLE(&TempPte))
        {
            /* Check if execute enable was set */
            if (CurrentProcess->Pcb.Flags.ExecuteEnable)
            {
                /* Fix up the PTE to be executable */
#ifdef _M_AMD64
                {
                    /* Clear only that bit: a Dirty bit set meanwhile must not be lost (D8) */
                    MMPTE Mask;

                    Mask.u.Long = ~(ULONG64)0;
                    Mask.u.Hard.NoExecute = 0;
                    InterlockedAnd64((PLONG64)PointerPte, (LONG64)Mask.u.Long);
                }
#else
                TempPte.u.Hard.NoExecute = 0;
                MI_UPDATE_VALID_PTE(PointerPte, TempPte);
#endif
                MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
                return STATUS_SUCCESS;
            }

            /* Return the status */
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return STATUS_ACCESS_VIOLATION;
        }
#endif

        /* The fault has already been resolved by a different thread */
        MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
        return STATUS_SUCCESS;
    }

    /* Quick check for demand-zero */
    if ((TempPte.u.Long == (MM_READWRITE << MM_PTE_SOFTWARE_PROTECTION_BITS)) ||
        (TempPte.u.Long == (MM_EXECUTE_READWRITE << MM_PTE_SOFTWARE_PROTECTION_BITS)))
    {
        /* Resolve the fault */
        Status = MiResolveDemandZeroFault(Address,
                                 PointerPte,
                                 TempPte.u.Soft.Protection,
                                 CurrentProcess,
                                 MM_NOIRQL);
        if (!NT_SUCCESS(Status))
        {
            goto ExitUser;
        }

#if MI_TRACE_PFNS
        /* Update debug info */
        if (TrapInformation)
            MiGetPfnEntry(PointerPte->u.Hard.PageFrameNumber)->CallSite = (PVOID)KeGetTrapFramePc(TrapInformation);
        else
            MiGetPfnEntry(PointerPte->u.Hard.PageFrameNumber)->CallSite = _ReturnAddress();
#endif

        /* A page of a write watch allocation is marked by a write and armed by a read */
        if (WatchProcess)
            MiWriteWatchAfterFault(Address, PointerPte, MI_IS_WRITE_ACCESS(FaultCode));

        /* Return the status */
        MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
        return STATUS_PAGE_FAULT_DEMAND_ZERO;
    }

    /* Check for zero PTE */
    if (TempPte.u.Long == 0)
    {
        /* Check if this address range belongs to a valid allocation (VAD) */
        ProtoPte = MiCheckVirtualAddress(Address, &ProtectionCode, &Vad);
        if (ProtectionCode == MM_NOACCESS)
        {
#if (_MI_PAGING_LEVELS == 2)
            /* Could be a page table for paged pool */
            MiCheckPdeForPagedPool(Address);
#endif
            /* Has the code above changed anything -- is this now a valid PTE? */
            Status = (PointerPte->u.Hard.Valid == 1) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;

            /* Either this was a bogus VA or we've fixed up a paged pool PDE */
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return Status;
        }

        /*
         * Check if this is a real user-mode address or actually a kernel-mode
         * page table for a user mode address
         */
        if (Address <= MM_HIGHEST_USER_ADDRESS
#if _MI_PAGING_LEVELS >= 3
            || MiIsUserPte(Address)
#if _MI_PAGING_LEVELS == 4
            || MiIsUserPde(Address)
#endif
#endif
        )
        {
            /* Add an additional page table reference */
            MiIncrementPageTableReferences(Address);
        }

        /* Is this a guard page? */
        if ((ProtectionCode & MM_PROTECT_SPECIAL) == MM_GUARDPAGE)
        {
            /* The VAD protection cannot be MM_DECOMMIT! */
            ASSERT(ProtectionCode != MM_DECOMMIT);

            if (ProtoPte != NULL)
            {
                /* A page of a view: it points to its prototype PTE from now on, without the guard, in the PTE and
                   in the protection table of the view */
                TempPte = PrototypePte;
                TempPte.u.Soft.Protection = ProtectionCode & ~MM_GUARDPAGE;
                MiSetViewPageProtection(Vad, (ULONG_PTR)Address >> PAGE_SHIFT, ProtectionCode & ~MM_GUARDPAGE);
            }
            else
            {
                /* Remove the bit */
                TempPte.u.Soft.Protection = ProtectionCode & ~MM_GUARDPAGE;
            }
            ASSERT(TempPte.u.Long != 0);
            MI_WRITE_INVALID_PTE(PointerPte, TempPte);

            ASSERT(CurrentThread->ApcNeeded == 0);

            /* Drop the working set lock */
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            ASSERT(KeGetCurrentIrql() == OldIrql);

            /* Handle stack expansion */
            return MiCheckForUserStackOverflow(Address, TrapInformation);
        }

        /* Did we get a prototype PTE back? */
        if (!ProtoPte)
        {
            /* Is this PTE actually part of the PDE-PTE self-mapping directory? */
            if (PointerPde == MiAddressToPde(PTE_BASE))
            {
                /* Then it's really a demand-zero PDE (on behalf of user-mode) */
#ifdef _M_ARM
                _WARN("This is probably completely broken!");
                MI_WRITE_INVALID_PDE((PMMPDE)PointerPte, DemandZeroPde);
#else
                MI_WRITE_INVALID_PDE(PointerPte, DemandZeroPde);
#endif
            }
            else
            {
                /* No, create a new PTE. First, write the protection */
                TempPte.u.Soft.Protection = ProtectionCode;
                MI_WRITE_INVALID_PTE(PointerPte, TempPte);
            }

            /* Lock the PFN database since we're going to grab a page */
            OldIrql = MiAcquirePfnLock();

            /* Make sure we have enough pages */
            //ASSERT(MmAvailablePages >= 32);

            /* Try to get a zero page */
            MI_SET_USAGE(MI_USAGE_PEB_TEB);
            MI_SET_PROCESS2(CurrentProcess->ImageFileName);
            Color = MI_GET_NEXT_PROCESS_COLOR(CurrentProcess);
            PageFrameIndex = MiRemoveZeroPageSafe(Color);
            NeedZero = FALSE;
            if (!PageFrameIndex)
            {
                /* Grab a page out of there. Later we should grab a colored zero page */
                PageFrameIndex = MiRemoveAnyPage(Color);
                if (PageFrameIndex == 0)
                {
                    MiReleasePfnLock(OldIrql);
                    Status = STATUS_NO_MEMORY;
                    goto ExitUser;
                }

                /* Zero it through a mapping of the type it is about to be mapped with,
                   below, after the PFN lock is dropped */
                MI_PFN_ELEMENT(PageFrameIndex)->u3.e1.CacheAttribute =
                    MiCacheAttributeFromProtection(PointerPte->u.Soft.Protection);
                NeedZero = TRUE;
            }

            /*
             * Initialize the PFN entry now. Until the PTE is made valid at the end, the
             * page is reachable only through this fault: the PTE stays invalid
             * and the working set lock is held, as in MiResolveDemandZeroFault
             */
            MiInitializePfn(PageFrameIndex, PointerPte, 1);

            /* Increment the count of pages in the process */
            CurrentProcess->NumberOfPrivatePages++;

            /* One more demand-zero fault */
            KeGetCurrentPrcb()->MmDemandZeroCount++;

            /* And we're done with the lock */
            MiReleasePfnLock(OldIrql);

            /* A previous owner's write-back system PTE must be gone before the page
               is mapped another way (a page from the zeroed list was zeroed write-back) */
            if (MI_PFN_ELEMENT(PageFrameIndex)->u3.e1.CacheAttribute != MiCached)
                MiFlushReleasedSystemPtesBeforeUncachedMapping();

            /* Zero out the page, since it's for user-mode */
            if (NeedZero) MiZeroPfn(PageFrameIndex);

            /* Fault on user PDE, or fault on user PTE? */
            if (PointerPte <= MiHighestUserPte)
            {
                /* User fault, build a user PTE */
                MI_MAKE_HARDWARE_PTE_USER(&TempPte,
                                          PointerPte,
                                          PointerPte->u.Soft.Protection,
                                          PageFrameIndex);
            }
            else
            {
                /* This is a user-mode PDE, create a kernel PTE for it */
                MI_MAKE_HARDWARE_PTE(&TempPte,
                                     PointerPte,
                                     PointerPte->u.Soft.Protection,
                                     PageFrameIndex);
            }

            /* Write the dirty bit for writeable pages */
            if (MI_IS_PAGE_WRITEABLE(&TempPte)) MI_MAKE_DIRTY_PAGE(&TempPte);

            /* A page of a write watch allocation becomes valid armed */
            if (WatchProcess) MiWriteWatchArmNewPte(Address, PointerPte, &TempPte);

            /* And now write down the PTE, making the address valid */
            MI_WRITE_VALID_PTE(PointerPte, TempPte);
            Pfn1 = MI_PFN_ELEMENT(PageFrameIndex);
            ASSERT(Pfn1->u1.Event == NULL);

            /* The first touch of a page of a write watch allocation, a read too, marks it: the page is reported
               by GetWriteWatch. Later reads of the page leave it armed */
            if (WatchProcess)
                MiWriteWatchAfterFault(Address, PointerPte, TRUE);

            /* Demand zero */
            ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            return STATUS_PAGE_FAULT_DEMAND_ZERO;
        }

        /* We should have a valid protection here */
        ASSERT(ProtectionCode != 0x100);

        /* Write the prototype PTE */
        TempPte = PrototypePte;
        TempPte.u.Soft.Protection = ProtectionCode;
        ASSERT(TempPte.u.Long != 0);
        MI_WRITE_INVALID_PTE(PointerPte, TempPte);
    }
    else
    {
        /* Get the protection code and check if this is a proto PTE */
        ProtectionCode = (ULONG)TempPte.u.Soft.Protection;
        if (TempPte.u.Soft.Prototype)
        {
            /* Do we need to go find the real PTE? */
            if (TempPte.u.Soft.PageFileHigh == MI_PTE_LOOKUP_NEEDED)
            {
                /* Get the prototype pte and VAD for it */
                ProtoPte = MiCheckVirtualAddress(Address,
                                                 &ProtectionCode,
                                                 &Vad);
                if (!ProtoPte)
                {
                    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
                    MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
                    return STATUS_ACCESS_VIOLATION;
                }
            }
            else
            {
                /* Get the prototype PTE! */
                ProtoPte = MiProtoPteToPte(&TempPte);

                /* Is it read-only */
                if (TempPte.u.Proto.ReadOnly)
                {
                    /* Set read-only code */
                    ProtectionCode = MM_READONLY;
                }
                else
                {
                    /* Set unknown protection */
                    ProtectionCode = 0x100;
                    ASSERT(CurrentProcess->CloneRoot != NULL);
                }
            }
        }
    }

    /* Do we have a valid protection code? */
    if (ProtectionCode != 0x100)
    {
        /* Run a software access check first, including to detect guard pages */
        Status = MiAccessCheck(PointerPte,
                               !MI_IS_NOT_PRESENT_FAULT(FaultCode),
                               Mode,
                               ProtectionCode,
                               TrapInformation,
                               FALSE);
        if (Status != STATUS_SUCCESS)
        {
            /* The guard MiAccessCheck removed from a page of a view goes from the view's protection table too */
            if ((Status == STATUS_GUARD_PAGE_VIOLATION) && (ProtoPte != NULL) && (Vad != NULL))
            {
                ASSERT(MiIsPrototypeViewVad(Vad));
                MiSetViewPageProtection(Vad, (ULONG_PTR)Address >> PAGE_SHIFT, ProtectionCode & ~MM_GUARDPAGE);
            }
            else if ((Status == STATUS_GUARD_PAGE_VIOLATION) && !TempPte.u.Soft.Prototype &&
                     (Address <= MM_HIGHEST_USER_ADDRESS))
            {
                /* A private copy that copy-on-write made in a view (out of the working set: a transition or paging
                   file PTE) keeps its protection in the view's table as well: its guard goes from there too */
                PMMVAD CopyVad = MiLocateAddress(Address);
                ULONG_PTR Vpn = (ULONG_PTR)Address >> PAGE_SHIFT;

                if ((CopyVad != NULL) && MiIsPrototypeViewVad(CopyVad) && (MiGetViewProtectionTable(CopyVad) != NULL))
                    MiSetViewPageProtection(CopyVad, Vpn, MiGetViewPageProtection(CopyVad, Vpn, FALSE) & ~MM_GUARDPAGE);
            }

            /* Not supported */
            ASSERT(CurrentThread->ApcNeeded == 0);

            /* Drop the working set lock */
            MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);
            ASSERT(KeGetCurrentIrql() == OldIrql);

            /* Did we hit a guard page? */
            if (Status == STATUS_GUARD_PAGE_VIOLATION)
            {
                /* Handle stack expansion */
                return MiCheckForUserStackOverflow(Address, TrapInformation);
            }

            /* Otherwise, fail back to the caller directly */
            return Status;
        }
    }

    /* Dispatch the fault */
    Status = MiDispatchFault(FaultCode,
                             Address,
                             PointerPte,
                             ProtoPte,
                             FALSE,
                             CurrentProcess,
                             TrapInformation,
                             Vad,
                             Mode);

    /* The page the fault mapped, in a write watch allocation: marked by a write, armed by a read */
    if (WatchProcess && NT_SUCCESS(Status))
        MiWriteWatchAfterFault(Address, PointerPte, MI_IS_WRITE_ACCESS(FaultCode));

ExitUser:

    /* Return the status */
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    MiUnlockProcessWorkingSet(CurrentProcess, CurrentThread);

    /* STATUS_NO_MEMORY is retried by MmAccessFault */
    return Status;
}

NTSTATUS
NTAPI
MmGetExecuteOptions(IN PULONG ExecuteOptions)
{
    PKPROCESS CurrentProcess = &PsGetCurrentProcess()->Pcb;
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    *ExecuteOptions = 0;

#ifdef _M_AMD64
    /* A native 64-bit process runs with DEP (unless the system policy is AlwaysOff, which turns it off for 64-bit
     * processes too), permanently and without thunk emulation, as on
     * Windows (the page protections already fault on an execute of data) */
    if (!PsGetCurrentProcess()->Wow64Process &&
        SharedUserData->NXSupportPolicy != NX_SUPPORT_POLICY_ALWAYSOFF)
    {
        *ExecuteOptions = MEM_EXECUTE_OPTION_DISABLE |
                          MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION |
                          MEM_EXECUTE_OPTION_PERMANENT;
        return STATUS_SUCCESS;
    }
#endif

    if (CurrentProcess->Flags.ExecuteDisable)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_DISABLE;
    }

    if (CurrentProcess->Flags.ExecuteEnable)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_ENABLE;
    }

    if (CurrentProcess->Flags.DisableThunkEmulation)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION;
    }

    if (CurrentProcess->Flags.Permanent)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_PERMANENT;
    }

    if (CurrentProcess->Flags.ExecuteDispatchEnable)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_EXECUTE_DISPATCH_ENABLE;
    }

    if (CurrentProcess->Flags.ImageDispatchEnable)
    {
        *ExecuteOptions |= MEM_EXECUTE_OPTION_IMAGE_DISPATCH_ENABLE;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
MmSetExecuteOptions(IN ULONG ExecuteOptions)
{
    PKPROCESS CurrentProcess = &PsGetCurrentProcess()->Pcb;
    KLOCK_QUEUE_HANDLE ProcessLock;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

#ifdef _M_AMD64
    /* DEP of a native 64-bit process is fixed: Windows refuses the change */
    if (!PsGetCurrentProcess()->Wow64Process &&
        SharedUserData->NXSupportPolicy != NX_SUPPORT_POLICY_ALWAYSOFF)
        return STATUS_INVALID_PARAMETER;
#endif

    /* Only accept valid flags */
    if (ExecuteOptions & ~MEM_EXECUTE_OPTION_VALID_FLAGS)
    {
        /* Fail */
        DPRINT1("Invalid no-execute options\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Change the NX state in the process lock */
    KiAcquireProcessLockRaiseToSynch(CurrentProcess, &ProcessLock);

    /* Don't change anything if the permanent flag was set */
    if (!CurrentProcess->Flags.Permanent)
    {
        /* Start by assuming it's not disabled */
        CurrentProcess->Flags.ExecuteDisable = FALSE;

        /* Now process each flag and turn the equivalent bit on */
        if (ExecuteOptions & MEM_EXECUTE_OPTION_DISABLE)
        {
            CurrentProcess->Flags.ExecuteDisable = TRUE;
        }
        if (ExecuteOptions & MEM_EXECUTE_OPTION_ENABLE)
        {
            CurrentProcess->Flags.ExecuteEnable = TRUE;
        }
        if (ExecuteOptions & MEM_EXECUTE_OPTION_DISABLE_THUNK_EMULATION)
        {
            CurrentProcess->Flags.DisableThunkEmulation = TRUE;
        }
        if (ExecuteOptions & MEM_EXECUTE_OPTION_PERMANENT)
        {
            CurrentProcess->Flags.Permanent = TRUE;
        }
        if (ExecuteOptions & MEM_EXECUTE_OPTION_EXECUTE_DISPATCH_ENABLE)
        {
            CurrentProcess->Flags.ExecuteDispatchEnable = TRUE;
        }
        if (ExecuteOptions & MEM_EXECUTE_OPTION_IMAGE_DISPATCH_ENABLE)
        {
            CurrentProcess->Flags.ImageDispatchEnable = TRUE;
        }

        /* These are turned on by default if no-execution is also enabled */
        if (CurrentProcess->Flags.ExecuteEnable)
        {
            CurrentProcess->Flags.ExecuteDispatchEnable = TRUE;
            CurrentProcess->Flags.ImageDispatchEnable = TRUE;
        }

        /* All good */
        Status = STATUS_SUCCESS;
    }

    /* Release the lock and return status */
    KiReleaseProcessLock(&ProcessLock);
    return Status;
}

/* EOF */
