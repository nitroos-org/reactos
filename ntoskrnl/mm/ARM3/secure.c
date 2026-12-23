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
 * In this version a range must lie in one private ARM3 VAD (memory of NtAllocateVirtualMemory). Views of
 * sections are refused; they come with the checks in the section view paths.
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
} MI_SECURE_ENTRY, *PMI_SECURE_ENTRY;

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
        if (State != MEM_COMMIT)
            return FALSE;
        if (Protect & (PAGE_GUARD | PAGE_NOACCESS))
            return FALSE;
        if (ProbeMode == PAGE_READWRITE)
        {
            if (!(Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
                return FALSE;
        }
        else
        {
            if (!(Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                             PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)))
                return FALSE;
        }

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
        /* One private ARM3 allocation holds the whole range */
        Vad = MiLocateAddress((PVOID)StartingAddress);
        if ((Vad != NULL) &&
            !MI_IS_MEMORY_AREA_VAD(Vad) &&
            Vad->u.VadFlags.PrivateMemory &&
            (Vad->u.VadFlags.VadType == VadNone) &&
            ((EndingAddress >> PAGE_SHIFT) <= Vad->EndingVpn))
        {
            for (Walk = Process->MmSecuredRanges, Count = 0; Walk != NULL; Walk = Walk->Next)
                Count++;

            if (Count < MI_MAX_SECURED_RANGES)
            {
                MiLockProcessWorkingSetShared(Process, Thread);
                Ok = MiIsRangeAccessible(Process, Vad, StartingAddress, EndingAddress, ProbeMode);
                MiUnlockProcessWorkingSetShared(Process, Thread);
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

    /* Not a handle of ours: win32k still passes markers below the system range for objects it never secured */
    if (((ULONG_PTR)Entry < (ULONG_PTR)MmSystemRangeStart) || (Entry->Signature != MI_SECURE_ENTRY_SIGNATURE))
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

/* EOF */
