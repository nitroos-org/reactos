/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test connection reuse after responses and requests with long Connection headers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A loopback server (127.0.0.1, ephemeral port, in this process) serves one connection at a time and counts
 * the connections it accepts. It never closes one itself: the client ends it, or keeps it for the next request.
 */

#include <winsock2.h>
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winhttp.h>
#include <stdio.h>

#define LONG_VALUE  "keep-alive, a-token-much-longer-than-twenty-characters"
#define LONG_VALUEW L"keep-alive, a-token-much-longer-than-twenty-characters"

#define REPLY(headers) "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n" headers "\r\nok"

static SOCKET listen_sock = INVALID_SOCKET;
static LONG accepted;

static DWORD WINAPI server_thread(void *param)
{
    for (;;)
    {
        DWORD timeout = 15000;
        SOCKET s = accept(listen_sock, NULL, NULL);
        char buf[2048];
        int have = 0, n;

        if (s == INVALID_SOCKET)
            break;
        InterlockedIncrement(&accepted);
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));

        while ((n = recv(s, buf + have, sizeof(buf) - 1 - have, 0)) > 0)
        {
            const char *reply;

            have += n;
            buf[have] = 0;
            if (!strstr(buf, "\r\n\r\n"))
                continue;
            have = 0;

            if (!strncmp(buf, "GET /long ", 10))
                reply = REPLY("Connection: " LONG_VALUE "\r\nProxy-Connection: " LONG_VALUE "\r\n");
            else if (!strncmp(buf, "GET /proxyclose ", 16))
                reply = REPLY("Connection: " LONG_VALUE "\r\nProxy-Connection: close\r\n");
            else if (!strncmp(buf, "GET /close ", 11))
                reply = REPLY("Connection: close\r\n");
            else
                reply = REPLY("");
            send(s, reply, strlen(reply), 0);
        }
        closesocket(s);
    }
    return 0;
}

/* Sends a GET and reads the whole response; returns the number of connections accepted so far */
static LONG get(HINTERNET connect, const WCHAR *path, const WCHAR *headers)
{
    HINTERNET request;
    DWORD status = 0, size = sizeof(status), read, total = 0;
    char data[16];
    BOOL ret;

    request = WinHttpOpenRequest(connect, L"GET", path, NULL, NULL, NULL, 0);
    ok(request != NULL, "%ls: WinHttpOpenRequest failed: %lu\n", path, GetLastError());
    if (!request)
        return accepted;

    ret = WinHttpSendRequest(request, headers, headers ? -1 : 0, NULL, 0, 0, 0);
    ok(ret, "%ls: WinHttpSendRequest failed: %lu\n", path, GetLastError());
    ret = WinHttpReceiveResponse(request, NULL);
    ok(ret, "%ls: WinHttpReceiveResponse failed: %lu\n", path, GetLastError());
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status,
                              &size, NULL);
    ok(ret && status == 200, "%ls: got status %lu\n", path, status);
    while (WinHttpReadData(request, data, sizeof(data), &read) && read)
        total += read;
    ok(total == 2, "%ls: read %lu bytes\n", path, total);

    /* the handle stays usable once the response has been read */
    size = sizeof(status);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status,
                              &size, NULL);
    ok(ret, "%ls: WinHttpQueryHeaders failed: %lu\n", path, GetLastError());
    ok(WinHttpCloseHandle(request), "%ls: WinHttpCloseHandle failed\n", path);
    return accepted;
}

START_TEST(WinHttpConnectionHeader)
{
    struct sockaddr_in addr;
    int len = sizeof(addr);
    HINTERNET session, connect;
    HANDLE thread;
    WSADATA wsa;
    LONG count;

    ok(!WSAStartup(MAKEWORD(2, 2), &wsa), "WSAStartup failed\n");
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listen_sock, (struct sockaddr *)&addr, sizeof(addr)) || listen(listen_sock, 4) ||
        getsockname(listen_sock, (struct sockaddr *)&addr, &len))
    {
        skip("no loopback listener: %d\n", WSAGetLastError());
        return;
    }
    thread = CreateThread(NULL, 0, server_thread, NULL, 0, NULL);

    session = WinHttpOpen(L"winhttp test", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);
    connect = WinHttpConnect(session, L"127.0.0.1", ntohs(addr.sin_port), 0);
    ok(connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());

    /* two long values, neither of them "close": the connection is kept */
    count = get(connect, L"/long", NULL);
    ok(count == 1, "got %ld connections\n", count);
    count = get(connect, L"/long", NULL);
    ok(count == 1, "got %ld connections\n", count);

    /* a long Connection value does not hide Proxy-Connection: close */
    count = get(connect, L"/proxyclose", NULL);
    ok(count == 1, "got %ld connections\n", count);
    count = get(connect, L"/", NULL);
    ok(count == 2, "got %ld connections\n", count);

    /* Connection: close closes it */
    count = get(connect, L"/close", NULL);
    ok(count == 2, "got %ld connections\n", count);
    count = get(connect, L"/", NULL);
    ok(count == 3, "got %ld connections\n", count);

    /* the same two headers on the request side */
    count = get(connect, L"/", L"Connection: " LONG_VALUEW L"\r\nProxy-Connection: " LONG_VALUEW L"\r\n");
    ok(count == 3, "got %ld connections\n", count);
    count = get(connect, L"/", L"Connection: close\r\n");
    ok(count == 3, "got %ld connections\n", count);
    count = get(connect, L"/", NULL);
    ok(count == 4, "got %ld connections\n", count);

    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    closesocket(listen_sock);
    ok(WaitForSingleObject(thread, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    CloseHandle(thread);
    WSACleanup();
}
