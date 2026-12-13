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
 * Measured: Windows showed no limit up to 815000 pending registrations in four processes; the bound here stays so that a
 * caller cannot make this process allocate without end. A registration is about 0.1 KB plus the name of the service
 * (it was 0.6 KB with a fixed name buffer), and it is given back when the service handle it was made on is closed, not
 * when the client gets round to closing the context handle. The key is the process on the other end of the pipe:
 * the registrations of a process that ended are freed by the rundown of their context handles, so a reused process
 * id does not inherit them; clients that are not on this machine have no process id here and share one count */
#define SCM_NOTIFY_MAX_PER_CLIENT   65536
#define SCM_NOTIFY_MAX_TOTAL        131072

/* The registrations are found by a number that is never given twice, not by their address: a context handle that a client
 * keeps after its registration was freed (the service handle was closed) names nothing, even when the memory is used again.
 * The number is odd, so it can be told from the heap pointer of a handle of another kind that a client passes in its place. */
#define SCM_NOTIFY_HASH             4096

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
    struct _SCM_NOTIFY_CONTEXT *HashNext;   /* the live contexts of this bucket (g_NotifyHash), under g_NotifyCs */
    struct _SCM_NOTIFY_CONTEXT *OwnerNext;  /* the contexts of the handle they were made on, under g_NotifyCs */
    struct _SCM_NOTIFY_CONTEXT *OwnerPrev;
    PVOID *ppOwner;                         /* the head of that list (in the handle), NULL once the context left it */
    ULONG_PTR Id;                           /* the value of the context handle: odd, never used twice */
    LONG lBusy;                             /* calls that use it (RGetNotifyResults), under g_NotifyCs */
    BOOLEAN bClosed;                        /* closed while a call used it: the last call frees it */
    BOOLEAN bScm;                           /* a registration on the service control manager (created, deleted) */
    ULONG ulClientPid;                      /* the process that registered (0: not known), for the per-client limit */
    DWORD dwGen;                            /* the service record this registration is for: a new record of the same name is not it */
    DWORD dwMask;
    DWORD dwSeen;                           /* sequence number up to which events were returned */
    DWORD dwLastState;                      /* the state of the service after the last event that was returned */
    WCHAR szName[1];                        /* the name of the service, as long as it is */
} SCM_NOTIFY_CONTEXT;

/* the registrations of one client process (0: not known or not on this machine), counted for the per-client bound */
typedef struct _SCM_NOTIFY_CLIENT
{
    struct _SCM_NOTIFY_CLIENT *Next;
    ULONG ulPid;
    DWORD dwCount;
} SCM_NOTIFY_CLIENT;

#define NOTIFY_STATE_BITS 0x7f

static CRITICAL_SECTION g_NotifyCs;
static BOOL g_NotifyInit;
static SCM_NOTIFY_EVENT g_NotifyRing[SCM_NOTIFY_RING];
static SCM_NOTIFY_CONTEXT *g_NotifyHash[SCM_NOTIFY_HASH];
static SCM_NOTIFY_CLIENT *g_NotifyClients;
static DWORD g_NotifyContextCount;  /* the number of live contexts, under g_NotifyCs */
static ULONG_PTR g_NotifyNextId;    /* the number of the last context, under g_NotifyCs */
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


#define NOTIFY_ID_BUCKET(Id) ((SIZE_T)(((Id) >> 1) % SCM_NOTIFY_HASH))

/* under g_NotifyCs: the live context with this number, NULL when there is none (the number comes from the client) */
static SCM_NOTIFY_CONTEXT *
NotifyFind(ULONG_PTR Id)
{
    SCM_NOTIFY_CONTEXT *p;

    if ((Id & 1) == 0)
        return NULL;
    for (p = g_NotifyHash[NOTIFY_ID_BUCKET(Id)]; p != NULL; p = p->HashNext)
    {
        if (p->Id == Id)
            return p;
    }
    return NULL;
}

/* The process on the other end of the pipe (not anything the client writes); 0: not known */
static ULONG
NotifyCallerPid(VOID)
{
    ULONG ulPid = 0;

    if (I_RpcBindingInqLocalClientPID(NULL, &ulPid) != RPC_S_OK)
        ulPid = 0;
    return ulPid;
}

/* under g_NotifyCs: the registrations of a client, and the entry that counts them (NULL: none yet, and no memory when Create) */
static SCM_NOTIFY_CLIENT *
NotifyClient(ULONG ulPid, BOOL bCreate)
{
    SCM_NOTIFY_CLIENT *c;

    for (c = g_NotifyClients; c != NULL; c = c->Next)
    {
        if (c->ulPid == ulPid)
            return c;
    }
    if (!bCreate)
        return NULL;
    c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (c != NULL)
    {
        c->ulPid = ulPid;
        c->Next = g_NotifyClients;
        g_NotifyClients = c;
    }
    return c;
}

/* under g_NotifyCs: the context leaves every list and the counts; the memory is freed by the caller when nobody uses it.
   Returns TRUE when it can be freed now. */
static BOOL
NotifyUnlink(SCM_NOTIFY_CONTEXT *Ctx)
{
    SCM_NOTIFY_CONTEXT **pp;
    SCM_NOTIFY_CLIENT *c, **ppc;

    for (pp = &g_NotifyHash[NOTIFY_ID_BUCKET(Ctx->Id)]; *pp != NULL && *pp != Ctx; pp = &(*pp)->HashNext)
        ;
    if (*pp == Ctx)
        *pp = Ctx->HashNext;

    if (Ctx->ppOwner != NULL)
    {
        if (Ctx->OwnerPrev != NULL)
            Ctx->OwnerPrev->OwnerNext = Ctx->OwnerNext;
        else
            *Ctx->ppOwner = Ctx->OwnerNext;
        if (Ctx->OwnerNext != NULL)
            Ctx->OwnerNext->OwnerPrev = Ctx->OwnerPrev;
        Ctx->ppOwner = NULL;
        Ctx->OwnerNext = Ctx->OwnerPrev = NULL;
    }

    for (ppc = &g_NotifyClients; (c = *ppc) != NULL; ppc = &c->Next)
    {
        if (c->ulPid == Ctx->ulClientPid)
        {
            if (--c->dwCount == 0)
            {
                *ppc = c->Next;
                HeapFree(GetProcessHeap(), 0, c);
            }
            break;
        }
    }
    g_NotifyContextCount--;

    if (Ctx->lBusy == 0)
        return TRUE;
    Ctx->bClosed = TRUE;
    return FALSE;
}


/* Called with the service database lock held; pService is NULL for a registration on the manager.
   ppOwner: the head of the list of registrations in the handle the call was made on: they are given back when that handle is closed. */
DWORD
ScmNotifyCreateContext(PSERVICE pService, DWORD dwMask, PVOID *ppOwner, SC_NOTIFY_RPC_HANDLE *phNotify)
{
    SCM_NOTIFY_CONTEXT *Ctx;
    SCM_NOTIFY_CLIENT *Client;
    SIZE_T cchName = 0;
    ULONG ulClientPid;

    if (!g_NotifyInit)
        return ERROR_SERVICE_NOT_ACTIVE;
    if (ppOwner == NULL)
        return ERROR_INVALID_HANDLE;

    ulClientPid = NotifyCallerPid();

    if (pService != NULL)
    {
        cchName = wcslen(pService->lpServiceName);
    }
    Ctx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(SCM_NOTIFY_CONTEXT, szName[cchName + 1]));
    if (Ctx == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Ctx->dwMask = dwMask;
    Ctx->bScm = (pService == NULL);
    Ctx->ulClientPid = ulClientPid;
    if (pService != NULL)
    {
        RtlCopyMemory(Ctx->szName, pService->lpServiceName, cchName * sizeof(WCHAR));
        Ctx->dwGen = pService->dwStatusHandle;
        Ctx->dwLastState = pService->Status.dwCurrentState;
    }
    EnterCriticalSection(&g_NotifyCs);
    Client = NotifyClient(ulClientPid, FALSE);
    if (g_NotifyContextCount >= SCM_NOTIFY_MAX_TOTAL || (Client != NULL && Client->dwCount >= SCM_NOTIFY_MAX_PER_CLIENT))
    {
        LeaveCriticalSection(&g_NotifyCs);
        HeapFree(GetProcessHeap(), 0, Ctx);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    /* The value of the handle is as wide as a pointer: 64 bits on amd64, where it does not run out; 32 bits on i386, where the
       counter stops at its limit with an error and never wraps (a number would be handed out twice, and a stale handle could
       close a newer registration) */
    if (g_NotifyNextId > (ULONG_PTR)-4)
    {
        LeaveCriticalSection(&g_NotifyCs);
        HeapFree(GetProcessHeap(), 0, Ctx);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (Client == NULL)
        Client = NotifyClient(ulClientPid, TRUE);
    if (Client == NULL)
    {
        LeaveCriticalSection(&g_NotifyCs);
        HeapFree(GetProcessHeap(), 0, Ctx);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    /* the next odd number: the counter only moves up, so a number is never handed out twice */
    g_NotifyNextId = (g_NotifyNextId < 3) ? 3 : g_NotifyNextId + 2;
    Ctx->Id = g_NotifyNextId;
    Client->dwCount++;
    g_NotifyContextCount++;
    Ctx->dwSeen = g_NotifySeq;
    Ctx->HashNext = g_NotifyHash[NOTIFY_ID_BUCKET(Ctx->Id)];
    g_NotifyHash[NOTIFY_ID_BUCKET(Ctx->Id)] = Ctx;
    Ctx->ppOwner = ppOwner;
    Ctx->OwnerNext = (SCM_NOTIFY_CONTEXT *)*ppOwner;
    if (Ctx->OwnerNext != NULL)
        Ctx->OwnerNext->OwnerPrev = Ctx;
    *ppOwner = Ctx;
    LeaveCriticalSection(&g_NotifyCs);

    *phNotify = (SC_NOTIFY_RPC_HANDLE)Ctx->Id;
    return ERROR_SUCCESS;
}


/* The handle the registrations were made on is closed: they are given back now, whatever the client does with its context handles
   (it closes them later, and a call that arrives after that finds nothing). A call that uses one of them at this moment finishes
   first: the last call frees it. */
VOID
ScmNotifyFreeOwned(PVOID *ppOwner)
{
    SCM_NOTIFY_CONTEXT *Ctx;

    if (ppOwner == NULL || !g_NotifyInit)
        return;
    for (;;)
    {
        BOOL bFree;

        EnterCriticalSection(&g_NotifyCs);
        Ctx = (SCM_NOTIFY_CONTEXT *)*ppOwner;
        if (Ctx == NULL)
        {
            LeaveCriticalSection(&g_NotifyCs);
            return;
        }
        bFree = NotifyUnlink(Ctx);
        LeaveCriticalSection(&g_NotifyCs);
        if (bFree)
            HeapFree(GetProcessHeap(), 0, Ctx);
    }
}


/* A close and a call that uses the context can run at the same time (the client closes a registration from another thread
   than the one that asks): the context goes away when the last call that uses it is done.
   Returns what the handle was: NOTIFY_FREE_LIVE a registration that is closed now, NOTIFY_FREE_GONE the number of a registration that
   was given back already (the handle of the runtime for it is to be dropped), NOTIFY_FREE_OTHER not a number of ours. The context
   handles of the interface are not typed, so a client can pass any of its handles (a service, manager or lock handle) here:
   that is not a registration and is left alone. The registration must be the caller's (the process on the pipe). */
DWORD
ScmNotifyFreeContext(SC_NOTIFY_RPC_HANDLE hNotify, BOOL bCheckCaller)
{
    SCM_NOTIFY_CONTEXT *Ctx;
    ULONG_PTR Id = (ULONG_PTR)hNotify;
    ULONG ulPid = bCheckCaller ? NotifyCallerPid() : 0;
    BOOL bFree = FALSE;
    DWORD dwResult;

    if (hNotify == NULL || !g_NotifyInit || (Id & 1) == 0)
        return NOTIFY_FREE_OTHER;

    EnterCriticalSection(&g_NotifyCs);
    Ctx = NotifyFind(Id);
    if (Ctx != NULL && ulPid != 0 && Ctx->ulClientPid != 0 && Ctx->ulClientPid != ulPid)
    {
        /* another process's registration: it is not found for this caller */
        LeaveCriticalSection(&g_NotifyCs);
        return NOTIFY_FREE_OTHER;
    }
    if (Ctx != NULL)
    {
        bFree = NotifyUnlink(Ctx);
        dwResult = NOTIFY_FREE_LIVE;
    }
    else
        dwResult = (Id <= g_NotifyNextId) ? NOTIFY_FREE_GONE : NOTIFY_FREE_OTHER;
    LeaveCriticalSection(&g_NotifyCs);

    if (bFree)
        HeapFree(GetProcessHeap(), 0, Ctx);

    return dwResult;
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
    SCM_NOTIFY_CONTEXT *Ctx;
    ULONG ulPid;
    DWORD dwError;
    BOOL bFree = FALSE;

    if (hNotify == NULL || ppList == NULL || !g_NotifyInit)
        return ERROR_INVALID_HANDLE;

    ulPid = NotifyCallerPid();
    EnterCriticalSection(&g_NotifyCs);
    Ctx = NotifyFind((ULONG_PTR)hNotify);
    if (Ctx == NULL || (ulPid != 0 && Ctx->ulClientPid != 0 && Ctx->ulClientPid != ulPid))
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
