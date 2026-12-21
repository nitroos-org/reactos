/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/include/internal/cm.h
 * PURPOSE:         Internal header for the Configuration Manager
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

#pragma once

#include <cmlib.h>
#include <cmreslist.h>
#include "cmboot.h"

//
// Define this if you want debugging support
//
#define _CM_DEBUG_                                      0x00

//
// These define the Debug Masks Supported
//
#define CM_HANDLE_DEBUG                                 0x01
#define CM_NAMESPACE_DEBUG                              0x02
#define CM_SECURITY_DEBUG                               0x04
#define CM_REFERENCE_DEBUG                              0x08
#define CM_CALLBACK_DEBUG                               0x10

//
// Debug/Tracing support
//
#if _CM_DEBUG_
#ifdef NEW_DEBUG_SYSTEM_IMPLEMENTED // enable when Debug Filters are implemented
#define CMTRACE DbgPrintEx
#else
#define CMTRACE(x, ...)                                 \
    if (x & CmpTraceLevel) DbgPrint(__VA_ARGS__)
#endif
#else
#define CMTRACE(x, fmt, ...) DPRINT(fmt, ##__VA_ARGS__)
#endif

//
// CM_KEY_CONTROL_BLOCK Signatures
//
#define CM_KCB_SIGNATURE                                'bKmC'
#define CM_KCB_INVALID_SIGNATURE                        '4FmC'

//
// CM_KEY_CONTROL_BLOCK ExtFlags
//
#define CM_KCB_NO_SUBKEY                                0x01
#define CM_KCB_SUBKEY_ONE                               0x02
#define CM_KCB_SUBKEY_HINT                              0x04
#define CM_KCB_SYM_LINK_FOUND                           0x08
#define CM_KCB_KEY_NON_EXIST                            0x10
#define CM_KCB_NO_DELAY_CLOSE                           0x20
#define CM_KCB_INVALID_CACHED_INFO                      0x40
#define CM_KCB_READ_ONLY_KEY                            0x80

//
// CM_KEY_BODY Types
//
#define CM_KEY_BODY_TYPE                                0x6B793032  // 'ky02'

//
// Number of various lists and hashes
//
#if 0 // See sdk/lib/cmlib/cmlib.h
#define CMP_SECURITY_HASH_LISTS                         64
#endif

//
// Longest descriptor read back from an 'sk' cell: two ACLs of 64 KB and the SIDs
//
#define CMP_MAX_STORED_SD_LENGTH                        (2 * 0x10000 + 0x400)
#define CMP_MAX_CALLBACKS                               100

//
// Hashing Constants
//
#define CMP_HASH_IRRATIONAL                             314159269
#define CMP_HASH_PRIME                                  1000000007

//
// CmpCreateKeyControlBlock Flags
//
#define CMP_CREATE_FAKE_KCB                             0x1
#define CMP_LOCK_HASHES_FOR_KCB                         0x2

//
// CmpDoCreate and CmpDoOpen flags
//
#define CMP_CREATE_KCB_KCB_LOCKED                       0x2
#define CMP_OPEN_KCB_NO_CREATE                          0x4

//
// Operations the registry access control log records (cmacl.c)
//
#define CM_REGACL_OP_OPEN                               0
#define CM_REGACL_OP_CREATE                             1
#define CM_REGACL_OP_CREATELINK                         2
#define CM_REGACL_OP_LINKNODE                           3
#define CM_REGACL_OP_FOLLOWLINK                         4
#define CM_REGACL_OP_RESTAMP                            5   /* a stored descriptor reset at boot */
#define CM_REGACL_OP_KEPTGRANT                          6   /* kept at boot although others may change the key */

//
// EnlistKeyBodyWithKCB Flags
//
#define CMP_ENLIST_KCB_LOCKED_SHARED                    0x1
#define CMP_ENLIST_KCB_LOCKED_EXCLUSIVE                 0x2

//
// CmpBuildAndLockKcbArray & CmpLockKcbArray Flags
//
#define CMP_LOCK_KCB_ARRAY_EXCLUSIVE                    0x1
#define CMP_LOCK_KCB_ARRAY_SHARED                       0x2

//
// Unload Flags
//
#define CMP_UNLOCK_KCB_LOCKED                    0x1
#define CMP_UNLOCK_REGISTRY_LOCKED               0x2

//
// Maximum size of Value Cache
//
#define MAXIMUM_CACHED_DATA                             (2 * PAGE_SIZE)

//
// Hives to load on startup
//
#define CM_NUMBER_OF_MACHINE_HIVES                      6

//
// Number of items that can fit inside an Allocation Page
//
#define CM_KCBS_PER_PAGE                                \
    ((PAGE_SIZE - FIELD_OFFSET(CM_ALLOC_PAGE, AllocPage)) / sizeof(CM_KEY_CONTROL_BLOCK))
#define CM_DELAYS_PER_PAGE                              \
    ((PAGE_SIZE - FIELD_OFFSET(CM_ALLOC_PAGE, AllocPage)) / sizeof(CM_DELAY_ALLOC))

//
// Cache Lookup & KCB Array constructs
//
#define CMP_SUBKEY_LEVELS_DEPTH_LIMIT   32
#define CMP_KCBS_IN_ARRAY_LIMIT         (CMP_SUBKEY_LEVELS_DEPTH_LIMIT + 2)

//
// Value Search Results
//
typedef enum _VALUE_SEARCH_RETURN_TYPE
{
    SearchSuccess,
    SearchNeedExclusiveLock,
    SearchFail
} VALUE_SEARCH_RETURN_TYPE;

//
// Key Hash
//
typedef struct _CM_KEY_HASH
{
    ULONG ConvKey;
    struct _CM_KEY_HASH *NextHash;
    PHHIVE KeyHive;
    HCELL_INDEX KeyCell;
} CM_KEY_HASH, *PCM_KEY_HASH;

//
// Key Hash Table Entry
//
typedef struct _CM_KEY_HASH_TABLE_ENTRY
{
    EX_PUSH_LOCK Lock;
    PKTHREAD Owner;
    PCM_KEY_HASH Entry;
#if DBG
    PVOID LockBackTrace[5];
#endif
} CM_KEY_HASH_TABLE_ENTRY, *PCM_KEY_HASH_TABLE_ENTRY;

//
// Name Hash
//
typedef struct _CM_NAME_HASH
{
    ULONG ConvKey;
    struct _CM_NAME_HASH *NextHash;
    USHORT NameLength;
    WCHAR Name[ANYSIZE_ARRAY];
} CM_NAME_HASH, *PCM_NAME_HASH;

//
// Name Hash Table Entry
//
typedef struct _CM_NAME_HASH_TABLE_ENTRY
{
    EX_PUSH_LOCK Lock;
    PCM_NAME_HASH Entry;
} CM_NAME_HASH_TABLE_ENTRY, *PCM_NAME_HASH_TABLE_ENTRY;

//
// Cached Child List
//
typedef struct _CACHED_CHILD_LIST
{
    ULONG Count;
    union
    {
        ULONG ValueList;
        struct _CM_KEY_CONTROL_BLOCK *RealKcb;
    };
} CACHED_CHILD_LIST, *PCACHED_CHILD_LIST;

//
// Index Hint Block
//
typedef struct _CM_INDEX_HINT_BLOCK
{
    ULONG Count;
    ULONG HashKey[ANYSIZE_ARRAY];
} CM_INDEX_HINT_BLOCK, *PCM_INDEX_HINT_BLOCK;

//
// Key Body
//
typedef struct _CM_KEY_BODY
{
    ULONG Type;
    struct _CM_KEY_CONTROL_BLOCK *KeyControlBlock;
    struct _CM_NOTIFY_BLOCK *NotifyBlock;
    HANDLE ProcessID;
    LIST_ENTRY KeyBodyList;

    /* ReactOS specific -- boolean flag to avoid recursive locking of the KCB */
    BOOLEAN KcbLocked;

    /* ReactOS specific -- what the first NtNotifyChangeKey on this handle asked for (completion filter and tree
     * flag) decides which changes complete every request made on the handle afterwards (measured on Windows) */
    BOOLEAN NotifySet;
    BOOLEAN NotifyWatchTree;
    ULONG NotifyFilter;

    /* ReactOS specific -- the WoW64 view (KEY_WOW64_32KEY, KEY_WOW64_64KEY or 0)
     * the key was opened in. A relative open that names no view uses it. */
    ULONG Wow64View;

    /* ReactOS specific -- set when the key body was counted by an application hive (CMHIVE::AppBodies): the
     * hive, which stays allocated until every body counted for it is gone */
    struct _CMHIVE *AppHive;

    /* ReactOS specific -- KeySetHandleTagsInformation: the tags the caller
     * set on this handle (per handle, not per key; nothing here reads them) */
    ULONG HandleTags;

    /* ReactOS specific -- the handle of a Perflib language key (Perflib\009, Perflib\CurrentLanguage) that NtOpenKey
     * answered with STATUS_PREDEFINED_HANDLE: advapi32 hands out HKEY_PERFORMANCE_TEXT / HKEY_PERFORMANCE_NLSTEXT in
     * its place, and the registry calls that read or change the key refuse the handle (STATUS_INVALID_HANDLE) */
    BOOLEAN PerflibText;
} CM_KEY_BODY, *PCM_KEY_BODY;

//
// Name Control Block (NCB)
//
typedef struct _CM_NAME_CONTROL_BLOCK
{
    BOOLEAN Compressed;
    ULONG RefCount; // shared by every KCB with this name: not 16-bit bounded
    union
    {
        CM_NAME_HASH NameHash;
        struct
        {
            ULONG ConvKey;
            PCM_KEY_HASH NextHash;
            USHORT NameLength;
            WCHAR Name[ANYSIZE_ARRAY];
        };
    };
} CM_NAME_CONTROL_BLOCK, *PCM_NAME_CONTROL_BLOCK;

//
// Largest value that fits the 12-bit DelayedCloseIndex field of the KCB
//
#define CM_KCB_MAX_DELAYED_CLOSE_SIZE                   0xFFF

//
// Key Control Block (KCB)
//
typedef struct _CM_KEY_CONTROL_BLOCK
{
    ULONG Signature;
    ULONG RefCount;
    struct
    {
        ULONG ExtFlags:8;
        ULONG PrivateAlloc:1;
        ULONG Delete:1;
        ULONG DelayedCloseIndex:12;
        ULONG TotalLevels:10;
    };
    union
    {
        CM_KEY_HASH KeyHash;
        struct
        {
            ULONG ConvKey;
            PCM_KEY_HASH NextHash;
            PHHIVE KeyHive;
            HCELL_INDEX KeyCell;
        };
    };
    struct _CM_KEY_CONTROL_BLOCK *ParentKcb;
    PCM_NAME_CONTROL_BLOCK NameBlock;
    PCM_KEY_SECURITY_CACHE CachedSecurity;
    CACHED_CHILD_LIST ValueCache;
    union
    {
        PCM_INDEX_HINT_BLOCK IndexHint;
        ULONG HashKey;
        ULONG SubKeyCount;
    };
    union
    {
        LIST_ENTRY KeyBodyListHead;
        LIST_ENTRY FreeListEntry;
    };
    PCM_KEY_BODY KeyBodyArray[4];
    PVOID DelayCloseEntry;
    LARGE_INTEGER KcbLastWriteTime;
    USHORT KcbMaxNameLen;
    USHORT KcbMaxValueNameLen;
    ULONG KcbMaxValueDataLen;
    struct
    {
         ULONG KcbUserFlags : 4;
         ULONG KcbVirtControlFlags : 4;
         ULONG KcbDebug : 8;
         ULONG Flags : 16;
    };
    ULONG InDelayClose;

    /*
     * Lookup table from a value name to its place in the key's value list. It is built when a key with many
     * values is searched again and again, kept in step with the list by the code that changes the list (it is
     * not part of the hive) and freed with the KCB. Readers hold the KCB lock shared and may publish it.
     */
    struct _CM_VALUE_INDEX *ValueIndex;
    LONG ValueIndexMisses;
} CM_KEY_CONTROL_BLOCK, *PCM_KEY_CONTROL_BLOCK;

//
// Renaming a KCB (CmpPrepareKcbRename): its new name block and hash key, and
// the cached KCBs below it with their new hash keys
//
typedef struct _CM_KCB_REHASH_ENTRY
{
    PCM_KEY_CONTROL_BLOCK Kcb;
    ULONG ConvKey;
} CM_KCB_REHASH_ENTRY, *PCM_KCB_REHASH_ENTRY;

typedef struct _CM_KCB_RENAME_CONTEXT
{
    PCM_NAME_CONTROL_BLOCK NameBlock;
    ULONG ConvKey;
    ULONG Count;
    PCM_KCB_REHASH_ENTRY Entries;
} CM_KCB_RENAME_CONTEXT, *PCM_KCB_RENAME_CONTEXT;

//
// Notify Block
//
typedef struct _CM_NOTIFY_BLOCK
{
    LIST_ENTRY HiveList;
    LIST_ENTRY PostList;
    PCM_KEY_CONTROL_BLOCK KeyControlBlock;
    PCM_KEY_BODY KeyBody;
    ULONG Filter:29;
    ULONG WatchTree:30;
    ULONG NotifyPending:31;
} CM_NOTIFY_BLOCK, *PCM_NOTIFY_BLOCK;

//
// Re-map Block
//
typedef struct _CM_CELL_REMAP_BLOCK
{
    HCELL_INDEX OldCell;
    HCELL_INDEX NewCell;
} CM_CELL_REMAP_BLOCK, *PCM_CELL_REMAP_BLOCK;

//
// Allocation Page
//
typedef struct _CM_ALLOC_PAGE
{
    ULONG FreeCount;
    ULONG Reserved;
    PVOID AllocPage;
} CM_ALLOC_PAGE, *PCM_ALLOC_PAGE;

//
// Allocation Page Entry
//
typedef struct _CM_DELAY_ALLOC
{
    LIST_ENTRY ListEntry;
    PCM_KEY_CONTROL_BLOCK Kcb;
} CM_DELAY_ALLOC, *PCM_DELAY_ALLOC;

//
// Delayed Close Entry
//
typedef struct _CM_DELAYED_CLOSE_ENTRY
{
    LIST_ENTRY DelayedLRUList;
    PCM_KEY_CONTROL_BLOCK KeyControlBlock;
} CM_DELAYED_CLOSE_ENTRY, *PCM_DELAYED_CLOSE_ENTRY;

//
// Delayed KCB Dereference Entry
//
typedef struct _CM_DELAY_DEREF_KCB_ITEM
{
    LIST_ENTRY ListEntry;
    PCM_KEY_CONTROL_BLOCK Kcb;
} CM_DELAY_DEREF_KCB_ITEM, *PCM_DELAY_DEREF_KCB_ITEM;

//
// Cached Value Index
//
typedef struct _CM_CACHED_VALUE_INDEX
{
    HCELL_INDEX CellIndex;
    union
    {
        CELL_DATA CellData;
        ULONG_PTR List[ANYSIZE_ARRAY];
    } Data;
} CM_CACHED_VALUE_INDEX, *PCM_CACHED_VALUE_INDEX;

//
// Cached Value
//
typedef struct _CM_CACHED_VALUE
{
    USHORT DataCacheType;
    USHORT ValueKeySize;
    ULONG HashKey;
    CM_KEY_VALUE KeyValue;
} CM_CACHED_VALUE, *PCM_CACHED_VALUE;

//
// Hive List Entry
//
typedef struct _HIVE_LIST_ENTRY
{
    PWSTR Name;
    PWSTR BaseName;
    PCMHIVE CmHive;
    ULONG HHiveFlags;
    ULONG CmHiveFlags;
    PCMHIVE CmHive2;
    BOOLEAN ThreadFinished;
    BOOLEAN ThreadStarted;
    BOOLEAN Allocate;
} HIVE_LIST_ENTRY, *PHIVE_LIST_ENTRY;

//
// Hash Cache Stack
//
typedef struct _CM_HASH_CACHE_STACK
{
    UNICODE_STRING NameOfKey;
    ULONG ConvKey;
} CM_HASH_CACHE_STACK, *PCM_HASH_CACHE_STACK;

//
// Parse context for Key Object
//
typedef struct _CM_PARSE_CONTEXT
{
    ULONG Wow64Flags;
    BOOLEAN Wow64Reparsed;
    ULONG TitleIndex;
    UNICODE_STRING Class;
    ULONG CreateOptions;
    ULONG Disposition;
    CM_KEY_REFERENCE ChildHive;
    HANDLE PredefinedHandle;
    BOOLEAN CreateLink;
    BOOLEAN CreateOperation;
    PCMHIVE OriginatingPoint;
    BOOLEAN CheckPerflibText;
    BOOLEAN PerflibText;
    BOOLEAN AppHiveOpen;
} CM_PARSE_CONTEXT, *PCM_PARSE_CONTEXT;

//
// MultiFunction Adapter Recognizer Structure
//
typedef struct _CMP_MF_TYPE
{
    PCHAR Identifier;
    USHORT InterfaceType;
    USHORT Count;
} CMP_MF_TYPE, *PCMP_MF_TYPE;

//
// System Control Vector
//
typedef struct _CM_SYSTEM_CONTROL_VECTOR
{
    PWCHAR KeyPath;
    PWCHAR ValueName;
    PVOID Buffer;
    PULONG BufferLength;
    PULONG Type;
} CM_SYSTEM_CONTROL_VECTOR, *PCM_SYSTEM_CONTROL_VECTOR;

//
// Structure for CmpQueryValueDataFromCache
//
typedef struct _KEY_VALUE_INFORMATION
{
    union
    {
        KEY_VALUE_BASIC_INFORMATION KeyValueBasicInformation;
        KEY_VALUE_FULL_INFORMATION KeyValueFullInformation;
        KEY_VALUE_PARTIAL_INFORMATION KeyValuePartialInformation;
        KEY_VALUE_PARTIAL_INFORMATION_ALIGN64 KeyValuePartialInformationAlign64;
    };
} KEY_VALUE_INFORMATION, *PKEY_VALUE_INFORMATION;

typedef struct _KEY_INFORMATION
{
    union
    {
        KEY_BASIC_INFORMATION KeyBasicInformation;
        KEY_FULL_INFORMATION KeyFullInformation;
        KEY_NODE_INFORMATION KeyNodeInformation;
    };
} KEY_INFORMATION, *PKEY_INFORMATION;

///////////////////////////////////////////////////////////////////////////////
//
// BUGBUG Old Hive Stuff for Temporary Support
//
NTSTATUS CmiCallRegisteredCallbacks(IN REG_NOTIFY_CLASS Argument1, IN PVOID Argument2);
///////////////////////////////////////////////////////////////////////////////

//
// Mapped View Hive Functions
//
VOID
NTAPI
CmpInitHiveViewList(
    IN PCMHIVE Hive
);

VOID
NTAPI
CmpDestroyHiveViewList(
    IN PCMHIVE Hive
);

//
// Security Management Functions
//
NTSTATUS
CmpAssignSecurityDescriptor(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PSECURITY_DESCRIPTOR SecurityDescriptor
);

//
// Security Cache Functions
//
VOID
NTAPI
CmpInitSecurityCache(
    IN PCMHIVE Hive
);

VOID
NTAPI
CmpDestroySecurityCache(
    IN PCMHIVE Hive
);

//
// Value Cache Functions
//
VALUE_SEARCH_RETURN_TYPE
NTAPI
CmpFindValueByNameFromCache(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PCUNICODE_STRING Name,
    OUT PCM_CACHED_VALUE **CachedValue,
    OUT ULONG *Index,
    OUT PCM_KEY_VALUE *Value,
    OUT BOOLEAN *ValueIsCached,
    OUT PHCELL_INDEX CellToRelease
);

VALUE_SEARCH_RETURN_TYPE
NTAPI
CmpQueryKeyValueData(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PCM_CACHED_VALUE *CachedValue,
    IN PCM_KEY_VALUE ValueKey,
    IN BOOLEAN ValueIsCached,
    IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
    IN PVOID KeyValueInformation,
    IN ULONG Length,
    OUT PULONG ResultLength,
    OUT PNTSTATUS Status
);

VALUE_SEARCH_RETURN_TYPE
NTAPI
CmpGetValueListFromCache(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    OUT PCELL_DATA *CellData,
    OUT BOOLEAN *IndexIsCached,
    OUT PHCELL_INDEX ValueListToRelease
);

VALUE_SEARCH_RETURN_TYPE
NTAPI
CmpGetValueKeyFromCache(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PCELL_DATA CellData,
    IN ULONG Index,
    OUT PCM_CACHED_VALUE **CachedValue,
    OUT PCM_KEY_VALUE *Value,
    IN BOOLEAN IndexIsCached,
    OUT BOOLEAN *ValueIsCached,
    OUT PHCELL_INDEX CellToRelease
);

VALUE_SEARCH_RETURN_TYPE
NTAPI
CmpCompareNewValueDataAgainstKCBCache(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PUNICODE_STRING ValueName,
    IN ULONG Type,
    IN PVOID Data,
    IN ULONG DataSize
);

//
// Hive List Routines
//
NTSTATUS
NTAPI
CmpAddToHiveFileList(
    _Inout_ PCMHIVE Hive);

VOID
NTAPI
CmpRemoveFromHiveFileList(
    _Inout_ PCMHIVE Hive);

//
// Quota Routines
//
VOID
NTAPI
CmpSetGlobalQuotaAllowed(
    VOID
);

//
// Notification Routines
//
VOID
NTAPI
CmpReportNotify(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PHHIVE Hive,
    IN HCELL_INDEX Cell,
    IN ULONG Filter
);

NTSTATUS
NTAPI
CmpPrepareKcbRename(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ PCUNICODE_STRING NewName,
    _Out_ PCM_KCB_RENAME_CONTEXT Context
);

VOID
NTAPI
CmpCommitKcbRename(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ HCELL_INDEX NewCell,
    _Inout_ PCM_KCB_RENAME_CONTEXT Context
);

VOID
NTAPI
CmpAbortKcbRename(
    _Inout_ PCM_KCB_RENAME_CONTEXT Context
);

VOID
NTAPI
CmpReportNotifyRename(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpFlushNotify(
    IN PCM_KEY_BODY KeyBody,
    IN BOOLEAN LockHeld
);

VOID
NTAPI
CmNotifyRunDown(
    _In_ PETHREAD Thread
);

NTSTATUS
NTAPI
CmpNotifyChangeKey(
    _In_ HANDLE KeyHandle,
    _In_opt_ HANDLE EventHandle,
    _In_opt_ PIO_APC_ROUTINE ApcRoutine,
    _In_opt_ PVOID ApcContext,
    _Out_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG CompletionFilter,
    _In_ BOOLEAN WatchTree,
    _In_ BOOLEAN Asynchronous
);

CODE_SEG("INIT")
VOID
NTAPI
CmpInitCallback(
    VOID
);

//
// KCB Cache/Delay Routines
//
CODE_SEG("INIT")
VOID
NTAPI
CmpInitializeCache(
    VOID
);

CODE_SEG("INIT")
VOID
NTAPI
CmpInitCmPrivateDelayAlloc(
    VOID
);

CODE_SEG("INIT")
VOID
NTAPI
CmpInitCmPrivateAlloc(
    VOID
);

CODE_SEG("INIT")
VOID
NTAPI
CmpInitDelayDerefKCBEngine(
    VOID
);

//
// Key Object Routines
//
VOID
NTAPI
CmpCloseKeyObject(
    IN PEPROCESS Process OPTIONAL,
    IN PVOID Object,
    IN ACCESS_MASK GrantedAccess,
    IN ULONG_PTR ProcessHandleCount,
    IN ULONG_PTR SystemHandleCount
);

VOID
NTAPI
CmpDeleteKeyObject(
    IN PVOID Object
);

BOOLEAN
CmpIsPerflibTextKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

NTSTATUS
NTAPI
CmpParseKey(
    IN PVOID ParseObject,
    IN PVOID ObjectType,
    IN OUT PACCESS_STATE AccessState,
    IN KPROCESSOR_MODE AccessMode,
    IN ULONG Attributes,
    IN OUT PUNICODE_STRING CompleteName,
    IN OUT PUNICODE_STRING RemainingName,
    IN OUT PVOID Context OPTIONAL,
    IN PSECURITY_QUALITY_OF_SERVICE SecurityQos OPTIONAL,
    OUT PVOID *Object
);

//
// Registry access control audit (cmacl.c)
//

/*
 * The ACEs of an ACL one after the other. RtlGetAce walks from the first ACE
 * for every index, so "for (i = 0; i < AceCount; i++) RtlGetAce(Acl, i)" is
 * quadratic, and an ACL of 64 KB (a descriptor in a hive file any user may
 * have written) holds thousands of ACEs. *Offset starts at sizeof(ACL); the
 * caller stops after AceCount ACEs. Returns the ACE at *Offset and moves
 * *Offset behind it, or NULL when that ACE does not lie wholly inside the ACL
 * (where RtlGetAce would fail or hand out an ACE running past the ACL's end).
 */
FORCEINLINE
PACE_HEADER
CmpAclNextAce(
    _In_ PACL Acl,
    _Inout_ PULONG Offset)
{
    ULONG Size = Acl->AclSize, At = *Offset;
    PACE_HEADER Ace;

    if (At < sizeof(ACL) || At > Size || Size - At < sizeof(ACE_HEADER))
        return NULL;
    Ace = (PACE_HEADER)((PUCHAR)Acl + At);
    if (Ace->AceSize < sizeof(ACE_HEADER) || Ace->AceSize > Size - At)
        return NULL;
    *Offset = At + Ace->AceSize;
    return Ace;
}

BOOLEAN
NTAPI
CmpAclInitialize(VOID);

VOID
NTAPI
CmpAclShutdownSystem(VOID);

VOID
NTAPI
CmpAclBootHivesLoaded(
    _In_ BOOLEAN SetupBoot
);

BOOLEAN
NTAPI
CmpStoreKeySecurity(VOID);

BOOLEAN
NTAPI
CmpStoreExplicitKeySecurity(VOID);

PSECURITY_DESCRIPTOR
NTAPI
CmpCaptureParentSecurity(
    _In_ PCM_KEY_CONTROL_BLOCK ParentKcb
);

VOID
NTAPI
CmpFreeParentSecurity(
    _In_ PSECURITY_DESCRIPTOR ParentSd
);

PSECURITY_DESCRIPTOR
NTAPI
CmpCaptureKeySecurity(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpAclStampHiveRoot(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb
);

/*
 * CMHIVE::Flags: a hive file loaded by a caller other than the system (an
 * administrator's NtLoadKey, not the boot hive list or the profile service,
 * which run as SYSTEM): its root is not stamped with the descriptor of the
 * place it is loaded at, which the file would keep.
 */
#define CMHIVE_FLAG_NO_ROOT_STAMP 0x80000000

/*
 * CMHIVE::Flags: a user hive whose check after the transition to enforcement
 * (CmpAclCheckUserHive) could not be completed: while it stays loaded, only
 * its own account, SYSTEM and administrators may open or create keys in it.
 */
#define CMHIVE_FLAG_ACL_UNCHECKED 0x20000000

/*
 * CMHIVE::Flags: an application hive, loaded with NtLoadKeyEx(REG_APP_HIVE) at
 * \REGISTRY\A\<name>. It is reachable only through the root handle that load
 * gives (the parser refuses a path into it for a user-mode caller), follows no
 * symbolic link, and is unloaded when the last key body of it goes away.
 */
#define CMHIVE_FLAG_APP_HIVE 0x10000000

#define CMP_APP_HIVE_ROOT_NAME L"A"

extern HCELL_INDEX CmpAppRootCell;

BOOLEAN
NTAPI
CmpIsAppHiveKcb(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb
);

BOOLEAN
NTAPI
CmpIsAppRootKcb(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpAppHiveQueueUnload(VOID);

VOID
NTAPI
CmpAppHiveUnloadInit(VOID);

NTSTATUS
NTAPI
CmOpenAppHiveRoot(
    _In_ PCMHIVE CmHive,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _Out_ PHANDLE Handle);

VOID
NTAPI
CmpAclCheckUserHive(
    _In_ PCMHIVE CmHive,
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb
);

PVOID
NTAPI
CmpAclUserHiveUnloading(
    _In_ PCMHIVE CmHive,
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb
);

VOID
NTAPI
CmpAclUserHiveUnloaded(
    _In_opt_ PVOID UnloadNote,
    _In_ BOOLEAN Unloaded
);

NTSTATUS
NTAPI
CmpStampKeySecurity(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor
);

BOOLEAN
NTAPI
CmpCheckKeyOpenAccess(
    _In_ PVOID Object,
    _Inout_ PACCESS_STATE AccessState,
    _In_ KPROCESSOR_MODE AccessMode,
    _Out_ PNTSTATUS AccessStatus
);

BOOLEAN
NTAPI
CmpAclCheckKeyOpen(
    _In_ PVOID Object,
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _Inout_ PACCESS_STATE AccessState,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ ULONG Options,
    _Out_ PNTSTATUS AccessStatus
);

NTSTATUS
NTAPI
CmpAclCheckKeyCreate(
    _In_ PCM_KEY_CONTROL_BLOCK ParentKcb,
    _In_ PCUNICODE_STRING ChildName,
    _In_ ULONG Operation,
    _In_ PACCESS_STATE AccessState,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ ULONG Options
);

BOOLEAN
NTAPI
CmpAclCheckLinkFollow(
    _In_ PCM_KEY_CONTROL_BLOCK LinkKcb,
    _In_ PCUNICODE_STRING Target
);

NTSTATUS
NTAPI
CmpCopyKeySecurityCell(
    _In_ PHHIVE SourceHive,
    _In_ HCELL_INDEX SourceCell,
    _In_ PHHIVE DestinationHive,
    _In_ HSTORAGE_TYPE StorageType,
    _Out_ PHCELL_INDEX DestinationCell
);

NTSTATUS
NTAPI
CmpSecurityMethod(
    IN PVOID Object,
    IN SECURITY_OPERATION_CODE OperationType,
    IN PSECURITY_INFORMATION SecurityInformation,
    IN PSECURITY_DESCRIPTOR SecurityDescriptor,
    IN OUT PULONG CapturedLength,
    IN OUT PSECURITY_DESCRIPTOR *ObjectSecurityDescriptor,
    IN POOL_TYPE PoolType,
    IN PGENERIC_MAPPING GenericMapping,
    IN KPROCESSOR_MODE AccessMode
);

NTSTATUS
NTAPI
CmpQueryKeyName(
    IN PVOID Object,
    IN BOOLEAN HasObjectName,
    OUT POBJECT_NAME_INFORMATION ObjectNameInfo,
    IN ULONG Length,
    OUT PULONG ReturnLength,
    IN KPROCESSOR_MODE AccessMode
);

//
// Hive Routines
//
NTSTATUS
NTAPI
CmpInitializeHive(
    _Out_ PCMHIVE *CmHive,
    _In_ ULONG OperationType,
    _In_ ULONG HiveFlags,
    _In_ ULONG FileType,
    _In_opt_ PVOID HiveData,
    _In_ HANDLE Primary,
    _In_ HANDLE Log,
    _In_ HANDLE External,
    _In_ HANDLE Alternate,
    _In_opt_ PCUNICODE_STRING FileName,
    _In_ ULONG CheckFlags
);

NTSTATUS
NTAPI
CmpDestroyHive(
    IN PCMHIVE CmHive
);

PSECURITY_DESCRIPTOR
NTAPI
CmpHiveRootSecurityDescriptor(
    VOID
);

NTSTATUS
NTAPI
CmpLinkHiveToMaster(
    IN PUNICODE_STRING LinkName,
    IN HANDLE RootDirectory,
    IN PCMHIVE CmHive,
    IN BOOLEAN Allocate,
    IN PSECURITY_DESCRIPTOR SecurityDescriptor
);

NTSTATUS
NTAPI
CmpOpenHiveFiles(
    IN PCUNICODE_STRING BaseName,
    IN PCWSTR Extension OPTIONAL,
    OUT PHANDLE Primary,
    OUT PHANDLE Log,
    OUT PULONG PrimaryDisposition,
    OUT PULONG LogDisposition,
    IN BOOLEAN CreateAllowed,
    IN BOOLEAN MarkAsSystemHive,
    IN BOOLEAN NoBuffering,
    OUT PULONG ClusterSize OPTIONAL
);

VOID
NTAPI
CmpCloseHiveFiles(
    IN PCMHIVE Hive
);

NTSTATUS
NTAPI
CmpInitHiveFromFile(
    IN PCUNICODE_STRING HiveName,
    IN ULONG HiveFlags,
    OUT PCMHIVE *Hive,
    IN OUT PBOOLEAN New,
    IN ULONG CheckFlags
);

VOID
NTAPI
CmpInitializeHiveList(
    VOID
);

//
// Registry Utility Functions
//
BOOLEAN
NTAPI
CmpTestRegistryLockExclusive(
    VOID
);

BOOLEAN
NTAPI
CmpTestRegistryLock(
    VOID
);

VOID
NTAPI
CmpLockRegistryExclusive(
    VOID
);

VOID
NTAPI
CmpLockRegistry(
    VOID
);

VOID
NTAPI
CmpUnlockRegistry(
    VOID
);

VOID
NTAPI
CmpLockHiveFlusherExclusive(
    IN PCMHIVE Hive
);

VOID
NTAPI
CmpLockHiveFlusherShared(
    IN PCMHIVE Hive
);

BOOLEAN
NTAPI
CmpTestHiveFlusherLockExclusive(
    IN PCMHIVE Hive
);

BOOLEAN
NTAPI
CmpTestHiveFlusherLockShared(
    IN PCMHIVE Hive
);

VOID
NTAPI
CmpUnlockHiveFlusher(
    IN PCMHIVE Hive
);

BOOLEAN
NTAPI
CmpAcquireHiveCellLock(
    _In_ PHHIVE Hive
);

VOID
NTAPI
CmpReleaseHiveCellLock(
    _In_ PHHIVE Hive,
    _In_ BOOLEAN Acquired
);

BOOLEAN
NTAPI
CmpAcquireHiveSecurityLock(
    _In_ PHHIVE Hive
);

VOID
NTAPI
CmpReleaseHiveSecurityLock(
    _In_ PHHIVE Hive,
    _In_ BOOLEAN Acquired
);

//
// Delay Functions
//
PVOID
NTAPI
CmpAllocateDelayItem(
    VOID
);

VOID
NTAPI
CmpFreeDelayItem(
    PVOID Entry
);

VOID
NTAPI
CmpDelayDerefKeyControlBlock(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpDerefKeyControlBlockOnClose(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN KcbLocked
);

VOID
NTAPI
CmpFlushDelayDerefKCBs(VOID);

VOID
NTAPI
CmpDelayCloseEnforceBound(VOID);

VOID
NTAPI
CmpAddToDelayedClose(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN LockHeldExclusively
);

VOID
NTAPI
CmpArmDelayedCloseTimer(
    VOID
);

VOID
NTAPI
CmpRemoveFromDelayedClose(IN PCM_KEY_CONTROL_BLOCK Kcb);

CODE_SEG("INIT")
VOID
NTAPI
CmpInitializeDelayedCloseTable(
    VOID
);

//
// KCB Functions
//
PCM_KEY_CONTROL_BLOCK
NTAPI
CmpCreateKeyControlBlock(
    IN PHHIVE Hive,
    IN HCELL_INDEX Index,
    IN PCM_KEY_NODE Node,
    IN PCM_KEY_CONTROL_BLOCK Parent,
    IN ULONG Flags,
    IN PUNICODE_STRING KeyName
);

PCM_KEY_CONTROL_BLOCK
NTAPI
CmpAllocateKeyControlBlock(
    VOID
);

VOID
NTAPI
CmpFreeKeyControlBlock(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpRemoveKeyControlBlock(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpCleanUpKcbValueCache(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

/* Drops the value name table of a KCB (the value list is about to change, or has changed in a way other than an append) */
VOID
NTAPI
CmpFreeKcbValueIndex(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

/* A value was appended at Position of the list (the KCB is locked exclusive, the list is already updated) */
VOID
NTAPI
CmpAppendKcbValueIndex(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PCUNICODE_STRING Name,
    IN ULONG Position
);

/* Finds a value by name through the table of the KCB, if it has one (or it is worth making one) */
BOOLEAN
NTAPI
CmpFindNameInKcbValueList(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PCUNICODE_STRING Name,
    OUT PULONG ChildIndex,
    OUT PHCELL_INDEX CellIndex
);

VOID
NTAPI
CmpCleanUpKcbCacheWithLock(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN LockHeldExclusively
);

VOID
NTAPI
CmpCleanUpSubKeyInfo(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

PUNICODE_STRING
NTAPI
CmpConstructName(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

BOOLEAN
NTAPI
CmpCopyKcbComponentName(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN UseKeyNode,
    IN ULONG ComponentLength,
    OUT PWCHAR Target
);

BOOLEAN
NTAPI
CmpReferenceKeyControlBlock(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
CmpDereferenceKeyControlBlockWithLock(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN LockHeldExclusively
);

VOID
NTAPI
CmpDereferenceKeyControlBlock(
    IN PCM_KEY_CONTROL_BLOCK Kcb
);

VOID
NTAPI
EnlistKeyBodyWithKCB(
    IN PCM_KEY_BODY KeyObject,
    IN ULONG Flags
);

VOID
NTAPI
DelistKeyBodyFromKCB(
    IN PCM_KEY_BODY KeyBody,
    IN BOOLEAN LockHeld
);

VOID
CmpUnLockKcbArray(
    _In_ PULONG LockedKcbs
);

PULONG
NTAPI
CmpBuildAndLockKcbArray(
    _In_ PCM_HASH_CACHE_STACK HashCacheStack,
    _In_ ULONG KcbLockFlags,
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _Inout_ PULONG OuterStackArray,
    _In_ ULONG TotalRemainingSubkeys,
    _In_ ULONG MatchRemainSubkeyLevel
);

VOID
NTAPI
CmpAcquireTwoKcbLocksExclusiveByKey(
    IN ULONG ConvKey1,
    IN ULONG ConvKey2
);

VOID
NTAPI
CmpReleaseTwoKcbLockByKey(
    IN ULONG ConvKey1,
    IN ULONG ConvKey2
);

VOID
NTAPI
CmpAcquireTwoKcbLocksSharedByKey(
    IN ULONG ConvKey1,
    IN ULONG ConvKey2
);

VOID
NTAPI
CmpReleaseTwoKcbLocksSharedByKey(
    IN ULONG ConvKey1,
    IN ULONG ConvKey2
);

VOID
NTAPI
CmpFlushNotifiesOnKeyBodyList(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN LockHeld
);

//
// Parse Routines
//
BOOLEAN
NTAPI
CmpGetNextName(
    IN OUT PUNICODE_STRING RemainingName,
    OUT PUNICODE_STRING NextName,
    OUT PBOOLEAN LastName
);

//
// Command Routines (Flush, Open, Close, Init)
//
BOOLEAN
NTAPI
CmpDoFlushAll(
    IN BOOLEAN ForceFlush
);

VOID
NTAPI
CmpShutdownWorkers(
    VOID
);

VOID
NTAPI
CmpCmdInit(
    IN BOOLEAN SetupBoot
);

NTSTATUS
NTAPI
CmpCmdHiveOpen(
    IN POBJECT_ATTRIBUTES FileAttributes,
    IN PSECURITY_CLIENT_CONTEXT ImpersonationContext,
    IN OUT PBOOLEAN Allocate,
    OUT PCMHIVE *NewHive,
    IN ULONG CheckFlags
);

VOID
NTAPI
CmpLazyFlush(
    VOID
);

//
// Open/Create Routines
//
NTSTATUS
NTAPI
CmpDoCreate(
    IN PHHIVE Hive,
    IN HCELL_INDEX Cell,
    IN PACCESS_STATE AccessState,
    IN PUNICODE_STRING Name,
    IN KPROCESSOR_MODE AccessMode,
    IN PCM_PARSE_CONTEXT Context,
    IN PCM_KEY_CONTROL_BLOCK ParentKcb,
    OUT PVOID *Object
);

NTSTATUS
NTAPI
CmpCreateLinkNode(
    IN PHHIVE Hive,
    IN HCELL_INDEX Cell,
    IN PACCESS_STATE AccessState,
    IN UNICODE_STRING Name,
    IN KPROCESSOR_MODE AccessMode,
    IN ULONG CreateOptions,
    IN PCM_PARSE_CONTEXT Context,
    IN PCM_KEY_CONTROL_BLOCK ParentKcb,
    IN PULONG KcbsLocked,
    OUT PVOID *Object
);

//
// Boot Routines
//
CODE_SEG("INIT")
VOID
NTAPI
CmGetSystemControlValues(
    IN PVOID SystemHiveData,
    IN PCM_SYSTEM_CONTROL_VECTOR ControlVector
);

NTSTATUS
NTAPI
CmpSaveBootControlSet(
    IN USHORT ControlSet
);

//
// Hardware Configuration Routines
//
CODE_SEG("INIT")
NTSTATUS
NTAPI
CmpInitializeRegistryNode(
    IN PCONFIGURATION_COMPONENT_DATA CurrentEntry,
    IN HANDLE NodeHandle,
    OUT PHANDLE NewHandle,
    IN INTERFACE_TYPE InterfaceType,
    IN ULONG BusNumber,
    IN PUSHORT DeviceIndexTable
);

NTSTATUS
NTAPI
CmpInitializeMachineDependentConfiguration(
    IN PLOADER_PARAMETER_BLOCK LoaderBlock
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
CmpInitializeHardwareConfiguration(
    IN PLOADER_PARAMETER_BLOCK LoaderBlock
);

//
// Wrapper Routines
//
NTSTATUS
NTAPI
CmpCreateEvent(
    IN EVENT_TYPE EventType,
    OUT PHANDLE EventHandle,
    OUT PKEVENT *Event
);

PVOID
NTAPI
CmpAllocate(
    IN SIZE_T Size,
    IN BOOLEAN Paged,
    IN ULONG Tag
);

VOID
NTAPI
CmpFree(
    IN PVOID Ptr,
    IN ULONG Quota
);

BOOLEAN
NTAPI
CmpFileRead(
    IN PHHIVE RegistryHive,
    IN ULONG FileType,
    IN OUT PULONG FileOffset,
    OUT PVOID Buffer,
    IN SIZE_T BufferLength
);

BOOLEAN
NTAPI
CmpFileWrite(
    IN PHHIVE RegistryHive,
    IN ULONG FileType,
    IN OUT PULONG FileOffset,
    IN PVOID Buffer,
    IN SIZE_T BufferLength
);

BOOLEAN
NTAPI
CmpFileSetSize(
    _In_ PHHIVE RegistryHive,
    _In_ ULONG FileType,
    _In_ ULONG FileSize,
    _In_ ULONG OldFileSize
);

BOOLEAN
NTAPI
CmpFileFlush(
   IN PHHIVE RegistryHive,
   IN ULONG FileType,
   IN OUT PLARGE_INTEGER FileOffset,
   IN ULONG Length
);

VOID
NTAPI
CmpScrubUnusedHiveLog(
    _In_ PCUNICODE_STRING HiveFileName
);

//
// Configuration Manager side of Registry System Calls
//
NTSTATUS
NTAPI
CmEnumerateValueKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN ULONG Index,
    IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
    IN PVOID KeyValueInformation,
    IN ULONG Length,
    IN PULONG ResultLength);

NTSTATUS
NTAPI
CmSetValueKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN PUNICODE_STRING ValueName,
    IN ULONG Type,
    IN PVOID Data,
    IN ULONG DataSize);

NTSTATUS
NTAPI
CmSetKeyInformation(
    _In_ PCM_KEY_BODY KeyBody,
    _In_ KEY_SET_INFORMATION_CLASS KeySetInformationClass,
    _In_ PVOID KeySetInformation);

NTSTATUS
NTAPI
CmQueryKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN KEY_INFORMATION_CLASS KeyInformationClass,
    IN PVOID KeyInformation,
    IN ULONG Length,
    IN PULONG ResultLength
);

NTSTATUS
NTAPI
CmEnumerateKey(IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN ULONG Index,
    IN KEY_INFORMATION_CLASS KeyInformationClass,
    IN PVOID KeyInformation,
    IN ULONG Length,
    IN PULONG ResultLength
);

NTSTATUS
NTAPI
CmDeleteKey(
    IN PCM_KEY_BODY KeyBody
);

NTSTATUS
NTAPI
CmRenameKey(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ PCUNICODE_STRING NewName
);

NTSTATUS
NTAPI
CmFlushKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN BOOLEAN EclusiveLock
);

NTSTATUS
NTAPI
CmDeleteValueKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN UNICODE_STRING ValueName
);

NTSTATUS
NTAPI
CmQueryValueKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN UNICODE_STRING ValueName,
    IN KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
    IN PVOID KeyValueInformation,
    IN ULONG Length,
    IN PULONG ResultLength
);

NTSTATUS
NTAPI
CmLoadKey(
    IN POBJECT_ATTRIBUTES TargetKey,
    IN POBJECT_ATTRIBUTES SourceFile,
    IN ULONG Flags,
    IN PCM_KEY_BODY KeyBody,
    OUT PCMHIVE *PinnedHive OPTIONAL
);

NTSTATUS
NTAPI
CmUnloadKey(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_ ULONG Flags
);

ULONG
NTAPI
CmpEnumerateOpenSubKeys(
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb,
    _In_ BOOLEAN RemoveEmptyCacheEntries,
    _In_ BOOLEAN DereferenceOpenedEntries
);

/* One open key of NtQueryOpenSubKeysEx's output: the process that holds it and the key's full name */
typedef struct _CM_OPEN_SUBKEY_PID
{
    HANDLE ProcessId;
    UNICODE_STRING KeyName;
} CM_OPEN_SUBKEY_PID, *PCM_OPEN_SUBKEY_PID;

/* The NtQueryOpenSubKeysEx output buffer: the entries, then the key names */
typedef struct _CM_OPEN_SUBKEYS_INFO
{
    ULONG Count;
    CM_OPEN_SUBKEY_PID KeyArray[1];
} CM_OPEN_SUBKEYS_INFO, *PCM_OPEN_SUBKEYS_INFO;

NTSTATUS
NTAPI
CmpSnapshotOpenSubKeys(
    _In_ PCM_KEY_CONTROL_BLOCK RootKcb,
    _Out_ PCM_OPEN_SUBKEYS_INFO *Snapshot,
    _Out_ PULONG SnapshotSize
);

HCELL_INDEX
NTAPI
CmpCopyCell(
    IN PHHIVE SourceHive,
    IN HCELL_INDEX SourceCell,
    IN PHHIVE DestinationHive,
    IN HSTORAGE_TYPE StorageType
);

NTSTATUS
NTAPI
CmpDeepCopyKey(
    IN PHHIVE SourceHive,
    IN HCELL_INDEX SrcKeyCell,
    IN PHHIVE DestinationHive,
    IN HSTORAGE_TYPE StorageType,
    OUT PHCELL_INDEX DestKeyCell OPTIONAL
);

NTSTATUS
NTAPI
CmRestoreKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN HANDLE KmKeyHandle,
    IN HANDLE KmFile,
    IN ULONG Flags
);

NTSTATUS
NTAPI
CmReplaceKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN HANDLE KmNewFile,
    IN PCUNICODE_STRING BackupName
);

NTSTATUS
NTAPI
CmSaveKey(
    IN PCM_KEY_CONTROL_BLOCK Kcb,
    IN HANDLE FileHandle,
    IN ULONG Flags
);

NTSTATUS
NTAPI
CmSaveMergedKeys(
    IN PCM_KEY_CONTROL_BLOCK HighKcb,
    IN PCM_KEY_CONTROL_BLOCK LowKcb,
    IN HANDLE FileHandle
);

//
// Startup and Shutdown
//
CODE_SEG("INIT")
BOOLEAN
NTAPI
CmInitSystem1(
    VOID
);

VOID
NTAPI
CmShutdownSystem(
    VOID
);

VOID
NTAPI
CmSetLazyFlushState(
    IN BOOLEAN Enable
);

VOID
NTAPI
CmpSetVersionData(
    VOID
);

//
// Driver List Routines
//
CODE_SEG("INIT")
PUNICODE_STRING*
NTAPI
CmGetSystemDriverList(
    VOID
);

//
// Global variables accessible from all of Cm
//
extern ULONG CmpTraceLevel;
extern BOOLEAN CmpSpecialBootCondition;
extern BOOLEAN CmpFlushOnLockRelease;
extern ULONG CmpVolatileBoot;
extern BOOLEAN CmpShareSystemHives;
extern BOOLEAN CmpMiniNTBoot;
extern BOOLEAN CmpNoVolatileCreates;
extern EX_PUSH_LOCK CmpHiveListHeadLock, CmpLoadHiveLock;
extern LIST_ENTRY CmpHiveListHead;
extern POBJECT_TYPE CmpKeyObjectType;
extern ERESOURCE CmpRegistryLock;
extern PCM_KEY_HASH_TABLE_ENTRY CmpCacheTable;
extern PCM_NAME_HASH_TABLE_ENTRY CmpNameCacheTable;
extern KGUARDED_MUTEX CmpDelayedCloseTableLock;
extern CMHIVE CmControlHive;
extern WCHAR CmDefaultLanguageId[];
extern ULONG CmDefaultLanguageIdLength;
extern ULONG CmDefaultLanguageIdType;
extern WCHAR CmInstallUILanguageId[];
extern ULONG CmInstallUILanguageIdLength;
extern ULONG CmInstallUILanguageIdType;
extern ULONG CmNtGlobalFlag;
extern LANGID PsInstallUILanguageId;
extern LANGID PsDefaultUILanguageId;
extern CM_SYSTEM_CONTROL_VECTOR CmControlVector[];
extern ULONG CmpConfigurationAreaSize;
extern PCM_FULL_RESOURCE_DESCRIPTOR CmpConfigurationData;
extern UNICODE_STRING CmTypeName[];
extern UNICODE_STRING CmClassName[];
extern CMP_MF_TYPE CmpMultifunctionTypes[];
extern USHORT CmpUnknownBusCount;
extern ULONG CmpTypeCount[MaximumType + 1];
extern HIVE_LIST_ENTRY CmpMachineHiveList[];
extern UNICODE_STRING CmSymbolicLinkValueName;
extern UNICODE_STRING CmpSystemStartOptions;
extern UNICODE_STRING CmpLoadOptions;
extern ULONG CmpBootType;
extern ULONG CmSelfHeal;
extern BOOLEAN CmpSelfHeal;
extern HANDLE CmpRegistryRootHandle;
extern BOOLEAN ExpInTextModeSetup;
extern BOOLEAN InitIsWinPEMode;
extern ULONG CmpHashTableSize;
extern ULONG CmpDelayedCloseSize;
extern BOOLEAN CmpNoWrite;
extern BOOLEAN CmpForceForceFlush;
extern BOOLEAN CmpWasSetupBoot;
extern BOOLEAN CmpProfileLoaded;
extern PCMHIVE CmiVolatileHive;
extern LIST_ENTRY CmiKeyObjectListHead;
extern BOOLEAN CmpHoldLazyFlush;
extern ULONG CmpLazyFlushIntervalInSeconds;
extern ULONG CmpLazyFlushHiveCount;
extern BOOLEAN HvShutdownComplete;

//
// Inlined functions
//
#include "cm_x.h"
