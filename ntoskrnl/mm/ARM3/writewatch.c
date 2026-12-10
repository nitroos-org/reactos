/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Write watch: VirtualAlloc(MEM_WRITE_WATCH), GetWriteWatch and ResetWriteWatch
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A private allocation made with MEM_WRITE_WATCH keeps one bit per page: the page was written since the allocation or
 * since the bit was last reset. Writes are seen as faults. While a page of such an allocation is mapped, its PTE does
 * not let the processor write (the page is "armed"), whatever the protection of the page says: the first write faults,
 * the fault handler sets the bit of the page and lets the PTE be written (MiWriteWatchWriteFault). A page that comes
 * back into the working set (first touch, transition, page file) is mapped armed (MiWriteWatchArmNewPte, before its
 * PTE is valid) and, when the fault that maps it is a write, marked and made writable (MiWriteWatchAfterFault).
 * Resetting the watch clears the bits and arms the pages again.
 *
 * The bits are kept in chunks of one page (32768 pages, 128 MB), allocated when the first page of the chunk is written,
 * so that a reservation of hundreds of gigabytes costs no more than its chunk table. A chunk that cannot be allocated
 * counts every page of it as written (never fewer pages than were written) until a reset covers all its pages or it can
 * be allocated after all: the next write to it tries again, and so does a reset of part of it.
 *
 * The process flag PSF_WRITE_WATCH_BIT is set with the first such allocation: a process without it never pays for any
 * of this in the fault path.
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* DEFINITIONS ****************************************************************/

#if defined(_M_IX86) || defined(_M_AMD64)
#define MI_WRITE_WATCH_SUPPORTED 1
#endif

#define MI_WRITE_WATCH_TAG          'wWmM'
#define MI_WW_PAGES_PER_CHUNK       (PAGE_SIZE * 8)
#define MI_WW_ULONGS_PER_CHUNK      (PAGE_SIZE / sizeof(ULONG))

/* The most pages one allocation can cover: 1 TB (a chunk table of 64 KB) */
#define MI_WW_MAX_PAGES             ((ULONG_PTR)1 << (40 - PAGE_SHIFT))

/* The mark of a chunk that could not be allocated: every page of it counts as written */
#define MI_WW_CHUNK_ALL             ((PULONG)(ULONG_PTR)1)

/* Where the table of a write watch VAD is: right behind the VAD, in the same allocation */
typedef struct _MI_WRITE_WATCH_TABLE
{
    ULONG_PTR Chunks;           /* the length of Chunk */
    ULONG_PTR HeadPages;        /* pages released from the start of the VAD since the table was made */
    PEPROCESS Process;          /* the process whose nonpaged pool quota pays for the table and the chunks */
    SIZE_T QuotaCharged;        /* what it was charged so far */
    PULONG Chunk[1];            /* one page of bits each, NULL while no page of it was written, MI_WW_CHUNK_ALL while
                                   it could not be had */
} MI_WRITE_WATCH_TABLE, *PMI_WRITE_WATCH_TABLE;

#define MI_WW_TABLE(Vad) ((PMI_WRITE_WATCH_TABLE)((PUCHAR)(Vad) + sizeof(MMVAD_LONG)))

/* A write watch VAD is a private one with the WriteWatch flag. The flags are set by whoever makes a VAD, so a pool block
   that held a write watch VAD before cannot make the next VAD in it look like one, as a pointer kept in it could */
#define MI_IS_WRITE_WATCH_VAD(Vad) \
    ((Vad)->u.VadFlags.PrivateMemory && !MI_IS_MEMORY_AREA_VAD(Vad) && (Vad)->u2.VadFlags2.WriteWatch)

/* The place of the bit of a page in the table: counted from where the VAD started when the table was made */
#define MI_WW_INDEX(Vad, Vpn) ((Vpn) - (Vad)->StartingVpn + MI_WW_TABLE(Vad)->HeadPages)

/* PRIVATE FUNCTIONS **********************************************************/

#if DBG
/* Debug builds only, for the tests: a one-shot value under
 * HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management, set back to 0 when it is taken (by the next
 * write watch allocation):
 *   WriteWatchInjectChunkFailAt = N | (L << 16)   the pages of bits taken after that, number N and the L - 1 after it
 *                                                 (L = 0 counts as 1), cannot be had */
static LONG MiWriteWatchDbgFailAt;
static LONG MiWriteWatchDbgFailLast;
static LONG MiWriteWatchDbgCount;

static
VOID
MiWriteWatchDbgArm(VOID)
{
    static const WCHAR Path[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
    static WCHAR Name[] = L"WriteWatchInjectChunkFailAt";
    ULONG Value = 0, Zero = 0;
    RTL_QUERY_REGISTRY_TABLE Table[2];

    if (KeGetCurrentIrql() > APC_LEVEL)
        return;

    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[0].Name = Name;
    Table[0].EntryContext = &Value;
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Path, Table, NULL, NULL)) || Value == 0)
        return;

    RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, Path, Name, REG_DWORD, &Zero, sizeof(Zero));
    InterlockedExchange(&MiWriteWatchDbgCount, 0);
    InterlockedExchange(&MiWriteWatchDbgFailLast, (LONG)((Value & 0xFFFF) + max(Value >> 16, 1) - 1));
    InterlockedExchange(&MiWriteWatchDbgFailAt, (LONG)(Value & 0xFFFF));
}

static
BOOLEAN
MiWriteWatchDbgChunkFails(VOID)
{
    LONG Count;

    if (!MiWriteWatchDbgFailAt)
        return FALSE;

    Count = InterlockedIncrement(&MiWriteWatchDbgCount);
    if (Count > MiWriteWatchDbgFailLast)
        InterlockedExchange(&MiWriteWatchDbgFailAt, 0);

    return Count >= MiWriteWatchDbgFailAt && Count <= MiWriteWatchDbgFailLast;
}
#endif

SIZE_T
NTAPI
MiWriteWatchVadSize(_In_ ULONG_PTR Pages)
{
    ULONG_PTR Chunks = (Pages + MI_WW_PAGES_PER_CHUNK - 1) / MI_WW_PAGES_PER_CHUNK;

    return sizeof(MMVAD_LONG) + FIELD_OFFSET(MI_WRITE_WATCH_TABLE, Chunk) + Chunks * sizeof(PULONG);
}

BOOLEAN
NTAPI
MiWriteWatchIsSupported(_In_ SIZE_T RegionSize)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    return (RegionSize >> PAGE_SHIFT) <= MI_WW_MAX_PAGES;
#else
    UNREFERENCED_PARAMETER(RegionSize);
    return FALSE;
#endif
}

/* Prepares a VAD that was allocated with MiWriteWatchVadSize and zeroed. The VAD itself (sizeof(MMVAD_LONG)) is charged
 * by the caller; the table behind it is charged here to the process' nonpaged pool quota */
NTSTATUS
NTAPI
MiWriteWatchInitializeVad(_In_ PMMVAD Vad, _In_ ULONG_PTR Pages, _In_ PEPROCESS Process)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    SIZE_T TableSize = MiWriteWatchVadSize(Pages) - sizeof(MMVAD_LONG);
    NTSTATUS Status;

#if DBG
    MiWriteWatchDbgArm();
#endif

    Status = PsChargeProcessNonPagedPoolQuota(Process, TableSize);
    if (!NT_SUCCESS(Status))
        return Status;

    Vad->u2.VadFlags2.WriteWatch = 1;
    Table->Chunks = (Pages + MI_WW_PAGES_PER_CHUNK - 1) / MI_WW_PAGES_PER_CHUNK;
    Table->Process = Process;
    Table->QuotaCharged = TableSize;

    /* From now on this process has pages that fault to be watched */
    PspSetProcessFlag(Process, PSF_WRITE_WATCH_BIT);
    return STATUS_SUCCESS;
}

VOID
NTAPI
MiWriteWatchFreeVad(_In_ PMMVAD Vad)
{
    PMI_WRITE_WATCH_TABLE Table;
    ULONG_PTR i;

    if (!MI_IS_WRITE_WATCH_VAD(Vad))
        return;

    Table = MI_WW_TABLE(Vad);
    for (i = 0; i < Table->Chunks; i++)
    {
        if (Table->Chunk[i] && Table->Chunk[i] != MI_WW_CHUNK_ALL)
        {
            ExFreePoolWithTag(Table->Chunk[i], MI_WRITE_WATCH_TAG);
            Table->Chunk[i] = NULL;
        }
    }

    if (Table->QuotaCharged)
    {
        PsReturnProcessNonPagedPoolQuota(Table->Process, Table->QuotaCharged);
        Table->QuotaCharged = 0;
    }

    /* The table is gone */
    Vad->u2.VadFlags2.WriteWatch = 0;
}

/* A page of bits, paid by the process: all zero, or all ones for a chunk whose pages count as written. NULL when the
 * process cannot pay for it or the pool has none */
static
PULONG
MiWriteWatchAllocChunk(_In_ PMI_WRITE_WATCH_TABLE Table, _In_ BOOLEAN AllWritten)
{
    PULONG Chunk;

#if DBG
    if (MiWriteWatchDbgChunkFails())
        return NULL;
#endif

    if (!NT_SUCCESS(PsChargeProcessNonPagedPoolQuota(Table->Process, PAGE_SIZE)))
        return NULL;

    Chunk = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, MI_WRITE_WATCH_TAG);
    if (!Chunk)
    {
        PsReturnProcessNonPagedPoolQuota(Table->Process, PAGE_SIZE);
        return NULL;
    }

    Table->QuotaCharged += PAGE_SIZE;
    RtlFillMemory(Chunk, PAGE_SIZE, AllWritten ? 0xFF : 0);
    return Chunk;
}

/* The working set lock is held */
static
VOID
MiWriteWatchSetBit(_In_ PMMVAD Vad, _In_ ULONG_PTR Vpn)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    ULONG_PTR Index = MI_WW_INDEX(Vad, Vpn);
    ULONG_PTR ChunkIndex = Index / MI_WW_PAGES_PER_CHUNK;
    ULONG Bit = (ULONG)(Index % MI_WW_PAGES_PER_CHUNK);
    PULONG Chunk = Table->Chunk[ChunkIndex];

    /* Every page of this chunk counts as written already */
    if (Chunk == MI_WW_CHUNK_ALL)
        return;

    if (!Chunk)
    {
        /* A chunk that cannot be had counts every page of it as written; the next write tries again once it was reset */
        Chunk = MiWriteWatchAllocChunk(Table, FALSE);
        if (!Chunk)
        {
            Table->Chunk[ChunkIndex] = MI_WW_CHUNK_ALL;
            return;
        }
        Table->Chunk[ChunkIndex] = Chunk;
    }

    Chunk[Bit / 32] |= (1UL << (Bit % 32));
}

static
BOOLEAN
MiWriteWatchTestBit(_In_ PMMVAD Vad, _In_ ULONG_PTR Vpn)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    ULONG_PTR Index = MI_WW_INDEX(Vad, Vpn);
    ULONG_PTR ChunkIndex = Index / MI_WW_PAGES_PER_CHUNK;
    ULONG Bit = (ULONG)(Index % MI_WW_PAGES_PER_CHUNK);
    PULONG Chunk = Table->Chunk[ChunkIndex];

    if (Chunk == MI_WW_CHUNK_ALL)
        return TRUE;
    if (!Chunk)
        return FALSE;

    return (Chunk[Bit / 32] & (1UL << (Bit % 32))) != 0;
}

static
VOID
MiWriteWatchClearBit(_In_ PMMVAD Vad, _In_ ULONG_PTR Vpn)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    ULONG_PTR Index = MI_WW_INDEX(Vad, Vpn);
    ULONG_PTR ChunkIndex = Index / MI_WW_PAGES_PER_CHUNK;
    ULONG Bit = (ULONG)(Index % MI_WW_PAGES_PER_CHUNK);
    PULONG Chunk = Table->Chunk[ChunkIndex];

    if (!Chunk)
        return;

    if (Chunk == MI_WW_CHUNK_ALL)
    {
        /* A part of the chunk is forgotten: it needs its bits now. Without them the page stays written until a reset
           covers the whole chunk (MiWriteWatchForgetCoveredChunks) */
        Chunk = MiWriteWatchAllocChunk(Table, TRUE);
        if (!Chunk)
            return;
        Table->Chunk[ChunkIndex] = Chunk;
    }

    Chunk[Bit / 32] &= ~(1UL << (Bit % 32));
}

/* A reset covered the pages FirstVpn to LastVpn: a chunk that could not be had and whose pages all lie in them has no
 * page left that counts as written */
static
VOID
MiWriteWatchForgetCoveredChunks(_In_ PMMVAD Vad, _In_ ULONG_PTR FirstVpn, _In_ ULONG_PTR LastVpn)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    ULONG_PTR FirstIndex = MI_WW_INDEX(Vad, FirstVpn);
    ULONG_PTR LastIndex = MI_WW_INDEX(Vad, LastVpn);
    ULONG_PTR VadFirstIndex = Table->HeadPages;
    ULONG_PTR VadLastIndex = Table->HeadPages + (Vad->EndingVpn - Vad->StartingVpn);
    ULONG_PTR ChunkIndex;

    for (ChunkIndex = FirstIndex / MI_WW_PAGES_PER_CHUNK;
         ChunkIndex <= LastIndex / MI_WW_PAGES_PER_CHUNK;
         ChunkIndex++)
    {
        /* The pages of the chunk that belong to the VAD */
        ULONG_PTR ChunkFirst = max(ChunkIndex * MI_WW_PAGES_PER_CHUNK, VadFirstIndex);
        ULONG_PTR ChunkLast = min(ChunkIndex * MI_WW_PAGES_PER_CHUNK + MI_WW_PAGES_PER_CHUNK - 1, VadLastIndex);

        if (Table->Chunk[ChunkIndex] == MI_WW_CHUNK_ALL && ChunkFirst >= FirstIndex && ChunkLast <= LastIndex)
            Table->Chunk[ChunkIndex] = NULL;
    }
}

/* Lets the processors write the page (Writable) or not: only that bit changes, whatever the processors do to the others */
static
VOID
MiWriteWatchSetPteWritable(_In_ PMMPTE PointerPte, _In_ BOOLEAN Writable)
{
    MMPTE OldPte, NewPte;

    for (;;)
    {
        OldPte = *PointerPte;
        if (!OldPte.u.Hard.Valid)
            return;

        NewPte = OldPte;
        if (Writable)
            MI_MAKE_WRITE_PAGE(&NewPte);
        else
            MI_MAKE_READ_ONLY_PAGE(&NewPte);

        if (NewPte.u.Long == OldPte.u.Long)
            return;

        if (InterlockedCompareExchangePte(PointerPte, NewPte.u.Long, OldPte.u.Long) == OldPte.u.Long)
            return;
    }
}

/* Whether the protection of the page, not what the PTE lets the processors do now, allows writing */
static
BOOLEAN
MiWriteWatchPageIsWritable(_In_ PMMPTE PointerPte)
{
    MMPTE Pte = *PointerPte;
    PMMPFN Pfn1;

    if (!Pte.u.Hard.Valid)
        return FALSE;

    Pfn1 = MiGetPfnEntry(PFN_FROM_PTE(&Pte));
    if (!Pfn1 || Pfn1->u3.e1.PrototypePte)
        return FALSE;

    return (Pfn1->OriginalPte.u.Soft.Protection & 7) >= MM_READWRITE;
}

/* Whether the page table that holds the PTE of the address is mapped (a page table of a decommitted range is gone) */
static
BOOLEAN
MiWriteWatchPageTableValid(_In_ PVOID Address)
{
#if _MI_PAGING_LEVELS == 4
    return MiIsPdeForAddressValid(Address);
#else
    return MiAddressToPde(Address)->u.Hard.Valid;
#endif
}

/* The pages of a chunk that was never written have no bit set: a loop over them goes on at the next chunk.
 * *Vpn is the page the loop is at; the loop adds one before the next test */
static
VOID
MiWriteWatchSkipEmptyChunk(_In_ PMMVAD Vad, _Inout_ PULONG_PTR Vpn)
{
    PMI_WRITE_WATCH_TABLE Table = MI_WW_TABLE(Vad);
    ULONG_PTR Index = MI_WW_INDEX(Vad, *Vpn);
    ULONG_PTR ChunkIndex = Index / MI_WW_PAGES_PER_CHUNK;

    if (!Table->Chunk[ChunkIndex])
        *Vpn += (ChunkIndex + 1) * MI_WW_PAGES_PER_CHUNK - 1 - Index;
}

static
PMMVAD
MiWriteWatchVadOf(_In_ PVOID Address)
{
    PMMVAD Vad = MiLocateAddress(Address);

    if (Vad && MI_IS_WRITE_WATCH_VAD(Vad))
        return Vad;

    return NULL;
}

BOOLEAN
NTAPI
MiWriteWatchIsVad(_In_ PMMVAD Vad)
{
    return MI_IS_WRITE_WATCH_VAD(Vad);
}

/* NtFreeVirtualMemory releases the first pages of the VAD, up to NewStartingVpn (the working set lock is held, the
 * VAD still has its old start): the bits of the pages that stay keep their place */
VOID
NTAPI
MiWriteWatchReleaseHead(_In_ PMMVAD Vad, _In_ ULONG_PTR NewStartingVpn)
{
    if (MI_IS_WRITE_WATCH_VAD(Vad))
        MI_WW_TABLE(Vad)->HeadPages += NewStartingVpn - Vad->StartingVpn;
}

/* NtFreeVirtualMemory released pages in the middle of the VAD: NewVad (made with MiWriteWatchVadSize and
 * MiWriteWatchInitializeVad for its own pages) takes the pages after the hole, which keep their bits (the working set
 * lock is held, Vad still has its old start) */
VOID
NTAPI
MiWriteWatchSplitVad(_In_ PMMVAD Vad, _In_ PMMVAD NewVad)
{
    ULONG_PTR Vpn;

    for (Vpn = NewVad->StartingVpn; Vpn <= NewVad->EndingVpn; Vpn++)
    {
        if (!MiWriteWatchTestBit(Vad, Vpn))
        {
            MiWriteWatchSkipEmptyChunk(Vad, &Vpn);
            continue;
        }
        MiWriteWatchSetBit(NewVad, Vpn);
    }
}

/* A write to a mapped page whose PTE is armed. The working set lock is held.
 * TRUE: the write is allowed, the page is marked, and the instruction can run again */
BOOLEAN
NTAPI
MiWriteWatchWriteFault(_In_ PVOID Address, _In_ PMMPTE PointerPte)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    PMMVAD Vad;

    if (Address > MM_HIGHEST_USER_ADDRESS)
        return FALSE;

    Vad = MiWriteWatchVadOf(Address);
    if (!Vad || !MiWriteWatchPageIsWritable(PointerPte))
        return FALSE;

    MiWriteWatchSetBit(Vad, (ULONG_PTR)Address >> PAGE_SHIFT);
    MiWriteWatchSetPteWritable(PointerPte, TRUE);
    return TRUE;
#else
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(PointerPte);
    return FALSE;
#endif
}

/* The fault path is about to make the PTE of a user page valid (the working set lock is held). A page of a write
 * watch allocation is mapped armed: once the PTE is valid, another processor can write the page without a fault, so
 * the PTE must not let it write before the bit is set. MiWriteWatchAfterFault marks a page that a write mapped */
VOID
NTAPI
MiWriteWatchArmNewPte(_In_ PVOID Address, _In_ PMMPTE PointerPte, _Inout_ PMMPTE TempPte)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    /* Only the PTE of the page itself: not a page table or a prototype PTE resolved for the address */
    if ((Address > MM_HIGHEST_USER_ADDRESS) ||
        (PointerPte != MiAddressToPte(Address)) ||
        !MI_PROCESS_HAS_WRITE_WATCH(PsGetCurrentProcess()) ||
        !MI_IS_PAGE_WRITEABLE(TempPte))
    {
        return;
    }

    if (MiWriteWatchVadOf(Address))
        MI_MAKE_READ_ONLY_PAGE(TempPte);
#else
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(PointerPte);
    UNREFERENCED_PARAMETER(TempPte);
#endif
}

/* The same for a PTE rebuilt from a new protection (VirtualProtect): the page stays armed */
VOID
NTAPI
MiWriteWatchArmVadPte(_In_ PMMVAD Vad, _Inout_ PMMPTE TempPte)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    if (MI_IS_WRITE_WATCH_VAD(Vad))
        MI_MAKE_READ_ONLY_PAGE(TempPte);
#else
    UNREFERENCED_PARAMETER(Vad);
    UNREFERENCED_PARAMETER(TempPte);
#endif
}

/* A fault mapped the page (the working set lock is held), armed (MiWriteWatchArmNewPte). A write marks the page and
 * lets the processors write it; a read leaves it armed, and a page that was mapped writable all the same is armed */
VOID
NTAPI
MiWriteWatchAfterFault(_In_ PVOID Address, _In_ PMMPTE PointerPte, _In_ BOOLEAN WriteFault)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    PMMVAD Vad;
    MMPTE Pte;

    if (Address > MM_HIGHEST_USER_ADDRESS)
        return;

    Vad = MiWriteWatchVadOf(Address);
    if (!Vad)
        return;

    Pte = *PointerPte;
    if (!Pte.u.Hard.Valid || !MiWriteWatchPageIsWritable(PointerPte))
        return;

    if (WriteFault)
    {
        MiWriteWatchSetBit(Vad, (ULONG_PTR)Address >> PAGE_SHIFT);
        if (!MI_IS_PAGE_WRITEABLE(&Pte))
            MiWriteWatchSetPteWritable(PointerPte, TRUE);
    }
    else if (MI_IS_PAGE_WRITEABLE(&Pte))
    {
        MiWriteWatchSetPteWritable(PointerPte, FALSE);
        KeFlushSingleTb(PAGE_ALIGN(Address), TRUE);
    }
#else
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(PointerPte);
    UNREFERENCED_PARAMETER(WriteFault);
#endif
}

/*
 * The pages written in [StartAddress, EndAddress] (page aligned, inclusive), the lowest first, at most *Count of them,
 * into Results (kernel memory). *Count is the number found; *Next is where the next call has to start when it was
 * not the end that stopped this one. Reset: the pages found are armed again and forgotten.
 */
NTSTATUS
NTAPI
MiQueryWriteWatch(_In_ PEPROCESS Process,
                  _In_ BOOLEAN Reset,
                  _In_ ULONG_PTR StartAddress,
                  _In_ ULONG_PTR EndAddress,
                  _Out_writes_(*Count) PVOID *Results,
                  _Inout_ PULONG_PTR Count,
                  _Out_ PULONG_PTR Next)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    PMMVAD Vad;
    PMMSUPPORT AddressSpace;
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR Vpn, LastVpn, Found = 0, Capacity = *Count;
    NTSTATUS Status = STATUS_SUCCESS;
    MM_TB_FLUSH_LIST FlushList;

    ASSERT(Process == PsGetCurrentProcess());
    MmInitializeTbFlushList(&FlushList, TRUE);

    *Next = EndAddress + 1;

    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);
    if (Process->VmDeleted)
    {
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    /* The whole range lies in one allocation made with MEM_WRITE_WATCH */
    Vad = MiLocateAddress((PVOID)StartAddress);
    if (!Vad || !MI_IS_WRITE_WATCH_VAD(Vad) || (EndAddress >> PAGE_SHIFT) > Vad->EndingVpn)
    {
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_INVALID_PARAMETER;
    }

    Vpn = StartAddress >> PAGE_SHIFT;
    LastVpn = EndAddress >> PAGE_SHIFT;

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    for (; Vpn <= LastVpn; Vpn++)
    {
        if (Found == Capacity)
        {
            *Next = Vpn << PAGE_SHIFT;
            break;
        }

        if (!MiWriteWatchTestBit(Vad, Vpn))
        {
            MiWriteWatchSkipEmptyChunk(Vad, &Vpn);
            continue;
        }

        Results[Found++] = (PVOID)(Vpn << PAGE_SHIFT);

        if (Reset)
        {
            PVOID Address = (PVOID)(Vpn << PAGE_SHIFT);
            PMMPTE PointerPte = MiAddressToPte(Address);

            MiWriteWatchClearBit(Vad, Vpn);

            /* Arm the page again if it is mapped (its page table can be gone) */
            if (MiWriteWatchPageTableValid(Address) && PointerPte->u.Hard.Valid &&
                MiWriteWatchPageIsWritable(PointerPte))
            {
                MiWriteWatchSetPteWritable(PointerPte, FALSE);
                MmAddToTbFlushList(&FlushList, Address);
            }
        }
    }

    /* The pages from the start up to where the loop stopped were looked at */
    if (Reset && Vpn > (StartAddress >> PAGE_SHIFT))
        MiWriteWatchForgetCoveredChunks(Vad, StartAddress >> PAGE_SHIFT, min(Vpn - 1, LastVpn));

    /* No processor writes an armed page without a fault once this returns */
    MmFlushTbList(&FlushList);

    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    MmUnlockAddressSpace(AddressSpace);

    *Count = Found;
    return Status;
#else
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Reset);
    UNREFERENCED_PARAMETER(StartAddress);
    UNREFERENCED_PARAMETER(EndAddress);
    UNREFERENCED_PARAMETER(Results);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Next);
    return STATUS_INVALID_PARAMETER;
#endif
}

/*
 * Pages that MiQueryWriteWatch reset and that could not be given to the caller (its result array was gone) count as
 * written again: the next call reports them. A page that is no longer in a write watch allocation (released or made
 * again meanwhile) has no bit to take back.
 */
VOID
NTAPI
MiRestoreWriteWatch(_In_ PEPROCESS Process, _In_reads_(Count) PVOID *Pages, _In_ ULONG_PTR Count)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    PMMSUPPORT AddressSpace;
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR i;

    ASSERT(Process == PsGetCurrentProcess());

    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);
    if (Process->VmDeleted)
    {
        MmUnlockAddressSpace(AddressSpace);
        return;
    }

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    for (i = 0; i < Count; i++)
    {
        PMMVAD Vad = MiWriteWatchVadOf(Pages[i]);

        if (Vad)
            MiWriteWatchSetBit(Vad, (ULONG_PTR)Pages[i] >> PAGE_SHIFT);
    }

    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    MmUnlockAddressSpace(AddressSpace);
#else
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Pages);
    UNREFERENCED_PARAMETER(Count);
#endif
}

/* ResetWriteWatch: forget every page of the range and arm them again */
NTSTATUS
NTAPI
MiResetWriteWatch(_In_ PEPROCESS Process, _In_ ULONG_PTR StartAddress, _In_ ULONG_PTR EndAddress)
{
#ifdef MI_WRITE_WATCH_SUPPORTED
    PMMVAD Vad;
    PMMSUPPORT AddressSpace;
    PETHREAD Thread = PsGetCurrentThread();
    ULONG_PTR Vpn, LastVpn;
    MM_TB_FLUSH_LIST FlushList;

    ASSERT(Process == PsGetCurrentProcess());
    MmInitializeTbFlushList(&FlushList, TRUE);

    AddressSpace = MmGetCurrentAddressSpace();
    MmLockAddressSpace(AddressSpace);
    if (Process->VmDeleted)
    {
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    Vad = MiLocateAddress((PVOID)StartAddress);
    if (!Vad || !MI_IS_WRITE_WATCH_VAD(Vad) || (EndAddress >> PAGE_SHIFT) > Vad->EndingVpn)
    {
        MmUnlockAddressSpace(AddressSpace);
        return STATUS_INVALID_PARAMETER;
    }

    Vpn = StartAddress >> PAGE_SHIFT;
    LastVpn = EndAddress >> PAGE_SHIFT;

    MiLockProcessWorkingSetUnsafe(Process, Thread);

    for (; Vpn <= LastVpn; Vpn++)
    {
        PVOID Address = (PVOID)(Vpn << PAGE_SHIFT);
        PMMPTE PointerPte = MiAddressToPte(Address);

        /* A page nobody wrote is armed already (or not mapped) */
        if (!MiWriteWatchTestBit(Vad, Vpn))
        {
            MiWriteWatchSkipEmptyChunk(Vad, &Vpn);
            continue;
        }

        MiWriteWatchClearBit(Vad, Vpn);

        if (MiWriteWatchPageTableValid(Address) && PointerPte->u.Hard.Valid && MiWriteWatchPageIsWritable(PointerPte))
        {
            MiWriteWatchSetPteWritable(PointerPte, FALSE);
            MmAddToTbFlushList(&FlushList, Address);
        }
    }

    MiWriteWatchForgetCoveredChunks(Vad, StartAddress >> PAGE_SHIFT, LastVpn);

    /* No processor writes an armed page without a fault once this returns */
    MmFlushTbList(&FlushList);

    MiUnlockProcessWorkingSetUnsafe(Process, Thread);
    MmUnlockAddressSpace(AddressSpace);

    return STATUS_SUCCESS;
#else
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(StartAddress);
    UNREFERENCED_PARAMETER(EndAddress);
    return STATUS_INVALID_PARAMETER;
#endif
}
