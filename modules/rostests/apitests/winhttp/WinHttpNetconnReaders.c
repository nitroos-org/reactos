/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Calls on a request handle from a second thread while the request thread connects and finishes it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The request thread runs GET /ok (the server answers and closes, so the connection is created, used and released by
 * finished_reading) and GET /ws (101 Switching Protocols, the websocket upgrade). Reader threads on the same request handle:
 *   A  WinHttpQueryOption: CONNECTION_INFO (the remote address must be the loopback server), SECURITY_KEY_BITNESS, SECURITY_FLAGS
 *   B  WinHttpSetTimeouts on the request (applies the timeouts to the connection)
 *   C  WinHttpWebSocketCompleteUpgrade on the upgrade request while the request thread closes the handle
 * Expected: no crash, no wrong address from CONNECTION_INFO, every thread returns, handle count equal before/after.
 * WINHTTP_STRESS_SECONDS sets the duration (default 4).
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winhttp.h>
#include <stdlib.h>

#define OK_REPLY "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"
#define WS_REPLY "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n"

static SOCKET listen_sock = INVALID_SOCKET;
static USHORT server_port;
static HANDLE server_thread;
static volatile LONG server_stop;

static unsigned int rnd(unsigned int *seed)
{
    *seed = *seed * 1103515245u + 12345u;
    return (*seed >> 16) & 0x7fff;
}

static DWORD WINAPI conn_thread(void *param)
{
    SOCKET s = (SOCKET)(ULONG_PTR)param;
    char buf[4096];
    int have = 0;
    DWORD tmo = 2000;
    char path[32] = "";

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
    if (!strcmp(path, "/ws"))
    {
        char c;
        send(s, WS_REPLY, (int)strlen(WS_REPLY), 0);
        recv(s, &c, 1, 0);      /* hold until the client goes or 2 s */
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

        FD_ZERO(&set);
        FD_SET(listen_sock, &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        if ((c = accept(listen_sock, NULL, NULL)) == INVALID_SOCKET) continue;
        CloseHandle(CreateThread(NULL, 0, conn_thread, (void *)(ULONG_PTR)c, 0, NULL));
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
    if (bind(listen_sock, (struct sockaddr *)&addr, sizeof(addr)) || listen(listen_sock, 64) ||
        getsockname(listen_sock, (struct sockaddr *)&addr, &len))
        return FALSE;
    server_port = ntohs(addr.sin_port);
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

struct shared
{
    HINTERNET request;
    volatile LONG stop;
    volatile LONG hits_info;        /* CONNECTION_INFO calls that succeeded */
    volatile LONG bad_address;
};

static volatile LONG total_info, total_bad, total_upgrades, total_iterations;

static DWORD WINAPI reader_a(void *param)
{
    struct shared *sh = param;

    while (!sh->stop)
    {
        WINHTTP_CONNECTION_INFO info;
        DWORD len = sizeof(info), bits, flags;

        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (WinHttpQueryOption(sh->request, WINHTTP_OPTION_CONNECTION_INFO, &info, &len))
        {
            const struct sockaddr_in *remote = (const struct sockaddr_in *)&info.RemoteAddress;

            InterlockedIncrement(&total_info);
            if (remote->sin_family != AF_INET || remote->sin_port != htons(server_port) ||
                remote->sin_addr.s_addr != htonl(INADDR_LOOPBACK))
                InterlockedIncrement(&total_bad);
        }
        len = sizeof(bits);
        WinHttpQueryOption(sh->request, WINHTTP_OPTION_SECURITY_KEY_BITNESS, &bits, &len);
        len = sizeof(flags);
        WinHttpQueryOption(sh->request, WINHTTP_OPTION_SECURITY_FLAGS, &flags, &len);
    }
    return 0;
}

static DWORD WINAPI reader_b(void *param)
{
    struct shared *sh = param;
    int v = 0;

    while (!sh->stop)
    {
        v = (v + 1) % 4;
        WinHttpSetTimeouts(sh->request, 0, 5000 + v, 5000 + v, 5000 + v);
    }
    return 0;
}

static DWORD WINAPI reader_c(void *param)
{
    struct shared *sh = param;
    HINTERNET sock;

    sock = WinHttpWebSocketCompleteUpgrade(sh->request, 0);
    if (sock)
    {
        InterlockedIncrement(&total_upgrades);
        WinHttpCloseHandle(sock);
    }
    return 0;
}

static volatile LONG run_stop;
static int mode;     /* WINHTTP_NR_MODE: 0 both, 1 only the readers on /ok, 2 only the upgrade */

static DWORD WINAPI worker(void *param)
{
    unsigned int seed = (unsigned int)(ULONG_PTR)param * 7919 + GetTickCount();

    while (!run_stop)
    {
        HINTERNET session, connect, request;
        struct shared sh = {0};
        HANDLE threads[3];
        int nthreads = 0, upgrade = mode == 1 ? 0 : mode == 2 ? 1 : rnd(&seed) % 4 == 0;

        session = WinHttpOpen(L"readers", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        if (!session) continue;
        WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000);
        connect = WinHttpConnect(session, L"127.0.0.1", server_port, 0);
        request = connect ? WinHttpOpenRequest(connect, L"GET", upgrade ? L"/ws" : L"/ok", NULL, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : NULL;
        if (request)
        {
            sh.request = request;
            if (upgrade) WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
            if (!upgrade)
            {
                threads[nthreads++] = CreateThread(NULL, 0, reader_a, &sh, 0, NULL);
                threads[nthreads++] = CreateThread(NULL, 0, reader_b, &sh, 0, NULL);
            }
            if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, NULL))
            {
                if (upgrade)
                {
                    /* the upgrade is completed from a second thread while this one closes the request handle */
                    threads[nthreads++] = CreateThread(NULL, 0, reader_c, &sh, 0, NULL);
                    Sleep(rnd(&seed) % 3);
                }
                else
                {
                    char data[64];
                    DWORD got, avail;
                    while (WinHttpQueryDataAvailable(request, &avail) && avail &&
                           WinHttpReadData(request, data, sizeof(data), &got) && got)
                        ;
                }
            }
            sh.stop = 1;
            if (upgrade) WinHttpCloseHandle(request);
            if (nthreads)
            {
                if (WaitForMultipleObjects(nthreads, threads, TRUE, 20000) != WAIT_OBJECT_0)
                    ok(0, "a thread did not return\n");
                while (nthreads) CloseHandle(threads[--nthreads]);
            }
            if (!upgrade) WinHttpCloseHandle(request);
        }
        if (connect) WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        InterlockedIncrement(&total_iterations);
    }
    return 0;
}

/* Windows 10 (measured): WinHttpWebSocketCompleteUpgrade on a request that was never sent, one whose send failed and one answered
 * with 200 instead of 101 returns NULL with ERROR_INVALID_OPERATION */
static void test_upgrade_errors(void)
{
    HINTERNET session, connect, request, sock;
    DWORD error;
    BOOL ret;
    int pass;

    session = WinHttpOpen(L"upgrade-errors", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(session != NULL, "WinHttpOpen: %lu\n", GetLastError());
    WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000);
    for (pass = 0; pass < 3; pass++)
    {
        /* 0: never sent; 1: sent to a port nobody listens on; 2: answered 200 by the local server */
        connect = WinHttpConnect(session, L"127.0.0.1", pass == 1 ? 1 : server_port, 0);
        ok(connect != NULL, "pass %d: WinHttpConnect: %lu\n", pass, GetLastError());
        request = WinHttpOpenRequest(connect, L"GET", L"/ok", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        ok(request != NULL, "pass %d: WinHttpOpenRequest: %lu\n", pass, GetLastError());
        ret = WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
        ok(ret, "pass %d: UPGRADE_TO_WEB_SOCKET: %lu\n", pass, GetLastError());
        if (pass)
        {
            ret = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
            if (pass == 1)
                ok(!ret, "pass 1: the send to a closed port worked\n");
            else
            {
                ok(ret, "pass 2: WinHttpSendRequest: %lu\n", GetLastError());
                ret = WinHttpReceiveResponse(request, NULL);
                ok(ret, "pass 2: WinHttpReceiveResponse: %lu\n", GetLastError());
            }
        }
        SetLastError(0xdeadbeef);
        sock = WinHttpWebSocketCompleteUpgrade(request, 0);
        error = GetLastError();
        ok(sock == NULL, "pass %d: the upgrade worked\n", pass);
        ok(error == ERROR_INVALID_OPERATION, "pass %d: error %lu, expected ERROR_INVALID_OPERATION\n", pass, error);
        if (sock) WinHttpCloseHandle(sock);
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
    }
    WinHttpCloseHandle(session);
}

START_TEST(WinHttpNetconnReaders)
{
    HANDLE threads[4];
    DWORD seconds = 4, before = 0, warm = 0, after = 0, start;
    char env[16];
    int i;

    if (GetEnvironmentVariableA("WINHTTP_STRESS_SECONDS", env, sizeof(env))) seconds = atoi(env);
    if (GetEnvironmentVariableA("WINHTTP_NR_MODE", env, sizeof(env))) mode = atoi(env);
    if (!start_server())
    {
        ok(0, "the local server could not start\n");
        return;
    }
    Sleep(200);
    test_upgrade_errors();
    GetProcessHandleCount(GetCurrentProcess(), &before);
    start = GetTickCount();
    for (i = 0; i < 4; i++) threads[i] = CreateThread(NULL, 0, worker, (void *)(ULONG_PTR)(i + 1), 0, NULL);
    /* the process opens a few handles once (thread pool, resolver, security provider): the count is compared with
     * the one at a fifth of the run, not with the empty process, so that only growth with the iterations fails */
    while (GetTickCount() - start < seconds * 200) Sleep(100);
    GetProcessHandleCount(GetCurrentProcess(), &warm);
    while (GetTickCount() - start < seconds * 1000) Sleep(100);
    run_stop = 1;
    ok(WaitForMultipleObjects(4, threads, TRUE, 90000) == WAIT_OBJECT_0, "the workers did not finish\n");
    for (i = 0; i < 4; i++) CloseHandle(threads[i]);
    stop_server();
    Sleep(1500);
    GetProcessHandleCount(GetCurrentProcess(), &after);
    trace("%lu seconds: %ld iterations, %ld CONNECTION_INFO answers (%ld wrong), %ld upgrades, handles before %lu, at a fifth %lu, after %lu\n",
          seconds, total_iterations, total_info, total_bad, total_upgrades, before, warm, after);
    ok(total_iterations > 0, "no iteration ran\n");
    ok(total_bad == 0, "%ld CONNECTION_INFO answers named a wrong address\n", total_bad);
    ok(after <= warm + 4, "handles leaked: at a fifth of the run %lu, after %lu\n", warm, after);
}
