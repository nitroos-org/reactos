/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Secured ranges of user memory (MmSecureVirtualMemory / MmUnsecureVirtualMemory)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/*
 * A secured range is a page-aligned range of user memory of one process that cannot be freed, decommitted or made
 * less accessible than the mode it was secured with, by the process or by anyone with a handle to it, until the
 * handle MmSecureVirtualMemory returned is given to MmUnsecureVirtualMemory. The kernel can then use the range
 * outside an exception frame (the bits of a DIB section, for one).
 *
 * The entries of a process are a singly linked list hanging off EPROCESS.MmSecuredRanges. The list is read and
 * changed only under the address space lock (AddressCreationLock) of that process. The handle is the entry; it
 * holds a reference on the process, so that unsecuring after the process has ended finds a valid EPROCESS: the
 * address space teardown (MmCleanProcessAddressSpace) takes every entry off the list first, and unsecuring such an
 * entry only frees it.
 *
 * A range lies in one private ARM3 VAD (memory of NtAllocateVirtualMemory) or in one view of a data section (an ARM3
 * view of a paging file section, or a RosMm view of a file). A view a secured range lies in cannot be unmapped either
 * (Windows 10 19045, measured: STATUS_INVALID_PAGE_PROTECTION for the view of a DIB section); its owner ends the range
 * and unmaps that same view with MmUnmapSecuredView. Image views are refused.
 */

#define MI_SECURE_ENTRY_SIGNATURE 'eSmM'

/* A bound on the entries of one process, whatever its pool quota: callers secure one range per object they own
   (one per DIB section, which the GDI handle quota of the process already bounds at 10000) */
#define MI_MAX_SECURED_RANGES 65536

typedef struct _MI_SECURE_ENTRY
{
    struct _MI_SECURE_ENTRY *Next;
    ULONG Signature;
    BOOLEAN Linked;         /* still on the list of its process (FALSE once the address space is gone) */
    PEPROCESS Process;      /* referenced */
    ULONG_PTR StartingAddress;
    ULONG_PTR EndingAddress; /* last byte, inclusive */
    ULONG ProbeMode;        /* PAGE_READWRITE or PAGE_READONLY */
    PMMVAD View;            /* the view the range lies in, NULL for private memory (compared, never followed) */
} MI_SECURE_ENTRY, *PMI_SECURE_ENTRY;

/* Is this a handle MmSecureVirtualMemory returned? win32k still passes markers below the system range for objects it
   never secured */
static
BOOLEAN
MiIsSecureEntry(
    _In_ PVOID SecureHandle)
{
    PMI_SECURE_ENTRY Entry = SecureHandle;

    return ((ULONG_PTR)Entry >= (ULONG_PTR)MmSystemRangeStart) && (Entry->Signature == MI_SECURE_ENTRY_SIGNATURE);
}

/* PRIVATE FUNCTIONS **********************************************************/

/*
 * May the range [StartingAddress, EndingAddress] of the process be freed, decommitted (ProtectionMask
 * MM_DELETE_CHECK) or given the protection ProtectionMask? Called with the address space lock of the process held.
 * A process without secured ranges costs one read.
 */
NTSTATUS
NTAPI
MiCheckSecuredRanges(
    _In_ PEPROCESS Process,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG ProtectionMask)
{
    PMI_SECURE_ENTRY Entry;

    for (Entry = Process->MmSecuredRanges; Entry != NULL; Entry = Entry->Next)
    {
        CHAR Required;

        /* Ranges that do not overlap are not concerned */
        if ((StartingAddress > Entry->EndingAddress) || (EndingAddress < Entry->StartingAddress))
            continue;

        /* Freeing or decommitting a secured page */
        if (ProtectionMask >= MM_DELETE_CHECK)
            return STATUS_INVALID_PAGE_PROTECTION;

        /* A guard page or no access is less than any mode */
        if (((ProtectionMask & MM_PROTECT_SPECIAL) == MM_GUARDPAGE) || (ProtectionMask == MM_NOACCESS))
            return STATUS_INVALID_PAGE_PROTECTION;

        Required = (Entry->ProbeMode == PAGE_READWRITE) ? MM_READ_WRITE_ALLOWED : MM_READ_ONLY_ALLOWED;
        if (MmReadWrite[ProtectionMask & 0x1F] < Required)
            return STATUS_INVALID_PAGE_PROTECTION;
    }

    return STATUS_SUCCESS;
}

/*
 * The address space of the process goes: its entries leave the list (their handles stay valid until they are
 * unsecured). Called by MmCleanProcessAddressSpace with the address space lock held.
 */
VOID
NTAPI
MiDetachSecuredRanges(
    _In_ PEPROCESS Process)
{
    PMI_SECURE_ENTRY Entry, Next;

    for (Entry = Process->MmSecuredRanges; Entry != NULL; Entry = Next)
    {
        Next = Entry->Next;
        Entry->Next = NULL;
        Entry->Linked = FALSE;
    }
    Process->MmSecuredRanges = NULL;
}

/*
 * May the view Vad be unmapped? Not while a secured range lies in it (Windows 10 19045, measured), except the one range
 * SecureHandle names, given by MmUnmapSecuredView: that one must still be on the list and lie in this same view, and it
 * leaves the list here. Called with the address space lock of the process held.
 */
NTSTATUS
NTAPI
MiCheckSecuredUnmap(
    _In_ PEPROCESS Process,
    _In_ PMMVAD Vad,
    _In_opt_ PVOID SecureHandle)
{
    PMI_SECURE_ENTRY Allowed = SecureHandle;
    PMI_SECURE_ENTRY Entry, *Link;
    ULONG_PTR StartingAddress = Vad->StartingVpn << PAGE_SHIFT;
    ULONG_PTR EndingAddress = (Vad->EndingVpn << PAGE_SHIFT) | (PAGE_SIZE - 1);

    /* The owner's own view, or none: an address that now holds another view is not unmapped */
    if ((Allowed != NULL) && (!Allowed->Linked || (Allowed->Process != Process) || (Allowed->View != Vad)))
        return STATUS_NOT_MAPPED_VIEW;

    for (Entry = Process->MmSecuredRanges; Entry != NULL; Entry = Entry->Next)
    {
        if ((Entry != Allowed) &&
            (StartingAddress <= Entry->EndingAddress) && (EndingAddress >= Entry->StartingAddress))
        {
            return STATUS_INVALID_PAGE_PROTECTION;
        }
    }

    if (Allowed != NULL)
    {
        for (Link = (PMI_SECURE_ENTRY *)&Process->MmSecuredRanges; *Link != NULL; Link = &(*Link)->Next)
        {
            if (*Link == Allowed)
            {
                *Link = Allowed->Next;
                break;
            }
        }
        Allowed->Next = NULL;
        Allowed->Linked = FALSE;
    }

    return STATUS_SUCCESS;
}

/* Does a page of this protection give at least the access of the mode? */
static
BOOLEAN
MiIsProtectionAccessible(
    _In_ ULONG Protect,
    _In_ ULONG ProbeMode)
{
    if (Protect & (PAGE_GUARD | PAGE_NOACCESS))
        return FALSE;
    if (ProbeMode == PAGE_READWRITE)
        return (Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) != 0;
    return (Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                       PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) != 0;
}

/* The pages of a RosMm file view are all committed: is each region of the range at least as accessible as the mode?
   Address space lock held */
static
BOOLEAN
MiIsRosViewRangeAccessible(
    _In_ PMEMORY_AREA MemoryArea,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG ProbeMode)
{
    ULONG_PTR Va = StartingAddress;
    PVOID RegionBase;
    PMM_REGION Region;

    while (Va <= EndingAddress)
    {
        Region = MmFindRegion((PVOID)MA_GetStartingAddress(MemoryArea),
                              &MemoryArea->SectionData.RegionListHead,
                              (PVOID)Va,
                              &RegionBase);
        if ((Region == NULL) || !MiIsProtectionAccessible(Region->Protect, ProbeMode))
            return FALSE;
        if ((ULONG_PTR)RegionBase + Region->Length <= Va)
            return FALSE;
        Va = (ULONG_PTR)RegionBase + Region->Length;
    }

    return TRUE;
}

/* Are all pages of the range committed and at least as accessible as the mode? Address space and working set
   (shared) locks held, in the context of the process */
static
BOOLEAN
MiIsRangeAccessible(
    _In_ PEPROCESS Process,
    _In_ PMMVAD Vad,
    _In_ ULONG_PTR StartingAddress,
    _In_ ULONG_PTR EndingAddress,
    _In_ ULONG ProbeMode)
{
    PVOID Va = (PVOID)StartingAddress;
    PVOID NextVa;
    ULONG State, Protect;

    while ((ULONG_PTR)Va <= EndingAddress)
    {
        State = MiQueryAddressState(Va, Vad, Process, &Protect, &NextVa);
        if ((State != MEM_COMMIT) || !MiIsProtectionAccessible(Protect, ProbeMode))
            return FALSE;

        /* MiQueryAddressState may return the start of the next page table: never step backwards or past the end */
        if ((ULONG_PTR)NextVa <= (ULONG_PTR)Va)
            NextVa = (PVOID)((ULONG_PTR)Va + PAGE_SIZE);
        Va = NextVa;
    }

    return TRUE;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/*
 * Secures [Address, Address + Length) of the current process for ProbeMode (PAGE_READWRITE or PAGE_READONLY).
 * Returns the handle for MmUnsecureVirtualMemory, or NULL when the range cannot be secured (not user memory, not
 * all committed and accessible for the mode, not one private allocation, the process is ending, or no memory).
 */
PVOID
NTAPI
MmSecureVirtualMemory(
    _In_ PVOID Address,
    _In_ SIZE_T Length,
    _In_ ULONG ProbeMode)
{
    PEPROCESS Process = PsGetCurrentProcess();
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR StartingAddress, EndingAddress;
    PMI_SECURE_ENTRY Entry, Walk;
    ULONG Count;
    PMMVAD Vad;
    BOOLEAN Ok = FALSE;

    PAGED_CODE();

    if ((ProbeMode != PAGE_READWRITE) && (ProbeMode != PAGE_READONLY))
        return NULL;
    if ((Length == 0) || (Process == PsInitialSystemProcess))
        return NULL;
    if (((ULONG_PTR)Address > (ULONG_PTR)MM_HIGHEST_USER_ADDRESS) ||
        (((ULONG_PTR)MM_HIGHEST_USER_ADDRESS - (ULONG_PTR)Address) < Length - 1))
    {
        return NULL;
    }

    StartingAddress = (ULONG_PTR)PAGE_ALIGN(Address);
    EndingAddress = (((ULONG_PTR)Address + Length - 1) | (PAGE_SIZE - 1));

    /* The entry is made before any lock is taken, and charged to the process */
    Entry = ExAllocatePoolWithTag(PagedPool, sizeof(*Entry), TAG_MM);
    if (Entry == NULL)
        return NULL;
    if (!NT_SUCCESS(PsChargeProcessPagedPoolQuota(Process, sizeof(*Entry))))
    {
        ExFreePoolWithTag(Entry, TAG_MM);
        return NULL;
    }
    RtlZeroMemory(Entry, sizeof(*Entry));
    Entry->Signature = MI_SECURE_ENTRY_SIGNATURE;
    Entry->Process = Process;
    Entry->StartingAddress = StartingAddress;
    Entry->EndingAddress = EndingAddress;
    Entry->ProbeMode = ProbeMode;

    MmLockAddressSpace(&Process->Vm);

    if (!Process->VmDeleted)
    {
        /* One allocation holds the whole range: private ARM3 memory, an ARM3 view of a paging file section, or a
           RosMm view of a file (not of an image) */
        Vad = MiLocateAddress((PVOID)StartingAddress);
        if ((Vad != NULL) && ((EndingAddress >> PAGE_SHIFT) <= Vad->EndingVpn))
        {
            for (Walk = Process->MmSecuredRanges, Count = 0; Walk != NULL; Walk = Walk->Next)
                Count++;

            if (Count >= MI_MAX_SECURED_RANGES)
            {
                /* Ok stays FALSE */
            }
            else if (!MI_IS_MEMORY_AREA_VAD(Vad) &&
                     Vad->u.VadFlags.PrivateMemory &&
                     (Vad->u.VadFlags.VadType == VadNone))
            {
                MiLockProcessWorkingSetShared(Process, Thread);
                Ok = MiIsRangeAccessible(Process, Vad, StartingAddress, EndingAddress, ProbeMode);
                MiUnlockProcessWorkingSetShared(Process, Thread);
            }
            else if (MiIsPrototypeViewVad(Vad))
            {
                MiLockProcessWorkingSetShared(Process, Thread);
                Ok = MiIsRangeAccessible(Process, Vad, StartingAddress, EndingAddress, ProbeMode);
                MiUnlockProcessWorkingSetShared(Process, Thread);
                Entry->View = Vad;
            }
            else if (MI_IS_ROSMM_VAD(Vad) &&
                     (((PMEMORY_AREA)Vad)->Type == MEMORY_AREA_SECTION_VIEW) &&
                     (Vad->u.VadFlags.VadType != VadImageMap) &&
                     !((PMEMORY_AREA)Vad)->DeleteInProgress)
            {
                Ok = MiIsRosViewRangeAccessible((PMEMORY_AREA)Vad, StartingAddress, EndingAddress, ProbeMode);
                Entry->View = Vad;
            }
        }
    }

    if (Ok)
    {
        ObReferenceObject(Process);
        Entry->Linked = TRUE;
        Entry->Next = Process->MmSecuredRanges;
        Process->MmSecuredRanges = Entry;
    }

    MmUnlockAddressSpace(&Process->Vm);

    if (!Ok)
    {
        PsReturnProcessPagedPoolQuota(Process, sizeof(*Entry));
        ExFreePoolWithTag(Entry, TAG_MM);
        return NULL;
    }

    return Entry;
}

/*
 * Ends a secured range. Any process context; the process of the range may have ended.
 */
VOID
NTAPI
MmUnsecureVirtualMemory(
    _In_ PVOID SecureHandle)
{
    PMI_SECURE_ENTRY Entry = SecureHandle;
    PMI_SECURE_ENTRY *Link;
    PEPROCESS Process;

    PAGED_CODE();

    if (!MiIsSecureEntry(Entry))
    {
        DPRINT1("MmUnsecureVirtualMemory: %p is not a secure handle\n", SecureHandle);
        return;
    }

    Process = Entry->Process;

    MmLockAddressSpace(&Process->Vm);
    if (Entry->Linked)
    {
        for (Link = (PMI_SECURE_ENTRY *)&Process->MmSecuredRanges; *Link != NULL; Link = &(*Link)->Next)
        {
            if (*Link == Entry)
            {
                *Link = Entry->Next;
                break;
            }
        }
        Entry->Linked = FALSE;
    }
    MmUnlockAddressSpace(&Process->Vm);

    Entry->Signature = 0;
    PsReturnProcessPagedPoolQuota(Process, sizeof(*Entry));
    ExFreePoolWithTag(Entry, TAG_MM);
    ObDereferenceObject(Process);
}

/*
 * Ends a range secured in a view of a section and unmaps that view, in one step under the address space lock: the
 * process cannot unmap the view meanwhile and put another mapping at its address. The view is unmapped only if the
 * range is still on the list of its process and lies in the view it was secured in; after the address space is gone,
 * or for a range of private memory, nothing is unmapped. The handle is freed in every case. Any process context.
 */
NTSTATUS
NTAPI
MmUnmapSecuredView(
    _In_ PVOID SecureHandle)
{
    PMI_SECURE_ENTRY Entry = SecureHandle;
    PEPROCESS Process;
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    if (!MiIsSecureEntry(Entry))
    {
        DPRINT1("MmUnmapSecuredView: %p is not a secure handle\n", SecureHandle);
        return STATUS_INVALID_PARAMETER;
    }

    if (Entry->View == NULL)
    {
        Status = STATUS_NOT_MAPPED_VIEW;
    }
    else
    {
        /* The entry references the process */
        Process = Entry->Process;
        if (Process != PsGetCurrentProcess())
        {
            KeStackAttachProcess(&Process->Pcb, &ApcState);
            Attached = TRUE;
        }

        /* Takes the entry off the list when the view at its address is still the one it was secured in */
        Status = MiUnmapSecuredViewOfSection(Process, (PVOID)Entry->StartingAddress, Entry);

        if (Attached)
            KeUnstackDetachProcess(&ApcState);
    }

    if (!NT_SUCCESS(Status))
        DPRINT1("MmUnmapSecuredView: the view at %p was not unmapped (0x%lx)\n", (PVOID)Entry->StartingAddress, Status);

    MmUnsecureVirtualMemory(Entry);
    return Status;
}

/* EOF */
