/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Authorization header that follows a redirect
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <winsock2.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>

#define MAX_REQUESTS 8

static const char Basic[] = "Basic dXNlcjpwYXNzd29yZA==";

/* The proxy of the session. It answers every request itself:
 * /logon and /ask want a logon, /proxylogon wants one for the proxy, /logon, /proxylogon and /go redirect, a tunnel is
 * refused, everything else is there. */
static struct
{
    SOCKET Listener;
    const char *Location;
    int Count;
    char Target[MAX_REQUESTS][128];
    char Logon[MAX_REQUESTS][128];
    char ProxyLogon[MAX_REQUESTS][128];
    char Cookie[MAX_REQUESTS][128];
} Proxy;

static void GetHeader(const char *Request, const char *Field, char *Value, size_t Size)
{
    const char *Start = strstr(Request, Field), *End;

    Value[0] = 0;
    if (!Start)
        return;
    Start += strlen(Field);
    End = strstr(Start, "\r\n");
    if (End && (size_t)(End - Start) < Size)
        lstrcpynA(Value, Start, (int)(End - Start) + 1);
}

static void Serve(SOCKET s)
{
    char Request[4096], Reply[512];
    char *Start, *End;
    const char *Logon, *ProxyLogon;
    int Length = 0, Got;
    DWORD Timeout = 5000;

    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    Request[0] = 0;
    while (!strstr(Request, "\r\n\r\n") && Length < (int)sizeof(Request) - 1)
    {
        Got = recv(s, Request + Length, sizeof(Request) - 1 - Length, 0);
        if (Got <= 0)
            break;
        Length += Got;
        Request[Length] = 0;
    }
    if (!strstr(Request, "\r\n\r\n") || Proxy.Count == MAX_REQUESTS)
        return;
    Logon = Proxy.Logon[Proxy.Count];
    GetHeader(Request, "\r\nAuthorization: ", Proxy.Logon[Proxy.Count], sizeof(Proxy.Logon[0]));
    ProxyLogon = Proxy.ProxyLogon[Proxy.Count];
    GetHeader(Request, "\r\nProxy-Authorization: ", Proxy.ProxyLogon[Proxy.Count], sizeof(Proxy.ProxyLogon[0]));
    GetHeader(Request, "\r\nCookie: ", Proxy.Cookie[Proxy.Count], sizeof(Proxy.Cookie[0]));
    Start = strchr(Request, ' ');
    End = Start ? strchr(Start + 1, ' ') : NULL;
    if (!End)
        return;
    *End = 0;
    /* the default port may be written out or not */
    End = strstr(Start, ":80/");
    if (End)
        memmove(End, End + 3, strlen(End + 3) + 1);
    lstrcpynA(Proxy.Target[Proxy.Count], Start + 1, sizeof(Proxy.Target[0]));

    if (!strncmp(Request, "CONNECT ", 8))
        strcpy(Reply, "HTTP/1.1 403 Forbidden\r\n");
    else if (strstr(Start, "/proxylogon") && !ProxyLogon[0])
        strcpy(Reply, "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"proxy\"\r\n");
    else if ((strstr(Start, "/logon") || strstr(Start, "/ask")) && !Logon[0])
        strcpy(Reply, "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\n");
    else if (strstr(Start, "/logon") || strstr(Start, "/proxylogon") || strstr(Start, "/go"))
        sprintf(Reply, "HTTP/1.1 302 Found\r\nLocation: %s\r\n", Proxy.Location);
    else
        strcpy(Reply, "HTTP/1.1 200 OK\r\n");
    strcat(Reply, "Content-Length: 0\r\nConnection: close\r\n\r\n");
    Proxy.Count++;
    send(s, Reply, (int)strlen(Reply), 0);
    shutdown(s, SD_SEND);
    while (recv(s, Request, sizeof(Request), 0) > 0)
        ;
}

static DWORD WINAPI ProxyThread(PVOID Parameter)
{
    SOCKET s;

    while ((s = accept(Proxy.Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        Serve(s);
        closesocket(s);
    }
    return 0;
}

static HINTERNET Open(HINTERNET Connect, const WCHAR *Path, BOOL Logon)
{
    HINTERNET Request = WinHttpOpenRequest(Connect, L"GET", Path, NULL, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, 0);

    ok(Request != NULL, "WinHttpOpenRequest failed: %lu\n", GetLastError());
    if (Logon)
        ok(WinHttpSetCredentials(Request, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC,
                                 L"user", L"password", NULL),
           "WinHttpSetCredentials failed: %lu\n", GetLastError());
    return Request;
}

static void Send(HINTERNET Request, const char *Name, const WCHAR *Headers, DWORD Expected)
{
    DWORD Status = 0, Size = sizeof(Status);

    Proxy.Count = 0;
    ok(WinHttpSendRequest(Request, Headers, Headers ? ~0u : 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(Request, NULL),
       "%s: failed with %lu\n", Name, GetLastError());
    ok(WinHttpQueryHeaders(Request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &Status, &Size, NULL),
       "%s: no status, error %lu\n", Name, GetLastError());
    ok(Status == Expected, "%s: status %lu, expected %lu\n", Name, Status, Expected);
}

static void CheckRequest(const char *Name, int Index, const char *Target, const char *Logon)
{
    ok(Index < Proxy.Count, "%s: %d requests\n", Name, Proxy.Count);
    if (Index >= Proxy.Count)
        return;
    ok(!strcmp(Proxy.Target[Index], Target), "%s: request %d for %s, expected %s\n",
       Name, Index, Proxy.Target[Index], Target);
    ok(!strcmp(Proxy.Logon[Index], Logon), "%s: request %d with logon '%s', expected '%s'\n",
       Name, Index, Proxy.Logon[Index], Logon);
}

static void SetOptions(HINTERNET Request)
{
    static WCHAR User[] = L"user", Password[] = L"password";
    WCHAR Url[64];
    DWORD Size = sizeof(Url);

    ok(WinHttpSetOption(Request, WINHTTP_OPTION_USERNAME, User, lstrlenW(User)), "error %lu\n", GetLastError());
    ok(WinHttpSetOption(Request, WINHTTP_OPTION_PASSWORD, Password, lstrlenW(Password)), "error %lu\n", GetLastError());
    ok(WinHttpQueryOption(Request, WINHTTP_OPTION_URL, Url, &Size), "no URL, error %lu\n", GetLastError());
    ok(!wcsncmp(Url, L"http://a.test/", 14), "URL '%S'\n", Url);
}

static void CheckNoOptions(HINTERNET Request, const char *Name)
{
    static const DWORD Option[] = { WINHTTP_OPTION_USERNAME, WINHTTP_OPTION_PASSWORD };
    WCHAR Value[64];
    unsigned int i;
    DWORD Size;

    for (i = 0; i < ARRAYSIZE(Option); i++)
    {
        Size = sizeof(Value);
        wcscpy(Value, L"unset");
        ok(WinHttpQueryOption(Request, Option[i], Value, &Size), "%s: option %lu, error %lu\n",
           Name, Option[i], GetLastError());
        ok(!Value[0], "%s: option %lu is '%S'\n", Name, Option[i], Value);
    }
}

/* the logon ends at a redirect on the same server too */
static void TestSameServer(HINTERNET Session)
{
    static const char *Location[] = { "http://a.test/ask", "/ask", "http://a.test:80/ask", "http://A.TEST/ask" };
    HINTERNET Connect, Request;
    unsigned int i;

    for (i = 0; i < ARRAYSIZE(Location); i++)
    {
        Proxy.Location = Location[i];
        Connect = WinHttpConnect(Session, L"a.test", 80, 0);
        ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());

        Request = Open(Connect, L"/logon", TRUE);
        Send(Request, Location[i], NULL, 401);
        ok(Proxy.Count == 2, "%s: %d requests\n", Location[i], Proxy.Count);
        CheckRequest(Location[i], 0, "http://a.test/logon", Basic);
        ok(!Proxy.Logon[1][0], "%s: logon '%s'\n", Location[i], Proxy.Logon[1]);
        WinHttpCloseHandle(Request);

        Request = Open(Connect, L"/logon", FALSE);
        SetOptions(Request);
        Send(Request, Location[i], NULL, 401);
        ok(Proxy.Count == 3, "%s, options: %d requests\n", Location[i], Proxy.Count);
        CheckRequest(Location[i], 1, "http://a.test/logon", Basic);
        ok(!Proxy.Logon[2][0], "%s, options: logon '%s'\n", Location[i], Proxy.Logon[2]);
        WinHttpCloseHandle(Request);

        /* the options end at a redirect that comes before any question, too */
        Request = Open(Connect, L"/go", FALSE);
        SetOptions(Request);
        Send(Request, Location[i], NULL, 401);
        ok(Proxy.Count == 2, "%s, not asked: %d requests\n", Location[i], Proxy.Count);
        CheckRequest(Location[i], 0, "http://a.test/go", "");
        ok(!Proxy.Logon[1][0], "%s, not asked: logon '%s'\n", Location[i], Proxy.Logon[1]);
        CheckNoOptions(Request, Location[i]);
        WinHttpCloseHandle(Request);
        WinHttpCloseHandle(Connect);
    }
}

/* the credentials are used for one exchange */
static void TestOnce(HINTERNET Session)
{
    HINTERNET Connect, Request, Other;

    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());

    Request = Open(Connect, L"/ask", TRUE);
    Send(Request, "credentials", NULL, 200);
    ok(Proxy.Count == 1, "%d requests\n", Proxy.Count);
    CheckRequest("credentials", 0, "http://a.test/ask", Basic);
    Send(Request, "credentials, again", NULL, 401);
    ok(Proxy.Count == 1, "%d requests\n", Proxy.Count);
    CheckRequest("credentials, again", 0, "http://a.test/ask", "");
    ok(WinHttpSetCredentials(Request, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC,
                             L"user", L"password", NULL),
       "WinHttpSetCredentials failed: %lu\n", GetLastError());
    Send(Request, "new credentials", NULL, 200);
    CheckRequest("new credentials", 0, "http://a.test/ask", Basic);
    WinHttpCloseHandle(Request);

    /* the options are not seen by another request of the connection handle */
    Request = Open(Connect, L"/ask", FALSE);
    Other = Open(Connect, L"/ask", FALSE);
    SetOptions(Request);
    CheckNoOptions(Other, "other request");
    Send(Other, "other request", NULL, 401);
    ok(Proxy.Count == 1, "%d requests\n", Proxy.Count);
    CheckRequest("other request", 0, "http://a.test/ask", "");
    Send(Request, "options", NULL, 200);
    ok(Proxy.Count == 2, "%d requests\n", Proxy.Count);
    CheckRequest("options", 1, "http://a.test/ask", Basic);
    CheckNoOptions(Request, "options");
    WinHttpCloseHandle(Other);
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);
}

static void TestLogon(HINTERNET Session)
{
    HINTERNET Connect, Request;

    /* another host does not get the credentials */
    Proxy.Location = "http://other.test/end";
    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = Open(Connect, L"/logon", TRUE);
    Send(Request, "other host", NULL, 200);
    ok(Proxy.Count == 2, "%d requests\n", Proxy.Count);
    CheckRequest("other host", 0, "http://a.test/logon", Basic);
    CheckRequest("other host", 1, "http://other.test/end", "");
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);

    /* not even if it asks, and the application sees the 401 */
    Proxy.Location = "http://other.test/ask";
    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = Open(Connect, L"/logon", TRUE);
    Send(Request, "other host asks", NULL, 401);
    ok(Proxy.Count == 2, "%d requests\n", Proxy.Count);
    CheckRequest("other host asks", 0, "http://a.test/logon", Basic);
    CheckRequest("other host asks", 1, "http://other.test/ask", "");
    /* the credentials do not come back when the request is sent again */
    Send(Request, "sent again", NULL, 401);
    ok(Proxy.Count == 1, "%d requests\n", Proxy.Count);
    CheckRequest("sent again", 0, "http://other.test/ask", "");
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);

    /* a header of the application is sent as it is */
    Proxy.Location = "http://other.test/end";
    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = Open(Connect, L"/go", FALSE);
    Send(Request, "own header", L"Authorization: Test abc\r\n", 200);
    ok(Proxy.Count == 2, "%d requests\n", Proxy.Count);
    CheckRequest("own header", 0, "http://a.test/go", "Test abc");
    CheckRequest("own header", 1, "http://other.test/end", "Test abc");
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);
}

/* a redirect does not change the server of the other requests of the connection handle */
static void TestConnection(HINTERNET Session)
{
    HINTERNET Connect, First, Second, Parent;
    WCHAR Url[64];
    DWORD Size;

    Proxy.Location = "http://other.test/ask";
    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Second = Open(Connect, L"/logon", FALSE);
    First = Open(Connect, L"/logon", FALSE);
    SetOptions(First);
    Send(First, "first", NULL, 401);
    ok(Proxy.Count == 3, "%d requests\n", Proxy.Count);
    CheckRequest("first", 0, "http://a.test/logon", "");
    CheckRequest("first", 1, "http://a.test/logon", Basic);
    CheckRequest("first", 2, "http://other.test/ask", "");

    Size = sizeof(Url);
    ok(WinHttpQueryOption(First, WINHTTP_OPTION_URL, Url, &Size), "error %lu\n", GetLastError());
    ok(!lstrcmpW(Url, L"http://other.test/ask"), "URL %ls\n", Url);
    Parent = NULL;
    Size = sizeof(Parent);
    ok(WinHttpQueryOption(First, WINHTTP_OPTION_PARENT_HANDLE, &Parent, &Size), "error %lu\n", GetLastError());
    ok(Parent == Connect, "parent %p, expected %p\n", Parent, Connect);

    /* a request that was open before the redirect */
    ok(WinHttpSetCredentials(Second, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"password", NULL),
       "WinHttpSetCredentials failed: %lu\n", GetLastError());
    Send(Second, "second", NULL, 401);
    ok(Proxy.Count == 2, "%d requests\n", Proxy.Count);
    CheckRequest("second", 0, "http://a.test/logon", Basic);
    CheckRequest("second", 1, "http://other.test/ask", "");
    WinHttpCloseHandle(Second);
    WinHttpCloseHandle(First);

    /* and one that is opened after it, without the user name of the first */
    Second = Open(Connect, L"/ask", FALSE);
    Send(Second, "third", NULL, 401);
    ok(Proxy.Count == 1, "%d requests\n", Proxy.Count);
    CheckRequest("third", 0, "http://a.test/ask", "");

    /* the request keeps its server when the connection handle is closed first */
    Proxy.Location = "http://other.test/end";
    First = Open(Connect, L"/go", FALSE);
    WinHttpCloseHandle(Connect);
    Send(First, "connection closed", NULL, 200);
    CheckRequest("connection closed", 0, "http://a.test/go", "");
    CheckRequest("connection closed", 1, "http://other.test/end", "");
    WinHttpCloseHandle(First);
    WinHttpCloseHandle(Second);
}

/* the request for a tunnel is in clear text and has nothing that is for the server */
static void TestTunnel(HINTERNET Session)
{
    HINTERNET Connect, Request;

    Connect = WinHttpConnect(Session, L"a.test", 443, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = WinHttpOpenRequest(Connect, L"GET", L"/end", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 WINHTTP_FLAG_SECURE);
    ok(Request != NULL, "WinHttpOpenRequest failed: %lu\n", GetLastError());
    ok(WinHttpSetCredentials(Request, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"password", NULL),
       "WinHttpSetCredentials failed: %lu\n", GetLastError());
    Proxy.Count = 0;
    WinHttpSendRequest(Request, L"Cookie: own=1\r\nProxy-Authorization: Test proxy\r\n", ~0u, NULL, 0, 0, 0);
    CheckRequest("tunnel, credentials", 0, "a.test:443", "");
    ok(!Proxy.Cookie[0][0], "cookie '%s'\n", Proxy.Cookie[0]);
    ok(!strcmp(Proxy.ProxyLogon[0], "Test proxy"), "proxy logon '%s'\n", Proxy.ProxyLogon[0]);
    WinHttpCloseHandle(Request);

    Request = WinHttpOpenRequest(Connect, L"GET", L"/end", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 WINHTTP_FLAG_SECURE);
    ok(Request != NULL, "WinHttpOpenRequest failed: %lu\n", GetLastError());
    Proxy.Count = 0;
    WinHttpSendRequest(Request, L"Authorization: Test abc\r\n", ~0u, NULL, 0, 0, 0);
    CheckRequest("tunnel, own header", 0, "a.test:443", "");
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);
}

/* a server that is reached without the proxy does not get the credentials for the proxy */
static void TestProxyLogon(const WCHAR *Name, USHORT Port)
{
    HINTERNET Session, Connect, Request;
    char Location[64];

    Session = WinHttpOpen(L"winhttp_apitest", WINHTTP_ACCESS_TYPE_NAMED_PROXY, Name, L"127.0.0.1", 0);
    ok(Session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    WinHttpSetTimeouts(Session, 5000, 5000, 5000, 5000);
    sprintf(Location, "http://127.0.0.1:%u/end", Port);
    Proxy.Location = Location;

    Connect = WinHttpConnect(Session, L"a.test", 80, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = Open(Connect, L"/proxylogon", FALSE);
    ok(WinHttpSetCredentials(Request, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"password", NULL),
       "WinHttpSetCredentials failed: %lu\n", GetLastError());
    Send(Request, "proxy logon", NULL, 200);
    ok(Proxy.Count == 3, "%d requests\n", Proxy.Count);
    CheckRequest("proxy logon", 0, "http://a.test/proxylogon", "");
    CheckRequest("proxy logon", 1, "http://a.test/proxylogon", "");
    CheckRequest("proxy logon", 2, "/end", "");
    ok(!Proxy.ProxyLogon[0][0], "proxy logon '%s'\n", Proxy.ProxyLogon[0]);
    ok(!strcmp(Proxy.ProxyLogon[1], Basic), "proxy logon '%s'\n", Proxy.ProxyLogon[1]);
    ok(!Proxy.ProxyLogon[2][0], "proxy logon '%s'\n", Proxy.ProxyLogon[2]);
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);

    /* a header of the application is sent as it is */
    Connect = WinHttpConnect(Session, L"127.0.0.1", Port, 0);
    ok(Connect != NULL, "WinHttpConnect failed: %lu\n", GetLastError());
    Request = Open(Connect, L"/end", FALSE);
    Send(Request, "own proxy header", L"Proxy-Authorization: Test abc\r\n", 200);
    CheckRequest("own proxy header", 0, "/end", "");
    ok(!strcmp(Proxy.ProxyLogon[0], "Test abc"), "proxy logon '%s'\n", Proxy.ProxyLogon[0]);
    WinHttpCloseHandle(Request);
    WinHttpCloseHandle(Connect);
    WinHttpCloseHandle(Session);
}

START_TEST(WinHttpRedirectLogon)
{
    struct sockaddr_in Address;
    int AddressLength = sizeof(Address);
    HINTERNET Session;
    HANDLE Thread;
    WCHAR Name[32];
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data))
    {
        skip("WSAStartup failed\n");
        return;
    }
    Proxy.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Proxy.Listener == INVALID_SOCKET ||
        bind(Proxy.Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Proxy.Listener, 4) ||
        getsockname(Proxy.Listener, (struct sockaddr *)&Address, &AddressLength))
    {
        skip("No listener on the loopback address: %d\n", WSAGetLastError());
        WSACleanup();
        return;
    }
    Thread = CreateThread(NULL, 0, ProxyThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    wsprintfW(Name, L"127.0.0.1:%u", ntohs(Address.sin_port));
    Session = WinHttpOpen(L"winhttp_apitest", WINHTTP_ACCESS_TYPE_NAMED_PROXY, Name, NULL, 0);
    ok(Session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());
    if (Thread && Session)
    {
        WinHttpSetTimeouts(Session, 5000, 5000, 5000, 5000);
        TestSameServer(Session);
        TestOnce(Session);
        TestLogon(Session);
        TestConnection(Session);
        TestTunnel(Session);
        TestProxyLogon(Name, ntohs(Address.sin_port));
    }
    if (Session)
        WinHttpCloseHandle(Session);
    closesocket(Proxy.Listener);
    if (Thread)
    {
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
    }
    WSACleanup();
}
