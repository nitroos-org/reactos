/*
 * services.h
 */

#ifndef _SERVICES_H
#define _SERVICES_H

#include <stdio.h>
#include <stdlib.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <winreg.h>
#include <winuser.h>
#include <netevent.h>

#define NTOS_MODE_USER
#include <ndk/setypes.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>

#include <services/services.h>
#include <svcctl_s.h>

#include "resource.h"

#ifndef SERVICE_CONTROL_PRESHUTDOWN
#define SERVICE_CONTROL_PRESHUTDOWN 0x0000000F
#endif

typedef struct _SERVICE_GROUP
{
    LIST_ENTRY GroupListEntry;
    LPWSTR lpGroupName;

    DWORD dwRefCount;
    BOOLEAN ServicesRunning;
    ULONG TagCount;
    PULONG TagArray;

    WCHAR szGroupName[1];
} SERVICE_GROUP, *PSERVICE_GROUP;


typedef struct _SERVICE_PROCESS_WATCH SERVICE_PROCESS_WATCH, *PSERVICE_PROCESS_WATCH;

typedef struct _SERVICE_IMAGE
{
    LIST_ENTRY ImageListEntry;
    LPWSTR pszImagePath;
    LPWSTR pszAccountName;
    DWORD dwImageRunCount;
    DWORD dwImageStopCount; /* Services of the image that reported STOPPED and wait for their stop thread (still counted in dwImageRunCount) */
    BOOL bDispatcherStopSent; /* A stop thread took the end of the dispatcher of this image: a new start makes a new image */
    BOOL bSharedProcess;

    HANDLE hControlPipe;
    HANDLE hProcess;
    DWORD dwProcessId;
    HANDLE hToken;
    HANDLE hProcessToken;   /* The primary token of the process when it is not hToken: the write restricted token of a service with
                               ServiceSidType RESTRICTED, or the token of a LocalSystem service with a service SID (hToken is NULL) */
    HANDLE hProfile;
    BOOL bServiceSid;       /* hToken has the service SID: the process gets the descriptor of ScmCreateServiceProcessSd */
    PSERVICE_PROCESS_WATCH pWatch;
    BOOL bProcessEnded; /* Its process is gone: a new start makes a new image */
    LONG lControlSenders;   /* Threads that took hControlPipe to send a control with the database lock released
                               (ScmAcquireImageForControl); changed under the database lock */
    BOOL bRemovePending;    /* ScmRemoveServiceImage ran while senders were in flight: the last one frees the record and the pipe */
    CRITICAL_SECTION ControlLock;   /* One operation at a time on hControlPipe, the connect and the read of the process id
                                       included; taken with no other lock held except the start critical section. The start
                                       that makes the process holds it from there until its start command is answered. */
} SERVICE_IMAGE, *PSERVICE_IMAGE;


typedef struct _SERVICE
{
    LIST_ENTRY ServiceListEntry;
    LPWSTR lpServiceName;
    LPWSTR lpDisplayName;
    PSERVICE_GROUP lpGroup;
    PSERVICE_IMAGE lpImage;
    BOOL bDeleted;
    BOOL bStarting;         /* The image is new with this start (its process was made for it, or is lsass, which connects by
                               itself), the start command is on its way and the service has not reported a state yet
                               (changed under the database lock) */
    LONG lStartSent;        /* The start command of the present run was sent, or is just being sent: the service can report
                               its state. Cleared under the database lock when a start begins, set without it. */
    DWORD dwResumeCount;
    LONG RefCount;

    SERVICE_STATUS Status;
    DWORD dwStartType;
    DWORD dwErrorControl;
    DWORD dwTag;

    DWORD dwServiceBits;
    DWORD dwServiceTag;

    /* The service status handle given to the service process: a 32-bit cookie, never 0.
     * Not a pointer, so it survives truncation in a WoW64 (32-bit) service process */
    DWORD dwStatusHandle;

    ULONG Flags;

    /* The failures that count towards the next failure action */
    DWORD dwFailureCount;
    BOOL bFailureOnNonCrash; /* FailureActionsOnNonCrashFailures, cached: set when loaded or changed */
    ULONGLONG ullLastFailureTime; /* 100 ns units since 1601 */

    PSECURITY_DESCRIPTOR pSecurityDescriptor;

    BOOLEAN ServiceVisited;

    WCHAR szServiceName[1];
} SERVICE, *PSERVICE;


#define LOCK_TAG 0x4C697041 /* 'ApiL' */

typedef struct _START_LOCK
{
    DWORD Tag;             /* Must be LOCK_TAG */
    DWORD TimeWhenLocked;  /* Number of seconds since 1970 */
    PSID LockOwnerSid;     /* It is NULL if the SCM acquired the lock */
    LPWSTR LockOwnerName;  /* The name of the owner, NULL if the SCM acquired the lock or it is unknown */
} START_LOCK, *PSTART_LOCK;


/* VARIABLES ***************************************************************/

extern LIST_ENTRY ServiceListHead;
extern LIST_ENTRY GroupListHead;
extern LIST_ENTRY ImageListHead;
extern BOOL ScmInitialize;
extern BOOL ScmShutdown;
extern BOOL ScmLiveSetup;
extern BOOL ScmSetupInProgress;


/* FUNCTIONS ***************************************************************/

/* config.c */

DWORD ScmOpenServiceKey(LPWSTR lpServiceName,
                        REGSAM samDesired,
                        PHKEY phKey);

DWORD ScmCreateServiceKey(LPCWSTR lpServiceName,
                          REGSAM samDesired,
                          PHKEY phKey,
                          PBOOL pbCreated);

DWORD ScmDeleteServiceKey(LPCWSTR lpServiceName);

BOOL ScmGetAnsiDependencyLength(LPCSTR lpDependencies,
                                DWORD cbSize,
                                PDWORD pcchLength);

DWORD ScmWriteDependencies(HKEY hServiceKey,
                           LPCWSTR lpDependencies,
                           DWORD dwDependenciesLength);

DWORD ScmCheckDependencyCycle(LPCWSTR lpServiceName,
                              LPCWSTR lpLoadOrderGroup,
                              LPCWSTR lpDependencies,
                              DWORD dwDependenciesLength);

DWORD ScmMarkServiceForDelete(PSERVICE pService);
BOOL ScmIsDeleteFlagSet(HKEY hServiceKey);

DWORD ScmReadString(HKEY hServiceKey,
                    LPCWSTR lpValueName,
                    LPWSTR *lpValue);

DWORD
ScmReadDependencies(HKEY hServiceKey,
                    LPWSTR *lpDependencies,
                    DWORD *lpdwDependenciesLength);

DWORD
ScmSetServicePassword(
    _In_ PCWSTR pszServiceName,
    _In_opt_ PCWSTR pszPassword);

DWORD
ScmWriteSecurityDescriptor(
    _In_ HKEY hServiceKey,
    _In_ PSECURITY_DESCRIPTOR pSecurityDescriptor);

DWORD
ScmReadSecurityDescriptor(
    _In_ HKEY hServiceKey,
    _Out_ PSECURITY_DESCRIPTOR *ppSecurityDescriptor);

DWORD
ScmDeleteRegKey(
    _In_ HKEY hKey,
    _In_ PCWSTR pszSubKey);

DWORD
ScmDecryptPassword(
    _In_ PVOID ContextHandle,
    _In_ PBYTE pPassword,
    _In_ DWORD dwPasswordSize,
    _Out_ PWSTR *pDecryptedPassword);


/* controlset.c */

DWORD
ScmCreateLastKnownGoodControlSet(VOID);

DWORD
ScmAcceptBoot(VOID);

DWORD
ScmRunLastKnownGood(VOID);


/* database.c */

DWORD ScmCreateServiceDatabase(VOID);
VOID ScmShutdownServiceDatabase(VOID);
VOID ScmGetBootAndSystemDriverState(VOID);
VOID ScmAutoStartServices(VOID);
VOID ScmPreshutdownServices(VOID);
VOID ScmAutoShutdownServices(VOID);
DWORD ScmStartService(PSERVICE Service,
                      DWORD argc,
                      const PCWSTR* argv);

/* From its start command on, a service with a process of its own is shown as SERVICE_START_PENDING */
#define SCM_START_WAIT_HINT 2000 /* ms */

BOOL ScmIsServiceShownStarting(_In_ PSERVICE pService);
VOID ScmSetStartPendingStatus(_Inout_ LPSERVICE_STATUS pStatus);
VOID ScmGetShownStatus(_In_ PSERVICE pService, _Out_ LPSERVICE_STATUS pStatus);

/* The services that depend on a service, directly or through others. The ones that depend on an entry come before it. The
   services have no reference of their own: the list is valid while the database lock is held. */
typedef struct _SCM_DEPENDENTS
{
    BOOL bCollect;          /* FALSE: only count them, Services stays NULL */
    PSERVICE *Services;     /* Count entries, from the process heap */
    DWORD dwAllocated;
    DWORD dwCount;
    DWORD dwBytesNeeded;    /* For their ENUM_SERVICE_STATUSW structures and strings */
} SCM_DEPENDENTS, *PSCM_DEPENDENTS;

DWORD Int_EnumDependentServices(_In_ HKEY hServicesKey,
                                _In_ PSERVICE lpService,
                                _In_ DWORD dwServiceState,
                                _In_ BOOL bStartingIsActive,
                                _Inout_ PSCM_DEPENDENTS pDependents);

VOID ScmLogServiceEvent(_In_ PSERVICE lpService, _In_ DWORD dwEventId, _In_ WORD wType, _In_ WORD wStrings,
                        _Inout_updates_(wStrings) LPCWSTR *lpStrings);

DWORD ScmReferenceService(PSERVICE lpService);
DWORD ScmDereferenceService(PSERVICE lpService);

VOID ScmWatchServiceProcess(PSERVICE_IMAGE pServiceImage);
VOID ScmCheckServiceProcessExited(PSERVICE Service);
VOID ScmServiceStoppedWithError(PSERVICE Service, PSERVICE_IMAGE Image, DWORD dwWin32ExitCode, DWORD dwServiceSpecificExitCode,
                                PLIST_ENTRY pLogQueue);
VOID ScmFlushFailureLog(PLIST_ENTRY pQueue);

VOID ScmRemoveServiceImage(PSERVICE_IMAGE pServiceImage);

/* One class of token information in a block of the process heap, NULL if it cannot be read */
PVOID ScmQueryTokenAlloc(_In_ HANDLE hToken, _In_ TOKEN_INFORMATION_CLASS InformationClass);
DWORD ScmGetTokenLogonSid(_In_ HANDLE hToken, _Out_writes_bytes_(SECURITY_MAX_SID_SIZE) PSID pLogonSid, _Out_ PBOOL pbInGroups);

/* A control is sent through the control pipe of the service's image with the database lock released. The
   image is taken first (lock held, shared or exclusive) and given back after the send; a removal in between
   (the service process ended) is held back until the last sender is done. */
PSERVICE_IMAGE ScmAcquireImageForControl(_In_ PSERVICE lpService, _Out_ HANDLE *phControlPipe);
VOID ScmReleaseImageAfterControl(_In_ PSERVICE_IMAGE pServiceImage); /* takes the lock itself */
VOID ScmReleaseImageAfterControlLocked(_In_ PSERVICE_IMAGE pServiceImage); /* lock held exclusively */
PSERVICE ScmGetServiceEntryByName(LPCWSTR lpServiceName);
PSERVICE ScmGetServiceEntryByDisplayName(LPCWSTR lpDisplayName);
PSERVICE ScmGetServiceEntryByResumeCount(DWORD dwResumeCount);
DWORD ScmCreateNewServiceRecord(LPCWSTR lpServiceName,
                                PSERVICE *lpServiceRecord,
                                DWORD dwServiceType,
                                DWORD dwStartType);
VOID ScmFreeServiceRecord(PSERVICE lpService);
VOID ScmDeleteServiceRecord(PSERVICE lpService);
DWORD ScmMarkServiceForDelete(PSERVICE pService);

DWORD
ScmSendControlPacket(
    _In_ PSERVICE_IMAGE pImage,
    _In_ PCWSTR pServiceName,
    _In_ DWORD dwControl,
    _In_ DWORD dwControlpacketSize,
    _In_ PVOID pControlPacket);

DWORD
ScmControlServiceEx(
    _In_ PSERVICE_IMAGE pImage,
    _In_ PCWSTR pServiceName,
    _In_ DWORD dwControl,
    _In_ DWORD dwStatusHandle,
    _In_opt_ DWORD dwServiceTag,
    _In_opt_ DWORD argc,
    _In_reads_opt_(argc) const PCWSTR* argv);

DWORD
ScmControlService(
    _In_ PSERVICE_IMAGE pImage,
    _In_ PCWSTR pServiceName,
    _In_ DWORD dwControl,
    _In_ DWORD dwStatusHandle);

PSERVICE ScmGetServiceByStatusHandle(_In_ ULONG64 hServiceStatus);

/* notify.c: the log NotifyServiceStatusChange reads */
VOID ScmNotifyInit(VOID);
VOID ScmNotifyStateChange(PSERVICE pService, DWORD dwPreviousState);
VOID ScmNotifyEvent(PSERVICE pService, DWORD dwKind);
BOOL ScmNotifyMaskValid(DWORD dwMask, BOOL bScm);
DWORD ScmNotifyCreateContext(PSERVICE pService, DWORD dwMask, PVOID *ppOwner, SC_NOTIFY_RPC_HANDLE *phNotify);
VOID ScmNotifyFreeOwned(PVOID *ppOwner);
#define NOTIFY_FREE_OTHER   0
#define NOTIFY_FREE_LIVE    1
#define NOTIFY_FREE_GONE    2
DWORD ScmNotifyFreeContext(SC_NOTIFY_RPC_HANDLE hNotify, BOOL bCheckCaller);
DWORD ScmNotifyGetResults(SC_NOTIFY_RPC_HANDLE hNotify, PSC_RPC_NOTIFY_PARAMS_LIST *ppList);

BOOL ScmLockDatabaseExclusive(VOID);
BOOL ScmLockDatabaseShared(VOID);
VOID ScmUnlockDatabase(VOID);

VOID ScmInitNamedPipeCriticalSection(VOID);
VOID ScmDeleteNamedPipeCriticalSection(VOID);

DWORD ScmGetServiceNameFromTag(PTAG_INFO_NAME_FROM_TAG_IN_PARAMS InParams,
                               PTAG_INFO_NAME_FROM_TAG_OUT_PARAMS *OutParams);

DWORD ScmGenerateServiceTag(PSERVICE lpServiceRecord);

/* driver.c */

DWORD ScmStartDriver(PSERVICE lpService);
DWORD ScmControlDriver(PSERVICE lpService,
                       DWORD dwControl,
                       LPSERVICE_STATUS lpServiceStatus);
VOID ScmRefreshLoadedDriver(PSERVICE lpService);
VOID ScmRefreshLoadedDrivers(DWORD dwServiceType);


/* groupdb.c */

PSERVICE_GROUP
ScmGetServiceGroupByName(
    _In_ LPCWSTR lpGroupName);

DWORD ScmCreateGroupList(VOID);
DWORD ScmSetServiceGroup(PSERVICE lpService,
                         LPCWSTR lpGroupName);


/* lock.c */

DWORD ScmAcquireServiceStartLock(IN BOOL IsServiceController,
                                 OUT LPSC_RPC_LOCK lpLock);
DWORD ScmReleaseServiceStartLock(IN OUT LPSC_RPC_LOCK lpLock);
DWORD ScmQueryServiceLockStatusW(OUT LPQUERY_SERVICE_LOCK_STATUSW lpLockStatus,
                                 IN DWORD cbBufSize,
                                 OUT LPDWORD pcbBytesNeeded);
DWORD ScmQueryServiceLockStatusA(OUT LPQUERY_SERVICE_LOCK_STATUSA lpLockStatus,
                                 IN DWORD cbBufSize,
                                 OUT LPDWORD pcbBytesNeeded);


/* rpcserver.c */

VOID ScmStartRpcServer(VOID);

DWORD
ScmReadFailureActions(HKEY hServiceKey,
                      PDWORD pdwResetPeriod,
                      PDWORD pcActions,
                      LPSC_ACTION *ppActions);


/* security.c */

DWORD ScmInitializeSecurity(VOID);
VOID ScmShutdownSecurity(VOID);
DWORD ScmCreateControlPipeSD(_In_opt_ HANDLE hToken, _Out_ PSECURITY_DESCRIPTOR *ppSecurityDescriptor);

/* The descriptor of the service control manager: read and replaced with the lock */
extern PSECURITY_DESCRIPTOR pScmManagerSD;

VOID ScmLockManagerSD(VOID);
VOID ScmUnlockManagerSD(VOID);

/* Stores pSecurityDescriptor as the descriptor of the service control manager (the registry), not in memory */
DWORD
ScmStoreManagerSD(
    _In_ PSECURITY_DESCRIPTOR pSecurityDescriptor);

/* Replaces the descriptor in memory (the caller holds the lock); the old one is freed */
VOID
ScmReplaceManagerSD(
    _In_ PSECURITY_DESCRIPTOR pSecurityDescriptor);

DWORD
ScmCreateDefaultServiceSD(
    PSECURITY_DESCRIPTOR *ppSecurityDescriptor);

PSECURITY_DESCRIPTOR
ScmGetDefaultServiceSD(VOID);

DWORD
ScmCreateServiceSDByName(
    _In_ PCWSTR pszServiceName,
    _Out_ PSECURITY_DESCRIPTOR *ppSecurityDescriptor);

BOOL
ScmIsValidStoredSD(
    _In_ PSECURITY_DESCRIPTOR pSecurityDescriptor,
    _In_ DWORD dwLength);


/* services.c */

VOID PrintString(LPCSTR fmt, ...);
DWORD SetSecurityServicesEvent(VOID);
VOID ScmLogEvent(DWORD dwEventId,
                 WORD wType,
                 WORD wStrings,
                 LPCWSTR *lpStrings);
VOID ScmWaitForLsa(VOID);

#endif /* _SERVICES_H */
