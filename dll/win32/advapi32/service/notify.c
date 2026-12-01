/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NotifyServiceStatusChangeA/W: asynchronous service state notifications
 *
 * The notification is implemented in the client: a registration records the
 * service handle, the state mask and the calling thread; one worker thread
 * observes the registered services with QueryServiceStatusEx and queues the
 * callback as a user APC to the registering thread when the state of the
 * service is one of the requested states (also when it already is at the time
 * of the call, unless that same registration - handle, structure and mask - was
 * already queued in that state: Wine's service test and the documentation say it
 * then waits for the next change). Closing the service handle cancels its
 * registrations.
 *
 * The caller's notification structure is written by the APC, on the calling
 * thread, just before the callback runs: the worker never touches it, so a
 * thread that exits (and frees the structure on its stack) with a notification
 * pending cannot make the worker write to freed memory. As on Windows, the
 * small block of a notification that is never delivered is lost with the thread.
 *
 * With a service control manager that has RNotifyServiceStatusChange (see base/system/services/notify.c) every registration is also a
 * registration there: its log of service events is asked with RGetNotifyResults every poll, so a state that lasts less than the poll
 * interval (RUNNING of a service that ends at once) is still reported, SERVICE_NOTIFY_DELETE_PENDING is delivered when DeleteService
 * is called (a service already marked for deletion: ERROR_SERVICE_MARKED_FOR_DELETE) and a service control manager handle takes
 * SERVICE_NOTIFY_CREATED / _DELETED. Without it the state is polled with QueryServiceStatusEx as before and those three report
 * ERROR_CALL_NOT_IMPLEMENTED.
 *
 * Limits: Windows alternates when one registration is repeated again and again in an unchanged state (measured:
 * queued, not queued, queued, ...); here it is queued once and then waits for a change; the log is asked every 25 ms
 * (one RPC per registration while it is pending: Windows pushes the events). When the service cannot be queried any more
 * (the service control manager is gone) the callback is queued with that error in dwNotificationStatus.
 */

#include <advapi32.h>
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

#define NOTIFY_STATE_MASK       0x7f    /* SERVICE_NOTIFY_STOPPED .. SERVICE_NOTIFY_PAUSED */
#define NOTIFY_SCM_MASK         (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)
#define NOTIFY_ALL_MASK         0x3ff
#define NOTIFY_POLL_MS          25
#define NOTIFY_POLL_MAX_MS      100
#define NOTIFY_POLL_PER_REG_MS  4       /* a round is at least this long for every pending registration ... */
#define NOTIFY_POLL_LIMIT_MS    1000    /* ... but never longer than this */

typedef struct _SVC_NOTIFY_REG
{
    struct _SVC_NOTIFY_REG *Next;
    ULONG Id;                   /* never reused: the worker finds its registration again by it */
    SC_HANDLE hService;
    DWORD dwMask;
    DWORD dwSeen;               /* the state last seen for this registration: it fires on a change into a requested state */
    HANDLE hThread;
    PSERVICE_NOTIFY_2W Notify;
    SC_NOTIFY_RPC_HANDLE hNotify;   /* the registration in the service control manager, NULL: the state is polled with QueryServiceStatusEx */
} SVC_NOTIFY_REG;

/* The state in which a registration (handle, structure, mask) was last queued */
typedef struct _SVC_NOTIFY_LAST
{
    struct _SVC_NOTIFY_LAST *Next;
    SC_HANDLE hService;
    PSERVICE_NOTIFY_2W Notify;
    DWORD dwMask;
    DWORD dwState;
} SVC_NOTIFY_LAST;

/* What the APC needs: allocated by the one who queues it, freed by the APC */
typedef struct _SVC_NOTIFY_DELIVERY
{
    PSERVICE_NOTIFY_2W Notify;
    SERVICE_STATUS_PROCESS Status;
    DWORD dwTriggered;
    DWORD dwNotificationStatus;
    PWSTR pszNames;             /* LocalAlloc, handed to the caller's structure (created/deleted services) */
} SVC_NOTIFY_DELIVERY;

typedef struct _SVC_NOTIFY_SNAP
{
    ULONG Id;
    SC_HANDLE hService;
    SC_NOTIFY_RPC_HANDLE hNotify;
    SERVICE_STATUS_PROCESS Status;
    DWORD dwError;
    PSC_RPC_NOTIFY_PARAMS_LIST List;    /* what the service control manager returned for hNotify */
} SVC_NOTIFY_SNAP;

static volatile LONG g_NotifyLock;     /* a spin lock: needs no initialization and no Vista-only import. Never held across an RPC. */
static SVC_NOTIFY_REG *g_NotifyList;
static SVC_NOTIFY_LAST *g_NotifyLastList;
static SVC_NOTIFY_REG *g_NotifyDead;    /* dropped registrations whose handle in the service control manager is still to be closed (no RPC under the lock) */
static BOOL g_NotifyWorker;
static BOOL g_NotifyPolling;            /* the worker is asking the service control manager about registrations it copied: their
                                           handles must not be closed meanwhile (under the lock) */
static volatile LONG g_NotifyNextId;
static volatile LONG g_NotifyChanges;   /* counts registrations added and dropped (delivered, cancelled): the worker polls fast again after one */

static VOID
NotifyLock(VOID)
{
    while (InterlockedCompareExchange(&g_NotifyLock, 1, 0) != 0)
        Sleep(1);
}

static VOID
NotifyUnlock(VOID)
{
    InterlockedExchange(&g_NotifyLock, 0);
}

static DWORD
StateToNotifyBit(DWORD dwState)
{
    switch (dwState)
    {
        case SERVICE_STOPPED: return SERVICE_NOTIFY_STOPPED;
        case SERVICE_START_PENDING: return SERVICE_NOTIFY_START_PENDING;
        case SERVICE_STOP_PENDING: return SERVICE_NOTIFY_STOP_PENDING;
        case SERVICE_RUNNING: return SERVICE_NOTIFY_RUNNING;
        case SERVICE_CONTINUE_PENDING: return SERVICE_NOTIFY_CONTINUE_PENDING;
        case SERVICE_PAUSE_PENDING: return SERVICE_NOTIFY_PAUSE_PENDING;
        case SERVICE_PAUSED: return SERVICE_NOTIFY_PAUSED;
    }
    return 0;
}

/* Called with the lock held. Notes that the registration was queued in this state. */
static VOID
NotifySetLast(SC_HANDLE hService, PSERVICE_NOTIFY_2W Notify, DWORD dwMask, DWORD dwState)
{
    SVC_NOTIFY_LAST *Last;

    for (Last = g_NotifyLastList; Last; Last = Last->Next)
    {
        if (Last->hService == hService && Last->Notify == Notify && Last->dwMask == dwMask)
        {
            Last->dwState = dwState;
            return;
        }
    }

    Last = HeapAlloc(GetProcessHeap(), 0, sizeof(*Last));
    if (Last == NULL)
        return;     /* it is then queued again in the same state */
    Last->hService = hService;
    Last->Notify = Notify;
    Last->dwMask = dwMask;
    Last->dwState = dwState;
    Last->Next = g_NotifyLastList;
    g_NotifyLastList = Last;
}

/* Called with the lock held. */
static BOOL
NotifyWasQueuedIn(SC_HANDLE hService, PSERVICE_NOTIFY_2W Notify, DWORD dwMask, DWORD dwState)
{
    SVC_NOTIFY_LAST *Last;

    for (Last = g_NotifyLastList; Last; Last = Last->Next)
    {
        if (Last->hService == hService && Last->Notify == Notify && Last->dwMask == dwMask)
            return Last->dwState == dwState;
    }
    return FALSE;
}

/* Runs on the registering thread, in its alertable wait */
static VOID WINAPI
NotifyApc(ULONG_PTR Parameter)
{
    SVC_NOTIFY_DELIVERY *Delivery = (SVC_NOTIFY_DELIVERY *)Parameter;
    PSERVICE_NOTIFY_2W Notify = Delivery->Notify;

    Notify->dwNotificationStatus = Delivery->dwNotificationStatus;
    if (Delivery->dwNotificationStatus == ERROR_SUCCESS)
    {
        Notify->ServiceStatus = Delivery->Status;
        if (Notify->dwVersion >= SERVICE_NOTIFY_STATUS_CHANGE_2)
        {
            Notify->dwNotificationTriggered = Delivery->dwTriggered;
            Notify->pszServiceNames = Delivery->pszNames;
            Delivery->pszNames = NULL;
        }
    }
    if (Delivery->pszNames != NULL)
        LocalFree(Delivery->pszNames);
    HeapFree(GetProcessHeap(), 0, Delivery);

    Notify->pfnNotifyCallback(Notify);
}

/* Queues the callback of a notification. Returns the error, ERROR_SUCCESS when queued. */
static DWORD
QueueNotification(HANDLE hThread,
                  PSERVICE_NOTIFY_2W Notify,
                  const SERVICE_STATUS_PROCESS *Status,
                  DWORD dwTriggered,
                  DWORD dwNotificationStatus,
                  PWSTR pszNames)
{
    SVC_NOTIFY_DELIVERY *Delivery;
    DWORD dwError;

    Delivery = HeapAlloc(GetProcessHeap(), 0, sizeof(*Delivery));
    if (Delivery == NULL)
    {
        if (pszNames != NULL)
            LocalFree(pszNames);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    Delivery->pszNames = pszNames;
    Delivery->Notify = Notify;
    if (Status)
        Delivery->Status = *Status;
    else
        RtlZeroMemory(&Delivery->Status, sizeof(Delivery->Status));
    Delivery->dwTriggered = dwTriggered;
    Delivery->dwNotificationStatus = dwNotificationStatus;

    if (QueueUserAPC(NotifyApc, hThread, (ULONG_PTR)Delivery))
        return ERROR_SUCCESS;

    dwError = GetLastError();
    if (Delivery->pszNames != NULL)
        LocalFree(Delivery->pszNames);
    HeapFree(GetProcessHeap(), 0, Delivery);
    return dwError;
}

/* Called with the lock held: the registration leaves the list; its handle in the service control manager is closed by NotifyReapDead */
static VOID
NotifyDropReg(SVC_NOTIFY_REG **pp)
{
    SVC_NOTIFY_REG *Reg = *pp;

    InterlockedIncrement(&g_NotifyChanges);
    *pp = Reg->Next;
    CloseHandle(Reg->hThread);
    Reg->hThread = NULL;
    if (Reg->hNotify != NULL)
    {
        Reg->Next = g_NotifyDead;
        g_NotifyDead = Reg;
    }
    else
    {
        HeapFree(GetProcessHeap(), 0, Reg);
    }
}

/* Called without the lock */
static VOID
NotifyReapDead(VOID)
{
    SVC_NOTIFY_REG *Dead, *Next;

    NotifyLock();
    if (g_NotifyPolling)
    {
        /* the worker may be inside RGetNotifyResults with one of these handles: it closes them when it is done */
        NotifyUnlock();
        return;
    }
    Dead = g_NotifyDead;
    g_NotifyDead = NULL;
    NotifyUnlock();

    for (; Dead; Dead = Next)
    {
        BOOL bApc = FALSE;

        Next = Dead->Next;
        RpcTryExcept
        {
            RCloseNotifyHandle(&Dead->hNotify, &bApc);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        RpcEndExcept;
        HeapFree(GetProcessHeap(), 0, Dead);
    }
}

/* The first notification the service control manager returned for a registration that is for it (NULL: none). The service
   control manager returns what the registration's mask asks for, and an error element when the service is gone. */
static PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2
NotifyFirstResult(PSC_RPC_NOTIFY_PARAMS_LIST List)
{
    if (List == NULL || List->cElements == 0)
        return NULL;
    if (List->NotifyParamsArray[0].dwInfoLevel != 2)
        return NULL;
    return List->NotifyParamsArray[0].pStatusChangeParam2;
}

static VOID
NotifyFreeList(PSC_RPC_NOTIFY_PARAMS_LIST List)
{
    DWORD i;

    if (List == NULL)
        return;
    for (i = 0; i < List->cElements; i++)
    {
        if (List->NotifyParamsArray[i].dwInfoLevel == 2 && List->NotifyParamsArray[i].pStatusChangeParam2 != NULL)
        {
            midl_user_free(List->NotifyParamsArray[i].pStatusChangeParam2->pszServiceNames);
            midl_user_free(List->NotifyParamsArray[i].pStatusChangeParam2);
        }
    }
    midl_user_free(List);
}

/* LocalAlloc'd copy of a name as a multi string (the caller of the A/W function frees it with LocalFree) */
static PWSTR
NotifyNamesCopy(PCWSTR pszName)
{
    SIZE_T cb;
    PWSTR psz;

    if (pszName == NULL || *pszName == UNICODE_NULL)
        return NULL;
    cb = (wcslen(pszName) + 2) * sizeof(WCHAR);
    psz = LocalAlloc(LMEM_FIXED, cb);
    if (psz != NULL)
    {
        wcscpy(psz, pszName);
        psz[wcslen(pszName) + 1] = UNICODE_NULL;
    }
    return psz;
}

static DWORD WINAPI
NotifyWorkerThread(PVOID Context)
{
    DWORD dwDelay = NOTIFY_POLL_MS, dwSleep = NOTIFY_POLL_MS;
    LONG lAdded = g_NotifyChanges;

    for (;;)
    {
        SVC_NOTIFY_SNAP *Snap = NULL;
        SVC_NOTIFY_REG *Reg;
        ULONG Count = 0, i, j;

        Sleep(dwSleep);

        /* Take a copy of what to look at: the service control manager is asked without the lock */
        NotifyLock();
        for (Reg = g_NotifyList; Reg; Reg = Reg->Next)
            Count++;
        if (Count == 0)
        {
            g_NotifyWorker = FALSE;
            NotifyUnlock();
            NotifyReapDead();
            return 0;
        }
        NotifyUnlock();

        Snap = HeapAlloc(GetProcessHeap(), 0, Count * sizeof(*Snap));
        if (Snap == NULL)
            continue;

        NotifyLock();
        for (Reg = g_NotifyList, i = 0; Reg && i < Count; Reg = Reg->Next, i++)
        {
            Snap[i].Id = Reg->Id;
            Snap[i].hService = Reg->hService;
            Snap[i].hNotify = Reg->hNotify;
            Snap[i].List = NULL;
        }
        Count = i;
        g_NotifyPolling = TRUE;
        NotifyUnlock();

        for (i = 0; i < Count; i++)
        {
            DWORD cbNeeded;

            /* a registration in the service control manager: it returns what happened since the last time, also the states
               that came and went between two questions */
            if (Snap[i].hNotify != NULL)
            {
                Snap[i].dwError = ERROR_SUCCESS;
                RpcTryExcept
                {
                    Snap[i].dwError = RGetNotifyResults(Snap[i].hNotify, &Snap[i].List);
                }
                RpcExcept(EXCEPTION_EXECUTE_HANDLER)
                {
                    Snap[i].dwError = ScmRpcStatusToWinError(RpcExceptionCode());
                    Snap[i].List = NULL;
                }
                RpcEndExcept;
                continue;
            }

            /* one question per service handle */
            for (j = 0; j < i; j++)
            {
                if (Snap[j].hNotify == NULL && Snap[j].hService == Snap[i].hService)
                {
                    Snap[i].Status = Snap[j].Status;
                    Snap[i].dwError = Snap[j].dwError;
                    break;
                }
            }
            if (j < i)
                continue;

            Snap[i].dwError = ERROR_SUCCESS;
            if (!QueryServiceStatusEx(Snap[i].hService, SC_STATUS_PROCESS_INFO,
                                      (LPBYTE)&Snap[i].Status, sizeof(Snap[i].Status), &cbNeeded))
            {
                Snap[i].dwError = GetLastError();
            }
        }

        NotifyLock();
        for (i = 0; i < Count; i++)
        {
            SVC_NOTIFY_REG **pp = &g_NotifyList;

            while (*pp && (*pp)->Id != Snap[i].Id)
                pp = &(*pp)->Next;
            Reg = *pp;
            if (Reg == NULL)
                continue;       /* cancelled while the service control manager was asked */

            if (Reg->hNotify != NULL && Snap[i].dwError == ERROR_SUCCESS)
            {
                PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Result = NotifyFirstResult(Snap[i].List);

                if (Result != NULL && Result->dwNotificationStatus != ERROR_SUCCESS)
                {
                    /* the service is gone */
                    QueueNotification(Reg->hThread, Reg->Notify, NULL, 0, Result->dwNotificationStatus, NULL);
                    NotifyDropReg(pp);
                }
                else if (Result != NULL)
                {
                    if (Reg->hService != NULL && (Result->dwNotificationTriggered & NOTIFY_STATE_MASK))
                        NotifySetLast(Reg->hService, Reg->Notify, Reg->dwMask, Result->ServiceStatus.dwCurrentState);
                    QueueNotification(Reg->hThread, Reg->Notify, &Result->ServiceStatus, Result->dwNotificationTriggered,
                                      ERROR_SUCCESS, NotifyNamesCopy(Result->pszServiceNames));
                    NotifyDropReg(pp);
                }
            }
            else if (Snap[i].dwError != ERROR_SUCCESS)
            {
                /* The service cannot be observed any more: say so instead of never answering */
                QueueNotification(Reg->hThread, Reg->Notify, NULL, 0, Snap[i].dwError, NULL);
                NotifyDropReg(pp);
            }
            else if (Snap[i].Status.dwCurrentState != Reg->dwSeen)
            {
                DWORD dwBit = StateToNotifyBit(Snap[i].Status.dwCurrentState);

                Reg->dwSeen = Snap[i].Status.dwCurrentState;
                if (dwBit & Reg->dwMask)
                {
                    NotifySetLast(Reg->hService, Reg->Notify, Reg->dwMask, Snap[i].Status.dwCurrentState);
                    QueueNotification(Reg->hThread, Reg->Notify, &Snap[i].Status, dwBit, ERROR_SUCCESS, NULL);
                    NotifyDropReg(pp);
                }
            }
        }
        g_NotifyPolling = FALSE;
        NotifyUnlock();

        for (i = 0; i < Count; i++)
            NotifyFreeList(Snap[i].List);
        HeapFree(GetProcessHeap(), 0, Snap);
        NotifyReapDead();

        /* Nothing changed: ask less often (up to the interval the polling client used before); a delivery or a new
           registration brings the fast interval back. Nothing is lost by it: the log keeps what happened. */
        if (lAdded != g_NotifyChanges)
        {
            lAdded = g_NotifyChanges;
            dwDelay = NOTIFY_POLL_MS;
        }
        else if (dwDelay < NOTIFY_POLL_MAX_MS)
        {
            dwDelay = min(dwDelay * 2, NOTIFY_POLL_MAX_MS);
        }

        /* Every pending registration is one call to the service control manager per round: the round gets longer with their
           number, so that what an idle process costs (and the service control manager with it) stays small */
        dwSleep = max(dwDelay, min(Count * NOTIFY_POLL_PER_REG_MS, NOTIFY_POLL_LIMIT_MS));
    }
}

/* Called by CloseServiceHandle: cancels the registrations of the handle. */
VOID
ScmCancelServiceNotifications(SC_HANDLE hService)
{
    SVC_NOTIFY_REG **pp;
    SVC_NOTIFY_LAST **ppLast;

    NotifyLock();
    pp = &g_NotifyList;
    while (*pp)
    {
        if ((*pp)->hService == hService)
            NotifyDropReg(pp);
        else
            pp = &(*pp)->Next;
    }


    ppLast = &g_NotifyLastList;
    while (*ppLast)
    {
        SVC_NOTIFY_LAST *Last = *ppLast;

        if (Last->hService == hService)
        {
            *ppLast = Last->Next;
            HeapFree(GetProcessHeap(), 0, Last);
        }
        else
        {
            ppLast = &Last->Next;
        }
    }
    NotifyUnlock();
    NotifyReapDead();
}

/* Registers with the service control manager. ERROR_SUCCESS with *phNotify NULL: it has no such function (the caller polls) */
static DWORD
NotifyRpcRegister(SC_HANDLE hService, DWORD dwMask, PSERVICE_NOTIFY_2W Notify, SC_NOTIFY_RPC_HANDLE *phNotify)
{
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 Params;
    SC_RPC_NOTIFY_PARAMS RpcParams;
    GUID ClientGuid, ScmGuid;
    BOOL bQueue = FALSE;
    DWORD dwError;

    *phNotify = NULL;
    RtlZeroMemory(&Params, sizeof(Params));
    RtlZeroMemory(&ClientGuid, sizeof(ClientGuid));
    RtlZeroMemory(&ScmGuid, sizeof(ScmGuid));
    Params.dwNotifyMask = dwMask;
    RpcParams.dwInfoLevel = 2;
    RpcParams.pStatusChangeParam2 = &Params;

    RpcTryExcept
    {
        dwError = RNotifyServiceStatusChange((SC_RPC_HANDLE)hService, RpcParams, &ClientGuid, &ScmGuid, &bQueue, phNotify);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        dwError = ERROR_CALL_NOT_IMPLEMENTED;
        *phNotify = NULL;
    }
    RpcEndExcept;

    if (dwError == ERROR_SUCCESS)
        return ERROR_SUCCESS;
    *phNotify = NULL;

    /* a service control manager without the function, or one that does not take the call: poll */
    if (dwError == ERROR_CALL_NOT_IMPLEMENTED || dwError == ERROR_INVALID_LEVEL || dwError == ERROR_NOT_SUPPORTED)
        return ERROR_SUCCESS;
    return dwError;
}

static VOID
NotifyRpcClose(SC_NOTIFY_RPC_HANDLE hNotify)
{
    BOOL bApc = FALSE;

    if (hNotify == NULL)
        return;
    RpcTryExcept
    {
        RCloseNotifyHandle(&hNotify, &bApc);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    RpcEndExcept;
}

/* Puts a registration in the list and starts the worker when it is not running. Takes the handle and the thread handle.
   bExclusive: the handle takes one pending registration only (a manager handle: a second one gets
   ERROR_ALREADY_REGISTERED, measured on Windows Server 2022). */
static DWORD
NotifyAddReg(SC_HANDLE hService, DWORD dwMask, DWORD dwSeen, HANDLE hThread, PSERVICE_NOTIFY_2W Notify,
             SC_NOTIFY_RPC_HANDLE hNotify, BOOL bExclusive)
{
    SVC_NOTIFY_REG *Reg;
    DWORD dwError;

    Reg = HeapAlloc(GetProcessHeap(), 0, sizeof(*Reg));
    if (Reg == NULL)
    {
        CloseHandle(hThread);
        NotifyRpcClose(hNotify);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    Reg->Id = (ULONG)InterlockedIncrement(&g_NotifyNextId);
    InterlockedIncrement(&g_NotifyChanges);
    Reg->hService = hService;
    Reg->dwMask = dwMask;
    Reg->dwSeen = dwSeen;
    Reg->hThread = hThread;
    Reg->Notify = Notify;
    Reg->hNotify = hNotify;

    NotifyLock();
    if (bExclusive)
    {
        SVC_NOTIFY_REG *Other;

        for (Other = g_NotifyList; Other != NULL; Other = Other->Next)
        {
            if (Other->hService == hService)
            {
                NotifyUnlock();
                CloseHandle(hThread);
                NotifyRpcClose(hNotify);
                HeapFree(GetProcessHeap(), 0, Reg);
                return ERROR_ALREADY_REGISTERED;
            }
        }
    }
    Reg->Next = g_NotifyList;
    g_NotifyList = Reg;
    if (!g_NotifyWorker)
    {
        HANDLE hWorker = CreateThread(NULL, 0, NotifyWorkerThread, NULL, 0, NULL);

        if (hWorker == NULL)
        {
            dwError = GetLastError();

            g_NotifyList = Reg->Next;
            NotifyUnlock();
            CloseHandle(hThread);
            NotifyRpcClose(hNotify);
            HeapFree(GetProcessHeap(), 0, Reg);
            return dwError;
        }
        CloseHandle(hWorker);
        g_NotifyWorker = TRUE;
    }
    NotifyUnlock();

    return ERROR_SUCCESS;
}

/* A registration on the service control manager handle (created and deleted services) */
static DWORD
NotifyRegisterScm(SC_HANDLE hScm, DWORD dwMask, PSERVICE_NOTIFY_2W Notify)
{
    SC_NOTIFY_RPC_HANDLE hNotify = NULL;
    HANDLE hThread;
    DWORD dwError;

    dwError = NotifyRpcRegister(hScm, dwMask, Notify, &hNotify);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    if (hNotify == NULL)
        return ERROR_CALL_NOT_IMPLEMENTED;      /* a service control manager that cannot tell */

    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                         &hThread, THREAD_SET_CONTEXT, FALSE, 0))
    {
        dwError = GetLastError();
        NotifyRpcClose(hNotify);
        return dwError;
    }

    Notify->dwNotificationStatus = ERROR_SUCCESS;
    return NotifyAddReg(hScm, dwMask, 0, hThread, Notify, hNotify, TRUE);
}

static DWORD
NotifyServiceStatusChange(SC_HANDLE hService,
                          DWORD dwNotifyMask,
                          PSERVICE_NOTIFY_2W Notify)
{
    SERVICE_STATUS_PROCESS Status;
    SC_NOTIFY_RPC_HANDLE hNotify = NULL;
    HANDLE hThread;
    DWORD cbNeeded, dwBit, dwError;

    if (hService == NULL || Notify == NULL || dwNotifyMask == 0 ||
        (dwNotifyMask & ~NOTIFY_ALL_MASK) != 0 ||
        Notify->dwVersion < SERVICE_NOTIFY_STATUS_CHANGE_1 ||
        Notify->dwVersion > SERVICE_NOTIFY_STATUS_CHANGE_2 ||
        Notify->pfnNotifyCallback == NULL)
    {
        return ERROR_INVALID_PARAMETER;
    }

    /* The created/deleted notifications cannot be combined with the others. */
    if ((dwNotifyMask & NOTIFY_SCM_MASK) && (dwNotifyMask & ~NOTIFY_SCM_MASK))
        return ERROR_INVALID_PARAMETER;

    /* Only a service handle can be observed: this reports access and handle errors. */
    if (!QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO,
                              (LPBYTE)&Status, sizeof(Status), &cbNeeded))
    {
        dwError = GetLastError();

        if (dwError == ERROR_INVALID_HANDLE && (dwNotifyMask & ~NOTIFY_SCM_MASK) == 0)
        {
            /* The handle of the service control manager, asking for created/deleted services. Only the second version
               of the structure is taken here: version 1 gets ERROR_INVALID_PARAMETER whatever the rights of the handle
               (measured on Windows Server 2022) */
            if (Notify->dwVersion != SERVICE_NOTIFY_STATUS_CHANGE_2)
                return ERROR_INVALID_PARAMETER;
            dwError = NotifyRegisterScm(hService, dwNotifyMask, Notify);
            return dwError;
        }
        return dwError;
    }

    if (dwNotifyMask & NOTIFY_SCM_MASK)
        return ERROR_INVALID_HANDLE;

    /* The registration in the service control manager first: what changes after it is in its log, so nothing that happens
       between the question below and the first poll is lost. A service control manager without it is polled. */
    dwError = NotifyRpcRegister(hService, dwNotifyMask, Notify, &hNotify);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (hNotify == NULL && (dwNotifyMask & ~NOTIFY_STATE_MASK) == SERVICE_NOTIFY_DELETE_PENDING)
        return ERROR_CALL_NOT_IMPLEMENTED;

    if (hNotify != NULL &&
        !QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &cbNeeded))
    {
        dwError = GetLastError();
        NotifyRpcClose(hNotify);
        return dwError;
    }

    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                         &hThread, THREAD_SET_CONTEXT, FALSE, 0))
    {
        dwError = GetLastError();
        NotifyRpcClose(hNotify);
        return dwError;
    }

    /* The registration clears the status of the structure (measured); the other fields are written when it fires */
    Notify->dwNotificationStatus = ERROR_SUCCESS;

    /*
     * The service is already in a requested state: notify at once, unless this registration was queued in that
     * state before and the state has not changed since: it then waits for the next time the service enters it.
     */
    dwBit = StateToNotifyBit(Status.dwCurrentState);
    if (dwBit & dwNotifyMask)
    {
        NotifyLock();
        if (!NotifyWasQueuedIn(hService, Notify, dwNotifyMask, Status.dwCurrentState))
        {
            NotifySetLast(hService, Notify, dwNotifyMask, Status.dwCurrentState);
            NotifyUnlock();

            NotifyRpcClose(hNotify);
            dwError = QueueNotification(hThread, Notify, &Status, dwBit, ERROR_SUCCESS, NULL);
            CloseHandle(hThread);
            return dwError;
        }
        NotifyUnlock();
    }

    return NotifyAddReg(hService, dwNotifyMask, Status.dwCurrentState, hThread, Notify, hNotify, FALSE);
}


/**********************************************************************
 *  NotifyServiceStatusChangeW
 *
 * @implemented
 */
DWORD WINAPI
NotifyServiceStatusChangeW(SC_HANDLE hService,
                           DWORD dwNotifyMask,
                           PSERVICE_NOTIFYW pNotifyBuffer)
{
    return NotifyServiceStatusChange(hService, dwNotifyMask, pNotifyBuffer);
}

/**********************************************************************
 *  NotifyServiceStatusChangeA
 *
 * @implemented
 *
 * The ANSI and Unicode structures have the same layout: no service names are
 * ever returned, so no string conversion takes place.
 */
DWORD WINAPI
NotifyServiceStatusChangeA(SC_HANDLE hService,
                           DWORD dwNotifyMask,
                           PSERVICE_NOTIFYA pNotifyBuffer)
{
    return NotifyServiceStatusChange(hService, dwNotifyMask, (PSERVICE_NOTIFY_2W)pNotifyBuffer);
}
