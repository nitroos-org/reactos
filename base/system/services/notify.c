/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Event log of service state changes for NotifyServiceStatusChange
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The service control manager keeps the last SCM_NOTIFY_RING events: every state a service reported
 * (a state that lasts less than the poll interval of a client is still in the log), the
 * deletion mark of a service (DeleteService), and the creation and the removal of service records.
 * A registration (RNotifyServiceStatusChange) is a context that remembers the sequence number it has
 * seen; RGetNotifyResults returns what happened after it, without waiting, and the client asks again.
 *
 * Lock order: the service database lock first, then the log's own lock. The log lock is never held
 * across anything that takes another lock.
 */

#include "services.h"

#define NDEBUG
#include <debug.h>

#define SCM_NOTIFY_RING     128
#define SCM_NOTIFY_MAX_OUT  64
#define SCM_NOTIFY_NAME_MAX 256

/* What a client may make the service control manager hold: registrations per client process and in total.
 * Measured: Windows showed no limit up to 30000 pending registrations of one process;
 * the bound here is above that, and it stays so that a caller cannot make this process allocate without end
 * (a registration is about 0.6 KB: the total is at most about 75 MB). A registration cancelled by closing the
 * service handle counts until the client has closed it (the client does that in the background), so the per-client
 * bound leaves room for two rounds of 30000 one after the other. The key is the process on the other end of the pipe:
 * the registrations of a process that ended are freed by the rundown of their context handles, so a reused process
 * id does not inherit them; clients that are not on this machine have no process id here and share one count */
#define SCM_NOTIFY_MAX_PER_CLIENT   65536
#define SCM_NOTIFY_MAX_TOTAL        131072

typedef struct _SCM_NOTIFY_EVENT
{
    DWORD dwSeq;
    DWORD dwKind;               /* one SERVICE_NOTIFY_* bit */
    DWORD dwGen;                /* the service record the event is about (SERVICE::dwStatusHandle, never reused) */
    SERVICE_STATUS_PROCESS Status;
    WCHAR szName[SCM_NOTIFY_NAME_MAX];
} SCM_NOTIFY_EVENT;

typedef struct _SCM_NOTIFY_CONTEXT
{
    struct _SCM_NOTIFY_CONTEXT *Next;   /* the live contexts (g_NotifyContexts), under g_NotifyCs */
    LONG lBusy;                         /* calls that use it (RGetNotifyResults), under g_NotifyCs */
    BOOL bClosed;                       /* closed while a call used it: the last call frees it */
    BOOL bScm;                  /* a registration on the service control manager (created, deleted) */
    ULONG ulClientPid;          /* the process that registered (0: not known), for the per-client limit */
    DWORD dwGen;                /* the service record this registration is for: a new record of the same name is not it */
    DWORD dwMask;
    DWORD dwSeen;               /* sequence number up to which events were returned */
    DWORD dwLastState;          /* the state of the service after the last event that was returned */
    WCHAR szName[SCM_NOTIFY_NAME_MAX];
} SCM_NOTIFY_CONTEXT;

#define NOTIFY_STATE_BITS 0x7f

static CRITICAL_SECTION g_NotifyCs;
static BOOL g_NotifyInit;
static SCM_NOTIFY_EVENT g_NotifyRing[SCM_NOTIFY_RING];
static SCM_NOTIFY_CONTEXT *g_NotifyContexts;
static DWORD g_NotifyContextCount;  /* the length of g_NotifyContexts, under g_NotifyCs */
static DWORD g_NotifySeq;       /* the sequence number of the newest event; 0 = none yet */


VOID
ScmNotifyInit(VOID)
{
    if (!g_NotifyInit)
    {
        InitializeCriticalSection(&g_NotifyCs);
        g_NotifyInit = TRUE;
    }
}


static DWORD
StateToBit(DWORD dwState)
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


static DWORD
BitToState(DWORD dwBit)
{
    switch (dwBit)
    {
        case SERVICE_NOTIFY_STOPPED: return SERVICE_STOPPED;
        case SERVICE_NOTIFY_START_PENDING: return SERVICE_START_PENDING;
        case SERVICE_NOTIFY_STOP_PENDING: return SERVICE_STOP_PENDING;
        case SERVICE_NOTIFY_RUNNING: return SERVICE_RUNNING;
        case SERVICE_NOTIFY_CONTINUE_PENDING: return SERVICE_CONTINUE_PENDING;
        case SERVICE_NOTIFY_PAUSE_PENDING: return SERVICE_PAUSE_PENDING;
        case SERVICE_NOTIFY_PAUSED: return SERVICE_PAUSED;
    }
    return 0;
}


static VOID
FillStatus(PSERVICE pService, SERVICE_STATUS_PROCESS *pStatus)
{
    RtlCopyMemory(pStatus, &pService->Status, sizeof(SERVICE_STATUS));
    if (pService->Status.dwCurrentState == SERVICE_STOPPED || pService->lpImage == NULL)
        pStatus->dwProcessId = 0;
    else
        pStatus->dwProcessId = pService->lpImage->dwProcessId;
    pStatus->dwServiceFlags = 0;
}


/* Called with the service database lock held (shared or exclusive) */
static VOID
AddEvent(PSERVICE pService, DWORD dwKind)
{
    SCM_NOTIFY_EVENT *Event;

    if (!g_NotifyInit)
        return;

    EnterCriticalSection(&g_NotifyCs);
    Event = &g_NotifyRing[(g_NotifySeq + 1) % SCM_NOTIFY_RING];
    g_NotifySeq++;
    if (g_NotifySeq == 0)       /* 0 is "nothing yet" */
        g_NotifySeq = 1;
    Event->dwSeq = g_NotifySeq;
    Event->dwKind = dwKind;
    Event->dwGen = pService->dwStatusHandle;
    FillStatus(pService, &Event->Status);
    wcsncpy(Event->szName, pService->lpServiceName, SCM_NOTIFY_NAME_MAX - 1);
    Event->szName[SCM_NOTIFY_NAME_MAX - 1] = UNICODE_NULL;
    LeaveCriticalSection(&g_NotifyCs);
}


/* RSetServiceStatus: the service reported a new status. Only a change of state is an event. */
VOID
ScmNotifyStateChange(PSERVICE pService, DWORD dwPreviousState)
{
    DWORD dwBit = StateToBit(pService->Status.dwCurrentState);

    if (dwBit != 0 && pService->Status.dwCurrentState != dwPreviousState)
        AddEvent(pService, dwBit);
}


/* SERVICE_NOTIFY_DELETE_PENDING (DeleteService), SERVICE_NOTIFY_CREATED, SERVICE_NOTIFY_DELETED */
VOID
ScmNotifyEvent(PSERVICE pService, DWORD dwKind)
{
    AddEvent(pService, dwKind);
}


/* The mask of a registration that may be made on a service handle / on the service control manager handle */
BOOL
ScmNotifyMaskValid(DWORD dwMask, BOOL bScm)
{
    if (dwMask == 0 || (dwMask & ~0x3ffUL) != 0)
        return FALSE;
    if (bScm)
        return (dwMask & ~(SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)) == 0;
    return (dwMask & (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)) == 0;
}


/* Called with the service database lock held; pService is NULL for a registration on the manager */
DWORD
ScmNotifyCreateContext(PSERVICE pService, DWORD dwMask, SC_NOTIFY_RPC_HANDLE *phNotify)
{
    SCM_NOTIFY_CONTEXT *Ctx, *p;
    ULONG ulClientPid = 0;
    DWORD dwCount = 0;

    if (!g_NotifyInit)
        return ERROR_SERVICE_NOT_ACTIVE;

    /* The client is the process on the other end of the pipe (not anything the client writes) */
    if (I_RpcBindingInqLocalClientPID(NULL, &ulClientPid) != RPC_S_OK)
        ulClientPid = 0;

    Ctx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Ctx));
    if (Ctx == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Ctx->dwMask = dwMask;
    Ctx->bScm = (pService == NULL);
    Ctx->ulClientPid = ulClientPid;
    if (pService != NULL)
    {
        wcsncpy(Ctx->szName, pService->lpServiceName, SCM_NOTIFY_NAME_MAX - 1);
        Ctx->dwGen = pService->dwStatusHandle;
        Ctx->dwLastState = pService->Status.dwCurrentState;
    }
    EnterCriticalSection(&g_NotifyCs);
    for (p = g_NotifyContexts; p != NULL; p = p->Next)
    {
        if (p->ulClientPid == ulClientPid)
            dwCount++;
    }
    if (g_NotifyContextCount >= SCM_NOTIFY_MAX_TOTAL || dwCount >= SCM_NOTIFY_MAX_PER_CLIENT)
    {
        LeaveCriticalSection(&g_NotifyCs);
        HeapFree(GetProcessHeap(), 0, Ctx);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    g_NotifyContextCount++;
    Ctx->dwSeen = g_NotifySeq;
    Ctx->Next = g_NotifyContexts;
    g_NotifyContexts = Ctx;
    LeaveCriticalSection(&g_NotifyCs);

    *phNotify = (SC_NOTIFY_RPC_HANDLE)Ctx;
    return ERROR_SUCCESS;
}


/* A close and a call that uses the context can run at the same time (the client closes a registration from another thread
   than the one that asks): the context goes away when the last call that uses it is done.
   Returns TRUE if the handle was a live registration. The context handles of the interface are not typed, so a client can
   pass any of its handles (a service, manager or lock handle) here: that is not a registration and is left alone. */
BOOL
ScmNotifyFreeContext(SC_NOTIFY_RPC_HANDLE hNotify)
{
    SCM_NOTIFY_CONTEXT **pp, *Ctx = (SCM_NOTIFY_CONTEXT *)hNotify;
    BOOL bFree = FALSE, bLive = FALSE;

    if (hNotify == NULL || !g_NotifyInit)
        return FALSE;

    EnterCriticalSection(&g_NotifyCs);
    for (pp = &g_NotifyContexts; *pp != NULL && *pp != Ctx; pp = &(*pp)->Next)
        ;
    if (*pp == Ctx)
    {
        bLive = TRUE;
        *pp = Ctx->Next;
        g_NotifyContextCount--;
        if (Ctx->lBusy == 0)
            bFree = TRUE;
        else
            Ctx->bClosed = TRUE;
    }
    LeaveCriticalSection(&g_NotifyCs);

    if (bFree)
        HeapFree(GetProcessHeap(), 0, Ctx);

    return bLive;
}


typedef struct _SCM_NOTIFY_RESULT
{
    DWORD dwSeq;
    DWORD dwKind;
    DWORD dwError;
    SERVICE_STATUS_PROCESS Status;
    WCHAR szName[SCM_NOTIFY_NAME_MAX];
} SCM_NOTIFY_RESULT;


/*
 * What happened since the last call, oldest first. For a service: the states it entered (also those that came and went
 * between two calls), the delete mark; if its state is not the one of the last event (a state set without an event),
 * the current state as one more event. A service that is gone ends the registration with ERROR_SERVICE_DOES_NOT_EXIST.
 * Called without any lock; takes the database lock (shared) and then the log lock, as everything else does.
 */
static DWORD
NotifyGetResults(SCM_NOTIFY_CONTEXT *Ctx, PSC_RPC_NOTIFY_PARAMS_LIST *ppList)
{
    SCM_NOTIFY_RESULT *Res = NULL;
    PSC_RPC_NOTIFY_PARAMS_LIST List;
    DWORD dwCount = 0, dwSeq, dwFirst, dwSlots, i;
    PSERVICE pService;

    if (Ctx == NULL || ppList == NULL)
        return ERROR_INVALID_HANDLE;

    *ppList = NULL;

    ScmLockDatabaseShared();
    EnterCriticalSection(&g_NotifyCs);

    /* At most one result for every event that can be new, one for the current state, one for the error: the space is
       what is needed, not the largest answer (an idle registration is asked many times a second) */
    dwFirst = (g_NotifySeq >= SCM_NOTIFY_RING) ? g_NotifySeq - SCM_NOTIFY_RING + 1 : 1;
    dwSeq = max(Ctx->dwSeen + 1, dwFirst);
    dwSlots = (g_NotifySeq >= dwSeq) ? min(g_NotifySeq - dwSeq + 1, SCM_NOTIFY_MAX_OUT) : 0;
    dwSlots++;
    Res = HeapAlloc(GetProcessHeap(), 0, dwSlots * sizeof(*Res));
    if (Res == NULL)
    {
        LeaveCriticalSection(&g_NotifyCs);
        ScmUnlockDatabase();
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    /* what is still in the log (a client that asks less often than the log holds loses the oldest events) */
    for (; dwSeq != 0 && dwSeq <= g_NotifySeq && dwCount < SCM_NOTIFY_MAX_OUT; dwSeq++)
    {
        SCM_NOTIFY_EVENT *Event = &g_NotifyRing[dwSeq % SCM_NOTIFY_RING];

        if (Event->dwSeq != dwSeq)
            continue;
        if (Ctx->bScm ? (Event->dwKind & (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)) == 0 :
                        Event->dwGen != Ctx->dwGen)
            continue;

        if (!Ctx->bScm && (Event->dwKind & NOTIFY_STATE_BITS))
            Ctx->dwLastState = BitToState(Event->dwKind);

        if ((Event->dwKind & Ctx->dwMask) == 0)
            continue;

        Res[dwCount].dwSeq = Event->dwSeq;
        Res[dwCount].dwKind = Event->dwKind;
        Res[dwCount].dwError = ERROR_SUCCESS;
        Res[dwCount].Status = Event->Status;
        wcscpy(Res[dwCount].szName, Event->szName);
        dwCount++;
    }
    /* up to the last event looked at: when more than SCM_NOTIFY_MAX_OUT matched, the rest comes with the next call */
    Ctx->dwSeen = dwSeq - 1;

    if (!Ctx->bScm)
    {
        pService = ScmGetServiceEntryByName(Ctx->szName);
        if (pService == NULL || pService->dwStatusHandle != Ctx->dwGen)
        {
            Res[0].dwSeq = Ctx->dwSeen;
            Res[0].dwKind = 0;
            Res[0].dwError = ERROR_SERVICE_DOES_NOT_EXIST;
            RtlZeroMemory(&Res[0].Status, sizeof(Res[0].Status));
            Res[0].szName[0] = UNICODE_NULL;
            dwCount = 1;
        }
        else if (pService->Status.dwCurrentState != Ctx->dwLastState && dwCount < SCM_NOTIFY_MAX_OUT)
        {
            DWORD dwBit = StateToBit(pService->Status.dwCurrentState);

            Ctx->dwLastState = pService->Status.dwCurrentState;
            if (dwBit != 0 && (dwBit & Ctx->dwMask))
            {
                Res[dwCount].dwSeq = Ctx->dwSeen;
                Res[dwCount].dwKind = dwBit;
                Res[dwCount].dwError = ERROR_SUCCESS;
                FillStatus(pService, &Res[dwCount].Status);
                Res[dwCount].szName[0] = UNICODE_NULL;
                dwCount++;
            }
        }
    }
    LeaveCriticalSection(&g_NotifyCs);
    ScmUnlockDatabase();

    List = MIDL_user_allocate(FIELD_OFFSET(SC_RPC_NOTIFY_PARAMS_LIST, NotifyParamsArray[dwCount ? dwCount : 1]));
    if (List == NULL)
    {
        HeapFree(GetProcessHeap(), 0, Res);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    List->cElements = 0;
    for (i = 0; i < dwCount; i++)
    {
        PSERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 P = MIDL_user_allocate(sizeof(*P));

        if (P == NULL)
            goto Fail;
        RtlZeroMemory(P, sizeof(*P));
        P->dwNotifyMask = Ctx->dwMask;
        P->ServiceStatus = Res[i].Status;
        P->dwNotificationStatus = Res[i].dwError;
        P->dwSequence = Res[i].dwSeq;
        P->dwNotificationTriggered = Res[i].dwKind;
        /* the name of the service that was created or removed; an empty string for the others (the field is never NULL on the wire) */
        P->pszServiceNames = MIDL_user_allocate((wcslen(Res[i].szName) + 1) * sizeof(WCHAR));
        if (P->pszServiceNames == NULL)
        {
            MIDL_user_free(P);
            goto Fail;
        }
        wcscpy(P->pszServiceNames, (Res[i].dwKind & (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED)) ? Res[i].szName : L"");
        List->NotifyParamsArray[i].dwInfoLevel = 2;
        List->NotifyParamsArray[i].pStatusChangeParam2 = P;
        List->cElements++;
    }

    HeapFree(GetProcessHeap(), 0, Res);
    *ppList = List;
    return ERROR_SUCCESS;

Fail:
    /* an answer that is not complete is an error, not a success with fewer results */
    for (i = 0; i < List->cElements; i++)
    {
        MIDL_user_free(List->NotifyParamsArray[i].pStatusChangeParam2->pszServiceNames);
        MIDL_user_free(List->NotifyParamsArray[i].pStatusChangeParam2);
    }
    MIDL_user_free(List);
    HeapFree(GetProcessHeap(), 0, Res);
    return ERROR_NOT_ENOUGH_MEMORY;
}


/* RGetNotifyResults: the context must be one that is open, and stays so while the call runs */
DWORD
ScmNotifyGetResults(SC_NOTIFY_RPC_HANDLE hNotify, PSC_RPC_NOTIFY_PARAMS_LIST *ppList)
{
    SCM_NOTIFY_CONTEXT *Ctx = (SCM_NOTIFY_CONTEXT *)hNotify, *p;
    DWORD dwError;
    BOOL bFree = FALSE;

    if (Ctx == NULL || ppList == NULL || !g_NotifyInit)
        return ERROR_INVALID_HANDLE;

    EnterCriticalSection(&g_NotifyCs);
    for (p = g_NotifyContexts; p != NULL && p != Ctx; p = p->Next)
        ;
    if (p == NULL)
    {
        LeaveCriticalSection(&g_NotifyCs);
        return ERROR_INVALID_HANDLE;
    }
    Ctx->lBusy++;
    LeaveCriticalSection(&g_NotifyCs);

    dwError = NotifyGetResults(Ctx, ppList);

    EnterCriticalSection(&g_NotifyCs);
    Ctx->lBusy--;
    if (Ctx->lBusy == 0 && Ctx->bClosed)
        bFree = TRUE;
    LeaveCriticalSection(&g_NotifyCs);
    if (bFree)
        HeapFree(GetProcessHeap(), 0, Ctx);

    return dwError;
}
