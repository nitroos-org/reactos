/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the requests that WinINet attaches stored cookies to
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <windows.h>
#include <wininet.h>
#include <stdio.h>
#include "winsock_loaded.h"

/* A listener on 127.0.0.1 is the proxy for all names, so nothing needs a name server or leaves the machine.
   "/set" answers with a Set-Cookie header, "/go" with a redirect. A tunnel is always refused. */

static SOCKET Listener;
static char Proxy[32];
static const char *SetCookie;
static const char *Target;
static char LastLine[256];
static char LastCookie[256];
static char LastAuthorization[256];

static void GetHeader(const char *Request, const char *Name, char *Value, ULONG Size)
{
    const char *Line = Request, *End;
    ULONG Length = (ULONG)strlen(Name);

    lstrcpynA(Value, "(none)", Size);
    while ((Line = strstr(Line, "\r\n")) != NULL)
    {
        Line += 2;
        if (_strnicmp(Line, Name, Length))
            continue;
        Line += Length;
        End = strstr(Line, "\r\n");
        lstrcpynA(Value, Line, min(Size, (ULONG)(End - Line) + 1));
        return;
    }
}

static DWORD WINAPI ProxyThread(LPVOID Parameter)
{
    char Request[4096], Answer[1024];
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
            GetHeader(Request, "Cookie: ", LastCookie, sizeof(LastCookie));
            GetHeader(Request, "Authorization: ", LastAuthorization, sizeof(LastAuthorization));
            lstrcpynA(LastLine, Request, min(sizeof(LastLine), (ULONG)(strstr(Request, "\r\n") - Request) + 1));
            if (!strncmp(Request, "CONNECT ", 8))
                strcpy(Answer, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            else if (strstr(LastLine, "/go HTTP/"))
                _snprintf(Answer, sizeof(Answer),
                          "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Target);
            else if (strstr(LastLine, "/set HTTP/"))
                _snprintf(Answer, sizeof(Answer),
                          "HTTP/1.1 200 OK\r\nSet-Cookie: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", SetCookie);
            else
                strcpy(Answer, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            send(Client, Answer, (int)strlen(Answer), 0);
        }
        shutdown(Client, SD_SEND);
        closesocket(Client);
    }
    return 0;
}

/* The Cookie header that the request had at the end is returned in Chosen */
static void Get(const char *Host, const char *Path, BOOL Secure, const char *Headers, char *Chosen, DWORD Size)
{
    HINTERNET Session, Connect, Request;
    DWORD Flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI;
    BOOL Ret;

    LastLine[0] = LastCookie[0] = LastAuthorization[0] = 0;
    Session = InternetOpenA("cookies", INTERNET_OPEN_TYPE_PROXY, Proxy, NULL, 0);
    ok(Session != NULL, "InternetOpen: %lu\n", GetLastError());
    Connect = InternetConnectA(Session, Host, Secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT,
                               NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    ok(Connect != NULL, "InternetConnect: %lu\n", GetLastError());
    Request = HttpOpenRequestA(Connect, "GET", Path, NULL, NULL, NULL, Flags | (Secure ? INTERNET_FLAG_SECURE : 0), 0);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    Ret = HttpSendRequestA(Request, Headers, Headers ? (DWORD)-1 : 0, NULL, 0);
    if (!Secure)
        ok(Ret, "%s%s: %lu\n", Host, Path, GetLastError());
    if (Chosen && !HttpQueryInfoA(Request, HTTP_QUERY_COOKIE | HTTP_QUERY_FLAG_REQUEST_HEADERS, Chosen, &Size, NULL))
        strcpy(Chosen, "(none)");
    InternetCloseHandle(Request);
    InternetCloseHandle(Connect);
    InternetCloseHandle(Session);
}

static void SetCookies(const char *Url, const char *First, const char *Second)
{
    ok(InternetSetCookieA(Url, NULL, First), "%s: %lu\n", First, GetLastError());
    if (Second)
        ok(InternetSetCookieA(Url, NULL, Second), "%s: %lu\n", Second, GetLastError());
}

static void TestSecure(void)
{
    char Chosen[256];
    DWORD Size;

    SetCookies("https://secure.example.test/", "s=1; secure", "p=1");
    Size = sizeof(Chosen);
    ok(InternetGetCookieA("http://secure.example.test/", NULL, Chosen, &Size), "InternetGetCookie: %lu\n", GetLastError());
    ok(!strcmp(Chosen, "p=1"), "Cookies for an http address: %s\n", Chosen);
    Size = sizeof(Chosen);
    ok(InternetGetCookieA("https://secure.example.test/", NULL, Chosen, &Size), "InternetGetCookie: %lu\n", GetLastError());
    ok(strstr(Chosen, "s=1") && strstr(Chosen, "p=1"), "Cookies for an https address: %s\n", Chosen);

    Get("secure.example.test", "/get", FALSE, NULL, NULL, 0);
    ok(!strcmp(LastCookie, "p=1"), "Cookie over http: %s\n", LastCookie);

    Get("secure.example.test", "/get", TRUE, "Authorization: Test abc\r\n", Chosen, sizeof(Chosen));
    ok(strstr(Chosen, "s=1") && strstr(Chosen, "p=1"), "Cookie for https: %s\n", Chosen);
    ok(!strncmp(LastLine, "CONNECT secure.example.test:443 ", 32), "The proxy got: %s\n", LastLine);
    ok(!strcmp(LastCookie, "(none)"), "Cookie to the proxy: %s\n", LastCookie);
    ok(!strcmp(LastAuthorization, "(none)"), "Authorization to the proxy: %s\n", LastAuthorization);

    SetCookie = "s=1; path=/; Secure";
    Get("answer.example.test", "/set", FALSE, NULL, NULL, 0);
    Get("answer.example.test", "/get", FALSE, NULL, NULL, 0);
    ok(!strcmp(LastCookie, "(none)"), "Secure cookie of an answer over http: %s\n", LastCookie);

    SetCookie = "p=1; path=/";
    Get("answer.example.test", "/set", FALSE, NULL, NULL, 0);
    Get("answer.example.test", "/get", FALSE, NULL, NULL, 0);
    ok(!strcmp(LastCookie, "p=1"), "Cookie of an answer over http: %s\n", LastCookie);
}

static void TestRedirect(const char *To, const char *Headers, const char *Expected)
{
    char Chosen[256];

    Target = To;
    Get("from.example.test", "/dir/go", FALSE, Headers, Chosen, sizeof(Chosen));
    ok(strstr(LastLine, "/end HTTP/") != NULL, "%s: the last request is %s\n", To, LastLine);
    ok(!strcmp(LastCookie, Expected), "%s: Cookie: %s, expected %s\n", To, LastCookie, Expected);
    ok(!strcmp(Chosen, Expected), "%s: the header is %s, expected %s\n", To, Chosen, Expected);
}

static void TestRedirects(void)
{
    SetCookies("http://from.example.test/dir/", "d=1; path=/dir", NULL);
    SetCookies("http://to.example.test/", "t=1; path=/", NULL);

    TestRedirect("http://from.example.test/dir/end", NULL, "d=1");
    TestRedirect("/dir/end", NULL, "d=1");
    TestRedirect("http://from.example.test/end", NULL, "(none)");
    TestRedirect("/end", NULL, "(none)");
    TestRedirect("http://to.example.test/end", NULL, "t=1");
    TestRedirect("http://other.example.test/end", NULL, "(none)");
    TestRedirect("http://other.example.test/end", "Cookie: own=1\r\n", "(none)");
}

/* A second process has only the stored form of the cookies */
static void TestStored(const char *Program)
{
    static const char Expires[] = "; expires=Fri, 01-Jan-2038 00:00:00 GMT";
    static const char Past[] = "; expires=Thu, 01-Jan-2004 00:00:00 GMT";
    char First[128], Second[128], CommandLine[MAX_PATH + 64];
    STARTUPINFOA StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION Process;
    DWORD Code = ~0u;

    _snprintf(First, sizeof(First), "s=1; secure; path=/%s", Expires);
    _snprintf(Second, sizeof(Second), "p=1; path=/%s", Expires);
    SetCookies("https://stored.example.test/", First, Second);

    _snprintf(CommandLine, sizeof(CommandLine), "\"%s\" CookieSecure stored", Program);
    if (CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &Process))
    {
        ok(WaitForSingleObject(Process.hProcess, 60000) == WAIT_OBJECT_0, "The second process did not end\n");
        GetExitCodeProcess(Process.hProcess, &Code);
        ok(Code == 0, "Failures in the second process: %lu\n", Code);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    else
    {
        ok(FALSE, "CreateProcess: %lu\n", GetLastError());
    }

    _snprintf(First, sizeof(First), "s=1; path=/%s", Past);
    _snprintf(Second, sizeof(Second), "p=1; path=/%s", Past);
    SetCookies("https://stored.example.test/", First, Second);
}

START_TEST(CookieSecure)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address), argc;
    char **argv, Chosen[256];
    HANDLE Thread;
    WSADATA Data;

    if (!LoadWinsock())
    {
        skip("Winsock is not available\n");
        return;
    }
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

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "stored"))
    {
        Get("stored.example.test", "/get", FALSE, NULL, NULL, 0);
        ok(!strcmp(LastCookie, "p=1"), "Stored cookie over http: %s\n", LastCookie);
        Get("stored.example.test", "/get", TRUE, NULL, Chosen, sizeof(Chosen));
        ok(strstr(Chosen, "s=1") && strstr(Chosen, "p=1"), "Stored cookie for https: %s\n", Chosen);
    }
    else
    {
        TestSecure();
        TestRedirects();
        TestStored(argv[0]);
    }

    closesocket(Listener);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    WSACleanup();
}
