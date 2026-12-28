/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/include/internal/ps.h
 * PURPOSE:         Internal header for the Process Manager
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

//
// Define this if you want debugging support
//
#define _PS_DEBUG_                                      0x00

//
// These define the Debug Masks Supported
//
#define PS_THREAD_DEBUG                                 0x01
#define PS_PROCESS_DEBUG                                0x02
#define PS_SECURITY_DEBUG                               0x04
#define PS_JOB_DEBUG                                    0x08
#define PS_NOTIFICATIONS_DEBUG                          0x10
#define PS_WIN32K_DEBUG                                 0x20
#define PS_STATE_DEBUG                                  0x40
#define PS_QUOTA_DEBUG                                  0x80
#define PS_KILL_DEBUG                                   0x100
#define PS_REF_DEBUG                                    0x200

//
// Debug/Tracing support
//
#if _PS_DEBUG_
#ifdef NEW_DEBUG_SYSTEM_IMPLEMENTED // enable when Debug Filters are implemented
#define PSTRACE(x, ...)                                     \
    {                                                       \
        DbgPrintEx("%s [%.16s] - ",                         \
                   __FUNCTION__,                            \
                   PsGetCurrentProcess()->ImageFileName);   \
        DbgPrintEx(__VA_ARGS__);                            \
    }
#else
#define PSTRACE(x, ...)                                     \
    if (x & PspTraceLevel)                                  \
    {                                                       \
        DbgPrint("%s [%.16s] - ",                           \
                 __FUNCTION__,                              \
                 PsGetCurrentProcess()->ImageFileName);     \
        DbgPrint(__VA_ARGS__);                              \
    }
#endif
#define PSREFTRACE(x)                                       \
    PSTRACE(PS_REF_DEBUG,                                   \
            "Pointer Count [%p] @%d: %lx\n",                \
            x,                                              \
            __LINE__,                                       \
            OBJECT_TO_OBJECT_HEADER(x)->PointerCount)
#else
#define PSTRACE(x, fmt, ...) DPRINT(fmt, ##__VA_ARGS__)
#define PSREFTRACE(x)
#endif

//
// Maximum Count of Notification Routines
//
#define PSP_MAX_CREATE_THREAD_NOTIFY            8
#define PSP_MAX_LOAD_IMAGE_NOTIFY               8
#define PSP_MAX_CREATE_PROCESS_NOTIFY           8

//
// Job Scheduling Classes
//
// The default is 5 per Yosifovich, P., "Windows 10 System Programming, Part 1"
#define PSP_JOB_SCHEDULING_CLASS_DEFAULT        5
#define PSP_JOB_SCHEDULING_CLASSES              10

//
// Valid Job Object Limits
//
#define PSP_JOB_BASIC_LIMIT_VALID_FLAGS     \
    (JOB_OBJECT_LIMIT_WORKINGSET |          \
     JOB_OBJECT_LIMIT_PROCESS_TIME |        \
     JOB_OBJECT_LIMIT_JOB_TIME |            \
     JOB_OBJECT_LIMIT_ACTIVE_PROCESS |      \
     JOB_OBJECT_LIMIT_AFFINITY |            \
     JOB_OBJECT_LIMIT_PRIORITY_CLASS |      \
     JOB_OBJECT_LIMIT_PRESERVE_JOB_TIME |   \
     JOB_OBJECT_LIMIT_SCHEDULING_CLASS)
#define PSP_JOB_EXTENDED_LIMIT_VALID_FLAGS          \
    (PSP_JOB_BASIC_LIMIT_VALID_FLAGS |              \
     JOB_OBJECT_LIMIT_PROCESS_MEMORY |              \
     JOB_OBJECT_LIMIT_JOB_MEMORY |                  \
     JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION |  \
     JOB_OBJECT_LIMIT_BREAKAWAY_OK |                \
     JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK |         \
     JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)

//
// Process Quota Threshold Values
//
#define PSP_NON_PAGED_POOL_QUOTA_THRESHOLD              0x10000
#define PSP_PAGED_POOL_QUOTA_THRESHOLD                  0x80000

//
// Flags for JobStatus in EPROCESS
//
// These are based on the layout of bit fields in the Flags2 set
// introduced in version 6.0
//
// More information:
// https://www.geoffchappell.com/studies/windows/km/ntoskrnl/inc/ntos/ps/eprocess/flags2.htm
//
#define PSP_JOB_NOT_REALLY_ACTIVE   0x00000001
#define PSP_JOB_ACCOUNTING_FOLDED   0x00000002

//
// Job Flags
//
// More information:
// https://www.geoffchappell.com/studies/windows/km/ntoskrnl/inc/ntos/ps/ejob/jobflags.htm
//
#define PSP_JOB_CLOSE_DONE      0x00000001
#define PSP_JOB_TERMINATING     0x00000080
/* ReactOS: win32k keeps state for this job (it had UI limits), to be released when the job goes */
#define PSP_JOB_WIN32_STATE     0x00010000

//
// Maximum depth of a job hierarchy (nested jobs), the root job included. Measured on Windows 10 22H2: a process
// outside any job can be put into 101 jobs one inside the other; the 102nd is refused with ERROR_NOT_SUPPORTED.
// Every walk over a chain is iterative, and the only array it sizes is the Chain[] of PspAssignNewProcessToJob.
//
#define PSP_JOB_MAX_NESTING     101

//
// ETHREAD CrossThreadFlags bit 30 (spare in the NDK layouts): the thread was ended by the
// first step of its process's exit (NtTerminateProcess without a handle, before the DLLs
// are told). Its exit leaves its user-mode stacks for the address space teardown.
//
#define CT_ENDED_BY_PROCESS_EXIT_BIT    0x40000000

//
// EPROCESS Flags bit 30 (spare in the NDK layout): the process has started, that is one of
// its threads has run past its start-up suspension or a second thread was created in it.
// A started process keeps its primary token (NtSetInformationProcess(ProcessAccessToken)
// fails with STATUS_NOT_SUPPORTED, as measured on Windows Server 2022).
//
#define PSF_STARTED_BIT         0x40000000

//
// Context flags that report the kind of kernel entry a thread is in (Windows 7+).
// A get with CONTEXT_EXCEPTION_REQUEST returns CONTEXT_EXCEPTION_REPORTING plus
// CONTEXT_SERVICE_ACTIVE (system call) or CONTEXT_EXCEPTION_ACTIVE (exception
// dispatch / not yet started). They are never part of a register group, so they
// are removed before the context is converted and ignored by a set.
//
#define PS_CONTEXT_EXCEPTION_ACTIVE     0x08000000
#define PS_CONTEXT_SERVICE_ACTIVE       0x10000000
#define PS_CONTEXT_EXCEPTION_REQUEST    0x40000000
#define PS_CONTEXT_EXCEPTION_REPORTING  0x80000000
#define PS_CONTEXT_EXCEPTION_FLAGS \
    (PS_CONTEXT_EXCEPTION_ACTIVE | PS_CONTEXT_SERVICE_ACTIVE | \
     PS_CONTEXT_EXCEPTION_REQUEST | PS_CONTEXT_EXCEPTION_REPORTING)

//
// ContextFlags of a get: the caller's flags without the exception bits, and when it asked
// for them the report (Active is 0, PS_CONTEXT_SERVICE_ACTIVE or PS_CONTEXT_EXCEPTION_ACTIVE).
//
#define PS_CONTEXT_FLAGS_REPORT(Flags, Active) \
    (((Flags) & ~PS_CONTEXT_EXCEPTION_FLAGS) | \
     (((Flags) & PS_CONTEXT_EXCEPTION_REQUEST) ? \
      (PS_CONTEXT_EXCEPTION_REQUEST | PS_CONTEXT_EXCEPTION_REPORTING | (Active)) : 0))

//
// Thread "Set/Get Context" Context Structure
//
typedef struct _GET_SET_CTX_CONTEXT
{
    KAPC Apc;
    KEVENT Event;
    KPROCESSOR_MODE Mode;
    CONTEXT Context;
#ifdef _M_AMD64
    PKI_XSTATE_CONTEXT XState;      /* CONTEXT_XSTATE requested, or NULL */
#endif
} GET_SET_CTX_CONTEXT, *PGET_SET_CTX_CONTEXT;

//
// Initialization Functions
//
CODE_SEG("INIT")
BOOLEAN
NTAPI
PsInitSystem(
    IN PLOADER_PARAMETER_BLOCK LoaderBlock
);

VOID
NTAPI
PsShutdownSystem(
    VOID
);

//
// Utility Routines
//
PETHREAD
NTAPI
PsGetNextProcessThread(
    IN PEPROCESS Process,
    IN PETHREAD Thread OPTIONAL
);

PEPROCESS
NTAPI
PsGetNextProcess(
    IN PEPROCESS OldProcess OPTIONAL
);

NTSTATUS
NTAPI
PspMapSystemDll(
    IN PEPROCESS Process,
    OUT PVOID *DllBase,
    IN BOOLEAN UseLargePages
);

CODE_SEG("INIT")
NTSTATUS
NTAPI
PsLocateSystemDll(
    VOID
);

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
NTSTATUS
NTAPI
PspMapSystemDll32(
    IN PEPROCESS Process
);

PVOID
NTAPI
PspGetSystemDll32(
    OUT PCUNICODE_STRING *FileName
);

PVOID
NTAPI
PspGetWow64ProcessStart(
    IN PEPROCESS Process
);
#endif

VOID
NTAPI
PspApplyProcessPriorityMode(
    IN PEPROCESS Process,
    IN PSPROCESSPRIORITYMODE Mode
);

BOOLEAN
NTAPI
PspIsForegroundWindowProcess(
    IN PEPROCESS Process
);

VOID
NTAPI
PsChangeQuantumTable(
    IN BOOLEAN Immediate,
    IN ULONG PrioritySeparation
);

NTSTATUS
NTAPI
PsReferenceProcessFilePointer(
    _In_ PEPROCESS Process,
    _Outptr_ PFILE_OBJECT *FileObject
);

//
// Process Routines
//
NTSTATUS
NTAPI
PspCreateProcess(
    OUT PHANDLE ProcessHandle,
    IN ACCESS_MASK DesiredAccess,
    IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
    IN HANDLE ParentProcess OPTIONAL,
    IN ULONG Flags,
    IN HANDLE SectionHandle OPTIONAL,
    IN HANDLE DebugPort OPTIONAL,
    IN HANDLE ExceptionPort OPTIONAL,
    IN BOOLEAN InJob,
    IN PHANDLE HandleList OPTIONAL,
    IN SIZE_T HandleCount,
    IN PEPROCESS SessionMember OPTIONAL
);

//
// Security Routines
//
PACCESS_TOKEN
NTAPI
PsReferenceEffectiveToken(
    IN PETHREAD Thread,
    OUT IN PTOKEN_TYPE TokenType,
    OUT PBOOLEAN EffectiveOnly,
    OUT PSECURITY_IMPERSONATION_LEVEL ImpersonationLevel
);

NTSTATUS
NTAPI
PsOpenTokenOfProcess(
    IN HANDLE ProcessHandle,
    OUT PACCESS_TOKEN* Token
);

NTSTATUS
NTAPI
PspSetPrimaryToken(
    IN PEPROCESS Process,
    IN HANDLE TokenHandle OPTIONAL,
    IN PACCESS_TOKEN Token OPTIONAL,
    IN BOOLEAN MakeCopy
);

NTSTATUS
NTAPI
PspInitializeProcessSecurity(
    IN PEPROCESS Process,
    IN PEPROCESS Parent OPTIONAL
);

VOID
NTAPI
PspDeleteProcessSecurity(
    IN PEPROCESS Process
);

VOID
NTAPI
PspDeleteThreadSecurity(
    IN PETHREAD Thread
);

//
// Reaping and Deletion
//
VOID
NTAPI
PsExitSpecialApc(
    PKAPC Apc,
    PKNORMAL_ROUTINE *NormalRoutine,
    PVOID *NormalContext,
    PVOID *SystemArgument1,
    PVOID *SystemArgument2
);

VOID
NTAPI
PspReapRoutine(
    IN PVOID Context
);

VOID
NTAPI
PspExitThread(
    IN NTSTATUS ExitStatus
);

NTSTATUS
NTAPI
PspTerminateThreadByPointer(
    IN PETHREAD Thread,
    IN NTSTATUS ExitStatus,
    IN BOOLEAN bSelf
);

NTSTATUS
NTAPI
PspTerminateCurrentProcessDeferred(
    IN NTSTATUS ExitStatus
);

VOID
NTAPI
PspExitProcess(
    IN BOOLEAN LastThread,
    IN PEPROCESS Process
);

NTSTATUS
NTAPI
PsTerminateProcess(
    IN PEPROCESS Process,
    IN NTSTATUS ExitStatus
);

VOID
NTAPI
PspDeleteProcess(
    IN PVOID ObjectBody
);

/* protected system processes: what a caller outside the protection may ask for (see PspProtectedOpenDenied) */
#define PS_PROTECTION(Type, Signer)   ((UCHAR)((Type) | ((Signer) << 4)))
#define PS_PROTECTION_TYPE(Prot)      ((Prot) & 7)
#define PS_PROTECTION_SIGNER(Prot)    ((Prot) >> 4)
#define PS_PROTECTED_TYPE_LIGHT       1
#define PS_PROTECTED_TYPE_PROTECTED   2
#define PS_PROTECTED_SIGNER_WINTCB    6
#define PS_PROTECTED_SIGNER_SYSTEM    7
#ifndef PROCESS_SET_LIMITED_INFORMATION
#define PROCESS_SET_LIMITED_INFORMATION 0x2000
#endif
#ifndef THREAD_RESUME
#define THREAD_RESUME 0x1000
#endif
#define PS_PROTECTED_PROCESS_ALLOWED_ACCESS \
    (SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_LIMITED_INFORMATION | PROCESS_SUSPEND_RESUME)
#define PS_PROTECTED_THREAD_ALLOWED_ACCESS \
    (SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION | THREAD_SUSPEND_RESUME)

BOOLEAN
NTAPI
PspProtectedOpenDenied(
    _In_ PEPROCESS Target,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ ACCESS_MASK AllowedAccess);

VOID
NTAPI
PspInheritProcessProtection(
    _In_ PEPROCESS Process,
    _In_opt_ PEPROCESS Parent);

NTSTATUS
NTAPI
PspProcessOpen(
    _In_ OB_OPEN_REASON Reason,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_opt_ PEPROCESS Process,
    _In_ PVOID ObjectBody,
    _Inout_ PACCESS_MASK GrantedAccess,
    _In_ ULONG HandleCount);

NTSTATUS
NTAPI
PspThreadOpen(
    _In_ OB_OPEN_REASON Reason,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_opt_ PEPROCESS Process,
    _In_ PVOID ObjectBody,
    _Inout_ PACCESS_MASK GrantedAccess,
    _In_ ULONG HandleCount);

VOID
NTAPI
PspDeleteThread(
    IN PVOID ObjectBody
);

//
// Thread/Process Startup
//
VOID
NTAPI
PspSystemThreadStartup(
    PKSTART_ROUTINE StartRoutine,
    PVOID StartContext
);

VOID
NTAPI
PsIdleThreadMain(
    IN PVOID Context
);

//
// Quota Support
//
VOID
NTAPI
PspInheritQuota(
    _In_ PEPROCESS Process,
    _In_ PEPROCESS ParentProcess
);

VOID
NTAPI
PspDereferenceQuotaBlock(
    _In_opt_ PEPROCESS Process,
    _In_ PEPROCESS_QUOTA_BLOCK QuotaBlock
);

NTSTATUS
NTAPI
PsReturnProcessPageFileQuota(
    _In_ PEPROCESS Process,
    _In_ SIZE_T Amount
);

NTSTATUS
NTAPI
PsChargeProcessPageFileQuota(
    _In_ PEPROCESS Process,
    _In_ SIZE_T Amount
);

VOID
NTAPI
PsReturnSharedPoolQuota(
    _In_ PEPROCESS_QUOTA_BLOCK QuotaBlock,
    _In_ SIZE_T AmountToReturnPaged,
    _In_ SIZE_T AmountToReturnNonPaged
);

PEPROCESS_QUOTA_BLOCK
NTAPI
PsChargeSharedPoolQuota(
    _In_ PEPROCESS Process,
    _In_ SIZE_T AmountToChargePaged,
    _In_ SIZE_T AmountToChargeNonPaged
);

NTSTATUS
NTAPI
PspSetQuotaLimits(
    _In_ PEPROCESS Process,
    _In_ ULONG Unused,
    _In_ PVOID QuotaLimits,
    _In_ ULONG QuotaLimitsLength,
    _In_ KPROCESSOR_MODE PreviousMode);

#if defined(_X86_)
//
// VDM and LDT Support
//
VOID
NTAPI
PspDeleteLdt(
    IN PEPROCESS Process
);

VOID
NTAPI
PspDeleteVdmObjects(
    IN PEPROCESS Process
);

NTSTATUS
NTAPI
PspQueryDescriptorThread(
    IN PETHREAD Thread,
    IN PVOID ThreadInformation,
    IN ULONG ThreadInformationLength,
    OUT PULONG ReturnLength OPTIONAL
);
#endif

//
// Job Routines
//
typedef NTSTATUS
(NTAPI *PJOB_ENUMERATOR_CALLBACK)(
    _In_ PEPROCESS Process,
    _In_opt_ PVOID Context
);

NTSTATUS
NTAPI
PsJobCheckAffinityMask(
    _In_ PEPROCESS Process
);

VOID
NTAPI
PsJobHoldAffinityMask(
    _In_ PEPROCESS Process
);

NTSTATUS
NTAPI
PspEnumerateProcessesInJob(
    _In_ PEJOB Job,
    _In_ PJOB_ENUMERATOR_CALLBACK Callback,
    _In_opt_ PVOID Context
);

NTSTATUS
NTAPI
PspAssignProcessToJob(
    _In_ PEPROCESS Process,
    _In_ PEJOB Job
);

NTSTATUS
NTAPI
PspSelectJobForNewProcess(
    _In_ PEJOB ParentJob,
    _In_ BOOLEAN Breakaway,
    _Out_ PEJOB *TargetJob
);

VOID
NTAPI
PspExitProcessFromJob(
    _In_ PEPROCESS Process
);

VOID
NTAPI
PspRemoveProcessFromJob(
    _In_ PEPROCESS Process
);

CODE_SEG("INIT")
VOID
NTAPI
PspInitializeJobStructures(
    VOID
);

VOID
NTAPI
PspCloseJob(
    _In_ PEPROCESS Process,
    _In_ PVOID ObjectBody,
    _In_ ACCESS_MASK GrantedAccess,
    _In_ ULONG_PTR ProcessHandleCount,
    _In_ ULONG_PTR SystemHandleCount
);

VOID
NTAPI
PspDeleteJob(
    _In_ PVOID ObjectBody
);

NTSTATUS
NTAPI
PspSendJobMessageLocked(
    _In_ PEJOB Job,
    _In_ ULONG Message,
    _In_opt_ PVOID CompletionValue,
    _In_ BOOLEAN Quota
);

/*
 * A commit of Process was refused by the memory limit of Job: tell the completion port of the job, once for
 * the process and kind of limit (Message is JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT or JOB_OBJECT_MSG_JOB_MEMORY_LIMIT).
 * PASSIVE_LEVEL, with no Mm lock held: it takes the job lock.
 */
VOID
NTAPI
PspReportJobMemoryLimit(
    _In_ PEJOB Job,
    _In_ ULONG Message,
    _In_ PEPROCESS Process
);

NTSTATUS
NTAPI
PspInvokeW32JobCallout(
    _In_ PEJOB Job,
    _In_ PSW32JOBCALLOUTTYPE CalloutType,
    _In_opt_ PVOID Data
);

//
// State routines
//
NTSTATUS
NTAPI
PsResumeThread(
    IN PETHREAD Thread,
    OUT PULONG PreviousCount OPTIONAL
);

NTSTATUS
NTAPI
PsSuspendThread(
    IN PETHREAD Thread,
    OUT PULONG PreviousCount OPTIONAL
);

VOID
NTAPI
PspGetOrSetContextKernelRoutine(
    IN PKAPC Apc,
    IN OUT PKNORMAL_ROUTINE* NormalRoutine,
    IN OUT PVOID* NormalContext,
    IN OUT PVOID* SystemArgument1,
    IN OUT PVOID* SystemArgument2
);

BOOLEAN
NTAPI
PspIsProcessExiting(IN PEPROCESS Process);

//
// Apphelp functions
//
CODE_SEG("INIT")
NTSTATUS
NTAPI
ApphelpCacheInitialize(VOID);

VOID
NTAPI
ApphelpCacheShutdown(VOID);

//
// Global data inside the Process Manager
//
extern ULONG PspTraceLevel;
extern LCID PsDefaultThreadLocaleId;
extern LCID PsDefaultSystemLocaleId;
extern LIST_ENTRY PspReaperListHead;
extern WORK_QUEUE_ITEM PspReaperWorkItem;
extern BOOLEAN PspReaping;
extern PEPROCESS PsIdleProcess;
extern LIST_ENTRY PsActiveProcessHead;
extern KGUARDED_MUTEX PspActiveProcessMutex;
extern LARGE_INTEGER ShortPsLockDelay;
extern EPROCESS_QUOTA_BLOCK PspDefaultQuotaBlock;
extern PHANDLE_TABLE PspCidTable;

/*
 * A process or thread is published (CID table, active process list, process
 * thread list) before its creator runs ObInsertObject on it, and
 * ObInsertObject only accepts an object that nobody has opened a handle to yet
 * (OB_FLAG_CREATE_INFO still set). Kernel code must keep finding such an
 * object (thread-create notify routines run before the insert), but the paths
 * that make a HANDLE to an object found by id or by walking the lists must
 * refuse it, or the creator's ObInsertObject fails.
 *
 * The flag is cleared only by ObInsertObject itself, after its own check, or
 * by a handle open; those paths never open a not-yet-inserted object. A reader
 * that sees the flag set may refuse an object whose insert is just completing
 * (harmless: the id was not visible a moment ago); a reader that sees it clear
 * knows the creator's check has passed, so opening a handle cannot disturb it.
 */
#define PspIsObjectInserted(Object) \
    (!(((volatile OBJECT_HEADER*)OBJECT_TO_OBJECT_HEADER(Object))->Flags & OB_FLAG_CREATE_INFO))
extern EX_CALLBACK PspThreadNotifyRoutine[PSP_MAX_CREATE_THREAD_NOTIFY];
extern EX_CALLBACK PspProcessNotifyRoutine[PSP_MAX_CREATE_PROCESS_NOTIFY];
extern EX_CALLBACK PspLoadImageNotifyRoutine[PSP_MAX_LOAD_IMAGE_NOTIFY];
extern PLEGO_NOTIFY_ROUTINE PspLegoNotifyRoutine;
extern ULONG PspThreadNotifyRoutineCount, PspProcessNotifyRoutineCount;
extern BOOLEAN PsImageNotifyEnabled;
extern PKWIN32_PROCESS_CALLOUT PspW32ProcessCallout;
extern PKWIN32_THREAD_CALLOUT PspW32ThreadCallout;
extern PKWIN32_JOB_CALLOUT PspW32JobCallout;
extern PVOID PspSystemDllEntryPoint;
extern PVOID PspSystemDllBase;
extern BOOLEAN PspUseJobSchedulingClasses;
extern CHAR PspJobSchedulingClasses[PSP_JOB_SCHEDULING_CLASSES];
extern ULONG PsRawPrioritySeparation;
extern ULONG PsPrioritySeparation;
extern POBJECT_TYPE _PsThreadType, _PsProcessType;
extern PTOKEN PspBootAccessToken;
extern GENERIC_MAPPING PspJobMapping;
extern POBJECT_TYPE PsJobType;
extern LARGE_INTEGER ShortPsLockDelay;
extern UNICODE_STRING PsNtDllPathName;
extern LIST_ENTRY PsLoadedModuleList;
extern KSPIN_LOCK PsLoadedModuleSpinLock;
extern ERESOURCE PsLoadedModuleResource;
extern ULONG_PTR PsNtosImageBase;

//
// Inlined Functions
//
#include "ps_x.h"

#if defined(_M_AMD64) && defined(BUILD_WOW64_ENABLED)
NTSTATUS NTAPI PspWow64ContextThread(HANDLE, PVOID, ULONG, BOOLEAN, KPROCESSOR_MODE);
VOID NTAPI PspWow64StageMainThread(VOID);
VOID NTAPI PspWow64ContinueEndsSaved(VOID);
BOOLEAN NTAPI PspWow64ContinueRestarted(PKTRAP_FRAME TrapFrame);
#endif
