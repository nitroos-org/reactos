/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Closing a request or websocket handle from another thread while a call is blocked in it, in a busy process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * WinHttpCloseBlocked: worker threads block in WinHttpReceiveResponse (the server reads the request and answers nothing)
 * or in WinHttpReadData (the server sends the headers and holds the body). For each call, a closer thread closes the
 * request handle after a random 2-40 ms. Every blocked call must return within 5 s of the close.
 * WinHttpCloseBlockedWebSocket: the same for an async websocket. A WinHttpWebSocketReceive is pending (the server sends
 * no frame), and the websocket handle is closed. Its HANDLE_CLOSING notification (sent once the receive has ended)
 * must come within 5 s.
 * Both tests keep the process busy while they run:
 * - two churn threads allocate and free heap blocks of many sizes filled with 0xff, so the memory of a freed object
 *   is soon reused;
 * - a bystander thread on its own session sends GET /ok in a loop, and every one of those requests must succeed.
 * A socket that is freed under a call in flight shows up as a crash, a call that never returns, or a bystander that
 * stops getting answers. WINHTTP_CLOSE_SECONDS sets the duration of each test (default 30).
 */

#include <winsock2.h>
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>

#define OK_REPLY    "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"
#define HEAD_REPLY  "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n"
#define WS_REPLY    "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n" \
                    "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n"
#define HOLD_MS     20000   /* how long the server holds a connection it does not answer */
#define RETURN_MS   5000    /* how long a blocked call may take to return after its handle is closed */
#define WORKERS     6

static SOCKET listen_sock = INVALID_SOCKET;
static USHORT server_port;
static HANDLE server_thread;
static volatile LONG server_stop;
static volatile LONG stop_all, churn_stop;
static volatile LONG not_ended, ended, bystander_done, bystander_bad;

static unsigned int rnd(unsigned int *seed)
{
    *seed = *seed * 1103515245u + 12345u;
    return (*seed >> 16) & 0x7fff;
}

static DWORD test_seconds(void)
{
    char buf[16];
    DWORD n = GetEnvironmentVariableA("WINHTTP_CLOSE_SECONDS", buf, sizeof(buf));
    int v = (n && n < sizeof(buf)) ? atoi(buf) : 0;
    return v > 0 ? v : 30;
}

/* ---- the server ---- */

static void hold(SOCKET s)
{
    DWORD tmo = HOLD_MS;
    char c;

    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
    while (recv(s, &c, 1, 0) > 0) ;   /* until the client goes, or HOLD_MS */
}

static DWORD WINAPI conn_thread(void *param)
{
    SOCKET s = (SOCKET)(ULONG_PTR)param;
    char buf[4096], path[32] = "";
    int have = 0;
    DWORD tmo = 5000;

    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
    while (have < (int)sizeof(buf) - 1)
    {
        int n = recv(s, buf + have, sizeof(buf) - 1 - have, 0);
        if (n <= 0) goto out;
        have += n;
        buf[have] = 0;
        if (strstr(buf, "\r\n\r\n")) break;
    }
    sscanf(buf, "%*s %31s", path);
    if (!strcmp(path, "/nohead"))
        hold(s);
    else if (!strcmp(path, "/nobody"))
    {
        send(s, HEAD_REPLY, (int)strlen(HEAD_REPLY), 0);
        hold(s);
    }
    else if (!strcmp(path, "/ws"))
    {
        send(s, WS_REPLY, (int)strlen(WS_REPLY), 0);
        hold(s);
    }
    else
        send(s, OK_REPLY, (int)strlen(OK_REPLY), 0);
out:
    closesocket(s);
    return 0;
}

static DWORD WINAPI server_proc(void *param)
{
    while (!server_stop)
    {
        fd_set set;
        struct timeval tv = { 0, 100000 };
        SOCKET c;
        HANDLE t;

        FD_ZERO(&set);
        FD_SET(listen_sock, &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        if ((c = accept(listen_sock, NULL, NULL)) == INVALID_SOCKET) continue;
        if ((t = CreateThread(NULL, 0, conn_thread, (void *)(ULONG_PTR)c, 0, NULL))) CloseHandle(t);
        else closesocket(c);
    }
    return 0;
}

static BOOL start_server(void)
{
    WSADATA wsa;
    struct sockaddr_in addr = {0};
    int len = sizeof(addr);

    WSAStartup(MAKEWORD(2, 2), &wsa);
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listen_sock, (struct sockaddr *)&addr, sizeof(addr)) || listen(listen_sock, 128) ||
        getsockname(listen_sock, (struct sockaddr *)&addr, &len))
    {
        ok(0, "the local server could not start: %d\n", WSAGetLastError());
        return FALSE;
    }
    server_port = ntohs(addr.sin_port);
    server_stop = 0;
    server_thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    return TRUE;
}

static void stop_server(void)
{
    server_stop = 1;
    WaitForSingleObject(server_thread, 5000);
    CloseHandle(server_thread);
    closesocket(listen_sock);
    WSACleanup();
}

/* ---- the busy part of the process ---- */

static DWORD WINAPI churn_thread(void *param)
{
    void *blocks[64] = {0};
    unsigned int seed = (unsigned int)(ULONG_PTR)param, i;

    while (!churn_stop)
    {
        i = rnd(&seed) % 64;
        if (blocks[i]) HeapFree(GetProcessHeap(), 0, blocks[i]);
        if ((blocks[i] = HeapAlloc(GetProcessHeap(), 0, 32 + (rnd(&seed) % 64) * 32)))
            memset(blocks[i], 0xff, HeapSize(GetProcessHeap(), 0, blocks[i]));
        if (!(rnd(&seed) % 64)) Sleep(1);
    }
    for (i = 0; i < 64; i++) if (blocks[i]) HeapFree(GetProcessHeap(), 0, blocks[i]);
    return 0;
}

static DWORD WINAPI bystander_thread(void *param)
{
    HINTERNET ses = WinHttpOpen(L"bystander", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0), con;

    if (!ses || !(con = WinHttpConnect(ses, L"127.0.0.1", server_port, 0)))
    {
        InterlockedIncrement(&bystander_bad);
        if (ses) WinHttpCloseHandle(ses);
        return 0;
    }
    WinHttpSetTimeouts(ses, 10000, 10000, 10000, 10000);
    while (!stop_all)
    {
        HINTERNET req = WinHttpOpenRequest(con, L"GET", L"/ok", NULL, NULL, NULL, 0);
        char buf[16];
        DWORD got = 0;
        BOOL good = FALSE;

        if (req && WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(req, NULL) &&
            WinHttpReadData(req, buf, sizeof(buf), &got))
            good = got == 2 && !memcmp(buf, "ok", 2);
        if (req) WinHttpCloseHandle(req);
        InterlockedIncrement(&bystander_done);
        if (!good)
        {
            InterlockedIncrement(&bystander_bad);
            trace("bystander request %ld failed: error %lu\n", bystander_done, GetLastError());
        }
    }
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return 0;
}

static void start_busy(HANDLE *churn, HANDLE *bystander)
{
    stop_all = churn_stop = 0;
    not_ended = ended = bystander_done = bystander_bad = 0;
    churn[0] = CreateThread(NULL, 0, churn_thread, (void *)4711, 0, NULL);
    churn[1] = CreateThread(NULL, 0, churn_thread, (void *)815, 0, NULL);
    *bystander = CreateThread(NULL, 0, bystander_thread, NULL, 0, NULL);
}

static void stop_busy(HANDLE *churn, HANDLE bystander)
{
    stop_all = 1;
    ok(WaitForSingleObject(bystander, 30000) == WAIT_OBJECT_0, "the bystander thread did not end\n");
    churn_stop = 1;
    WaitForMultipleObjects(2, churn, TRUE, 5000);
    CloseHandle(churn[0]);
    CloseHandle(churn[1]);
    CloseHandle(bystander);
    ok(bystander_done > 0, "the bystander sent nothing\n");
    ok(bystander_bad == 0, "%ld of %ld requests of the bystander failed\n", bystander_bad, bystander_done);
}

/* ---- WinHttpCloseBlocked ---- */

struct worker
{
    HINTERNET connect;
    unsigned int seed;
    HINTERNET request;          /* the handle the closer closes */
    HANDLE ready, returned;     /* worker -> closer: about to block / the call returned */
    DWORD end;                  /* GetTickCount after which no new call starts */
};

static DWORD WINAPI blocked_worker(void *param)
{
    struct worker *w = param;

    while (!stop_all && (LONG)(GetTickCount() - w->end) < 0)
    {
        BOOL body = rnd(&w->seed) & 1;
        char buf[64];
        DWORD got;

        w->request = WinHttpOpenRequest(w->connect, L"GET", body ? L"/nobody" : L"/nohead", NULL, NULL, NULL, 0);
        if (!w->request) { Sleep(10); continue; }
        SetEvent(w->ready);
        /* blocks until the handle is closed (or the server gives up after HOLD_MS) */
        if (WinHttpSendRequest(w->request, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(w->request, NULL) && body)
            WinHttpReadData(w->request, buf, sizeof(buf), &got);
        SetEvent(w->returned);
    }
    w->request = NULL;
    SetEvent(w->ready);   /* a NULL request tells the closer that the worker is done */
    return 0;
}

static DWORD WINAPI blocked_closer(void *param)
{
    struct worker *w = param;

    for (;;)
    {
        HINTERNET request;

        WaitForSingleObject(w->ready, INFINITE);
        if (!(request = w->request)) break;
        Sleep(2 + rnd(&w->seed) % 39);
        WinHttpCloseHandle(request);
        if (WaitForSingleObject(w->returned, RETURN_MS) == WAIT_TIMEOUT)
        {
            /* the first one is enough: the call stays blocked until the server lets it go */
            if (InterlockedIncrement(&not_ended) == 1)
                trace("a blocked call did not return within %u ms of the close of its handle\n", RETURN_MS);
            stop_all = 1;
            WaitForSingleObject(w->returned, HOLD_MS + 10000);
            break;
        }
        InterlockedIncrement(&ended);
    }
    return 0;
}

START_TEST(WinHttpCloseBlocked)
{
    struct worker w[WORKERS];
    HANDLE threads[2 * WORKERS], churn[2], bystander;
    HINTERNET session;
    DWORD seconds = test_seconds(), handles_before = 0, handles_after = 0, start;
    int i;

    if (!start_server()) return;
    session = WinHttpOpen(L"closeblocked", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    if (!session) { stop_server(); return; }
    WinHttpSetTimeouts(session, 0, 0, 0, 0);   /* infinite: only the close may end a call */
    GetProcessHandleCount(GetCurrentProcess(), &handles_before);
    start_busy(churn, &bystander);
    start = GetTickCount();
    for (i = 0; i < WORKERS; i++)
    {
        w[i].connect = WinHttpConnect(session, L"127.0.0.1", server_port, 0);
        w[i].seed = 1234 + i * 77;
        w[i].request = NULL;
        w[i].ready = CreateEventW(NULL, FALSE, FALSE, NULL);
        w[i].returned = CreateEventW(NULL, FALSE, FALSE, NULL);
        w[i].end = start + seconds * 1000;
        threads[2 * i] = CreateThread(NULL, 0, blocked_worker, &w[i], 0, NULL);
        threads[2 * i + 1] = CreateThread(NULL, 0, blocked_closer, &w[i], 0, NULL);
    }
    for (i = 0; i < 2 * WORKERS; i++)
    {
        ok(WaitForSingleObject(threads[i], seconds * 1000 + HOLD_MS + 30000) == WAIT_OBJECT_0,
           "thread %d did not end\n", i);
        CloseHandle(threads[i]);
    }
    stop_busy(churn, bystander);
    for (i = 0; i < WORKERS; i++)
    {
        WinHttpCloseHandle(w[i].connect);
        CloseHandle(w[i].ready);
        CloseHandle(w[i].returned);
    }
    WinHttpCloseHandle(session);
    GetProcessHandleCount(GetCurrentProcess(), &handles_after);
    trace("%lu seconds: %ld blocked calls ended by a close, %ld bystander requests, handles %lu -> %lu\n",
          (GetTickCount() - start) / 1000, ended, bystander_done, handles_before, handles_after);
    ok(not_ended == 0, "%ld blocked calls did not return after their handle was closed\n", not_ended);
    ok(ended > 0, "no blocked call was ended by a close\n");
    stop_server();
}

/* ---- WinHttpCloseBlockedWebSocket ---- */

struct ws_round
{
    HINTERNET request, websocket;
    HANDLE sent, headers, ws_closed, req_closed;
    volatile LONG failed;
    char buf[64];
};

static void CALLBACK ws_callback(HINTERNET handle, DWORD_PTR context, DWORD status, void *info, DWORD len)
{
    struct ws_round *r = (struct ws_round *)context;

    if (!r) return;
    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        SetEvent(r->sent);
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        SetEvent(r->headers);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        if (handle == r->request)
        {
            r->failed = 1;
            SetEvent(r->sent);
            SetEvent(r->headers);
        }
        break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        SetEvent(handle == r->request ? r->req_closed : r->ws_closed);
        break;
    }
}

struct ws_worker
{
    HINTERNET connect;
    unsigned int seed;
    DWORD end;
};

static DWORD WINAPI ws_worker_thread(void *param)
{
    struct ws_worker *w = param;

    while (!stop_all && (LONG)(GetTickCount() - w->end) < 0)
    {
        struct ws_round *r = calloc(1, sizeof(*r));
        BOOL leak = FALSE;

        if (!r) break;
        r->sent = CreateEventW(NULL, FALSE, FALSE, NULL);
        r->headers = CreateEventW(NULL, FALSE, FALSE, NULL);
        r->ws_closed = CreateEventW(NULL, TRUE, FALSE, NULL);
        r->req_closed = CreateEventW(NULL, TRUE, FALSE, NULL);
        r->request = WinHttpOpenRequest(w->connect, L"GET", L"/ws", NULL, NULL, NULL, 0);
        if (!r->request) goto next;
        WinHttpSetOption(r->request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
        if (!WinHttpSendRequest(r->request, NULL, 0, NULL, 0, 0, (DWORD_PTR)r) ||
            WaitForSingleObject(r->sent, 10000) || r->failed ||
            !WinHttpReceiveResponse(r->request, NULL) || WaitForSingleObject(r->headers, 10000) || r->failed)
        {
            WinHttpCloseHandle(r->request);
            leak = TRUE;   /* a late notification may still use the round */
            goto next;
        }
        r->websocket = WinHttpWebSocketCompleteUpgrade(r->request, (DWORD_PTR)r);
        WinHttpCloseHandle(r->request);
        if (!r->websocket) { leak = TRUE; goto next; }
        if (WinHttpWebSocketReceive(r->websocket, r->buf, sizeof(r->buf), NULL, NULL) != ERROR_SUCCESS)
        {
            WinHttpCloseHandle(r->websocket);
            leak = TRUE;
            goto next;
        }
        Sleep(2 + rnd(&w->seed) % 39);   /* the receive task is blocked in the server's silence now */
        WinHttpCloseHandle(r->websocket);
        if (WaitForSingleObject(r->ws_closed, RETURN_MS) == WAIT_TIMEOUT)
        {
            if (InterlockedIncrement(&not_ended) == 1)
                trace("a pending websocket receive did not end within %u ms of the close of its handle\n", RETURN_MS);
            stop_all = 1;
            leak = TRUE;
            goto next;
        }
        InterlockedIncrement(&ended);
        /* the request's own HANDLE_CLOSING still uses the round */
        if (WaitForSingleObject(r->req_closed, RETURN_MS) == WAIT_TIMEOUT) leak = TRUE;
next:
        if (!r->request) leak = FALSE;
        if (!leak)
        {
            CloseHandle(r->sent);
            CloseHandle(r->headers);
            CloseHandle(r->ws_closed);
            CloseHandle(r->req_closed);
            free(r);
        }
    }
    return 0;
}

START_TEST(WinHttpCloseBlockedWebSocket)
{
    struct ws_worker w[WORKERS];
    HANDLE threads[WORKERS], churn[2], bystander;
    HINTERNET session;
    DWORD seconds = test_seconds(), start;
    int i;

    if (!start_server()) return;
    session = WinHttpOpen(L"closeblockedws", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, WINHTTP_FLAG_ASYNC);
    ok(session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    if (!session) { stop_server(); return; }
    WinHttpSetStatusCallback(session, ws_callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
    WinHttpSetTimeouts(session, 0, 0, 0, 0);
    start_busy(churn, &bystander);
    start = GetTickCount();
    for (i = 0; i < WORKERS; i++)
    {
        w[i].connect = WinHttpConnect(session, L"127.0.0.1", server_port, 0);
        w[i].seed = 999 + i * 31;
        w[i].end = start + seconds * 1000;
        threads[i] = CreateThread(NULL, 0, ws_worker_thread, &w[i], 0, NULL);
    }
    for (i = 0; i < WORKERS; i++)
    {
        ok(WaitForSingleObject(threads[i], seconds * 1000 + 60000) == WAIT_OBJECT_0, "thread %d did not end\n", i);
        CloseHandle(threads[i]);
    }
    stop_busy(churn, bystander);
    for (i = 0; i < WORKERS; i++) WinHttpCloseHandle(w[i].connect);
    WinHttpCloseHandle(session);
    trace("%lu seconds: %ld pending websocket receives ended by a close, %ld bystander requests\n",
          (GetTickCount() - start) / 1000, ended, bystander_done);
    ok(not_ended == 0, "%ld pending websocket receives did not end after their handle was closed\n", not_ended);
    ok(ended > 0, "no pending websocket receive was ended by a close\n");
    stop_server();
}
