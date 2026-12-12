/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The queue of the deployment service: one operation at a time, four pending per user, cancel, results
 *              that only their owner reads
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include "appxcore.h"
#include "appxsvc_c.h"

static HANDLE g_gate;           /* operations wait here until the test opens it */
static volatile LONG g_running, g_max_running, g_runs;
static DWORD g_order[16];

static DWORD runner(struct appx_operation *operation, DWORD *extended)
{
    LONG now = InterlockedIncrement(&g_running);
    DWORD i;

    if (now > g_max_running) g_max_running = now;
    i = InterlockedIncrement(&g_runs) - 1;
    if (i < 16) g_order[i] = appx_operation_kind(operation);
    appx_operation_progress(operation, 10);
    appx_operation_progress(operation, 5);          /* never backwards */
    while (WaitForSingleObject(g_gate, 10) == WAIT_TIMEOUT)
        if (appx_operation_canceled(operation)) { InterlockedDecrement(&g_running); return ERROR_INSTALL_CANCEL; }
    InterlockedDecrement(&g_running);
    if (!wcscmp(appx_operation_target(operation), L"fail"))
    {
        *extended = 0x80004005;
        return ERROR_INSTALL_FAILED;
    }
    return ERROR_SUCCESS;
}

/* a caller that waits a minute for an operation while the queue stops */
struct waiter
{
    const struct appx_caller *Caller;
    const GUID *Id;
    DWORD Error;
};

static DWORD WINAPI WaitThread(PVOID Param)
{
    struct waiter *W = Param;
    struct appx_status Status;

    W->Error = appx_queue_wait(W->Caller, W->Id, 60000, &Status);
    return 0;
}

static struct appx_caller MakeCaller(HANDLE Token)
{
    struct appx_caller Caller;

    ok(appx_caller_from_token(Token, &Caller) == ERROR_SUCCESS, "no caller\n");
    return Caller;
}

START_TEST(AppxQueue)
{
    HANDLE Self;
    struct appx_caller A, B;
    GUID Ids[8], Unknown = { 1, 2, 3, { 4, 5, 6, 7, 8, 9, 10, 11 } };
    GUID Id;
    struct appx_status Status;
    DWORD Error, Extended, i;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Self))
    {
        skip("no process token\n");
        return;
    }
    g_gate = CreateEventW(NULL, TRUE, FALSE, NULL);
    Error = appx_queue_start(runner);
    ok(Error == ERROR_SUCCESS, "appx_queue_start: %lu\n", Error);
    if (Error) return;
    A = MakeCaller(Self);

    /* argument rows */
    Error = appx_queue_begin(&A, 0, 0, L"x", &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "kind 0: %lu\n", Error);
    Error = appx_queue_begin(&A, 8, 0, L"x", &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "kind 8: %lu\n", Error);
    Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, NULL, &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "no target: %lu\n", Error);
    Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, L"", &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "empty target: %lu\n", Error);
    {
        static WCHAR Long[40000];

        for (i = 0; i < _countof(Long) - 1; i++) Long[i] = L'a';
        Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, Long, &Id, &Extended);
        ok(Error == ERROR_INVALID_PARAMETER, "a target of 40000 units: %lu\n", Error);
    }
    ok(appx_queue_pending() == 0, "pending after refusals: %lu\n", appx_queue_pending());

    /* four operations of one user: one runs, three wait; the fifth is refused at once */
    for (i = 0; i < 4; i++)
    {
        static const DWORD Kinds[4] = { APPXSVC_OP_ADD, APPXSVC_OP_STAGE, APPXSVC_OP_REGISTER, APPXSVC_OP_REMOVE };

        Error = appx_queue_begin(&A, Kinds[i], 0, i == 1 ? L"fail" : L"x", &Ids[i], &Extended);
        ok(Error == ERROR_SUCCESS, "operation %lu: %lu\n", i, Error);
    }
    Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, L"x", &Id, &Extended);
    ok(Error == ERROR_INSTALL_FAILED && Extended == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), "the fifth: %lu, %lx\n", Error, Extended);
    ok(appx_queue_pending() == 4, "pending: %lu\n", appx_queue_pending());

    /* the first is running, the second waits: Wait with a short time gives Processing / Queued */
    Sleep(200);
    ok(appx_queue_wait(&A, &Ids[0], 0, &Status) == ERROR_SUCCESS, "wait\n");
    ok(Status.state == APPXSVC_STATE_PROCESSING, "the first: state %lu\n", Status.state);
    ok(Status.percent == 10, "the first: percent %lu\n", Status.percent);
    ok(appx_queue_wait(&A, &Ids[1], 0, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_QUEUED, "the second: state %lu\n", Status.state);
    ok(g_max_running == 1, "%ld operations at once\n", g_max_running);

    /* cancel a queued one: it ends at once and never runs */
    ok(appx_queue_cancel(&A, &Ids[2]) == ERROR_SUCCESS, "cancel\n");
    ok(appx_queue_wait(&A, &Ids[2], 0, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_CANCELED, "canceled: state %lu\n", Status.state);
    ok(Status.error == ERROR_INSTALL_CANCEL, "canceled: error %lu\n", Status.error);

    /* an operation that does not exist, and one that is asked for by a wrong id */
    Error = appx_queue_wait(&A, &Unknown, 0, &Status);
    ok(Error == ERROR_NOT_FOUND, "unknown id: %lu\n", Error);
    Error = appx_queue_cancel(&A, &Unknown);
    ok(Error == ERROR_NOT_FOUND, "cancel of an unknown id: %lu\n", Error);

    /* open the gate: 0 completes, 1 fails with its code, 3 completes; 2 never ran */
    SetEvent(g_gate);
    ok(appx_queue_wait(&A, &Ids[0], 20000, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_COMPLETED && Status.percent == 100,
       "the first: state %lu percent %lu\n", Status.state, Status.percent);
    ok(appx_queue_wait(&A, &Ids[1], 20000, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_ERROR &&
       Status.error == ERROR_INSTALL_FAILED && Status.extended == 0x80004005, "the second: %lu, %lu, %lx\n", Status.state, Status.error, Status.extended);
    ok(appx_queue_wait(&A, &Ids[3], 20000, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_COMPLETED, "the fourth: state %lu\n", Status.state);
    ok(g_runs == 3, "%ld operations ran\n", g_runs);
    ok(g_order[0] == APPXSVC_OP_ADD && g_order[1] == APPXSVC_OP_STAGE && g_order[2] == APPXSVC_OP_REMOVE, "run order %lu %lu %lu\n", g_order[0], g_order[1], g_order[2]);
    ok(appx_queue_pending() == 0, "pending at the end: %lu\n", appx_queue_pending());

    /* the slot is free again */
    Error = appx_queue_begin(&A, APPXSVC_OP_REMOVE, 0, L"x", &Id, &Extended);
    ok(Error == ERROR_SUCCESS, "after the end: %lu\n", Error);
    ok(appx_queue_wait(&A, &Id, 20000, &Status) == ERROR_SUCCESS && Status.state == APPXSVC_STATE_COMPLETED, "state %lu\n", Status.state);

    /* an operation that needs an administrator, from one who is none */
    {
        HANDLE Filtered;
        SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
        PSID Admins;
        SID_AND_ATTRIBUTES Disable;

        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);
        Disable.Sid = Admins;
        Disable.Attributes = 0;
        if (CreateRestrictedToken(Self, 0, 1, &Disable, 0, NULL, 0, NULL, &Filtered))
        {
            B = MakeCaller(Filtered);
            Error = appx_queue_begin(&B, APPXSVC_OP_PROVISION, 0, L"x", &Id, &Extended);
            ok(Error == ERROR_ACCESS_DENIED, "provision by a caller that is no administrator: %lu\n", Error);
            Error = appx_queue_begin(&B, APPXSVC_OP_ADD, 0, L"x", &Id, &Extended);
            ok(Error == ERROR_SUCCESS, "add by the same: %lu\n", Error);
            /* the result is the owner's: the same user SID reads it, which this token has too, so only the unknown id row above
             * covers the other-user case in this process */
            appx_queue_wait(&B, &Id, 20000, &Status);
            appx_caller_free(&B);
            CloseHandle(Filtered);
        }
        FreeSid(Admins);
    }

    /* Begin and Cancel in a loop (any user can): every Begin is taken, and what the queue holds for the user stays bounded,
     * the oldest results going first */
    {
        DWORD Taken = 0;

        for (i = 0; i < 100; i++)
        {
            Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, L"x", &Id, &Extended);
            if (Error != ERROR_SUCCESS) continue;
            Taken++;
            appx_queue_cancel(&A, &Id);
            appx_queue_wait(&A, &Id, 20000, &Status);
        }
        ok(Taken == 100, "%lu of 100 taken\n", Taken);
        ok(appx_queue_held(&A) <= APPX_MAX_KEPT_PER_USER + APPX_MAX_PENDING_PER_USER, "the queue holds %lu operations of the user\n",
           appx_queue_held(&A));
    }

    /* the queue is bounded for all users together: users with sids of their own take four each and the thirty-third is refused;
     * the one running holds the others, so the gate stays closed */
    {
        struct appx_caller U[10];
        DWORD n, Taken = 0, Refused = 0;
        GUID Mark[APPX_MAX_PENDING_GLOBAL + 8];
        BYTE Sid[10][SECURITY_MAX_SID_SIZE];
        SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };

        ResetEvent(g_gate);
        for (n = 0; n < _countof(U); n++)
        {
            DWORD Size = sizeof(Sid[n]);

            U[n] = A;
            ok(CreateWellKnownSid(WinNullSid, NULL, Sid[n], &Size), "sid\n");
            /* a SID of its own per user: S-1-5-21-1-2-3-(1000 + n) */
            ((PISID)Sid[n])->IdentifierAuthority = Nt;
            ((PISID)Sid[n])->SubAuthorityCount = 5;
            ((PISID)Sid[n])->SubAuthority[0] = 21;
            ((PISID)Sid[n])->SubAuthority[1] = 4242;
            ((PISID)Sid[n])->SubAuthority[2] = 4243;
            ((PISID)Sid[n])->SubAuthority[3] = 4244;
            ((PISID)Sid[n])->SubAuthority[4] = 1000 + n;
            U[n].user = (PSID)Sid[n];
            U[n].administrator = FALSE;
        }
        for (n = 0; n < _countof(U); n++)
            for (i = 0; i < APPX_MAX_PENDING_PER_USER; i++)
            {
                Error = appx_queue_begin(&U[n], APPXSVC_OP_ADD, 0, L"x", &Mark[Taken], &Extended);
                if (Error == ERROR_SUCCESS) Taken++;
                else
                {
                    Refused++;
                    ok(Error == ERROR_INSTALL_FAILED && Extended == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), "refused with %lu, %lx\n", Error, Extended);
                }
            }
        ok(Taken == APPX_MAX_PENDING_GLOBAL && Refused == _countof(U) * APPX_MAX_PENDING_PER_USER - APPX_MAX_PENDING_GLOBAL,
           "taken %lu, refused %lu\n", Taken, Refused);
        ok(appx_queue_pending() == APPX_MAX_PENDING_GLOBAL, "pending %lu\n", appx_queue_pending());
        /* the user that is already served is refused too, by the global bound */
        Error = appx_queue_begin(&A, APPXSVC_OP_ADD, 0, L"x", &Id, &Extended);
        ok(Error == ERROR_INSTALL_FAILED, "a user with nothing pending, queue full: %lu\n", Error);

        /* one user cannot hold all the RPC threads with waits: eight wait, the ninth is refused at once, a poll still works */
        {
            struct waiter W[APPX_MAX_WAITS_PER_USER];
            HANDLE T[APPX_MAX_WAITS_PER_USER];
            struct appx_status St;

            for (n = 0; n < APPX_MAX_WAITS_PER_USER; n++)
            {
                W[n].Caller = &U[0];
                W[n].Id = &Mark[3];         /* U[0]s last, still queued behind the running one */
                W[n].Error = 0xFFFF;
                T[n] = CreateThread(NULL, 0, WaitThread, &W[n], 0, NULL);
            }
            Sleep(500);
            Error = appx_queue_wait(&U[0], &Mark[3], 5000, &St);
            ok(Error == ERROR_NOT_ENOUGH_QUOTA, "the ninth wait: %lu\n", Error);
            Error = appx_queue_wait(&U[0], &Mark[3], 0, &St);
            ok(Error == ERROR_SUCCESS && St.state == APPXSVC_STATE_QUEUED, "a poll: %lu, state %lu\n", Error, St.state);
            Error = appx_queue_wait(&U[1], &Mark[7], 0, &St);
            ok(Error == ERROR_SUCCESS || Error == ERROR_NOT_FOUND, "another user polls: %lu\n", Error);
            /* the end of the operation lets the eight go */
            appx_queue_cancel(&U[0], &Mark[3]);
            for (n = 0; n < APPX_MAX_WAITS_PER_USER; n++)
            {
                ok(WaitForSingleObject(T[n], 20000) == WAIT_OBJECT_0 && W[n].Error == ERROR_SUCCESS, "waiter %lu: %lu\n", n, W[n].Error);
                CloseHandle(T[n]);
            }
        }
        for (n = 0; n < Taken; n++) appx_queue_cancel(&A, &Mark[n]);   /* not theirs: refused as not found */
        for (n = 0; n < _countof(U); n++)
            for (i = 0; i < Taken; i++) appx_queue_cancel(&U[n], &Mark[i]);
        for (n = 0; n < 200 && appx_queue_pending(); n++) Sleep(100);
        ok(appx_queue_pending() == 0, "pending after the cancels: %lu\n", appx_queue_pending());
    }

    /* stopping with work in the queue: what waits ends canceled, what runs is asked to stop, and a caller waiting for an
     * operation returns at once instead of holding it while it is freed */
    ResetEvent(g_gate);
    for (i = 0; i < 3; i++)
        appx_queue_begin(&A, APPXSVC_OP_ADD, 0, L"x", &Ids[i], &Extended);
    Sleep(100);
    {
        struct waiter W = { &A, &Ids[0] };
        HANDLE Thread = CreateThread(NULL, 0, WaitThread, &W, 0, NULL);
        DWORD Start;

        Sleep(200);
        Start = GetTickCount();
        appx_queue_stop();
        ok(GetTickCount() - Start < 10000, "stop took %lu ms\n", GetTickCount() - Start);
        ok(Thread && WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the waiting caller did not return\n");
        ok(W.Error == ERROR_SUCCESS, "the waiting caller: %lu\n", W.Error);
        if (Thread) CloseHandle(Thread);
    }
    ok(1, "stopped\n");
    appx_caller_free(&A);
    CloseHandle(g_gate);
    CloseHandle(Self);
}
