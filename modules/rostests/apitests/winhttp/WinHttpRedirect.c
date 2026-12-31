/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The request and the callback that follow a redirect, for each form of Location
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <winsock2.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>

/* One redirect per case: the first request gets the Location, the second one is recorded */
typedef struct
{
    SOCKET Listener;
    const char *Location;
    char First[2048];
    char Second[2048];
} SERVER;

static BOOL WaitReadable(SOCKET s)
{
    fd_set Set;
    struct timeval Timeout = { 5, 0 };

    FD_ZERO(&Set);
    FD_SET(s, &Set);
    return select(0, &Set, NULL, NULL, &Timeout) == 1;
}

/* Answer one connection; Line receives the target of its request line */
static BOOL Serve(SOCKET Listener, const char *Location, char *Line, size_t LineSize)
{
    char Request[4096], Reply[2048];
    char *Start, *End;
    int Length = 0, Got;
    SOCKET s;

    if (!WaitReadable(Listener))
        return FALSE;
    s = accept(Listener, NULL, NULL);
    if (s == INVALID_SOCKET)
        return FALSE;
    Request[0] = 0;
    while (!strstr(Request, "\r\n\r\n") && Length < (int)sizeof(Request) - 1 && WaitReadable(s))
    {
        Got = recv(s, Request + Length, sizeof(Request) - 1 - Length, 0);
        if (Got <= 0)
            break;
        Length += Got;
        Request[Length] = 0;
    }
    Start = strchr(Request, ' ');
    End = Start ? strchr(Start + 1, ' ') : NULL;
    if (End)
    {
        *End = 0;
        lstrcpynA(Line, Start + 1, (int)LineSize);
    }
    if (Location)
        sprintf(Reply, "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Location);
    else
        strcpy(Reply, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    send(s, Reply, (int)strlen(Reply), 0);
    shutdown(s, SD_SEND);
    while (WaitReadable(s) && recv(s, Request, sizeof(Request), 0) > 0)
        ;
    closesocket(s);
    return End != NULL;
}

static DWORD WINAPI ServerThread(PVOID Parameter)
{
    SERVER *Server = Parameter;

    if (Serve(Server->Listener, Server->Location, Server->First, sizeof(Server->First)))
        Serve(Server->Listener, NULL, Server->Second, sizeof(Server->Second));
    return 0;
}

/* The URL given to the redirect callback */
static char CallbackUrl[2048];
static DWORD CallbackLength;

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Information, DWORD Length)
{
    if (Status != WINHTTP_CALLBACK_STATUS_REDIRECT)
        return;
    CallbackLength = Length;
    WideCharToMultiByte(CP_ACP, 0, Information, -1, CallbackUrl, sizeof(CallbackUrl), NULL, NULL);
}

/*
 * Location may hold one %u for the port of the listener.
 * Expected is the target of the second request, NULL if there is none. Error is the failure of the request.
 * Url is the callback URL: a path on the listener if it starts with '/', NULL if it is not checked,
 * empty if there is no callback.
 */
static void TestRedirect(HINTERNET Session, const WCHAR *Path, const char *Location, const char *Expected,
                         DWORD Error, const char *Url)
{
    struct sockaddr_in Address;
    int AddressLength = sizeof(Address);
    SERVER Server;
    HANDLE Thread;
    HINTERNET Connect = NULL, Request = NULL;
    DWORD Failure = ERROR_SUCCESS;
    char Target[2048], ExpectedUrl[2048];

    ZeroMemory(&Server, sizeof(Server));
    Server.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Server.Listener == INVALID_SOCKET ||
        bind(Server.Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Server.Listener, 2) ||
        getsockname(Server.Listener, (struct sockaddr *)&Address, &AddressLength))
    {
        skip("No listener on the loopback address: %d\n", WSAGetLastError());
        goto Done;
    }
    sprintf(Target, Location, ntohs(Address.sin_port));
    Server.Location = Target;
    CallbackUrl[0] = 0;
    CallbackLength = 0;
    Thread = CreateThread(NULL, 0, ServerThread, &Server, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        goto Done;

    Connect = WinHttpConnect(Session, L"127.0.0.1", ntohs(Address.sin_port), 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    if (Connect)
        Request = WinHttpOpenRequest(Connect, L"GET", Path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    ok(Request != NULL, "WinHttpOpenRequest failed: %lu\n", GetLastError());
    if (Request)
    {
        if (!WinHttpSendRequest(Request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) ||
            !WinHttpReceiveResponse(Request, NULL))
            Failure = GetLastError();
        ok(Failure == Error, "'%s': error %lu, expected %lu\n", Location, Failure, Error);
    }
    if (Request)
        WinHttpCloseHandle(Request);
    if (Connect)
        WinHttpCloseHandle(Connect);

    /* The server gives up by itself after a few seconds */
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    if (Expected)
        ok(!strcmp(Server.Second, Expected), "'%s' after %s: asked for %s, expected %s\n",
           Location, Server.First, Server.Second, Expected);
    else
        ok(!Server.Second[0], "'%s': second request for %s\n", Location, Server.Second);
    if (Url)
    {
        if (Url[0] == '/')
            sprintf(ExpectedUrl, "http://127.0.0.1:%u%s", ntohs(Address.sin_port), Url);
        else
            strcpy(ExpectedUrl, Url);
        ok(!strcmp(CallbackUrl, ExpectedUrl), "'%s': callback %s, expected %s\n", Location, CallbackUrl, ExpectedUrl);
        ok(CallbackLength == (ExpectedUrl[0] ? strlen(ExpectedUrl) + 1 : 0), "'%s': callback length %lu\n",
           Location, CallbackLength);
    }
Done:
    if (Server.Listener != INVALID_SOCKET)
        closesocket(Server.Listener);
}

/* The second request and the callback name the same path */
static void TestPath(HINTERNET Session, const WCHAR *Path, const char *Location, const char *Expected)
{
    TestRedirect(Session, Path, Location, Expected, ERROR_SUCCESS, Expected);
}

START_TEST(WinHttpRedirect)
{
    static char Long[1301], LongPath[1310];
    HINTERNET Session;
    WSADATA Data;
    int i;

    if (WSAStartup(MAKEWORD(2, 2), &Data))
    {
        skip("WSAStartup failed\n");
        return;
    }
    Session = WinHttpOpen(L"winhttp_apitest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(Session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    if (Session)
    {
        WinHttpSetTimeouts(Session, 5000, 5000, 5000, 5000);
        WinHttpSetStatusCallback(Session, StatusCallback, WINHTTP_CALLBACK_FLAG_REDIRECT, 0);
        for (i = 0; i < 1300; i++)
            Long[i] = 'a' + i % 26;
        sprintf(LongPath, "/dir/%s", Long);

        /* relative to the directory of the request */
        TestPath(Session, L"/a", "next", "/next");
        TestPath(Session, L"/dir/page", "next", "/dir/next");
        TestPath(Session, L"/dir/sub/", "x", "/dir/sub/x");
        TestPath(Session, L"/", "next", "/next");
        TestPath(Session, L"", "next", "/next");
        TestPath(Session, L"/dir/page", "n", "/dir/n");
        TestPath(Session, L"/dir/page", "../up", "/up");
        TestPath(Session, L"/dir/page", "./same", "/dir/same");
        TestPath(Session, L"/dir/page?q=/a/b", "next", "/dir/next");
        TestRedirect(Session, L"/dir/page", Long, LongPath, ERROR_SUCCESS, NULL);
        /* from the root of the server */
        TestPath(Session, L"/dir/page", "/root", "/root");
        /* a query or a fragment alone keeps the path; the fragment is not sent */
        TestPath(Session, L"/dir/page", "?x=1", "/dir/page?x=1");
        TestRedirect(Session, L"/dir/page", "#frag", "/dir/page", ERROR_SUCCESS, "/dir/page#frag");
        TestRedirect(Session, L"/dir/page", "next#frag", "/dir/next", ERROR_SUCCESS, "/dir/next#frag");
        TestRedirect(Session, L"/dir/page", "/root#frag", "/root", ERROR_SUCCESS, "/root#frag");
        /* a full URL */
        TestRedirect(Session, L"/dir/page", "http://127.0.0.1:%u/abs/x?y#z", "/abs/x?y#z", ERROR_SUCCESS, NULL);
        /* without a scheme: the default port, where nothing listens */
        TestRedirect(Session, L"/dir/page", "//127.0.0.1/x", NULL, ERROR_WINHTTP_CANNOT_CONNECT, "http://127.0.0.1/x");
        /* not followed */
        TestRedirect(Session, L"/dir/page", "", NULL, ERROR_WINHTTP_REDIRECT_FAILED, "");
        TestRedirect(Session, L"/dir/page", "ftp://127.0.0.1/x", NULL, ERROR_WINHTTP_REDIRECT_FAILED, "");
        TestRedirect(Session, L"/dir/page", "a:b", NULL, ERROR_WINHTTP_REDIRECT_FAILED, "");
        WinHttpCloseHandle(Session);
    }
    WSACleanup();
}
