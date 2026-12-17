/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The queue of operations: one runs at a time, each user has at most four pending
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <winerror.h>
#include "appxcore.h"
#include "appxsvc_s.h"

#define MAX_TARGET_UNITS    32767

struct appx_operation
{
    struct appx_operation *next;
    GUID id;
    DWORD kind, options;
    WCHAR *target;
    struct appx_caller caller;
    struct appx_status status;
    BOOL cancel;
    DWORD ended;                /* GetTickCount when it ended */
    LONG waiters;
    HANDLE done;                /* manual reset: set when the operation ended */
};

static CRITICAL_SECTION g_lock;
static CRITICAL_SECTION g_run;  /* held while an operation runs, and by appx_queue_exclusive: one change of the machine state at a time */
static struct appx_operation *g_first, *g_last;
static HANDLE g_wake, g_thread;
static HANDLE g_quit;           /* manual reset: set when the queue stops; every wait ends then */
static BOOL g_started, g_stopping;
static appx_runner g_runner;

const GUID *appx_operation_id(const struct appx_operation *operation) { return &operation->id; }
DWORD appx_operation_kind(const struct appx_operation *operation) { return operation->kind; }
DWORD appx_operation_options(const struct appx_operation *operation) { return operation->options; }
const WCHAR *appx_operation_target(const struct appx_operation *operation) { return operation->target; }
const struct appx_caller *appx_operation_caller(const struct appx_operation *operation) { return &operation->caller; }

void appx_operation_progress(struct appx_operation *operation, DWORD percent)
{
    EnterCriticalSection(&g_lock);
    /* never backwards, never above 100 */
    if (percent > 100) percent = 100;
    if (percent > operation->status.percent) operation->status.percent = percent;
    LeaveCriticalSection(&g_lock);
}

BOOL appx_operation_canceled(const struct appx_operation *operation)
{
    BOOL canceled;

    EnterCriticalSection(&g_lock);
    canceled = operation->cancel;
    LeaveCriticalSection(&g_lock);
    return canceled;
}

static void free_operation(struct appx_operation *op)
{
    appx_caller_free(&op->caller);
    HeapFree(GetProcessHeap(), 0, op->target);
    if (op->done) CloseHandle(op->done);
    HeapFree(GetProcessHeap(), 0, op);
}

static BOOL is_ended(const struct appx_operation *op)
{
    return op->status.state >= APPXSVC_STATE_COMPLETED;
}

/* the lock is held; unlinks and frees operations whose result was kept long enough and that nobody waits for */
static void purge(void)
{
    struct appx_operation **link = &g_first, *op;
    DWORD now = GetTickCount();

    while ((op = *link) != NULL)
    {
        if (is_ended(op) && !op->waiters && now - op->ended >= APPX_RESULT_KEEP_MS)
        {
            *link = op->next;
            free_operation(op);
            continue;
        }
        link = &op->next;
    }
    g_last = NULL;
    for (op = g_first; op; op = op->next) g_last = op;
}

static struct appx_operation *find(const struct appx_caller *caller, const GUID *id)
{
    struct appx_operation *op;

    for (op = g_first; op; op = op->next)
        if (IsEqualGUID(&op->id, id) && EqualSid(op->caller.user, caller->user)) return op;
    return NULL;
}

static DWORD WINAPI worker(PVOID unused)
{
    for (;;)
    {
        struct appx_operation *op;
        DWORD error, extended = 0;

        WaitForSingleObject(g_wake, INFINITE);
        EnterCriticalSection(&g_lock);
        if (g_stopping) { LeaveCriticalSection(&g_lock); return 0; }
        purge();
        for (op = g_first; op && op->status.state != APPXSVC_STATE_QUEUED; op = op->next) ;
        if (!op)
        {
            ResetEvent(g_wake);
            LeaveCriticalSection(&g_lock);
            continue;
        }
        op->status.state = APPXSVC_STATE_PROCESSING;
        LeaveCriticalSection(&g_lock);

        EnterCriticalSection(&g_run);
        error = g_runner(op, &extended);
        LeaveCriticalSection(&g_run);

        EnterCriticalSection(&g_lock);
        op->status.error = error;
        op->status.extended = extended;
        if (error == ERROR_SUCCESS)
        {
            op->status.state = APPXSVC_STATE_COMPLETED;
            op->status.percent = 100;
        }
        else if (error == ERROR_INSTALL_CANCEL || (op->cancel && error != ERROR_SUCCESS))
        {
            op->status.state = APPXSVC_STATE_CANCELED;
            op->status.error = ERROR_INSTALL_CANCEL;
        }
        else
            op->status.state = APPXSVC_STATE_ERROR;
        op->ended = GetTickCount();
        SetEvent(op->done);
        LeaveCriticalSection(&g_lock);
    }
}

DWORD appx_queue_start(appx_runner runner)
{
    if (g_started) return ERROR_ALREADY_EXISTS;
    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_run);
    g_runner = runner;
    g_stopping = FALSE;
    g_first = g_last = NULL;
    g_wake = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_wake) return GetLastError();
    g_quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_quit)
    {
        DWORD error = GetLastError();

        CloseHandle(g_wake);
        return error;
    }
    g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (!g_thread)
    {
        DWORD error = GetLastError();

        CloseHandle(g_wake);
        CloseHandle(g_quit);
        return error;
    }
    g_started = TRUE;
    return ERROR_SUCCESS;
}

void appx_queue_quiesce(void)
{
    struct appx_operation *op;

    if (!g_started) return;
    EnterCriticalSection(&g_lock);
    g_stopping = TRUE;
    /* what is queued ends canceled; what runs is asked to stop; every Wait returns */
    for (op = g_first; op; op = op->next)
    {
        op->cancel = TRUE;
        if (op->status.state == APPXSVC_STATE_QUEUED)
        {
            op->status.state = APPXSVC_STATE_CANCELED;
            op->status.error = ERROR_INSTALL_CANCEL;
            op->ended = GetTickCount();
            SetEvent(op->done);
        }
    }
    SetEvent(g_quit);
    SetEvent(g_wake);
    LeaveCriticalSection(&g_lock);
}

void appx_queue_stop(void)
{
    struct appx_operation *op, *next;
    DWORD i, waiters;

    if (!g_started) return;
    appx_queue_quiesce();
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread);
    CloseHandle(g_wake);
    /* a caller still inside appx_queue_wait holds an operation: it returns at once now (g_quit), and nothing is freed
     * under it. The service waits for its RPC calls before it gets here; this covers callers in the same process. */
    for (i = 0; i < 700; i++)
    {
        EnterCriticalSection(&g_lock);
        for (waiters = 0, op = g_first; op; op = op->next) waiters += op->waiters;
        LeaveCriticalSection(&g_lock);
        if (!waiters) break;
        Sleep(100);
    }
    CloseHandle(g_quit);
    for (op = g_first; op; op = next)
    {
        next = op->next;
        free_operation(op);
    }
    g_first = g_last = NULL;
    g_started = FALSE;
    DeleteCriticalSection(&g_run);
    DeleteCriticalSection(&g_lock);
}

/* Runs FN under the lock the queue's operations run under: a change of the machine state made outside the queue (the machine part
 * of the per-logon function, a user's report) never interleaves with an operation. It waits for the operation that runs; the RPC
 * calls end before the queue stops (service_main), so the lock is there for every caller. */
DWORD appx_queue_exclusive(DWORD (*fn)(void *context), void *context)
{
    BOOL stopping;
    DWORD error;

    if (!g_started) return ERROR_SERVICE_NOT_ACTIVE;
    EnterCriticalSection(&g_run);
    EnterCriticalSection(&g_lock);
    stopping = g_stopping;
    LeaveCriticalSection(&g_lock);
    error = stopping ? ERROR_SERVICE_NOT_ACTIVE : fn(context);
    LeaveCriticalSection(&g_run);
    return error;
}

DWORD appx_queue_begin(const struct appx_caller *caller, DWORD kind, DWORD options, const WCHAR *target, GUID *id,
                       DWORD *extended)
{
    struct appx_operation *op, *other;
    DWORD pending = 0, pending_all = 0, kept = 0, length, size;

    *extended = 0;
    memset(id, 0, sizeof(*id));
    if (kind < APPXSVC_OP_ADD || kind > APPXSVC_OP_REMOVE_ALL_USERS) return ERROR_INVALID_PARAMETER;
    for (length = 0; target && length <= MAX_TARGET_UNITS && target[length]; length++) ;
    if (!target || !length || length > MAX_TARGET_UNITS) return ERROR_INVALID_PARAMETER;
    if (!appx_caller_may(caller, kind)) return ERROR_ACCESS_DENIED;

    op = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*op));
    if (!op) return ERROR_OUTOFMEMORY;
    op->kind = kind;
    op->options = options;
    op->target = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    op->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    size = GetLengthSid(caller->user);
    op->caller.user = HeapAlloc(GetProcessHeap(), 0, size);
    if (!op->target || !op->done || !op->caller.user || UuidCreate(&op->id) == RPC_S_UUID_NO_ADDRESS ||
        !DuplicateHandle(GetCurrentProcess(), caller->token, GetCurrentProcess(), &op->caller.token, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        op->caller.token = NULL;
        free_operation(op);
        return ERROR_OUTOFMEMORY;
    }
    memcpy(op->target, target, length * sizeof(WCHAR));
    op->target[length] = 0;
    CopySid(size, op->caller.user, caller->user);
    op->caller.administrator = caller->administrator;
    op->caller.admin_account = caller->admin_account;
    op->status.state = APPXSVC_STATE_QUEUED;

    EnterCriticalSection(&g_lock);
    if (g_stopping) { LeaveCriticalSection(&g_lock); free_operation(op); return ERROR_SERVICE_NOT_ACTIVE; }
    for (other = g_first; other; other = other->next)
    {
        if (!is_ended(other)) pending_all++;
        if (EqualSid(other->caller.user, caller->user))
        {
            if (!is_ended(other)) pending++;
            else kept++;
        }
    }
    /* the results a user keeps are bounded too: else Begin and Cancel in a loop would pile up operations (a copy of the
     * caller's token, an event, up to 64 KB of target each) for ten minutes. The oldest result nobody waits for goes. */
    while (kept >= APPX_MAX_KEPT_PER_USER)
    {
        struct appx_operation **link;

        for (link = &g_first; *link; link = &(*link)->next)
            if (is_ended(*link) && !(*link)->waiters && EqualSid((*link)->caller.user, caller->user)) break;
        if (!*link) break;
        other = *link;
        *link = other->next;
        free_operation(other);
        kept--;
        g_last = NULL;
        for (other = g_first; other; other = other->next) g_last = other;
    }
    if (pending >= APPX_MAX_PENDING_PER_USER || pending_all >= APPX_MAX_PENDING_GLOBAL || kept >= APPX_MAX_KEPT_PER_USER)
    {
        LeaveCriticalSection(&g_lock);
        free_operation(op);
        *extended = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        return ERROR_INSTALL_FAILED;
    }
    if (g_last) g_last->next = op; else g_first = op;
    g_last = op;
    *id = op->id;
    SetEvent(g_wake);
    LeaveCriticalSection(&g_lock);
    return ERROR_SUCCESS;
}

DWORD appx_queue_wait(const struct appx_caller *caller, const GUID *id, DWORD timeout_ms, struct appx_status *status)
{
    struct appx_operation *op;
    HANDLE done;

    HANDLE waits[2];

    EnterCriticalSection(&g_lock);
    if (g_stopping) { LeaveCriticalSection(&g_lock); return ERROR_SERVICE_NOT_ACTIVE; }
    op = find(caller, id);
    if (!op) { LeaveCriticalSection(&g_lock); return ERROR_NOT_FOUND; }
    if (timeout_ms)
    {
        struct appx_operation *other;
        DWORD waits = 0;

        /* a wait holds an RPC thread for up to a minute: one user cannot hold them all */
        for (other = g_first; other; other = other->next)
            if (other->waiters && EqualSid(other->caller.user, caller->user)) waits += other->waiters;
        if (waits >= APPX_MAX_WAITS_PER_USER) { LeaveCriticalSection(&g_lock); return ERROR_NOT_ENOUGH_QUOTA; }
    }
    op->waiters++;
    done = op->done;
    LeaveCriticalSection(&g_lock);

    waits[0] = done;
    waits[1] = g_quit;
    WaitForMultipleObjects(2, waits, FALSE, timeout_ms);

    EnterCriticalSection(&g_lock);
    *status = op->status;
    op->waiters--;
    LeaveCriticalSection(&g_lock);
    return ERROR_SUCCESS;
}

DWORD appx_queue_cancel(const struct appx_caller *caller, const GUID *id)
{
    struct appx_operation *op;

    EnterCriticalSection(&g_lock);
    if (g_stopping) { LeaveCriticalSection(&g_lock); return ERROR_SERVICE_NOT_ACTIVE; }
    op = find(caller, id);
    if (!op) { LeaveCriticalSection(&g_lock); return ERROR_NOT_FOUND; }
    if (!is_ended(op))
    {
        op->cancel = TRUE;
        if (op->status.state == APPXSVC_STATE_QUEUED)
        {
            op->status.state = APPXSVC_STATE_CANCELED;
            op->status.error = ERROR_INSTALL_CANCEL;
            op->ended = GetTickCount();
            SetEvent(op->done);
        }
    }
    LeaveCriticalSection(&g_lock);
    return ERROR_SUCCESS;
}

DWORD appx_queue_held(const struct appx_caller *caller)
{
    struct appx_operation *op;
    DWORD held = 0;

    EnterCriticalSection(&g_lock);
    for (op = g_first; op; op = op->next)
        if (EqualSid(op->caller.user, caller->user)) held++;
    LeaveCriticalSection(&g_lock);
    return held;
}

DWORD appx_queue_pending(void)
{
    struct appx_operation *op;
    DWORD pending = 0;

    EnterCriticalSection(&g_lock);
    for (op = g_first; op; op = op->next)
        if (!is_ended(op)) pending++;
    LeaveCriticalSection(&g_lock);
    return pending;
}
