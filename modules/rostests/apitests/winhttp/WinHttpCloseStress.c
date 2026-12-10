/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Closing WinHTTP handles from one thread while another thread is in a call on them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A loopback server (127.0.0.1, ephemeral port, in this process) offers paths that keep a request in each phase:
 *   /ok      answers at once
 *   /slow    answers after 200 ms
 *   /hang    reads the request and never answers (closes after 15 s or when the client goes)
 *   /drip    sends the headers, then the body one byte at a time
 *   /noread  does not read the request (a large POST body blocks in the send)
 * Worker threads open a request (to "localhost" too, so that the name is resolved), start the call in a helper thread
 * and close the request, connect or session handle after a random delay while the helper is in resolve, connect, send,
 * receive headers or receive body. The run takes WINHTTP_STRESS_SECONDS seconds (default 4; the review runs 120).
 * Expected: no crash, every helper returns, the process handle count after the run equals the count before (+- a few
 * for the thread pool), all handles closed.
 */

#include <winsock2.h>
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winhttp.h>
#include <stdlib.h>

#define OK_REPLY "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"
#define DRIP_HEAD "HTTP/1.1 200 OK\r\nContent-Length: 200\r\nConnection: close\r\n\r\n"

static unsigned int rand_r_compat(unsigned int *seed)
{
    *seed = *seed * 1103515245u + 12345u;
    return (*seed >> 16) & 0x7fff;
}

static SOCKET listen_sock = INVALID_SOCKET;
static USHORT server_port;
static HANDLE server_thread;
static volatile LONG server_stop;

static void send_all(SOCKET s, const char *data, int len)
{
    while (len > 0)
    {
        int n = send(s, data, len, 0);
        if (n <= 0) return;
        data += n;
        len -= n;
    }
}

static DWORD WINAPI conn_thread(void *param)
{
    SOCKET s = (SOCKET)(ULONG_PTR)param;
    char buf[8192];
    int have = 0, i;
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
    if (!strcmp(path, "/ok"))
        send_all(s, OK_REPLY, (int)strlen(OK_REPLY));
    else if (!strcmp(path, "/slow"))
    {
        Sleep(200);
        send_all(s, OK_REPLY, (int)strlen(OK_REPLY));
    }
    else if (!strcmp(path, "/hang"))
    {
        DWORD start = GetTickCount();
        tmo = 500;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
        while (GetTickCount() - start < 15000)
        {
            char c;
            int n = recv(s, &c, 1, 0);
            if (n == 0 || (n < 0 && WSAGetLastError() != WSAETIMEDOUT)) break;
        }
    }
    else if (!strcmp(path, "/drip"))
    {
        send_all(s, DRIP_HEAD, (int)strlen(DRIP_HEAD));
        for (i = 0; i < 200; i++)
        {
            if (send(s, "x", 1, 0) <= 0) break;
            Sleep(20);
        }
    }
    else if (!strcmp(path, "/noread"))
    {
        Sleep(3000);
    }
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

struct job
{
    HINTERNET request;
    BOOL post;
    volatile LONG done;
};

static DWORD WINAPI call_thread(void *param)
{
    struct job *job = param;
    static char big[1 << 20];
    BOOL sent;

    if (job->post)
        sent = WinHttpSendRequest(job->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, big, sizeof(big), sizeof(big) * 8, 0);
    else
        sent = WinHttpSendRequest(job->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (sent && WinHttpReceiveResponse(job->request, NULL))
    {
        char data[64];
        DWORD got, avail;
        while (WinHttpQueryDataAvailable(job->request, &avail) && avail && WinHttpReadData(job->request, data, sizeof(data), &got) && got)
            ;
    }
    InterlockedExchange(&job->done, 1);
    return 0;
}

static volatile LONG stress_stop;
static volatile LONG iterations, closed_early;
static volatile LONG hung_helpers;

static DWORD WINAPI worker(void *param)
{
    static const char *paths[] = { "/ok", "/slow", "/hang", "/drip", "/noread" };
    static const WCHAR *hosts[] = { L"127.0.0.1", L"localhost" };
    unsigned int seed = (unsigned int)(ULONG_PTR)param * 7919 + GetTickCount();

    while (!stress_stop)
    {
        HINTERNET session, connect, request;
        struct job job = {0};
        HANDLE helper;
        int which = rand_r_compat(&seed) % 5, host = rand_r_compat(&seed) % 2, victim = rand_r_compat(&seed) % 3;
        WCHAR path[32];
        DWORD delay = rand_r_compat(&seed) % 250;

        session = WinHttpOpen(L"stress", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        if (!session) continue;
        WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000);
        connect = WinHttpConnect(session, hosts[host], server_port, 0);
        _snwprintf(path, 32, L"%hs", paths[which]);
        request = connect ? WinHttpOpenRequest(connect, which == 4 ? L"POST" : L"GET", path, NULL, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : NULL;
        if (request)
        {
            job.request = request;
            job.post = which == 4;
            helper = CreateThread(NULL, 0, call_thread, &job, 0, NULL);
            Sleep(delay);
            /* close the request, its connect handle or the whole session while the helper is inside a call */
            if (victim == 0) WinHttpCloseHandle(request);
            else if (victim == 1) { WinHttpCloseHandle(connect); WinHttpCloseHandle(request); }
            else { WinHttpCloseHandle(session); WinHttpCloseHandle(connect); WinHttpCloseHandle(request); }
            if (!job.done) InterlockedIncrement(&closed_early);
            if (WaitForSingleObject(helper, 20000) != WAIT_OBJECT_0) InterlockedIncrement(&hung_helpers);
            CloseHandle(helper);
            if (victim == 0) { WinHttpCloseHandle(connect); WinHttpCloseHandle(session); }
            else if (victim == 1) WinHttpCloseHandle(session);
        }
        else
        {
            if (connect) WinHttpCloseHandle(connect);
            WinHttpCloseHandle(session);
        }
        InterlockedIncrement(&iterations);
    }
    return 0;
}

START_TEST(WinHttpCloseStress)
{
    HANDLE threads[8];
    DWORD seconds = 4, before = 0, after = 0, start;
    char env[16];
    int i;

    if (GetEnvironmentVariableA("WINHTTP_STRESS_SECONDS", env, sizeof(env))) seconds = atoi(env);
    if (!start_server())
    {
        ok(0, "the local server could not start\n");
        return;
    }
    Sleep(200);
    GetProcessHandleCount(GetCurrentProcess(), &before);
    start = GetTickCount();
    for (i = 0; i < 8; i++) threads[i] = CreateThread(NULL, 0, worker, (void *)(ULONG_PTR)(i + 1), 0, NULL);
    while (GetTickCount() - start < seconds * 1000) Sleep(100);
    stress_stop = 1;
    ok(WaitForMultipleObjects(8, threads, TRUE, 60000) == WAIT_OBJECT_0, "the workers did not finish\n");
    for (i = 0; i < 8; i++) CloseHandle(threads[i]);
    stop_server();
    Sleep(1500);
    GetProcessHandleCount(GetCurrentProcess(), &after);
    trace("%lu seconds: %ld iterations, %ld closed while the call was running, handles before %lu after %lu\n", seconds,
          iterations, closed_early, before, after);
    ok(iterations > 0, "no iteration ran\n");
    ok(hung_helpers == 0, "%ld calls did not return after their handle was closed\n", hung_helpers);
    ok(after <= before + 4, "handles leaked: before %lu, after %lu\n", before, after);
}
