/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the credentials of a request after a redirect
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <windows.h>
#include <wininet.h>
#include <stdio.h>

/* A listener on 127.0.0.1 is the proxy for all names, so nothing needs a name server or leaves the machine.
   "/logon" wants an Authorization header and then answers with a redirect, "/ask" wants one and ends there. */

#define LOGON "Basic dXNlcjpwYXNzd29yZA==" /* user:password */

static SOCKET Listener;
static char Proxy[32];
static const char *Target;
static char LastLine[256];
static char LastAuthorization[256];

static DWORD WINAPI ProxyThread(LPVOID Parameter)
{
    char Request[4096], Answer[1024], *Header;
    SOCKET Client;
    int Length, Read;

    while ((Client = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        Length = 0;
        Request[0] = 0;
        while (!strstr(Request, "\r\n\r\n") && Length < (int)sizeof(Request) - 1)
        {
            Read = recv(Client, Request + Length, sizeof(Request) - 1 - Length, 0);
            if (Read <= 0)
                break;
            Length += Read;
            Request[Length] = 0;
        }
        if (strstr(Request, "\r\n\r\n"))
        {
            strcpy(LastAuthorization, "(none)");
            Header = strstr(Request, "\r\nAuthorization: ");
            if (Header)
            {
                Header += 17;
                lstrcpynA(LastAuthorization, Header, min(sizeof(LastAuthorization), (ULONG)(strstr(Header, "\r\n") - Header) + 1));
            }
            lstrcpynA(LastLine, Request, min(sizeof(LastLine), (ULONG)(strstr(Request, "\r\n") - Request) + 1));

            if (!Header && (strstr(LastLine, "/logon HTTP/") || strstr(LastLine, "/ask HTTP/")))
                strcpy(Answer, "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\n"
                               "Content-Length: 0\r\nConnection: close\r\n\r\n");
            else if (strstr(LastLine, "/logon HTTP/"))
                _snprintf(Answer, sizeof(Answer),
                          "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Target);
            else
                strcpy(Answer, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            send(Client, Answer, (int)strlen(Answer), 0);
        }
        shutdown(Client, SD_SEND);
        closesocket(Client);
    }
    return 0;
}

/* Each case has a host of its own: WinINet keeps the credentials that a host accepted for the whole process */
static void TestRedirect(const char *Host, const char *User, const char *Headers, const char *To, const char *Expected)
{
    HINTERNET Session, Connect, Request;
    DWORD Flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES;
    BOOL Ret;

    Target = To;
    LastLine[0] = LastAuthorization[0] = 0;
    Session = InternetOpenA("credentials", INTERNET_OPEN_TYPE_PROXY, Proxy, NULL, 0);
    ok(Session != NULL, "InternetOpen: %lu\n", GetLastError());
    Connect = InternetConnectA(Session, Host, INTERNET_DEFAULT_HTTP_PORT, User, User ? "password" : NULL,
                               INTERNET_SERVICE_HTTP, 0, 0);
    ok(Connect != NULL, "InternetConnect: %lu\n", GetLastError());
    Request = HttpOpenRequestA(Connect, "GET", "/logon", NULL, NULL, NULL, Flags, 0);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    Ret = HttpSendRequestA(Request, Headers, Headers ? (DWORD)-1 : 0, NULL, 0);
    ok(Ret, "%s: %lu\n", Host, GetLastError());
    ok(!strstr(LastLine, "/logon"), "%s: the last request is %s\n", Host, LastLine);
    ok(!strcmp(LastAuthorization, Expected), "%s to %s: Authorization: %s, expected %s\n",
       Host, To, LastAuthorization, Expected);
    InternetCloseHandle(Request);
    InternetCloseHandle(Connect);
    InternetCloseHandle(Session);
}

START_TEST(RedirectCredentials)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    HANDLE Thread;
    WSADATA Data;

    WSAStartup(MAKEWORD(2, 2), &Data);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind: %d\n", WSAGetLastError());
    ok(listen(Listener, 5) == 0, "listen: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Address, &Length);
    _snprintf(Proxy, sizeof(Proxy), "127.0.0.1:%u", ntohs(Address.sin_port));
    Thread = CreateThread(NULL, 0, ProxyThread, NULL, 0, NULL);

    TestRedirect("same1.test", "user", NULL, "/end", LOGON);
    TestRedirect("same2.test", "user", NULL, "http://SAME2.test/end", LOGON);
    TestRedirect("host1.test", "user", NULL, "http://other1.test/end", "(none)");
    TestRedirect("host2.test", "user", NULL, "http://a.host2.test/end", "(none)");
    TestRedirect("host3.test", "user", NULL, "http://host3.test:81/end", "(none)");
    TestRedirect("host4.test", "user", NULL, "http://user@other4.test/ask", "Basic dXNlcjo=" /* user: */);

    /* A header of the application itself */
    TestRedirect("same5.test", NULL, "Authorization: Test abc\r\n", "/end", "Test abc");
    TestRedirect("host5.test", NULL, "Authorization: Test abc\r\n", "http://other5.test/end", "(none)");

    closesocket(Listener);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    WSACleanup();
}
