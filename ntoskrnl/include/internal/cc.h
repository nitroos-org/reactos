#pragma once

//
// Define this if you want debugging support
//
#define _CC_DEBUG_                                      0x00

//
// These define the Debug Masks Supported
//
#define CC_API_DEBUG                                    0x01

//
// Debug/Tracing support
//
#if _CC_DEBUG_
#ifdef NEW_DEBUG_SYSTEM_IMPLEMENTED // enable when Debug Filters are implemented
#define CCTRACE(x, ...)                                     \
    {                                                       \
        DbgPrintEx("%s [%.16s] - ",                         \
                   __FUNCTION__,                            \
                   PsGetCurrentProcess()->ImageFileName);   \
        DbgPrintEx(__VA_ARGS__);                            \
    }
#else
#define CCTRACE(x, ...)                                     \
    if (x & CcRosTraceLevel)                                \
    {                                                       \
        DbgPrint("%s [%.16s] - ",                           \
                 __FUNCTION__,                              \
                 PsGetCurrentProcess()->ImageFileName);     \
        DbgPrint(__VA_ARGS__);                              \
    }
#endif
#else
#define CCTRACE(x, fmt, ...) DPRINT(fmt, ##__VA_ARGS__)
#endif

//
// Global Cc Data
//
extern ULONG CcRosTraceLevel;
extern LIST_ENTRY DirtyVacbListHead;
extern ULONG CcDirtyPageThreshold;
extern ULONG CcTotalDirtyPages;
/* Pulsed by the lazy writer after each chunk it wrote: a writer above the dirty pace limit waits for it (MmRequestPageMemoryConsumer) */
extern KEVENT CcWriteBehindProgress;
extern LIST_ENTRY CcDeferredWrites;
extern KSPIN_LOCK CcDeferredWriteSpinLock;
extern ULONG CcNumberWorkerThreads;
extern LIST_ENTRY CcIdleWorkerThreadList;
extern LIST_ENTRY CcExpressWorkQueue;
extern LIST_ENTRY CcRegularWorkQueue;
extern LIST_ENTRY CcPostTickWorkQueue;
extern NPAGED_LOOKASIDE_LIST CcTwilightLookasideList;
extern LARGE_INTEGER CcIdleDelay;

//
// Counters
//
extern ULONG CcLazyWritePages;
extern ULONG CcLazyWriteIos;
extern ULONG CcMapDataWait;
extern ULONG CcMapDataNoWait;
extern ULONG CcPinReadWait;
extern ULONG CcPinReadNoWait;
extern ULONG CcPinMappedDataCount;
extern ULONG CcDataPages;
extern ULONG CcDataFlushes;

typedef struct _PF_SCENARIO_ID
{
    WCHAR ScenName[30];
    ULONG HashId;
} PF_SCENARIO_ID, *PPF_SCENARIO_ID;

typedef struct _PF_LOG_ENTRY
{
    ULONG FileOffset:30;
    ULONG Type:2;
    union
    {
        ULONG FileKey;
        ULONG FileSequenceNumber;
    };
} PF_LOG_ENTRY, *PPF_LOG_ENTRY;

typedef struct _PFSN_LOG_ENTRIES
{
    LIST_ENTRY TraceBuffersLink;
    LONG NumEntries;
    LONG MaxEntries;
    PF_LOG_ENTRY Entries[ANYSIZE_ARRAY];
} PFSN_LOG_ENTRIES, *PPFSN_LOG_ENTRIES;

typedef struct _PF_SECTION_INFO
{
    ULONG FileKey;
    ULONG FileSequenceNumber;
    ULONG FileIdLow;
    ULONG FileIdHigh;
} PF_SECTION_INFO, *PPF_SECTION_INFO;

typedef struct _PF_TRACE_HEADER
{
    ULONG Version;
    ULONG MagicNumber;
    ULONG Size;
    PF_SCENARIO_ID ScenarioId;
    ULONG ScenarioType; // PF_SCENARIO_TYPE
    ULONG EventEntryIdxs[8];
    ULONG NumEventEntryIdxs;
    ULONG TraceBufferOffset;
    ULONG NumEntries;
    ULONG SectionInfoOffset;
    ULONG NumSections;
    ULONG FaultsPerPeriod[10];
    LARGE_INTEGER LaunchTime;
    ULONGLONG Reserved[5];
} PF_TRACE_HEADER, *PPF_TRACE_HEADER;

typedef struct _PFSN_TRACE_DUMP
{
    LIST_ENTRY CompletedTracesLink;
    PF_TRACE_HEADER Trace;
} PFSN_TRACE_DUMP, *PPFSN_TRACE_DUMP;

typedef struct _PFSN_TRACE_HEADER
{
    ULONG Magic;
    LIST_ENTRY ActiveTracesLink;
    PF_SCENARIO_ID ScenarioId;
    ULONG ScenarioType; // PF_SCENARIO_TYPE
    ULONG EventEntryIdxs[8];
    ULONG NumEventEntryIdxs;
    PPFSN_LOG_ENTRIES CurrentTraceBuffer;
    LIST_ENTRY TraceBuffersList;
    ULONG NumTraceBuffers;
    KSPIN_LOCK TraceBufferSpinLock;
    KTIMER TraceTimer;
    LARGE_INTEGER TraceTimerPeriod;
    KDPC TraceTimerDpc;
    KSPIN_LOCK TraceTimerSpinLock;
    ULONG FaultsPerPeriod[10];
    LONG LastNumFaults;
    LONG CurPeriod;
    LONG NumFaults;
    LONG MaxFaults;
    PEPROCESS Process;
    EX_RUNDOWN_REF RefCount;
    WORK_QUEUE_ITEM EndTraceWorkItem;
    LONG EndTraceCalled;
    PPFSN_TRACE_DUMP TraceDump;
    NTSTATUS TraceDumpStatus;
    LARGE_INTEGER LaunchTime;
    PPF_SECTION_INFO SectionInfo;
    ULONG SectionInfoCount;
} PFSN_TRACE_HEADER, *PPFSN_TRACE_HEADER;

typedef struct _PFSN_PREFETCHER_GLOBALS
{
    LIST_ENTRY ActiveTraces;
    KSPIN_LOCK ActiveTracesLock;
    PPFSN_TRACE_HEADER SystemWideTrace;
    LIST_ENTRY CompletedTraces;
    FAST_MUTEX CompletedTracesLock;
    LONG NumCompletedTraces;
    PKEVENT CompletedTracesEvent;
    LONG ActivePrefetches;
} PFSN_PREFETCHER_GLOBALS, *PPFSN_PREFETCHER_GLOBALS;

typedef struct _WORK_QUEUE_ENTRY
{
    LIST_ENTRY WorkQueueLinks;
    union
    {
        struct
        {
            FILE_OBJECT *FileObject;
        } Read;
        struct
        {
            SHARED_CACHE_MAP *SharedCacheMap;
        } Write;
        struct
        {
            KEVENT *Event;
        } Event;
        struct
        {
            unsigned long Reason;
        } Notification;
    } Parameters;
    unsigned char Function;
} WORK_QUEUE_ENTRY, *PWORK_QUEUE_ENTRY;

typedef struct _ROS_SHARED_CACHE_MAP
{
    CSHORT NodeTypeCode;
    CSHORT NodeByteSize;
    ULONG OpenCount;
    LARGE_INTEGER FileSize;
    LIST_ENTRY BcbList;
    LARGE_INTEGER SectionSize;
    LARGE_INTEGER ValidDataLength;
    PFILE_OBJECT FileObject;
    ULONG DirtyPages;
    LIST_ENTRY SharedCacheMapLinks;
    ULONG Flags;
    PVOID Section;
    PKEVENT CreateEvent;
    PCACHE_MANAGER_CALLBACKS Callbacks;
    PVOID LazyWriteContext;
    LIST_ENTRY PrivateList;
    ULONG DirtyPageThreshold;
    KSPIN_LOCK BcbSpinLock;
    PRIVATE_CACHE_MAP PrivateCacheMap;

    /* ROS specific */
    LIST_ENTRY CacheMapVacbListHead;
    struct _ROS_VACB *LastVacb; /* the view the last lookup found, where the next starts (both locks; cleared when a view leaves CacheMapVacbListHead) */
    BOOLEAN PinAccess;
    KSPIN_LOCK CacheMapLock;
    KGUARDED_MUTEX FlushCacheLock;
    WORK_QUEUE_ENTRY FlushDereferenceEntry; /* posted by the holder of the last temporary reference (CcRosDereferenceSharedCacheMap) */
    PCACHE_UNINITIALIZE_EVENT UninitializeEvents; /* signalled when the map is deleted (deferred CcUninitializeCacheMap) */
    ULONG DeferredVacbs; /* views counted in CcDeferredVacbs while SHARED_CACHE_MAP_DEFERRED */
    ULONG LazyWriteFailures; /* consecutive failed writes of a view of this map (CcRosFlushDirtyPages) */
    ULONGLONG FirstLazyWriteFailure; /* interrupt time of the first of them */
    /*
     * Lazy writers at work on this map (CcRosFlushDirtyPages).  A map the file system lets the lazy writer close
     * (SHARED_CACHE_MAP_LAZY_CLOSE: NTFS-NG, which orders the transfers of one stream itself) is written by up to
     * CC_LAZY_WRITERS_PER_MAP workers at once, each claiming the range of views it flushes (LazyClaim) so that no
     * view is taken twice; the others get one at a time (SHARED_CACHE_MAP_IN_LAZYWRITE).
     */
    LONG LazyWriteActive;
    struct { LONGLONG Start; LONGLONG End; BOOLEAN Used; } LazyClaim[2];
    /*
     * Views of this map on their way out that are still mapped: taken off CacheMapVacbListHead (trim, a purge, a view
     * freed for address space) or parked (a close), they are unmapped by a thread after it dropped the master lock, and
     * until then their pages keep a share in the segment.  RetiringVacbListHead (linked through CacheMapVacbListEntry)
     * holds those a trim took off and nobody unmaps yet: a purge takes those of its range over and unmaps them itself, a
     * deletion of the map all of them (CcRosTakeRetiringViewsLocked).  RetiringVacbs counts the views whose unmap a thread
     * has claimed and not finished (CcRosBeginRetire, CcRosEndRetire), parked views included: a purge waits for those
     * (CcRosWaitForRetiringViews), and the map is not freed before the count is 0.  Master lock.  RetireEvent
     * (notification) is set exactly when RetiringVacbs is 0; both change only under the master lock.
     */
    ULONG RetiringVacbs;
    KEVENT RetireEvent;
    LIST_ENTRY RetiringVacbListHead;
#if DBG
    BOOLEAN Trace; /* enable extra trace output for this cache map and it's VACBs */
#endif
} ROS_SHARED_CACHE_MAP, *PROS_SHARED_CACHE_MAP;

#define READAHEAD_DISABLED 0x1
#define WRITEBEHIND_DISABLED 0x2
#define SHARED_CACHE_MAP_IN_CREATION 0x4
#define SHARED_CACHE_MAP_IN_LAZYWRITE 0x8
#define CC_LAZY_WRITERS_PER_MAP 2
#define SHARED_CACHE_MAP_DEFERRED 0x10 /* closed with dirty data, left to the lazy writer (CcRosDeleteOrDeferFileCache) */
#define SHARED_CACHE_MAP_LAZY_CLOSE 0x20 /* the file system allows it (CcRosAllowLazyClose): without, the last close writes and deletes the map */
#define SHARED_CACHE_MAP_SYNC_DELETE 0x40 /* somebody waits for the deletion (UninitializeCompleteEvent): never deferred */
#define SHARED_CACHE_MAP_DISCARD 0x80 /* writes keep failing: the dirty data of this closed map is dropped at its deletion */

typedef struct _ROS_VACB
{
    /* Base address of the region where the view's data is mapped. */
    PVOID BaseAddress;
    /* Are the contents of the view newer than those on disk. */
    BOOLEAN Dirty;
    /* Page out in progress */
    BOOLEAN PageOut;
    ULONG MappedCount;
    /* Entry in the list of VACBs for this shared cache map. */
    LIST_ENTRY CacheMapVacbListEntry;
    /* Entry in the list of VACBs which are dirty. */
    LIST_ENTRY DirtyVacbListEntry;
    /* Entry in the list of VACBs. */
    LIST_ENTRY VacbLruListEntry;
    /* Offset in the file which this view maps. */
    LARGE_INTEGER FileOffset;
    /* Number of references. */
    volatile ULONG ReferenceCount;
    /* Pointer to the shared cache map for the file which this view maps data for. */
    PROS_SHARED_CACHE_MAP SharedCacheMap;
    /* Pages counted in CcTotalDirtyPages and the map's DirtyPages while Dirty (CcRosMarkDirtyVacb) */
    ULONG DirtyPagesCharged;
    /* KeQueryInterruptTime when the view became dirty (CcRosMarkDirtyVacb); the dirty list is in this order */
    ULONGLONG DirtySince;
    /* Pointer to the next VACB in a chain. */
} ROS_VACB, *PROS_VACB;

typedef struct _INTERNAL_BCB
{
    /* Lock */
    ERESOURCE Lock;
    PUBLIC_BCB PFCB;
    PROS_VACB Vacb;
    ULONG PinCount;
    CSHORT RefCount; /* (At offset 0x34 on WinNT4) */
    LIST_ENTRY BcbEntry;
    /* Stable pin-type attribute: TRUE for a BCB created by a pin
     * (CcPinRead / CcPinMappedData), FALSE for one created by a plain map
     * (CcMapData). Set before the BCB is linked into BcbList under
     * BcbSpinLock and never changed while linked, so CcpFindBcb can tell
     * pinned BCBs from mapped ones for the BCB's whole RefCount>0 lifetime,
     * independent of the instantaneous PinCount (which legitimately hits 0
     * during an exclusive-pin ownership handoff). */
    BOOLEAN Pinned;
    /* CC_BCB_WRITE_*: how the BCB has been pinned for writing since all its
     * pins and repins last went; BcbSpinLock */
    UCHAR PinWrite;
    /* KeQueryInterruptTime of the last event that set PinWrite bits; BcbSpinLock */
    ULONGLONG PinWriteTime;
    /* CcRepinBcb calls not yet matched by CcUnpinRepinnedBcb: a repinned
     * BCB is still pinned for the lazy writer; BcbSpinLock */
    ULONG RepinCount;
} INTERNAL_BCB, *PINTERNAL_BCB;

/*
 * A range pinned for writing is left out of the lazy write until it is
 * unpinned (CcpGetPinHeldPages, CcRosFlushVacb): pinned PIN_EXCLUSIVE, or
 * made dirty (CcSetDirtyPinnedData) while pinned or repinned. A BCB made
 * dirty while pinned is made dirty again when its last pin or repin goes, so
 * that a write which does not hold pinned ranges back (CcFlushCache, a trim
 * or shutdown flush, Mm) cannot leave the changes made after it unwritten.
 */
#define CC_BCB_WRITE_EXCLUSIVE 0x1
#define CC_BCB_WRITE_DIRTY     0x2
/* Views a flush writes in one request (CcRosFlushVacb) */
#define CC_FLUSH_CLUSTER_VACBS 8
/* How long (100 ns units) after its last pin-for-writing event a pinned range is held back from the lazy write: ten
 * lazy writer periods (10 s); after that it is written, its pins stay (CcpGetPinHeldPages) */
#define CC_PIN_HOLD_MAX (10ULL * 10000000)

/* Node type codes of the BCB handles Cc gives to file systems */
#define CC_NTC_BCB  0x2FD
#define CC_NTC_OBCB 0x2FA

/*
 * Overlap BCB: the handle of ONE pin whose range is not contained in a single
 * pinned BCB. Linked pinned BCBs of a shared cache map never overlap each
 * other (see CcpPinData), so such a pin is covered by several of them - the
 * existing BCBs it overlaps plus new BCBs for the gaps - and holds all of
 * their locks, so it excludes every pin that overlaps any part of its range.
 * It is private to the pin: CcUnpinData(ForThread), CcRepinBcb,
 * CcUnpinRepinnedBcb, CcSetDirtyPinnedData, CcSetBcbOwnerPointer and
 * CcGetFileObjectFromBcb accept it like an INTERNAL_BCB handle and tell the
 * two apart by PFCB.NodeTypeCode.
 */
typedef struct _INTERNAL_OBCB
{
    PUBLIC_BCB PFCB;          /* CC_NTC_OBCB, the range that was pinned */
    volatile LONG RefCount;   /* 1 for the pin, +1 per CcRepinBcb */
    volatile LONG Pinned;     /* the member locks are still held */
    ULONG Count;
    PINTERNAL_BCB Bcbs[ANYSIZE_ARRAY]; /* ascending, non-overlapping; one reference each */
} INTERNAL_OBCB, *PINTERNAL_OBCB;

typedef struct _LAZY_WRITER
{
    LIST_ENTRY WorkQueue;
    KDPC ScanDpc;
    KTIMER ScanTimer;
    BOOLEAN ScanActive;
    BOOLEAN OtherWork;
    BOOLEAN PendingTeardown;
} LAZY_WRITER, *PLAZY_WRITER;

typedef enum _WORK_QUEUE_FUNCTIONS
{
    ReadAhead = 1,
    WriteBehind = 2,
    LazyScan = 3,
    SetDone = 4,
    DereferenceSharedMap = 5, /* ReactOS: a reference CcFlushCache left behind */
} WORK_QUEUE_FUNCTIONS, *PWORK_QUEUE_FUNCTIONS;

extern LAZY_WRITER LazyWriter;

#define NODE_TYPE_DEFERRED_WRITE 0x02FC
#define NODE_TYPE_PRIVATE_MAP    0x02FE
#define NODE_TYPE_SHARED_MAP     0x02FF

CODE_SEG("INIT")
VOID
NTAPI
CcPfInitializePrefetcher(
    VOID
);

VOID
NTAPI
CcMdlReadComplete2(
    IN PFILE_OBJECT FileObject,
    IN PMDL MemoryDescriptorList
);

VOID
NTAPI
CcMdlWriteComplete2(
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN PMDL MdlChain
);

NTSTATUS
CcRosFlushVacb(
    _In_ PROS_VACB Vacb,
    _Out_opt_ PIO_STATUS_BLOCK Iosb,
    _Out_writes_opt_(CC_FLUSH_CLUSTER_VACBS) PROS_VACB *HeldViews,
    _Out_opt_ PULONG HeldCount
);

BOOLEAN
CcpGetPinHeldPages(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap,
    _In_ LONGLONG Start,
    _In_ ULONG Pages,
    _Out_writes_((Pages + 31) / 32) PULONG Held);

NTSTATUS
CcRosGetVacb(
    PROS_SHARED_CACHE_MAP SharedCacheMap,
    LONGLONG FileOffset,
    PROS_VACB *Vacb
);

BOOLEAN
CcRosEnsureVacbResident(
    _In_ PROS_VACB Vacb,
    _In_ BOOLEAN Wait,
    _In_ BOOLEAN NoRead,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _In_ BOOLEAN WaitForPages
);

CODE_SEG("INIT")
VOID
NTAPI
CcInitView(VOID);

VOID
NTAPI
CcShutdownLazyWriter(VOID);

CODE_SEG("INIT")
BOOLEAN
CcInitializeCacheManager(VOID);

PROS_VACB
CcRosLookupVacb(
    PROS_SHARED_CACHE_MAP SharedCacheMap,
    LONGLONG FileOffset
);

VOID
NTAPI
CcInitCacheZeroPage(VOID);

VOID
CcRosMarkDirtyVacb(
    PROS_VACB Vacb);

BOOLEAN
CcRosUnmarkDirtyVacb(
    PROS_VACB Vacb,
    BOOLEAN LockViews);

NTSTATUS
CcRosFlushDirtyPages(
    ULONG Target,
    PULONG Count,
    BOOLEAN Wait,
    BOOLEAN CalledFromLazy
);

VOID
CcRosDereferenceCache(PFILE_OBJECT FileObject);

VOID
CcRosReferenceCache(PFILE_OBJECT FileObject);

NTSTATUS
CcRosReleaseVacb(
    PROS_SHARED_CACHE_MAP SharedCacheMap,
    PROS_VACB Vacb,
    BOOLEAN Dirty,
    BOOLEAN Mapped
);

NTSTATUS
CcRosRequestVacb(
    PROS_SHARED_CACHE_MAP SharedCacheMap,
    LONGLONG FileOffset,
    PROS_VACB *Vacb
);

NTSTATUS
CcRosInitializeFileCache(
    PFILE_OBJECT FileObject,
    PCC_FILE_SIZES FileSizes,
    BOOLEAN PinAccess,
    PCACHE_MANAGER_CALLBACKS CallBacks,
    PVOID LazyWriterContext
);

NTSTATUS
CcRosReleaseFileCache(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN AllowDeferredDelete,
    _In_opt_ PCACHE_UNINITIALIZE_EVENT UninitializeCompleteEvent,
    _Out_opt_ PBOOLEAN EventQueued
);

PROS_SHARED_CACHE_MAP
CcRosReferenceSharedCacheMap(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointers);

VOID
CcRosDereferenceSharedCacheMap(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);

VOID
CcRosBeginRetire(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);

VOID
CcRosEndRetire(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);

BOOLEAN
CcRosWaitForRetiringViews(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);

VOID
CcRosFreeRetiredVacbs(
    _Inout_ PLIST_ENTRY FreeList);

VOID
CcRosTakeRetiringViewsLocked(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap,
    _In_ LONGLONG Start,
    _In_ LONGLONG End,
    _Inout_ PLIST_ENTRY FreeList);

BOOLEAN
CcRosRetireViewsForPurge(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap,
    _In_ LONGLONG Start,
    _In_ LONGLONG End);

VOID
NTAPI
CcShutdownSystem(VOID);

VOID
NTAPI
CcWorkerThread(PVOID Parameter);

VOID
NTAPI
CcScanDpc(
    PKDPC Dpc,
    PVOID DeferredContext,
    PVOID SystemArgument1,
    PVOID SystemArgument2);

VOID
CcScheduleLazyWriteScan(BOOLEAN NoDelay);

VOID
CcKickStreamingWriteBehind(ULONG FileDirtyPages);

BOOLEAN
CcLazyUnderPressure(VOID);

/* view.c: the last lazy writer call left old dirty data because of its per-volume share */
extern volatile BOOLEAN CcLazyAgedLeft;

BOOLEAN
CcRosDeferredBacklogHigh(VOID);

VOID
CcPostDeferredWrites(VOID);

VOID
CcRosDereferenceFlushedCacheMap(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);

VOID
CcPostWorkQueue(
    IN PWORK_QUEUE_ENTRY WorkItem,
    IN PLIST_ENTRY WorkQueue);

VOID
CcPerformReadAhead(
    IN PFILE_OBJECT FileObject);

NTSTATUS
CcRosInternalFreeVacb(
    IN PROS_VACB Vacb);

FORCEINLINE
BOOLEAN
DoRangesIntersect(
    _In_ LONGLONG Offset1,
    _In_ LONGLONG Length1,
    _In_ LONGLONG Offset2,
    _In_ LONGLONG Length2)
{
    if (Offset1 + Length1 <= Offset2)
        return FALSE;
    if (Offset2 + Length2 <= Offset1)
        return FALSE;
    return TRUE;
}

FORCEINLINE
BOOLEAN
IsPointInRange(
    _In_ LONGLONG Offset1,
    _In_ LONGLONG Length1,
    _In_ LONGLONG Point)
{
    return DoRangesIntersect(Offset1, Length1, Point, 1);
}

#define CcBugCheck(A, B, C) KeBugCheckEx(CACHE_MANAGER, BugCheckFileId | ((ULONG)(__LINE__)), A, B, C)

#if DBG
#define CcRosVacbIncRefCount(vacb) CcRosVacbIncRefCount_(vacb,__FILE__,__LINE__)
#define CcRosVacbDecRefCount(vacb) CcRosVacbDecRefCount_(vacb,__FILE__,__LINE__)
#define CcRosVacbGetRefCount(vacb) CcRosVacbGetRefCount_(vacb,__FILE__,__LINE__)

ULONG
CcRosVacbIncRefCount_(
    PROS_VACB vacb,
    PCSTR file,
    INT line);

ULONG
CcRosVacbDecRefCount_(
    PROS_VACB vacb,
    PCSTR file,
    INT line);

ULONG
CcRosVacbGetRefCount_(
    PROS_VACB vacb,
    PCSTR file,
    INT line);

#else
#define CcRosVacbIncRefCount(vacb) InterlockedIncrement((PLONG)&(vacb)->ReferenceCount)
FORCEINLINE
ULONG
CcRosVacbDecRefCount(
    PROS_VACB vacb)
{
    ULONG Refs;

    Refs = InterlockedDecrement((PLONG)&vacb->ReferenceCount);
    if (Refs == 0)
    {
        CcRosInternalFreeVacb(vacb);
    }
    return Refs;
}
#define CcRosVacbGetRefCount(vacb) InterlockedCompareExchange((PLONG)&(vacb)->ReferenceCount, 0, 0)
#endif

BOOLEAN
CcRosFreeOneUnusedVacb(
    VOID);

BOOLEAN
CcRosDeferredBacklog(VOID);

BOOLEAN
CcRosIsDeleteFlushPending(
    _In_ PSECTION_OBJECT_POINTERS SectionObjectPointer);

BOOLEAN
CcRosHasLazyWritableData(VOID);

BOOLEAN
CcRosHasLazyWritableDataLocked(VOID);

VOID
CcRosFlushSharedCacheMapNoCallbacks(
    _In_ PROS_SHARED_CACHE_MAP SharedCacheMap);
