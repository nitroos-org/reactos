/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the hosts that WinHTTP sends a cookie to
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>

/* A listener on 127.0.0.1 is the proxy for all names, so nothing needs a name server or leaves the machine.
   "/set" answers with the Set-Cookie header of the case, "/go" with a redirect to its target. */

typedef struct _COOKIECASE
{
    const char *Name;
    const char *SetHost;
    const char *SetCookie;
    const char *GetHost;
    BOOL Sent;
} COOKIECASE;

static const COOKIECASE Cases[] =
{
    { "same host", "a.example.test", "c=1", "a.example.test", TRUE },
    { "other host", "a.example.test", "c=1", "b.example.test", FALSE },
    { "host above", "a.example.test", "c=1", "example.test", FALSE },
    { "host below", "example.test", "c=1", "a.example.test", TRUE },
    { "domain, itself", "a.example.test", "c=1; domain=example.test", "example.test", TRUE },
    { "domain, other host in it", "a.example.test", "c=1; domain=example.test", "b.example.test", TRUE },
    { "domain with a dot", "a.example.test", "c=1; domain=.example.test", "b.example.test", TRUE },
    { "domain in other case", "a.example.test", "c=1; domain=EXAMPLE.test", "b.example.test", TRUE },
    { "domain at the start of a name", "a.example.test", "c=1; domain=example.test", "example.test.other.test", FALSE },
    { "domain at the end of a label", "a.example.test", "c=1; domain=example.test", "otherexample.test", FALSE },
    { "host name inside another", "example.test", "c=1", "example.test.other.test", FALSE },
    { "foreign domain", "a.example.test", "c=1; domain=other.test", "other.test", FALSE },
    { "domain below the host", "example.test", "c=1; domain=a.example.test", "a.example.test", FALSE },
    { "domain without a dot", "a.example.test", "c=1; domain=test", "b.test", FALSE },
    { "single name", "single", "c=1; domain=single", "single", TRUE },
    { "end of an address", "10.0.0.1", "c=1; domain=0.0.1", "20.0.0.1", FALSE },
    { "address", "10.0.0.1", "c=1; domain=10.0.0.1", "10.0.0.1", TRUE },
    { "secure over http", "a.example.test", "c=1; secure", "a.example.test", FALSE },
};

static SOCKET Listener;
static WCHAR Proxy[32];
static const char *SetCookie;
static const char *Target;
static char LastHost[256];
static char LastCookie[256];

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

static BOOL DefaultPath; /* no path attribute */

static DWORD WINAPI ProxyThread(LPVOID Parameter)
{
    char Request[4096], Answer[1024], Extra[512];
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
        if (Length)
        {
            Extra[0] = 0;
            if (strstr(Request, "/set HTTP/"))
                _snprintf(Extra, sizeof(Extra), "Set-Cookie: %s%s\r\n", SetCookie, DefaultPath ? "" : "; path=/");
            GetHeader(Request, "Host: ", LastHost, sizeof(LastHost));
            GetHeader(Request, "Cookie: ", LastCookie, sizeof(LastCookie));
            if (strstr(Request, "/go HTTP/"))
                _snprintf(Answer, sizeof(Answer),
                          "HTTP/1.1 302 Found\r\nLocation: http://%s/end\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Target);
            else
                _snprintf(Answer, sizeof(Answer), "HTTP/1.1 200 OK\r\n%sContent-Length: 0\r\nConnection: close\r\n\r\n", Extra);
            send(Client, Answer, (int)strlen(Answer), 0);
        }
        shutdown(Client, SD_SEND);
        closesocket(Client);
    }
    return 0;
}

static BOOL Get(HINTERNET Session, const char *Host, const WCHAR *Path, const WCHAR *Headers)
{
    HINTERNET Connect, Request;
    WCHAR HostW[256];
    BOOL Ret;

    LastHost[0] = LastCookie[0] = 0;
    MultiByteToWideChar(CP_ACP, 0, Host, -1, HostW, _countof(HostW));
    Connect = WinHttpConnect(Session, HostW, INTERNET_DEFAULT_HTTP_PORT, 0);
    ok(Connect != NULL, "WinHttpConnect: %lu\n", GetLastError());
    Request = WinHttpOpenRequest(Connect, L"GET", Path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    ok(Request != NULL, "WinHttpOpenRequest: %lu\n", GetLastError());
    Ret = WinHttpSendRequest(Request, Headers, Headers ? (DWORD)-1 : 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(Request, NULL);
    ok(Ret, "%s%S: %lu\n", Host, Path, GetLastError());
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);
    return Ret;
}

static HINTERNET OpenSession(void)
{
    HINTERNET Session = WinHttpOpen(L"cookies", WINHTTP_ACCESS_TYPE_NAMED_PROXY, Proxy, WINHTTP_NO_PROXY_BYPASS, 0);

    ok(Session != NULL, "WinHttpOpen: %lu\n", GetLastError());
    return Session;
}

static void TestCases(void)
{
    HINTERNET Session;
    ULONG i;

    for (i = 0; i < _countof(Cases); i++)
    {
        Session = OpenSession();
        SetCookie = Cases[i].SetCookie;
        if (Get(Session, Cases[i].SetHost, L"/set", NULL) && Get(Session, Cases[i].GetHost, L"/get", NULL))
        {
            ok(!strcmp(LastHost, Cases[i].GetHost), "%s: the host is %s\n", Cases[i].Name, LastHost);
            ok(!strcmp(LastCookie, Cases[i].Sent ? "c=1" : "(none)"), "%s: '%s' from %s, Cookie to %s: %s\n",
               Cases[i].Name, Cases[i].SetCookie, Cases[i].SetHost, Cases[i].GetHost, LastCookie);
        }
        WinHttpCloseHandle(Session);
    }
}

static void TestRedirect(const char *Cookie, const char *To, const WCHAR *Headers, const char *Expected)
{
    HINTERNET Session = OpenSession();

    SetCookie = Cookie;
    Target = To;
    if (Get(Session, "a.example.test", L"/set", NULL) && Get(Session, "a.example.test", L"/go", Headers))
    {
        ok(!strcmp(LastHost, To), "The host is %s, expected %s\n", LastHost, To);
        ok(!strcmp(LastCookie, Expected), "Redirect to %s after '%s': Cookie: %s, expected %s\n", To, Cookie, LastCookie, Expected);
    }
    WinHttpCloseHandle(Session);
}

static void TestDefaultPath(const char *Cookie, const char *Host)
{
    HINTERNET Session = OpenSession();

    DefaultPath = TRUE;
    SetCookie = Cookie;
    if (Get(Session, "a.example.test", L"/set", NULL) && Get(Session, Host, L"/get", NULL))
        ok(!strcmp(LastCookie, "c=1"), "'%s' without a path, Cookie to %s/get: %s\n", Cookie, Host, LastCookie);
    DefaultPath = FALSE;
    WinHttpCloseHandle(Session);
}

START_TEST(WinHttpCookies)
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
    _snwprintf(Proxy, _countof(Proxy), L"127.0.0.1:%u", ntohs(Address.sin_port));
    Thread = CreateThread(NULL, 0, ProxyThread, NULL, 0, NULL);

    TestCases();
    TestRedirect("c=1", "a.example.test", NULL, "c=1");
    TestRedirect("c=1", "other.test", NULL, "(none)");
    TestRedirect("c=1; domain=example.test", "b.example.test", NULL, "c=1");
    TestRedirect("c=1", "other.test", L"Cookie: own=1\r\n", "own=1");

    TestDefaultPath("c=1", "a.example.test");
    TestDefaultPath("c=1; domain=example.test", "b.example.test");

    closesocket(Listener);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    WSACleanup();
}
