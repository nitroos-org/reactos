#pragma once

#include <internal/arch/mm.h>

#ifdef __cplusplus
extern "C" {
#endif

/* TYPES *********************************************************************/

struct _EPROCESS;

extern PMMSUPPORT MmKernelAddressSpace;
extern PFN_COUNT MiFreeSwapPages;
extern PFN_COUNT MiUsedSwapPages;
extern PFN_COUNT MmNumberOfPhysicalPages;
extern UCHAR MmDisablePagingExecutive;
extern PFN_NUMBER MmLowestPhysicalPage;
extern PFN_NUMBER MmHighestPhysicalPage;
extern PFN_NUMBER MmAvailablePages;
extern PFN_NUMBER MmResidentAvailablePages;
extern ULONG MmThrottleTop;
extern ULONG MmThrottleBottom;

extern LIST_ENTRY MmLoadedUserImageList;

extern KMUTANT MmSystemLoadLock;

extern ULONG MmNumberOfPagingFiles;

/* The record of the drivers that were unloaded, as a debugger reads it */
#define MI_UNLOADED_DRIVERS 50
#define MI_UNLOADED_NAME_MAX 64
typedef struct _UNLOADED_DRIVERS
{
    UNICODE_STRING Name;
    PVOID StartAddress;
    PVOID EndAddress;
    LARGE_INTEGER CurrentTime;
} UNLOADED_DRIVERS, *PUNLOADED_DRIVERS;

extern PUNLOADED_DRIVERS MmUnloadedDrivers;
extern ULONG MmLastUnloadedDriver;
extern PVOID MmTriageActionTaken;
extern PVOID KernelVerifier;
extern MM_DRIVER_VERIFIER_DATA MmVerifierData;

extern SIZE_T MmTotalCommitLimit;
extern SIZE_T MmTotalCommitLimitMaximum;
extern SIZE_T MmTotalCommittedPages;

/*
 * Page-fault statistics for SystemPerformanceInformation: counted per processor in the PRCB fields Windows
 * uses (MmPageFaultCount, MmCopyOnWriteCount, ...) and summed when queried. Interlocked, never under a lock.
 */
#define MI_PRCB_COUNT_ADD(Field, N) \
    ((VOID)InterlockedExchangeAdd((volatile LONG*)&KeGetCurrentPrcb()->Field, (LONG)(N)))
#define MI_COUNT_PAGE_READ(Pages) \
    do { MI_PRCB_COUNT_ADD(MmPageReadCount, (Pages)); MI_PRCB_COUNT_ADD(MmPageReadIoCount, 1); } while (0)
extern SIZE_T MmSharedCommit;
extern SIZE_T MmDriverCommit;
extern SIZE_T MmProcessCommit;
extern SIZE_T MmPagedPoolCommit;
extern SIZE_T MmPeakCommitment;
extern SIZE_T MmtotalCommitLimitMaximum;
ULONG NTAPI MiQueryFreeSystemPtes(VOID); /* free system PTEs, including those waiting for their TLB flush */

extern PVOID MiDebugMapping; // internal
extern PMMPTE MmDebugPte; // internal

extern KSPIN_LOCK MmPfnLock;

//struct _KTRAP_FRAME;
struct _EPROCESS;
struct _MM_RMAP_ENTRY;
typedef ULONG_PTR SWAPENTRY;

//
// Pool Quota values
//
#define MI_QUOTA_NON_PAGED_NEEDED_PAGES             64
#define MI_NON_PAGED_QUOTA_MIN_RESIDENT_PAGES       200
#define MI_CHARGE_PAGED_POOL_QUOTA                  0x80000
#define MI_CHARGE_NON_PAGED_POOL_QUOTA              0x10000

//
// Special IRQL value (found in assertions)
//
#define MM_NOIRQL ((KIRQL)0xFFFFFFFF)

//
// MmDbgCopyMemory Flags
//
#define MMDBG_COPY_WRITE            0x00000001
#define MMDBG_COPY_PHYSICAL         0x00000002
#define MMDBG_COPY_UNSAFE           0x00000004
#define MMDBG_COPY_CACHED           0x00000008
#define MMDBG_COPY_UNCACHED         0x00000010
#define MMDBG_COPY_WRITE_COMBINED   0x00000020

//
// Maximum chunk size per copy
//
#define MMDBG_COPY_MAX_SIZE         0x8

#if defined(_X86_) // intenal for marea.c
#define MI_STATIC_MEMORY_AREAS              (14)
#else
#define MI_STATIC_MEMORY_AREAS              (13)
#endif

#define MEMORY_AREA_SECTION_VIEW            (1)
#ifdef NEWCC
#define MEMORY_AREA_CACHE                   (2)
#endif
#define MEMORY_AREA_OWNED_BY_ARM3           (15)
#define MEMORY_AREA_STATIC                  (0x80000000)

/* Although Microsoft says this isn't hardcoded anymore,
   they won't be able to change it. Stuff depends on it */
#define MM_VIRTMEM_GRANULARITY              (64 * 1024)

#define STATUS_MM_RESTART_OPERATION         ((NTSTATUS)0xD0000001)

/*
 * Additional flags for protection attributes
 */
#define PAGE_WRITETHROUGH                   (1024)

#define MC_USER                             (0)
#define MC_SYSTEM                           (1)
#define MC_MAXIMUM                          (2)

#define PAGED_POOL_MASK                     1
#define MUST_SUCCEED_POOL_MASK              2
#define CACHE_ALIGNED_POOL_MASK             4
#define QUOTA_POOL_MASK                     8
#define SESSION_POOL_MASK                   32
#define VERIFIER_POOL_MASK                  64

#define MAX_PAGING_FILES                    (16)

// FIXME: use ALIGN_UP_BY
#define MM_ROUND_UP(x,s)                    \
    ((PVOID)(((ULONG_PTR)(x)+(s)-1) & ~((ULONG_PTR)(s)-1)))

#define MM_ROUND_DOWN(x,s)                  \
    ((PVOID)(((ULONG_PTR)(x)) & ~((ULONG_PTR)(s)-1)))

/* PAGE_ROUND_UP and PAGE_ROUND_DOWN equivalent, with support for 64-bit-only data types */
#define PAGE_ROUND_UP_64(x) \
    (((x) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))

#define PAGE_ROUND_DOWN_64(x) \
    ((x) & ~(PAGE_SIZE - 1))

#define PAGE_FLAGS_VALID_FOR_SECTION \
    (PAGE_READONLY | \
     PAGE_READWRITE | \
     PAGE_WRITECOPY | \
     PAGE_EXECUTE | \
     PAGE_EXECUTE_READ | \
     PAGE_EXECUTE_READWRITE | \
     PAGE_EXECUTE_WRITECOPY | \
     PAGE_NOACCESS | \
     PAGE_NOCACHE | \
     PAGE_WRITECOMBINE)

#define PAGE_IS_READABLE                    \
    (PAGE_READONLY | \
    PAGE_READWRITE | \
    PAGE_WRITECOPY | \
    PAGE_EXECUTE_READ | \
    PAGE_EXECUTE_READWRITE | \
    PAGE_EXECUTE_WRITECOPY)

#define PAGE_IS_WRITABLE                    \
    (PAGE_READWRITE | \
    PAGE_WRITECOPY | \
    PAGE_EXECUTE_READWRITE | \
    PAGE_EXECUTE_WRITECOPY)

#define PAGE_IS_EXECUTABLE                  \
    (PAGE_EXECUTE | \
    PAGE_EXECUTE_READ | \
    PAGE_EXECUTE_READWRITE | \
    PAGE_EXECUTE_WRITECOPY)

#define PAGE_IS_WRITECOPY                   \
    (PAGE_WRITECOPY | \
    PAGE_EXECUTE_WRITECOPY)

//
// Wait entry for marking pages that are being serviced
//
#ifdef _M_IX86
#define MM_WAIT_ENTRY            0x7ffffc00
#elif defined(_M_AMD64)
#define MM_WAIT_ENTRY            0x7FFFFFFFFFFFFC00ULL
#else
#error Unsupported architecture!
#endif

#ifdef _M_AMD64
#define InterlockedCompareExchangePte(PointerPte, Exchange, Comperand) \
    InterlockedCompareExchange64((PLONG64)(PointerPte), Exchange, Comperand)

#define InterlockedExchangePte(PointerPte, Value) \
    InterlockedExchange64((PLONG64)(PointerPte), Value)
#else
#define InterlockedCompareExchangePte(PointerPte, Exchange, Comperand) \
    InterlockedCompareExchange((PLONG)(PointerPte), Exchange, Comperand)

#define InterlockedExchangePte(PointerPte, Value) \
    InterlockedExchange((PLONG)(PointerPte), Value)
#endif

typedef struct _MM_SECTION_SEGMENT
{
    LONG64 RefCount;
    PFILE_OBJECT FileObject;

    FAST_MUTEX Lock;		/* lock which protects the page directory */
    LARGE_INTEGER RawLength;		/* length of the segment which is part of the mapped file */
    LARGE_INTEGER Length;			/* absolute length of the segment */
    PLONG64 ReferenceCount;
	ULONG SectionCount;
    ULONG CacheSectionCount; /* data segments: how many of SectionCount are the cache manager's own sections */
    LONG UserMapCount;      /* data segments: views mapped in process address spaces */
    LONG SystemMapCount;    /* data segments: views mapped in system space, without those of the cache manager */
    ULONG Protection;
    PULONG Flags;
    BOOLEAN WriteCopy;
	BOOLEAN Locked;
    BOOLEAN Extending;      /* data segments: NtExtendSection is setting the end of file (segment lock) */
    LIST_ENTRY Writers;     /* data segments: the paging writes in flight, MI_SEGMENT_WRITER (segment lock) */

	struct
	{
		ULONGLONG FileOffset;		/* start offset into the file for image sections */
		ULONG_PTR VirtualAddress;	/* start offset into the address range for image sections */
		ULONG Characteristics;
	} Image;

	ULONG SegFlags;

    ULONGLONG LastPage;

	RTL_GENERIC_TABLE PageTable;
} MM_SECTION_SEGMENT, *PMM_SECTION_SEGMENT;

typedef struct _MM_IMAGE_SECTION_OBJECT
{
    LONG64 RefCount;
    PFILE_OBJECT FileObject;
    ULONG SectionCount;
    LONG MapCount;
    ULONG SharedReleaseGeneration; /* raised under the PFN lock with every new view (MiReleaseSharedImagePagesLast) */
    ULONG SegFlags;

    SECTION_IMAGE_INFORMATION ImageInformation;
    ULONG SizeOfImage; /* from the optional header; ImageInformation.ImageFileSize changes at mapping */
    PVOID BasedAddress;
    ULONG NrSegments;
    PMM_SECTION_SEGMENT Segments;
} MM_IMAGE_SECTION_OBJECT, *PMM_IMAGE_SECTION_OBJECT;

#define MM_PHYSICALMEMORY_SEGMENT           (0x1)
#define MM_DATAFILE_SEGMENT                 (0x2)
#define MM_SEGMENT_INDELETE                 (0x4)
#define MM_SEGMENT_INCREATE                 (0x8)
#define MM_IMAGE_SECTION_FLUSH_DELETE       (0x10)
#define MM_IMAGE_SECTION_RELEASE_BOUND_SEEN (0x20) /* the release bound was reported for this image (said once) */


#define MA_GetStartingAddress(_MemoryArea) ((_MemoryArea)->VadNode.StartingVpn << PAGE_SHIFT)
#define MA_GetEndingAddress(_MemoryArea) (((_MemoryArea)->VadNode.EndingVpn + 1) << PAGE_SHIFT)

typedef struct _MEMORY_AREA
{
    MMVAD VadNode;

    ULONG Type;
    ULONG Flags;
    BOOLEAN DeleteInProgress;
    ULONG Magic;
    /* Threads that wait for a page of the view with the address space unlocked and use the area again after they
     * relock (MmAlterViewAttributes). Changed and read under the address space lock: unmapping waits until it is 0. */
    ULONG LockDropUsers;

    struct
    {
        LONGLONG ViewOffset;
        PMM_SECTION_SEGMENT Segment;
        LIST_ENTRY RegionListHead;
        /* Pages of commit charge this view owns (copy-on-write views) */
        SIZE_T CommitCharge;
        /* A region change of this view is running (MmAlterRegion with its alter function, which may drop the address
         * space lock): another change of the same view waits for it. Changed and read under the address space lock. */
        ULONG RegionChangeInFlight;
        /* This view counts in the SystemMapCount of its segment */
        BOOLEAN CountedInSystemMap;
    } SectionData;
} MEMORY_AREA, *PMEMORY_AREA;

#define MI_SET_MEMORY_AREA_VAD(Vad) do { (Vad)->u.VadFlags.Spare |= 1; } while (0)
#define MI_IS_MEMORY_AREA_VAD(Vad) (((Vad)->u.VadFlags.Spare & 1) != 0)
#define MI_SET_ROSMM_VAD(Vad) do { (Vad)->u.VadFlags.Spare |= 2; } while (0)
#define MI_IS_ROSMM_VAD(Vad) (((Vad)->u.VadFlags.Spare & 2) != 0)

/*
 * P4. A private VAD whose committed pages the NitroPager trimmer may page out
 * (MiIsTrimmableVad), so whose commitment may use the paging files. Such a VAD
 * is always an MMVAD_LONG (NtAllocateVirtualMemory, placeholders).
 */
#define MI_IS_PAGEABLE_COMMIT_VAD(Vad) \
    (!MI_IS_MEMORY_AREA_VAD(Vad) && \
     ((Vad)->u.VadFlags.PrivateMemory != 0) && \
     ((Vad)->u.VadFlags.VadType == VadNone) && \
     ((Vad)->u.VadFlags.NoChange == 0))

/*
 * P4. A pageable VAD whose whole CommitCharge was charged as MiCommitUserPrivate
 * and so counts in the pageable private count. The mark is decided only while
 * the CommitCharge of the VAD is 0 (MI_DECIDE_PAGER_COMMIT_VAD); every return of
 * that CommitCharge then gives the private count back as well, so credits mirror
 * charges exactly.
 */
#define MI_IS_PAGER_COMMIT_VAD(Vad) \
    (MI_IS_PAGEABLE_COMMIT_VAD(Vad) && ((Vad)->u2.VadFlags2.PagerCommit != 0))
#define MI_VAD_COMMIT_TIER(Vad) \
    (MI_IS_PAGER_COMMIT_VAD(Vad) ? MiCommitUserPrivate : MiCommitUser)
#define MI_DECIDE_PAGER_COMMIT_VAD(Vad) \
    do { \
        ASSERT((Vad)->u.VadFlags.CommitCharge == 0); \
        if (MI_IS_PAGEABLE_COMMIT_VAD(Vad)) \
            (Vad)->u2.VadFlags2.PagerCommit = MiPagerBacksCommit() ? 1 : 0; \
    } while (0)

typedef struct _MM_RMAP_ENTRY
{
   struct _MM_RMAP_ENTRY* Next;
   PEPROCESS Process;
   PVOID Address;
#if DBG
   PVOID Caller;
#endif
}
MM_RMAP_ENTRY, *PMM_RMAP_ENTRY;

#if MI_TRACE_PFNS
extern ULONG MI_PFN_CURRENT_USAGE;
extern CHAR MI_PFN_CURRENT_PROCESS_NAME[16];
#define MI_SET_USAGE(x)     MI_PFN_CURRENT_USAGE = x
#define MI_SET_PROCESS2(x)  memcpy(MI_PFN_CURRENT_PROCESS_NAME, x, min(sizeof(x), sizeof(MI_PFN_CURRENT_PROCESS_NAME)))
FORCEINLINE
void
MI_SET_PROCESS(PEPROCESS Process)
{
    if (!Process)
        MI_SET_PROCESS2("Kernel");
    else if (Process == (PEPROCESS)1)
        MI_SET_PROCESS2("Hydra");
    else
        MI_SET_PROCESS2(Process->ImageFileName);
}

FORCEINLINE
void
MI_SET_PROCESS_USTR(PUNICODE_STRING ustr)
{
    PWSTR pos, strEnd;
    ULONG i;

    if (!ustr->Buffer || ustr->Length == 0)
    {
        MI_PFN_CURRENT_PROCESS_NAME[0] = 0;
        return;
    }

    pos = strEnd = &ustr->Buffer[ustr->Length / sizeof(WCHAR)];
    while ((*pos != L'\\') && (pos >  ustr->Buffer))
        pos--;

    if (*pos == L'\\')
        pos++;

    for (i = 0; i < sizeof(MI_PFN_CURRENT_PROCESS_NAME) && pos <= strEnd; i++, pos++)
        MI_PFN_CURRENT_PROCESS_NAME[i] = (CHAR)*pos;
}
#else
#define MI_SET_USAGE(x)
#define MI_SET_PROCESS(x)
#define MI_SET_PROCESS2(x)
#endif

typedef enum _MI_PFN_USAGES
{
    MI_USAGE_NOT_SET = 0,
    MI_USAGE_PAGED_POOL,
    MI_USAGE_NONPAGED_POOL,
    MI_USAGE_NONPAGED_POOL_EXPANSION,
    MI_USAGE_KERNEL_STACK,
    MI_USAGE_KERNEL_STACK_EXPANSION,
    MI_USAGE_SYSTEM_PTE,
    MI_USAGE_VAD,
    MI_USAGE_PEB_TEB,
    MI_USAGE_SECTION,
    MI_USAGE_PAGE_TABLE,
    MI_USAGE_PAGE_DIRECTORY,
    MI_USAGE_LEGACY_PAGE_DIRECTORY,
    MI_USAGE_DRIVER_PAGE,
    MI_USAGE_CONTINOUS_ALLOCATION,
    MI_USAGE_MDL,
    MI_USAGE_DEMAND_ZERO,
    MI_USAGE_ZERO_LOOP,
    MI_USAGE_CACHE,
    MI_USAGE_PFN_DATABASE,
    MI_USAGE_BOOT_DRIVER,
    MI_USAGE_INIT_MEMORY,
    MI_USAGE_PAGE_FILE,
    MI_USAGE_COW,
    MI_USAGE_WSLE,
    MI_USAGE_FREE_PAGE
} MI_PFN_USAGES;

//
// These two mappings are actually used by Windows itself, based on the ASSERTS
//
#define StartOfAllocation ReadInProgress
#define EndOfAllocation WriteInProgress

typedef struct _MMPFNENTRY
{
    USHORT Modified:1;
    USHORT ReadInProgress:1;                 // StartOfAllocation
    USHORT WriteInProgress:1;                // EndOfAllocation
    USHORT PrototypePte:1;
    USHORT PageColor:4;
    USHORT PageLocation:3;
    USHORT RemovalRequested:1;
    USHORT CacheAttribute:2;
    USHORT Rom:1;
    USHORT ParityError:1;
} MMPFNENTRY;

#ifdef _WIN64
#define MI_PTE_FRAME_BITS 57
#else
#define MI_PTE_FRAME_BITS 25
#endif

// Mm internal
typedef struct _MMPFN
{
    union
    {
        PFN_NUMBER Flink;
        ULONG WsIndex;
        PKEVENT Event;
        NTSTATUS ReadStatus;
        SINGLE_LIST_ENTRY NextStackPfn;

        // HACK for ROSPFN
        SWAPENTRY SwapEntry;
    } u1;
    PMMPTE PteAddress;
    union
    {
        PFN_NUMBER Blink;
        ULONG_PTR ShareCount;
    } u2;
    union
    {
        struct
        {
            USHORT ReferenceCount;
            MMPFNENTRY e1;
        };
        struct
        {
            USHORT ReferenceCount;
            USHORT ShortFlags;
        } e2;
    } u3;
#ifdef _WIN64
    ULONG UsedPageTableEntries;
#endif
    union
    {
        MMPTE OriginalPte;
        LONG AweReferenceCount;

        // HACK for ROSPFN
        PMM_RMAP_ENTRY RmapListHead;
    };
    union
    {
        ULONG_PTR EntireFrame;
        struct
        {
            ULONG_PTR PteFrame : MI_PTE_FRAME_BITS;
            ULONG_PTR InPageError:1;
            ULONG_PTR VerifierAllocation:1;
            ULONG_PTR AweAllocation:1;
            ULONG_PTR Priority:3;
            ULONG_PTR MustBeCached:1;
        };
    } u4;
#if MI_TRACE_PFNS
    MI_PFN_USAGES PfnUsage;
    CHAR ProcessName[16];
#define MI_SET_PFN_PROCESS_NAME(pfn, x) memcpy(pfn->ProcessName, x, min(sizeof(x), sizeof(pfn->ProcessName)))
    PVOID CallSite;
#endif

    // HACK until WS lists are supported
    MMWSLE Wsle;
    struct _MMPFN* NextLRU;
    struct _MMPFN* PreviousLRU;
} MMPFN, *PMMPFN;

extern PMMPFN MmPfnDatabase;

typedef struct _MMPFNLIST
{
    PFN_NUMBER Total;
    MMLISTS ListName;
    PFN_NUMBER Flink;
    PFN_NUMBER Blink;
} MMPFNLIST, *PMMPFNLIST;

extern MMPFNLIST MmZeroedPageListHead;
extern MMPFNLIST MmFreePageListHead;
extern MMPFNLIST MmStandbyPageListHead;
extern MMPFNLIST MmModifiedPageListHead;
extern MMPFNLIST MmModifiedNoWritePageListHead;

typedef struct _MM_MEMORY_CONSUMER
{
    ULONG PagesUsed;
    ULONG PagesTarget;
    NTSTATUS (*Trim)(ULONG Target, ULONG Priority, PULONG NrFreed);
} MM_MEMORY_CONSUMER, *PMM_MEMORY_CONSUMER;

typedef struct _MM_REGION
{
    ULONG Type;
    ULONG Protect;
    SIZE_T Length;
    LIST_ENTRY RegionListEntry;
} MM_REGION, *PMM_REGION;

// Mm internal
/* Entry describing free pool memory */
typedef struct _MMFREE_POOL_ENTRY
{
    LIST_ENTRY List;
    PFN_COUNT Size;
    ULONG Signature;
    struct _MMFREE_POOL_ENTRY *Owner;
} MMFREE_POOL_ENTRY, *PMMFREE_POOL_ENTRY;

/* Signature of a freed block */
#define MM_FREE_POOL_SIGNATURE 'ARM3'

/* Paged pool information */
typedef struct _MM_PAGED_POOL_INFO
{
    PRTL_BITMAP PagedPoolAllocationMap;
    PRTL_BITMAP EndOfPagedPoolBitmap;
    PMMPTE FirstPteForPagedPool;
    PMMPTE LastPteForPagedPool;
    PMMPDE NextPdeForPagedPoolExpansion;
    ULONG PagedPoolHint;
    SIZE_T PagedPoolCommit;
    SIZE_T AllocatedPagedPool;
} MM_PAGED_POOL_INFO, *PMM_PAGED_POOL_INFO;

extern MM_MEMORY_CONSUMER MiMemoryConsumers[MC_MAXIMUM];

/* Page file information */
typedef struct _MMPAGING_FILE
{
    PFN_NUMBER Size;
    PFN_NUMBER MaximumSize;
    PFN_NUMBER MinimumSize;
    PFN_NUMBER FreeSpace;
    PFN_NUMBER CurrentUsage;
    PFN_NUMBER PeakUsage;
    PFILE_OBJECT FileObject;
    UNICODE_STRING PageFileName;
    PRTL_BITMAP Bitmap;
    HANDLE FileHandle;
    /* Growing it failed once: it keeps its size until the next boot */
    BOOLEAN CannotGrow;
    /* NitroPager: owner tag of every slot below SlotTagCount (0 = unwritten); NULL = no ARM3 slots here */
    PULONG SlotTags;
    PFN_NUMBER SlotTagCount;
    /* While the tag array is being replaced by a larger one: tag writes go to it as well (slot lock) */
    PULONG SlotTagsMirror;
    /* Where the next ARM3 slot search starts */
    ULONG SlotHint;
    /* NitroPager writer: failed cluster writes in a row (since FirstFailure, interrupt time);
       Retired = no new ARM3 slots from this file (since RetiredAt; for good when RetiredForGood) */
    ULONG WriteFailuresInARow;
    BOOLEAN Retired;
    BOOLEAN RetiredForGood;
    ULONGLONG FirstFailure;
    ULONGLONG RetiredAt;
    /* NitroPager slot runs (F8): no run of NoRunOf slots or more was found when FreeSpace was NoRunFree */
    ULONG NoRunOf;
    PFN_NUMBER NoRunFree;
}
MMPAGING_FILE, *PMMPAGING_FILE;

extern PMMPAGING_FILE MmPagingFile[MAX_PAGING_FILES];

NTSTATUS
NTAPI
MmQueryPagingFileInformation(
    _Out_writes_bytes_opt_(Size) PSYSTEM_PAGEFILE_INFORMATION Buffer,
    _In_ ULONG Size,
    _Out_ PULONG ReqSize);

BOOLEAN
NTAPI
MiWaitForPagingFileGrowth(
    _In_ SIZE_T Shortfall);

VOID
NTAPI
MiRequestPagingFileGrowth(
    _In_ SIZE_T Shortfall);

VOID
NTAPI
MiReportKernelCommitFailure(
    _In_ SIZE_T Pages,
    _In_ PCSTR Site);

typedef VOID
(*PMM_ALTER_REGION_FUNC)(
    PMMSUPPORT AddressSpace,
    PVOID BaseAddress,
    SIZE_T Length,
    ULONG OldType,
    ULONG OldProtect,
    ULONG NewType,
    ULONG NewProtect
);

typedef VOID
(*PMM_FREE_PAGE_FUNC)(
    PVOID Context,
    PMEMORY_AREA MemoryArea,
    PVOID Address,
    PFN_NUMBER Page,
    SWAPENTRY SwapEntry,
    BOOLEAN Dirty
);

//
// Mm copy support for Kd
//
NTSTATUS
NTAPI
MmDbgCopyMemory(
    IN ULONG64 Address,
    IN PVOID Buffer,
    IN ULONG Size,
    IN ULONG Flags
);

//
// Determines if a given address is a session address
//
BOOLEAN
NTAPI
MmIsSessionAddress(
    IN PVOID Address
);

ULONG
NTAPI
MmGetSessionId(
    IN PEPROCESS Process
);

ULONG
NTAPI
MmGetSessionIdEx(
    IN PEPROCESS Process
);

/* marea.c *******************************************************************/

NTSTATUS
NTAPI
MmCreateMemoryArea(
    PMMSUPPORT AddressSpace,
    ULONG Type,
    PVOID *BaseAddress,
    SIZE_T Length,
    ULONG Protection,
    PMEMORY_AREA *Result,
    ULONG AllocationFlags,
    ULONG AllocationGranularity
);

PMEMORY_AREA
NTAPI
MmLocateMemoryAreaByAddress(
    PMMSUPPORT AddressSpace,
    PVOID Address
);

NTSTATUS
NTAPI
MmFreeMemoryArea(
    PMMSUPPORT AddressSpace,
    PMEMORY_AREA MemoryArea,
    PMM_FREE_PAGE_FUNC FreePage,
    PVOID FreePageContext
);

/* Removes an area of system space whose PTEs were all cleared and flushed already.  Kernel address space lock held. */
VOID
NTAPI
MmFreeUnmappedSystemMemoryArea(
    _In_ PMEMORY_AREA MemoryArea);

/*
 * Views in system space unmapped with their TB flush batched (section.c, MI_LAZY_VIEW): a view keeps its pages,
 * segment reference and address range until a KeFlushEntireTb that came after its PTEs were cleared.
 */
NTSTATUS
NTAPI
MmUnmapViewInSystemSpaceLazy(
    _In_ PVOID MappedBase);

BOOLEAN
NTAPI
MmLazyViewsPending(VOID);

VOID
NTAPI
MmFlushLazyMemoryAreas(
    _In_opt_ PMM_SECTION_SEGMENT Segment);

VOID
NTAPI
MmFlushLazyMemoryAreasForTrim(VOID);

BOOLEAN
NTAPI
MmReleaseLazyViewRanges(VOID);

#if DBG
BOOLEAN
NTAPI
MiIsPageOnUnflushedLazyView(
    _In_ PFN_NUMBER Page);
#endif

VOID
NTAPI
MiRosCleanupMemoryArea(
    PEPROCESS Process,
    PMMVAD Vad);

PMEMORY_AREA
NTAPI
MmLocateMemoryAreaByRegion(
    PMMSUPPORT AddressSpace,
    PVOID Address,
    SIZE_T Length
);

BOOLEAN
NTAPI
MmIsAddressRangeFree(
    _In_ PMMSUPPORT AddressSpace,
    _In_ PVOID Address,
    _In_ ULONG_PTR Length);

PVOID
NTAPI
MmFindGapInRange(
    PMMSUPPORT AddressSpace,
    ULONG_PTR Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown,
    ULONG_PTR HighestAddress);

PVOID
NTAPI
MmFindGapInRangeEx(
    PMMSUPPORT AddressSpace,
    ULONG_PTR Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown,
    ULONG_PTR LowestAddress,
    ULONG_PTR HighestAddress);

/* MmMapViewOfSection with a lowest and a highest address for an automatic placement (0: none) */
NTSTATUS
NTAPI
MiMapViewOfSection(
    _In_ PVOID SectionObject,
    _In_ PEPROCESS Process,
    _Inout_ PVOID *BaseAddress,
    _In_ ULONG_PTR ZeroBits,
    _In_ SIZE_T CommitSize,
    _Inout_opt_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _In_ SECTION_INHERIT InheritDisposition,
    _In_ ULONG AllocationType,
    _In_ ULONG Protect,
    _In_ ULONG_PTR LowestAddress,
    _In_ ULONG_PTR HighestBound);

PVOID
NTAPI
MmFindGap(
    PMMSUPPORT AddressSpace,
    SIZE_T Length,
    ULONG_PTR Granularity,
    BOOLEAN TopDown
);

/* npool.c *******************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
MiInitializeNonPagedPool(VOID);

PVOID
NTAPI
MiAllocatePoolPages(
    IN POOL_TYPE PoolType,
    IN SIZE_T SizeInBytes
);

POOL_TYPE
NTAPI
MmDeterminePoolType(
    IN PVOID VirtualAddress
);

ULONG
NTAPI
MiFreePoolPages(
    IN PVOID StartingAddress
);

/* pool.c *******************************************************************/

_Requires_lock_held_(PspQuotaLock)
BOOLEAN
NTAPI
MmRaisePoolQuota(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T CurrentMaxQuota,
    _Out_ PSIZE_T NewMaxQuota
);

_Requires_lock_held_(PspQuotaLock)
VOID
NTAPI
MmReturnPoolQuota(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T QuotaToReturn
);

/* mdl.c *********************************************************************/

VOID
NTAPI
MmBuildMdlFromPages(
    PMDL Mdl,
    PPFN_NUMBER Pages
);

/* mminit.c ******************************************************************/

CODE_SEG("INIT")
BOOLEAN
NTAPI
MmInitSystem(IN ULONG Phase,
             IN PLOADER_PARAMETER_BLOCK LoaderBlock);


/* pagefile.c ****************************************************************/

SWAPENTRY
NTAPI
MmAllocSwapPage(VOID);

VOID
NTAPI
MmFreeSwapPage(SWAPENTRY Entry);

CODE_SEG("INIT")
VOID
NTAPI
MmInitPagingFile(VOID);

BOOLEAN
NTAPI
MmIsFileObjectAPagingFile(PFILE_OBJECT FileObject);

/* NitroPagerDebug 0x80 (test): this IRP/MDL allocation for paging-file I/O is to fail (pager.c) */
BOOLEAN
NTAPI
MmPagerInjectPagingAllocationFailure(
    _In_ PFILE_OBJECT FileObject);

NTSTATUS
NTAPI
MmReadFromSwapPage(
    SWAPENTRY SwapEntry,
    PFN_NUMBER Page
);

NTSTATUS
NTAPI
MmWriteToSwapPage(
    SWAPENTRY SwapEntry,
    PFN_NUMBER Page
);

VOID
NTAPI
MmShowOutOfSpaceMessagePagingFile(VOID);

NTSTATUS
NTAPI
MiReadPageFile(
    _In_ PFN_NUMBER Page,
    _In_ ULONG PageFileIndex,
    _In_ ULONG_PTR PageFileOffset);

NTSTATUS
NTAPI
MiReadPageFileCluster(
    _Inout_ PMDL Mdl,
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR FirstSlot);

/* NitroPager slot layer (pagefile.c) and pager (ARM3/pager.c) */
extern KSPIN_LOCK MiPagingFileSlotLock;
/* The pager mode is a constant of the architecture: 1 = ARM3 private memory is paged to the paging file (amd64), 0 = not (i386). */
#if defined(_M_AMD64)
#define MiNitroPagerMode ((ULONG)1)
#else
#define MiNitroPagerMode ((ULONG)0)
#endif
/* Pager test hooks (fault injection, test commands): a value of the SYSTEM hive in checked builds only */
#if DBG
extern ULONG MiNitroPagerDebug;
#else
#define MiNitroPagerDebug ((ULONG)0)
#endif

/* Session images (win32k and the images it imports, one copy per session) */
BOOLEAN NTAPI MmIsSessionImage(_In_ PVOID ImageHandle);
PVOID NTAPI MmGetWin32kSessionImage(VOID);
BOOLEAN NTAPI MmIsWin32kASessionImage(VOID);
VOID NTAPI MmSetWin32kSessionImage(_In_ PVOID ImageHandle);
VOID NTAPI MmSetWin32kLoadedInCurrentSession(VOID);
BOOLEAN NTAPI MmIsWin32kLoadedInCurrentSession(VOID);

BOOLEAN
NTAPI
MiAllocatePageFileSlot(
    _Out_ PULONG FileIndex,
    _Out_ PULONG_PTR Slot);

BOOLEAN
NTAPI
MiReleasePageFileSlot(
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR Slot,
    _In_ ULONG Owner);

VOID
NTAPI
MiSetPageFileSlotTag(
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR Slot,
    _In_ ULONG Owner);

BOOLEAN
NTAPI
MiCheckPageFileSlotTag(
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR Slot,
    _In_ ULONG Owner,
    _Out_ PULONG Found);

NTSTATUS
NTAPI
MiWritePageFileSlot(
    _In_ PFN_NUMBER Page,
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR Slot);

/*
 * NitroPager P1: cluster writes, slot runs, file retirement, the writer thread. A cluster is one paging
 * request of up to 64 pages (256 KB): a paging request costs about the same up to that size (pager2,
 * 2026-11-12: 4 KB to 256 KB unbuffered requests 115 to 152 us read, 200 to 257 us write on the
 * benchmark VMs), so the request count, not the bytes, set the time of a paging-bound workload.
 */
#define MI_PAGER_CLUSTER_MAX 64

ULONG
NTAPI
MiAllocatePageFileSlots(
    _In_ ULONG Wanted,
    _Out_ PULONG FileIndex,
    _Out_ PULONG_PTR Slot);

NTSTATUS
NTAPI
MiWritePageFileCluster(
    _In_reads_(Count) PPFN_NUMBER Pages,
    _In_ ULONG Count,
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR FirstSlot);

PFN_NUMBER
NTAPI
MiPagerFreeSlotCount(VOID);

BOOLEAN
NTAPI
MiPagerSlotsScarce(VOID);

BOOLEAN
NTAPI
MiPagerPagingFileWriteResult(
    _In_ ULONG FileIndex,
    _In_ NTSTATUS Status);

VOID
NTAPI
MiPagerStartWriter(VOID);

VOID
NTAPI
MiPagerShutdownWriter(VOID);

ULONG
NTAPI
MiPagerBalance(
    _In_ ULONG LowWaterPages,
    _In_ ULONG Target);

BOOLEAN
NTAPI
MiPagerCanMakeProgress(
    _Out_ PULONG_PTR WriterState);

VOID
NTAPI
MiPagerWaitForProgress(VOID);

VOID
NTAPI
MiPagerBalancerPassDone(
    _In_ PFN_NUMBER UsableBefore,
    _In_ ULONG Freed);

extern volatile LONG MiPagingIoInFlight;

/* What MiPagerSlotProblem reports (first bugcheck parameter is 0x50474E00 | code) */
#define MI_PAGER_BAD_SLOT_FREE      1
#define MI_PAGER_TAG_MISMATCH_FREE  2
#define MI_PAGER_TAG_MISMATCH_READ  3
#define MI_PAGER_BAD_REPURPOSE      4

VOID
NTAPI
MiPagerSlotProblem(
    _In_ ULONG Code,
    _In_ ULONG FileIndex,
    _In_ ULONG_PTR Slot,
    _In_ ULONG Expected,
    _In_ ULONG Found);

NTSTATUS
NTAPI
MmSetMemoryListInformation(
    _In_ ULONG Command,
    _In_opt_ PVOID Address,
    _In_ KPROCESSOR_MODE PreviousMode);

NTSTATUS
NTAPI
MmQueryMemoryListInformation(
    _Out_ PSYSTEM_MEMORY_LIST_INFORMATION Information);

/* process.c ****************************************************************/

NTSTATUS
NTAPI
MmInitializeProcessAddressSpace(
    IN PEPROCESS Process,
    IN PEPROCESS Clone OPTIONAL,
    IN PVOID Section OPTIONAL,
    IN OUT PULONG Flags,
    IN POBJECT_NAME_INFORMATION *AuditName OPTIONAL
);

NTSTATUS
NTAPI
MmCreatePeb(
    IN PEPROCESS Process,
    IN PINITIAL_PEB InitialPeb,
    OUT PPEB *BasePeb
);

NTSTATUS
NTAPI
MmCreateTeb(
    IN PEPROCESS Process,
    IN PCLIENT_ID ClientId,
    IN PINITIAL_TEB InitialTeb,
    OUT PTEB* BaseTeb
);

VOID
NTAPI
MmDeleteTeb(
    struct _EPROCESS *Process,
    PTEB Teb
);

VOID
NTAPI
MmCleanProcessAddressSpace(IN PEPROCESS Process);

VOID
NTAPI
MmDeleteProcessAddressSpace(IN PEPROCESS Process);

ULONG
NTAPI
MmGetSessionLocaleId(VOID);

NTSTATUS
NTAPI
MmSetMemoryPriorityProcess(
    IN PEPROCESS Process,
    IN UCHAR MemoryPriority
);

/* special.c *****************************************************************/

VOID
NTAPI
MiInitializeSpecialPool(VOID);

BOOLEAN
NTAPI
MmUseSpecialPool(
    IN SIZE_T NumberOfBytes,
    IN ULONG Tag);

BOOLEAN
NTAPI
MiSpecialPoolConfigured(VOID);

extern BOOLEAN MmSpecialPoolEnabled;

VOID
NTAPI
MmCheckSpecialPoolFault(
    _In_ ULONG FaultCode,
    _In_ PVOID Address,
    _In_opt_ PVOID TrapInformation);

BOOLEAN
NTAPI
MmSpecialPoolSelectsLookaside(
    IN SIZE_T NumberOfBytes,
    IN ULONG Tag);

BOOLEAN
NTAPI
MmIsSpecialPoolAddress(
    IN PVOID P);

BOOLEAN
NTAPI
MmIsSpecialPoolAddressFree(
    IN PVOID P);

PVOID
NTAPI
MmAllocateSpecialPool(
    IN SIZE_T NumberOfBytes,
    IN ULONG Tag,
    IN POOL_TYPE PoolType,
    IN ULONG SpecialType);

VOID
NTAPI
MmFreeSpecialPool(
    IN PVOID P);

/* mm.c **********************************************************************/

NTSTATUS
NTAPI
MmAccessFault(
    IN ULONG FaultCode,
    IN PVOID Address,
    IN KPROCESSOR_MODE Mode,
    IN PVOID TrapInformation
);

/* process.c *****************************************************************/

PVOID
NTAPI
MmCreateKernelStack(BOOLEAN GuiStack, UCHAR Node);

VOID
NTAPI
MmDeleteKernelStack(PVOID Stack,
                    BOOLEAN GuiStack);

/* balance.c / pagefile.c******************************************************/

/* commit.c ******************************************************************/

typedef enum _MI_COMMIT_TIER
{
    /* Fails above the commit limit minus the kernel reserve */
    MiCommitUser,
    /*
     * Legacy Mm copy-on-write views, whose private pages can be paged out:
     * fails above RAM plus all paging file space, minus the kernel reserve.
     * Return it with MiReturnPageableCommit.
     */
    MiCommitUserPageable,
    /* Fails above the commit limit only (pool, kernel stack growth) */
    MiCommitKernel,
    /*
     * P4. Private memory of a VAD marked PagerCommit (MI_IS_PAGER_COMMIT_VAD). It
     * always counts in the pageable private count. While the pager backs
     * commitment (MiPagerBacksCommit) it fails above RAM plus paging files less
     * the resident headroom and the kernel reserve, otherwise where MiCommitUser
     * fails. Return it as plain commitment plus MiReturnPrivateCommitCredit.
     */
    MiCommitUserPrivate
} MI_COMMIT_TIER;

extern SIZE_T MiCommitReserve;
extern PKTHREAD MiKernelTierStackCreator;

CODE_SEG("INIT")
VOID
NTAPI
MiInitializeCommitLimit(VOID);

BOOLEAN
NTAPI
MiChargeCommit(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier);

VOID
NTAPI
MiReturnBootCommit(
    _In_ SIZE_T Pages);

SIZE_T
NTAPI
MiGetCommitLimit(VOID);

SIZE_T
NTAPI
MiGetReportedCommitLimit(VOID);

SIZE_T
NTAPI
MiGetChargeableCommitLimit(VOID);

SIZE_T
NTAPI
MiGetPageableCommittedPages(VOID);

/* The System process and processes marked critical: their commitment and faults keep a reserve */
BOOLEAN
NTAPI
MiIsCriticalProcess(
    _In_opt_ PEPROCESS Process);

/*
 * Whether the calling thread may wait for a balancer pass to free pages.
 * FALSE when it holds what the balancer may need (an address space lock,
 * a working set lock unless IgnoreWorkingSetLocks) or is the balancer.
 */
BOOLEAN
NTAPI
MiThreadCanWaitForBalancer(
    _In_ BOOLEAN IgnoreWorkingSetLocks);

VOID
NTAPI
MiReturnPageableCommit(
    _In_ SIZE_T Pages);

VOID
NTAPI
MiReturnCommit(
    _In_ SIZE_T Pages);

BOOLEAN
NTAPI
MiWaitForCommitGrowth(
    _In_ SIZE_T Pages);

BOOLEAN
NTAPI
MiChargeCommitWithGrowth(
    _In_ SIZE_T Pages);

/* P4: the same with a tier (MiCommitUser or MiCommitUserPrivate) */
BOOLEAN
NTAPI
MiWaitForCommitGrowthEx(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier);

BOOLEAN
NTAPI
MiChargeCommitWithGrowthEx(
    _In_ SIZE_T Pages,
    _In_ MI_COMMIT_TIER Tier);

/* P4: what a PagerCommit VAD gives back leaves the pageable private count (a return above the count is ignored) */
VOID
NTAPI
MiReturnPrivateCommitCredit(
    _In_ SIZE_T Pages);

/* P4: the pageable private count (diagnostics) */
SIZE_T
NTAPI
MiGetPrivatePageableCommit(VOID);

/* P4: NitroPager on and an ARM3 paging file present: private commitment may use the paging files */
BOOLEAN
NTAPI
MiPagerBacksCommit(VOID);

/* P4: an ARM3 paging file takes slots and is not retired for good (cached by pagefile.c) */
BOOLEAN
NTAPI
MiPagerHasSlotFile(VOID);

/*
 * A process charge changes only under the process address space lock. The
 * exceptions are a process whose address space is already deleted or was never
 * initialized: its last returns come from the teardown paths.
 */
#define MI_ASSERT_PROCESS_COMMIT_LOCKED(Process)                                  \
    ASSERT(((Process)->AddressCreationLock.Owner == KeGetCurrentThread()) ||      \
           ((Process)->VmDeleted) ||                                              \
           ((Process)->AddressSpaceInitialized < 2))

VOID
NTAPI
MiAddProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages);

/*
 * The job whose memory limit refused a charge, and the message for its completion port. Filled
 * by MiTryAddProcessCommit; the caller reports it after it has dropped the Mm locks.
 */
typedef struct _MI_JOB_LIMIT_HIT
{
    PEJOB Job;
    ULONG Message;
} MI_JOB_LIMIT_HIT, *PMI_JOB_LIMIT_HIT;

/*
 * MiAddProcessCommit for a charge that a job memory limit can refuse: STATUS_COMMITMENT_LIMIT and
 * nothing charged when the limit of a job of the process is exceeded. Hit can be NULL. The process
 * address space lock is held.
 */
NTSTATUS
NTAPI
MiTryAddProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages,
    _Out_opt_ PMI_JOB_LIMIT_HIT Hit);

/*
 * Tell the completion port of the job that refused a charge (and drop the reference MiTryAddProcessCommit
 * took on it). PASSIVE_LEVEL, no Mm lock held; nothing to do when Hit holds no job.
 */
VOID
NTAPI
MiReportJobMemoryLimit(
    _In_ PEPROCESS Process,
    _Inout_ PMI_JOB_LIMIT_HIT Hit);

VOID
NTAPI
MiSubtractProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages);

VOID
NTAPI
MiReturnProcessCommit(
    _Inout_ PEPROCESS Process,
    _In_ SIZE_T Pages);

/*
 * Memory accounting of jobs. Ps calls these under the job locks (job lock, then the process
 * address space lock): the process enters a job or is nested deeper, and leaves it for good.
 */
VOID
NTAPI
MmAttachProcessCommitToJob(
    _Inout_ PEPROCESS Process,
    _In_ PEJOB Leaf);

VOID
NTAPI
MmDetachProcessCommitFromJob(
    _Inout_ PEPROCESS Process);

/* balance.c *****************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
MmInitializeMemoryConsumer(
    ULONG Consumer,
    NTSTATUS (*Trim)(ULONG Target, ULONG Priority, PULONG NrFreed)
);

CODE_SEG("INIT")
VOID
NTAPI
MmInitializeBalancer(
    ULONG NrAvailablePages,
    ULONG NrSystemPages
);

NTSTATUS
NTAPI
MmReleasePageMemoryConsumer(
    ULONG Consumer,
    PFN_NUMBER Page
);

NTSTATUS
NTAPI
MmRequestPageMemoryConsumer(
    ULONG Consumer,
    BOOLEAN MyWait,
    PPFN_NUMBER AllocatedPage
);

CODE_SEG("INIT")
VOID
NTAPI
MiInitBalancerThread(VOID);

VOID
NTAPI
MmRebalanceMemoryConsumers(VOID);

/* rmap.c **************************************************************/
extern volatile LONG MiReclaimProgress;

#define RMAP_SEGMENT_MASK ~((ULONG_PTR)0xff)
#define RMAP_IS_SEGMENT(x) (((ULONG_PTR)(x) & RMAP_SEGMENT_MASK) == RMAP_SEGMENT_MASK)

VOID
NTAPI
MmSetRmapListHeadPage(
    PFN_NUMBER Page,
    struct _MM_RMAP_ENTRY* ListHead
);

struct _MM_RMAP_ENTRY*
NTAPI
MmGetRmapListHeadPage(PFN_NUMBER Page);

PVOID
NTAPI
MmAllocateRmapEntry(VOID);

VOID
NTAPI
MmFreeRmapEntry(PVOID Entry);

ULONG
NTAPI
MmCountPageMappers(
    PFN_NUMBER Page
);

VOID
NTAPI
MmInsertRmapEntry(
    PFN_NUMBER Page,
    struct _EPROCESS *Process,
    PVOID Address,
    PVOID Entry
);

VOID
NTAPI
MmInsertRmap(
    PFN_NUMBER Page,
    struct _EPROCESS *Process,
    PVOID Address
);

VOID
NTAPI
MmDeleteAllRmaps(
    PFN_NUMBER Page,
    PVOID Context,
    VOID (*DeleteMapping)(PVOID Context, struct _EPROCESS *Process, PVOID Address)
);

VOID
NTAPI
MmDeleteRmap(
    PFN_NUMBER Page,
    struct _EPROCESS *Process,
    PVOID Address
);

CODE_SEG("INIT")
VOID
NTAPI
MmInitializeRmapList(VOID);

NTSTATUS
NTAPI
MmPageOutPhysicalAddress(PFN_NUMBER Page);

PMM_SECTION_SEGMENT
NTAPI
MmGetSectionAssociation(PFN_NUMBER Page,
                        PLARGE_INTEGER Offset);

/* freelist.c **********************************************************/
_IRQL_raises_(DISPATCH_LEVEL)
_IRQL_requires_max_(DISPATCH_LEVEL)
_Requires_lock_not_held_(MmPfnLock)
_Acquires_lock_(MmPfnLock)
_IRQL_saves_
FORCEINLINE
KIRQL
MiAcquirePfnLock(VOID)
{
    return KeAcquireQueuedSpinLock(LockQueuePfnLock);
}

_Requires_lock_held_(MmPfnLock)
_Releases_lock_(MmPfnLock)
_IRQL_requires_(DISPATCH_LEVEL)
FORCEINLINE
VOID
MiReleasePfnLock(
    _In_ _IRQL_restores_ KIRQL OldIrql)
{
    KeReleaseQueuedSpinLock(LockQueuePfnLock, OldIrql);
}

_IRQL_requires_min_(DISPATCH_LEVEL)
_Requires_lock_not_held_(MmPfnLock)
_Acquires_lock_(MmPfnLock)
FORCEINLINE
VOID
MiAcquirePfnLockAtDpcLevel(VOID)
{
    PKSPIN_LOCK_QUEUE LockQueue;

    ASSERT(KeGetCurrentIrql() >= DISPATCH_LEVEL);
    LockQueue = &KeGetCurrentPrcb()->LockQueue[LockQueuePfnLock];
    KeAcquireQueuedSpinLockAtDpcLevel(LockQueue);
}

_Requires_lock_held_(MmPfnLock)
_Releases_lock_(MmPfnLock)
_IRQL_requires_min_(DISPATCH_LEVEL)
FORCEINLINE
VOID
MiReleasePfnLockFromDpcLevel(VOID)
{
    PKSPIN_LOCK_QUEUE LockQueue;

    LockQueue = &KeGetCurrentPrcb()->LockQueue[LockQueuePfnLock];
    KeReleaseQueuedSpinLockFromDpcLevel(LockQueue);
    ASSERT(KeGetCurrentIrql() >= DISPATCH_LEVEL);
}

#define MI_ASSERT_PFN_LOCK_HELD() NT_ASSERT((KeGetCurrentIrql() >= DISPATCH_LEVEL) && (MmPfnLock != 0))

FORCEINLINE
PMMPFN
MiGetPfnEntry(IN PFN_NUMBER Pfn)
{
    PMMPFN Page;
    extern RTL_BITMAP MiPfnBitMap;

    /* Make sure the PFN number is valid */
    if (Pfn > MmHighestPhysicalPage) return NULL;

    /* Make sure this page actually has a PFN entry */
    if ((MiPfnBitMap.Buffer) && !(RtlTestBit(&MiPfnBitMap, (ULONG)Pfn))) return NULL;

    /* Get the entry */
    Page = &MmPfnDatabase[Pfn];

    /* Return it */
    return Page;
};

FORCEINLINE
PFN_NUMBER
MiGetPfnEntryIndex(IN PMMPFN Pfn1)
{
    //
    // This will return the Page Frame Number (PFN) from the MMPFN
    //
    return Pfn1 - MmPfnDatabase;
}

PFN_NUMBER
NTAPI
MmGetLRUNextUserPage(PFN_NUMBER PreviousPage, BOOLEAN MoveToLast);

PFN_NUMBER
NTAPI
MmGetLRUFirstUserPage(VOID);

VOID
NTAPI
MmDumpArmPfnDatabase(
   IN BOOLEAN StatusOnly
);

VOID
NTAPI
MmZeroPageThread(
    VOID
);

/* hypermap.c *****************************************************************/
PVOID
NTAPI
MiMapPageInHyperSpace(IN PEPROCESS Process,
                      IN PFN_NUMBER Page,
                      IN PKIRQL OldIrql);

VOID
NTAPI
MiUnmapPageInHyperSpace(IN PEPROCESS Process,
                        IN PVOID Address,
                        IN KIRQL OldIrql);

PVOID
NTAPI
MiMapPagesInZeroSpace(IN PMMPFN Pfn1,
                      IN PFN_NUMBER NumberOfPages);

VOID
NTAPI
MiUnmapPagesInZeroSpace(IN PVOID VirtualAddress,
                        IN PFN_NUMBER NumberOfPages);

/* i386/page.c *********************************************************/

NTSTATUS
NTAPI
MmCreateVirtualMapping(
    struct _EPROCESS* Process,
    PVOID Address,
    ULONG flProtect,
    PFN_NUMBER Page
);

NTSTATUS
NTAPI
MmCreateVirtualMappingUnsafe(
    struct _EPROCESS* Process,
    PVOID Address,
    ULONG flProtect,
    PFN_NUMBER Page
);

NTSTATUS
NTAPI
MmCreatePhysicalMapping(
    _Inout_opt_ PEPROCESS Process,
    _In_ PVOID Address,
    _In_ ULONG flProtect,
    _In_ PFN_NUMBER Page);

/* The exclusive bound of the physical addresses the processor can map (MAXPHYADDR) */
ULONG64
MiPhysMemMaxAddress(VOID);

ULONG
NTAPI
MmGetPageProtect(
    struct _EPROCESS* Process,
    PVOID Address);

VOID
NTAPI
MmSetPageProtect(
    struct _EPROCESS* Process,
    PVOID Address,
    ULONG flProtect
);

NTSTATUS
NTAPI
MmHoldPageTable(
    _In_ struct _EPROCESS* Process,
    _In_ PVOID Address
);

VOID
NTAPI
MmReleasePageTable(
    _In_ struct _EPROCESS* Process,
    _In_ PVOID Address
);

BOOLEAN
NTAPI
MmIsPagePresent(
    struct _EPROCESS* Process,
    PVOID Address
);

BOOLEAN
NTAPI
MmIsDisabledPage(
    struct _EPROCESS* Process,
    PVOID Address
);

CODE_SEG("INIT")
VOID
NTAPI
MmInitGlobalKernelPageDirectory(VOID);

VOID
NTAPI
MmDeletePageFileMapping(
    struct _EPROCESS *Process,
    PVOID Address,
    SWAPENTRY* SwapEntry
);

NTSTATUS
NTAPI
MmCreatePageFileMapping(
    struct _EPROCESS *Process,
    PVOID Address,
    SWAPENTRY SwapEntry
);

VOID
NTAPI
MmGetPageFileMapping(
    PEPROCESS Process,
    PVOID Address,
    SWAPENTRY *SwapEntry);

BOOLEAN
NTAPI
MmIsPageSwapEntry(
    struct _EPROCESS *Process,
    PVOID Address
);

PFN_NUMBER
NTAPI
MmAllocPage(
    ULONG Consumer
);

VOID
NTAPI
MmDereferencePage(PFN_NUMBER Page);

VOID
NTAPI
MmReferencePage(PFN_NUMBER Page);

ULONG
NTAPI
MmGetReferenceCountPage(PFN_NUMBER Page);

BOOLEAN
NTAPI
MmIsPageInUse(PFN_NUMBER Page);

VOID
NTAPI
MmSetSavedSwapEntryPage(
    PFN_NUMBER Page,
    SWAPENTRY SavedSwapEntry);

SWAPENTRY
NTAPI
MmGetSavedSwapEntryPage(PFN_NUMBER Page);

VOID
NTAPI
MmSetDirtyBit(PEPROCESS Process, PVOID Address, BOOLEAN Bit);
#define MmSetCleanPage(__P, __A) MmSetDirtyBit(__P, __A, FALSE)
#define MmSetDirtyPage(__P, __A) MmSetDirtyBit(__P, __A, TRUE)

PFN_NUMBER
NTAPI
MmGetPfnForProcess(
    struct _EPROCESS *Process,
    PVOID Address
);

BOOLEAN
NTAPI
MmCreateProcessAddressSpace(
    IN ULONG MinWs,
    IN PEPROCESS Dest,
    IN PULONG_PTR DirectoryTableBase
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
MmInitializeHandBuiltProcess(
    IN PEPROCESS Process,
    IN PULONG_PTR DirectoryTableBase
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
MmInitializeHandBuiltProcess2(
    IN PEPROCESS Process
);

NTSTATUS
NTAPI
MmSetExecuteOptions(IN ULONG ExecuteOptions);

NTSTATUS
NTAPI
MmGetExecuteOptions(IN PULONG ExecuteOptions);

/*
 * Pages whose translations were removed or changed, flushed together with one
 * request to the processors that may cache them (one IPI round per batch).
 * KeFlushRangeTb flushes the whole TB of the targets above its own threshold.
 * A page that was unmapped must not be freed or reused before the list that
 * holds it is flushed.
 */
typedef struct _MM_TB_FLUSH_LIST
{
    ULONG_PTR Low;
    ULONG_PTR High;
    ULONG Count;
    BOOLEAN AllProcessors;
    BOOLEAN Entire;
} MM_TB_FLUSH_LIST, *PMM_TB_FLUSH_LIST;

FORCEINLINE
VOID
MmInitializeTbFlushList(
    _Out_ PMM_TB_FLUSH_LIST List,
    _In_ BOOLEAN AllProcessors)
{
    List->Low = List->High = 0;
    List->Count = 0;
    List->AllProcessors = AllProcessors;
    List->Entire = FALSE;
}

FORCEINLINE
VOID
MmAddToTbFlushList(
    _Inout_ PMM_TB_FLUSH_LIST List,
    _In_ PVOID Address)
{
    ULONG_PTR Page = (ULONG_PTR)PAGE_ALIGN(Address);

    if (List->Count++ == 0)
        List->Low = List->High = Page;
    else if (Page < List->Low)
        List->Low = Page;
    else if (Page > List->High)
        List->High = Page;
}

FORCEINLINE
VOID
MmFlushTbList(
    _Inout_ PMM_TB_FLUSH_LIST List)
{
    ULONG_PTR Pages;

    if (List->Count == 0)
        return;

    if (List->Entire)
    {
        KeFlushEntireTb(TRUE, TRUE);
    }
    else
    {
        Pages = ((List->High - List->Low) >> PAGE_SHIFT) + 1;
        KeFlushRangeTb((PVOID)List->Low,
                       (Pages > MAXULONG) ? MAXULONG : (ULONG)Pages,
                       List->AllProcessors);
    }
    List->Count = 0;
    List->Entire = FALSE;
}

/*
 * Takes the hardware dirty bit of a user PTE (see i386/page.c).  The TB entry is NOT flushed: the caller adds the
 * address to FlushList (when TRUE is returned) and must flush the list before it marks the page dirty elsewhere
 * and before it releases the lock that keeps others from sampling that mark.
 */
BOOLEAN
NTAPI
MmTakeDirtyBit(
    _In_ PEPROCESS Process,
    _In_ PVOID Address,
    _In_ PFN_NUMBER Page,
    _Inout_ PMM_TB_FLUSH_LIST FlushList);

/*
 * A freed page table: flush every TB entry and paging-structure cache on every
 * processor. Low and High may then be stale; only MmFlushTbList clears Entire.
 */
FORCEINLINE
VOID
MmForceEntireTbFlush(
    _Inout_ PMM_TB_FLUSH_LIST List)
{
    List->Count++;
    List->Entire = TRUE;
}

/*
 * Pages unmapped under the PFN lock whose last mapping reference is dropped
 * only after the TB flush that covers them, so the cross-processor flush wait
 * does not happen with the PFN lock held. Until then the page keeps its share
 * count (and with it its reference), so it stays off the free, zeroed, standby
 * and modified lists and cannot be reused. An entry with the low bit set is a
 * RosMm page, whose mapping count is released without ARM3 list handling.
 */
#define MI_DEFERRED_RELEASE_INLINE 32

typedef struct _MI_DEFERRED_RELEASE
{
    MM_TB_FLUSH_LIST FlushList;
    ULONG Count;
    ULONG Capacity;
    PULONG_PTR Entries;
    ULONG_PTR Inline[MI_DEFERRED_RELEASE_INLINE];
} MI_DEFERRED_RELEASE, *PMI_DEFERRED_RELEASE;

/* Entries one user PDE deletion may add (the page table and the upper levels it empties) */
#if (_MI_PAGING_LEVELS >= 3)
#define MI_DEFERRED_PDE_ENTRIES (_MI_PAGING_LEVELS - 1)
#else
#define MI_DEFERRED_PDE_ENTRIES 1
#endif

VOID
MiInitializeDeferredRelease(
    _Out_ PMI_DEFERRED_RELEASE Deferred,
    _In_ BOOLEAN AllProcessors,
    _In_ PFN_NUMBER PageHint);

VOID
MiCleanupDeferredRelease(
    _Inout_ PMI_DEFERRED_RELEASE Deferred);

/* Flush, then release the pages; the PFN lock must not be held */
VOID
MiCompleteDeferredRelease(
    _Inout_ PMI_DEFERRED_RELEASE Deferred);

/* Same with the PFN lock held: it is dropped for the flush and held again on return */
KIRQL
MiCompleteDeferredReleaseLocked(
    _Inout_ PMI_DEFERRED_RELEASE Deferred,
    _In_ KIRQL OldIrql);

FORCEINLINE
ULONG
MiDeferredReleaseRoom(
    _In_ PMI_DEFERRED_RELEASE Deferred)
{
    return Deferred->Capacity - Deferred->Count;
}

FORCEINLINE
VOID
MiDeferTbFlush(
    _Inout_ PMI_DEFERRED_RELEASE Deferred,
    _In_ PVOID Address)
{
    MmAddToTbFlushList(&Deferred->FlushList, Address);
}

FORCEINLINE
VOID
MiDeferShareRelease(
    _Inout_ PMI_DEFERRED_RELEASE Deferred,
    _In_ PMMPFN Pfn1,
    _In_ BOOLEAN RosMmPage)
{
    /* Callers check the room first: an overflow would corrupt the stack */
    if (Deferred->Count >= Deferred->Capacity)
        KeBugCheckEx(MEMORY_MANAGEMENT, 0x61950, (ULONG_PTR)Deferred, Deferred->Count, Deferred->Capacity);
    ASSERT(((ULONG_PTR)Pfn1 & 1) == 0);
    Deferred->Entries[Deferred->Count++] = (ULONG_PTR)Pfn1 | (RosMmPage ? 1 : 0);
}

_Success_(return)
BOOLEAN
MmDeleteVirtualMapping(
    _Inout_opt_ PEPROCESS Process,
    _In_ PVOID Address,
    _Out_opt_ BOOLEAN* WasDirty,
    _Out_opt_ PPFN_NUMBER Page
);

/*
 * The flush, the page's mapping count and any page table it frees go to the
 * deferred list, which needs room for 1 + MI_DEFERRED_PDE_ENTRIES entries. The
 * caller completes the list before it frees the page.
 */
_Success_(return)
BOOLEAN
MmDeleteVirtualMappingDeferFlush(
    _Inout_opt_ PEPROCESS Process,
    _In_ PVOID Address,
    _Out_opt_ BOOLEAN* WasDirty,
    _Out_opt_ PPFN_NUMBER Page,
    _In_ BOOLEAN IsPhysical,
    _Inout_ PMI_DEFERRED_RELEASE Deferred
);

/*
 * The caller flushes FlushList before it returns or drops the address space lock; with a NULL
 * FlushList the TB is flushed here. PhysicalView: a \Device\PhysicalMemory view, which keeps
 * the requested cache bits instead of the PFN's type.
 */
VOID
NTAPI
MmSetPageProtectDeferFlush(
    struct _EPROCESS *Process,
    PVOID Address,
    ULONG flProtect,
    BOOLEAN PhysicalView,
    PMM_TB_FLUSH_LIST FlushList
);

_Success_(return)
BOOLEAN
MmDeletePhysicalMapping(
    _Inout_opt_ PEPROCESS Process,
    _In_ PVOID Address,
    _Out_opt_ BOOLEAN * WasDirty,
    _Out_opt_ PPFN_NUMBER Page
);

/* arch/procsup.c ************************************************************/

BOOLEAN
MiArchCreateProcessAddressSpace(
    _In_ PEPROCESS Process,
    _In_ PULONG_PTR DirectoryTableBase);

/* wset.c ********************************************************************/

NTSTATUS
MmTrimUserMemory(
    ULONG Target,
    ULONG Priority,
    PULONG NrFreedPages
);

/* region.c ************************************************************/

NTSTATUS
NTAPI
MmAlterRegion(
    PMMSUPPORT AddressSpace,
    PVOID BaseAddress,
    PLIST_ENTRY RegionListHead,
    PVOID StartAddress,
    SIZE_T Length,
    ULONG NewType,
    ULONG NewProtect,
    PMM_ALTER_REGION_FUNC AlterFunc
);

NTSTATUS
NTAPI
MmInitializeRegion(
    PLIST_ENTRY RegionListHead,
    SIZE_T Length,
    ULONG Type,
    ULONG Protect
);

PMM_REGION
NTAPI
MmFindRegion(
    PVOID BaseAddress,
    PLIST_ENTRY RegionListHead,
    PVOID Address,
    PVOID* RegionBaseAddress
);

/* section.c *****************************************************************/

/*
 * Section segment entry (SSE): bit 0 swap, bit 1 dirty, bit 2 write, then the page and the share count (the
 * number of address spaces that map the page). A 32-bit entry keeps the count in bits 3..11 (at most 0x1FF)
 * and the page in bits 12..31. A 64-bit entry keeps the page in bits 12..39 and the count in bits 40..63,
 * so a page of a section (a page of ntdll.dll, say) can be mapped by up to 0xFFFFFF address spaces; with
 * the 9 bit count the 512th process that mapped such a page bugchecked the system.
 */
#ifdef _WIN64
#define PFN_FROM_SSE(E)          ((PFN_NUMBER)(((E) & 0xFFFFFFF000ULL) >> PAGE_SHIFT))
#else
#define PFN_FROM_SSE(E)          ((PFN_NUMBER)((E) >> PAGE_SHIFT))
#endif
#define IS_SWAP_FROM_SSE(E)      ((E) & 0x00000001)
#define MM_IS_WAIT_PTE(E)        \
    (IS_SWAP_FROM_SSE(E) && SWAPENTRY_FROM_SSE(E) == MM_WAIT_ENTRY)
#define MAKE_PFN_SSE(P)          ((ULONG_PTR)((P) << PAGE_SHIFT))
#define SWAPENTRY_FROM_SSE(E)    ((E) >> 1)
#define MAKE_SWAP_SSE(S)         (((ULONG_PTR)(S) << 1) | 0x1)
#define DIRTY_SSE(E)             ((E) | 2)
#define CLEAN_SSE(E)             ((E) & ~2)
#define IS_DIRTY_SSE(E)          ((E) & 2)
#define WRITE_SSE(E)             ((E) | 4)
#define IS_WRITE_SSE(E)          ((E) & 4)
/* A read or page operation (wait entry) or a write is in flight on the page of this entry */
#define MM_IS_BUSY_SSE(E)        \
    (MM_IS_WAIT_PTE(E) || (((E) != 0) && !IS_SWAP_FROM_SSE(E) && IS_WRITE_SSE(E)))
#ifdef _WIN64
#define PAGE_FROM_SSE(E)         ((E) & 0xFFFFFFF000ULL)
#else
#define PAGE_FROM_SSE(E)         ((E) & 0xFFFFF000)
#endif
#ifdef _WIN64
#define SSE_SHARE_SHIFT          40
#define SHARE_COUNT_FROM_SSE(E)  ((ULONG_PTR)(E) >> SSE_SHARE_SHIFT)
#define MAX_SHARE_COUNT          0xFFFFFF
#else
#define SSE_SHARE_SHIFT          3
#define SHARE_COUNT_FROM_SSE(E)  (((E) & 0x00000FFC) >> 3)
#define MAX_SHARE_COUNT          0x1FF
#endif
#define MAKE_SSE(P, C)           ((ULONG_PTR)((P) | ((ULONG_PTR)(C) << SSE_SHARE_SHIFT)))
/*
 * A count that reached MAX_SHARE_COUNT stays there (it is never an underestimate, so the page is not freed
 * while a mapping may remain): only a 32-bit entry gets there, with 511 address spaces mapping one page,
 * and the page then stays until the segment is deleted.
 */
#define SSE_COUNT_UP(E)          ((SHARE_COUNT_FROM_SSE(E) >= MAX_SHARE_COUNT) ? MAX_SHARE_COUNT : SHARE_COUNT_FROM_SSE(E) + 1)
#define SSE_COUNT_DOWN(E)        ((SHARE_COUNT_FROM_SSE(E) >= MAX_SHARE_COUNT) ? MAX_SHARE_COUNT : SHARE_COUNT_FROM_SSE(E) - 1)
#define BUMPREF_SSE(E)           (PAGE_FROM_SSE(E) | ((ULONG_PTR)SSE_COUNT_UP(E) << SSE_SHARE_SHIFT) | ((E) & 0x7))
#define DECREF_SSE(E)            (PAGE_FROM_SSE(E) | ((ULONG_PTR)SSE_COUNT_DOWN(E) << SSE_SHARE_SHIFT) | ((E) & 0x7))

VOID
NTAPI
_MmLockSectionSegment(PMM_SECTION_SEGMENT Segment,
                      const char *file,
                      int line);

#define MmLockSectionSegment(x) _MmLockSectionSegment(x,__FILE__,__LINE__)

VOID
NTAPI
_MmUnlockSectionSegment(PMM_SECTION_SEGMENT Segment,
                        const char *file,
                        int line);

#define MmUnlockSectionSegment(x) _MmUnlockSectionSegment(x,__FILE__,__LINE__)

VOID
NTAPI
MmGetImageInformation(
    OUT PSECTION_IMAGE_INFORMATION ImageInformation
);

NTSTATUS
NTAPI
MmGetProcessImageInformation(
    IN PEPROCESS Process,
    OUT PSECTION_IMAGE_INFORMATION ImageInformation
);

ULONG_PTR
NTAPI
MmGetProcessAutoPlacementLimit(
    IN PEPROCESS Process
);

PFILE_OBJECT
NTAPI
MmGetFileObjectForSection(
    IN PVOID Section
);
NTSTATUS
NTAPI
MmGetFileNameForAddress(
    IN PVOID Address,
    OUT PUNICODE_STRING ModuleName
);

NTSTATUS
NTAPI
MmGetFileNameForAddressInProcess(
    IN PEPROCESS Process,
    IN PVOID Address,
    OUT PUNICODE_STRING ModuleName
);

NTSTATUS
NTAPI
MmGetFileNameForSection(
    IN PVOID Section,
    OUT POBJECT_NAME_INFORMATION *ModuleName
);

NTSTATUS
NTAPI
MmQuerySectionView(
    PMEMORY_AREA MemoryArea,
    PVOID Address,
    PMEMORY_BASIC_INFORMATION Info,
    PSIZE_T ResultLength
);

NTSTATUS
NTAPI
MmProtectSectionView(
    PMMSUPPORT AddressSpace,
    PMEMORY_AREA MemoryArea,
    PVOID BaseAddress,
    SIZE_T Length,
    ULONG Protect,
    PULONG OldProtect,
    BOOLEAN CheckOnly
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
MmInitSectionImplementation(VOID);

NTSTATUS
NTAPI
MmNotPresentFaultSectionView(
    PMMSUPPORT AddressSpace,
    MEMORY_AREA* MemoryArea,
    PVOID Address,
    BOOLEAN Locked
);

NTSTATUS
NTAPI
MmPageOutSectionView(
    PMMSUPPORT AddressSpace,
    PMEMORY_AREA MemoryArea,
    PVOID Address,
    ULONG_PTR Entry
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
MmCreatePhysicalMemorySection(VOID);

NTSTATUS
NTAPI
MmAccessFaultSectionView(
    PMMSUPPORT AddressSpace,
    MEMORY_AREA* MemoryArea,
    PVOID Address,
    BOOLEAN Locked
);

VOID
NTAPI
MmFreeSectionSegments(PFILE_OBJECT FileObject);

/* Exported from NT 6.2 onward. We keep it internal. */
NTSTATUS
NTAPI
MmMapViewInSystemSpaceEx(
    _In_ PVOID Section,
    _Outptr_result_bytebuffer_ (*ViewSize) PVOID *MappedBase,
    _Inout_ PSIZE_T ViewSize,
    _Inout_ PLARGE_INTEGER SectionOffset,
    _In_ ULONG_PTR Flags);

VOID
NTAPI
MmMarkCacheSection(
    _In_ PVOID SectionObject);

VOID
NTAPI
MmMapResidentSystemViewPages(
    _In_ PVOID Address,
    _In_ SIZE_T Length);

BOOLEAN
NTAPI
MmIsDataSectionResident(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_ LONGLONG Offset,
    _In_ ULONG Length);

/* The most pages one MmTakeViewDirtyBits call covers (a bounded lock hold and a bounded bitmap) */
#define MM_TAKE_VIEW_DIRTY_MAX_PAGES 1024

VOID
NTAPI
MmTakeViewDirtyBits(
    _In_ PEPROCESS Process,
    _In_ PMEMORY_AREA MemoryArea,
    _In_ ULONG_PTR Start,
    _In_ ULONG_PTR End);

NTSTATUS
NTAPI
MmMakeSegmentDirty(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_ LONGLONG Offset,
    _In_ ULONG Length);

NTSTATUS
NTAPI
MmFlushSegment(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_opt_ PLARGE_INTEGER Offset,
    _In_ ULONG Length,
    _Out_opt_ PIO_STATUS_BLOCK Iosb);

NTSTATUS
NTAPI
MmMakeDataSectionResident(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_ LONGLONG Offset,
    _In_ ULONG Length,
    _In_ PLARGE_INTEGER ValidDataLength,
    _In_ BOOLEAN WaitForPages);

BOOLEAN
NTAPI
MmPurgeSegment(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_opt_ PLARGE_INTEGER Offset,
    _In_ ULONG Length,
    _In_ BOOLEAN SystemViewsTransient);

BOOLEAN
NTAPI
MmPurgeWaitedForWrite(VOID);

VOID
NTAPI
MmZeroResidentSegmentRange(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_ LONGLONG Start,
    _In_ LONGLONG End);

NTSTATUS
NTAPI
MmZeroSegmentRange(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer,
    _In_ LONGLONG Start,
    _In_ LONGLONG End,
    _In_ BOOLEAN Wait);

BOOLEAN
NTAPI
MmCheckDirtySegment(
    PMM_SECTION_SEGMENT Segment,
    PLARGE_INTEGER Offset,
    BOOLEAN ForceDirty,
    BOOLEAN PageOut);

BOOLEAN
NTAPI
MmCheckDirtySegmentEx(
    PMM_SECTION_SEGMENT Segment,
    PLARGE_INTEGER Offset,
    BOOLEAN ForceDirty,
    BOOLEAN PageOut,
    _Out_ PNTSTATUS WriteStatus);

BOOLEAN
NTAPI
MmUnsharePageEntrySectionSegment(PMEMORY_AREA MemoryArea,
                                 PMM_SECTION_SEGMENT Segment,
                                 PLARGE_INTEGER Offset,
                                 BOOLEAN Dirty,
                                 BOOLEAN PageOut,
                                 ULONG_PTR *InEntry);

_When_(OldIrql == MM_NOIRQL, _IRQL_requires_max_(DISPATCH_LEVEL))
_When_(OldIrql == MM_NOIRQL, _Requires_lock_not_held_(MmPfnLock))
_When_(OldIrql != MM_NOIRQL, _Requires_lock_held_(MmPfnLock))
_When_(OldIrql != MM_NOIRQL, _Releases_lock_(MmPfnLock))
_When_(OldIrql != MM_NOIRQL, _IRQL_requires_(DISPATCH_LEVEL))
VOID
NTAPI
MmDereferenceSegmentWithLock(
    _In_ PMM_SECTION_SEGMENT Segment,
    _In_ _When_(OldIrql != MM_NOIRQL, _IRQL_restores_) KIRQL OldIrql);

_IRQL_requires_max_(DISPATCH_LEVEL)
_Requires_lock_not_held_(MmPfnLock)
FORCEINLINE
VOID
MmDereferenceSegment(PMM_SECTION_SEGMENT Segment)
{
    MmDereferenceSegmentWithLock(Segment, MM_NOIRQL);
}

NTSTATUS
NTAPI
MmExtendSection(
    _In_ PVOID Section,
    _Inout_ PLARGE_INTEGER NewSize,
    _In_ BOOLEAN IgnoreFileSizeChecking);

/* sptab.c *******************************************************************/

NTSTATUS
NTAPI
_MmSetPageEntrySectionSegment(PMM_SECTION_SEGMENT Segment,
                              PLARGE_INTEGER Offset,
                              ULONG_PTR Entry,
                              const char *file,
                              int line);

ULONG_PTR
NTAPI
_MmGetPageEntrySectionSegment(PMM_SECTION_SEGMENT Segment,
                              PLARGE_INTEGER Offset,
                              const char *file,
                              int line);

#define MmSetPageEntrySectionSegment(S,O,E) _MmSetPageEntrySectionSegment(S,O,E,__FILE__,__LINE__)

#define MmGetPageEntrySectionSegment(S,O) _MmGetPageEntrySectionSegment(S,O,__FILE__,__LINE__)

/* section.c: waiting for a busy page entry (see MiRegisterPageWait) */

typedef struct _MI_PAGE_WAIT_SLOT *PMI_PAGE_WAIT_SLOT;

extern volatile LONG MiPageWaitActive;

PMI_PAGE_WAIT_SLOT
NTAPI
MiRegisterPageWait(
    _In_ PVOID Owner,
    _In_ ULONG_PTR Page);

VOID
NTAPI
MiWaitForPageWait(
    _In_opt_ PMI_PAGE_WAIT_SLOT Slot);

VOID
NTAPI
MiWakePageWaitersSlow(
    _In_ PVOID Owner,
    _In_ ULONG_PTR Page,
    _In_ BOOLEAN AllPages);

/* The thread that changes a busy entry, still holding the lock that protects it */
FORCEINLINE
VOID
MiWakePageWaiters(
    _In_ PVOID Owner,
    _In_ ULONG_PTR Page)
{
    if (*(volatile LONG *)&MiPageWaitActive != 0)
        MiWakePageWaitersSlow(Owner, Page, FALSE);
}

#define MI_SEGMENT_WAIT_PAGE(Offset)  ((ULONG_PTR)((ULONGLONG)(Offset)->QuadPart >> PAGE_SHIFT))
#define MI_VA_WAIT_PAGE(Address)      ((ULONG_PTR)(Address) >> PAGE_SHIFT)

/* sysldr.c ******************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
MiReloadBootLoadedDrivers(
    IN PLOADER_PARAMETER_BLOCK LoaderBlock
);

CODE_SEG("INIT")
BOOLEAN
NTAPI
MiInitializeLoadedModuleList(
    IN PLOADER_PARAMETER_BLOCK LoaderBlock
);

BOOLEAN
NTAPI
MmChangeKernelResourceSectionProtection(IN ULONG_PTR ProtectionMask);

VOID
NTAPI
MmMakeKernelResourceSectionWritable(VOID);

NTSTATUS
NTAPI
MmLoadSystemImage(
    IN PUNICODE_STRING FileName,
    IN PUNICODE_STRING NamePrefix OPTIONAL,
    IN PUNICODE_STRING LoadedName OPTIONAL,
    IN ULONG Flags,
    OUT PVOID *ModuleObject,
    OUT PVOID *ImageBaseAddress
);

NTSTATUS
NTAPI
MmUnloadSystemImage(
    IN PVOID ImageHandle
);

#ifdef CONFIG_SMP
BOOLEAN
NTAPI
MmVerifyImageIsOkForMpUse(
    _In_ PVOID BaseAddress);
#endif // CONFIG_SMP

NTSTATUS
NTAPI
MmCheckSystemImage(
    _In_ HANDLE ImageHandle);

NTSTATUS
NTAPI
MmCallDllInitialize(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry,
    _In_ PLIST_ENTRY ModuleListHead);

VOID
NTAPI
MmFreeDriverInitialization(
    IN PLDR_DATA_TABLE_ENTRY LdrEntry);

/* ReactOS-only, used by psmgr.c PspLookupSystemDllEntryPoint() as well */
NTSTATUS
NTAPI
RtlpFindExportedRoutineByName(
    _In_ PVOID ImageBase,
    _In_ PCSTR ExportName,
    _Out_ PVOID* Function,
    _Out_opt_ PBOOLEAN IsForwarder,
    _In_ NTSTATUS NotFoundStatus);

/* Exported from NT 10.0 onward. We keep it internal. */
PVOID
NTAPI
RtlFindExportedRoutineByName(
    _In_ PVOID ImageBase,
    _In_ PCSTR ExportName);

/* procsup.c *****************************************************************/

NTSTATUS
NTAPI
MmGrowKernelStack(
    IN PVOID StackPointer
);

/* virtual.c *****************************************************************/

NTSTATUS
NTAPI
MmProbeUserCallbackStack(
    _In_ ULONG_PTR StackPointer,
    _In_ SIZE_T Length);


FORCEINLINE
VOID
MmLockAddressSpace(PMMSUPPORT AddressSpace)
{
    ASSERT(!PsGetCurrentThread()->OwnsProcessWorkingSetExclusive);
    ASSERT(!PsGetCurrentThread()->OwnsProcessWorkingSetShared);
    ASSERT(!PsGetCurrentThread()->OwnsSystemWorkingSetExclusive);
    ASSERT(!PsGetCurrentThread()->OwnsSystemWorkingSetShared);
    ASSERT(!PsGetCurrentThread()->OwnsSessionWorkingSetExclusive);
    ASSERT(!PsGetCurrentThread()->OwnsSessionWorkingSetShared);
    KeAcquireGuardedMutex(&CONTAINING_RECORD(AddressSpace, EPROCESS, Vm)->AddressCreationLock);
}

FORCEINLINE
VOID
MmUnlockAddressSpace(PMMSUPPORT AddressSpace)
{
    KeReleaseGuardedMutex(&CONTAINING_RECORD(AddressSpace, EPROCESS, Vm)->AddressCreationLock);
}

FORCEINLINE
PEPROCESS
MmGetAddressSpaceOwner(IN PMMSUPPORT AddressSpace)
{
    if (AddressSpace == MmKernelAddressSpace) return NULL;
    return CONTAINING_RECORD(AddressSpace, EPROCESS, Vm);
}

FORCEINLINE
PMMSUPPORT
MmGetCurrentAddressSpace(VOID)
{
    return &((PEPROCESS)KeGetCurrentThread()->ApcState.Process)->Vm;
}

FORCEINLINE
PMMSUPPORT
MmGetKernelAddressSpace(VOID)
{
    return MmKernelAddressSpace;
}


/* expool.c ******************************************************************/

VOID
NTAPI
ExpCheckPoolAllocation(
    PVOID P,
    POOL_TYPE PoolType,
    ULONG Tag);

VOID
NTAPI
ExReturnPoolQuota(
    IN PVOID P);


/* mmsup.c *****************************************************************/

NTSTATUS
NTAPI
MmAdjustWorkingSetSize(
    IN SIZE_T WorkingSetMinimumInBytes,
    IN SIZE_T WorkingSetMaximumInBytes,
    IN ULONG SystemCache,
    IN BOOLEAN IncreaseOkay);


/* session.c *****************************************************************/

_IRQL_requires_max_(APC_LEVEL)
NTSTATUS
NTAPI
MmAttachSession(
    _Inout_ PVOID SessionEntry,
    _Out_ PKAPC_STATE ApcState);

_IRQL_requires_max_(APC_LEVEL)
VOID
NTAPI
MmDetachSession(
    _Inout_ PVOID SessionEntry,
    _Out_ PKAPC_STATE ApcState);

VOID
NTAPI
MmQuitNextSession(
    _Inout_ PVOID SessionEntry);

PVOID
NTAPI
MmGetSessionById(
    _In_ ULONG SessionId);

_IRQL_requires_max_(APC_LEVEL)
VOID
NTAPI
MmSetSessionLocaleId(
    _In_ LCID LocaleId);

/* shutdown.c *****************************************************************/

VOID
MmShutdownSystem(IN ULONG Phase);

/* virtual.c *****************************************************************/

NTSTATUS
NTAPI
MmCopyVirtualMemory(IN PEPROCESS SourceProcess,
                    IN PVOID SourceAddress,
                    IN PEPROCESS TargetProcess,
                    OUT PVOID TargetAddress,
                    IN SIZE_T BufferSize,
                    IN KPROCESSOR_MODE PreviousMode,
                    OUT PSIZE_T ReturnSize);

/* wslist.cpp ****************************************************************/
_Requires_exclusive_lock_held_(WorkingSet->WorkingSetMutex)
VOID
NTAPI
MiInitializeWorkingSetList(_Inout_ PMMSUPPORT WorkingSet);

#ifdef __cplusplus
} // extern "C"

namespace ntoskrnl
{
using MiPfnLockGuard = const KiQueuedSpinLockGuard<LockQueuePfnLock>;
} // namespace ntoskrnl

#endif
