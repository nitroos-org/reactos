/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The answer of a proxy to the tunnel request sets no cookies and is not cached for the https server
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The proxy is a listener on 127.0.0.1, which is also the server behind the tunnel. Each answer of the proxy has a cookie,
 * dates and, when it refuses, a page. The names of the servers are the test's own; their cookies and cache entries are
 * removed at the end. Not run on Windows.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)

#define FROM_PROXY "Set-Cookie: proxy=1; path=/\r\nLast-Modified: Mon, 03 Jan 2005 10:00:00 GMT\r\n" \
                   "Expires: Sun, 03 Jan 2060 10:00:00 GMT\r\n"
#define SERVED "served by the server"

static SOCKET g_Listener;
static USHORT g_Port;
static LONG g_Tunnels;
static HANDLE g_Closed;             /* the server has closed the tunnel */
static const char *g_Answers;       /* one letter for each CONNECT request: 'o' open, 'f' 403, 'a' 407 */

static BOOL ReadHeaders(SOCKET Socket, TLS_CONNECTION *Tls, char *Request, int Size)
{
    int Length = 0;

    Request[0] = 0;
    while (Length < Size - 1 && !strstr(Request, "\r\n\r\n"))
    {
        if ((Tls ? TlsRead(Tls, Request + Length, 1) : recv(Socket, Request + Length, 1, 0)) != 1)
            return FALSE;
        Request[++Length] = 0;
    }
    return TRUE;
}

static DWORD WINAPI ClientThread(void *Argument)
{
    static const char Served[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nSet-Cookie: server=1; path=/\r\n"
                                 "Content-Length: 20\r\nConnection: close\r\n\r\n" SERVED;
    SOCKET Socket = (SOCKET)Argument;
    TLS_CONNECTION *Tls;
    DWORD Timeout = 4000;
    char Request[2048], Letter = 0;
    const char *Answer;
    LONG Index;

    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    while (Letter != 'o' && ReadHeaders(Socket, NULL, Request, sizeof(Request)) && !strncmp(Request, "CONNECT ", 8))
    {
        Index = InterlockedIncrement(&g_Tunnels) - 1;
        Letter = g_Answers[min(Index, (LONG)strlen(g_Answers) - 1)];
        if (Letter == 'o')
            Answer = "HTTP/1.1 200 Connection established\r\n" FROM_PROXY "\r\n";
        else if (Letter == 'a')
            Answer = "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n" FROM_PROXY
                     "Content-Length: 7\r\n\r\nrefused";
        else
            Answer = "HTTP/1.1 403 Forbidden\r\n" FROM_PROXY "Content-Length: 7\r\n\r\nrefused";
        send(Socket, Answer, (int)strlen(Answer), 0);
    }
    if (Letter == 'o' && TlsIsWanted(Socket) && (Tls = TlsAccept(Socket)) != NULL)
    {
        if (ReadHeaders(INVALID_SOCKET, Tls, Request, sizeof(Request)))
            TlsWrite(Tls, Served, sizeof(Served) - 1);
        /* The client gets the end of the connection only, without a last TLS record before it */
        shutdown(Socket, SD_SEND);
        TlsClose(Tls);
    }
    closesocket(Socket);
    if (Letter == 'o')
        SetEvent(g_Closed);
    return 0;
}

static DWORD WINAPI Proxy(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Socket;

    while ((Socket = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
        CloseHandle(CreateThread(NULL, 0, ClientThread, (void *)Socket, 0, NULL));
    return 0;
}

static BOOL StartProxy(const char *Answers)
{
    struct sockaddr_in Address;
    int Size = sizeof(Address);

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_Listener = socket(AF_INET, SOCK_STREAM, 0);
    if (g_Listener == INVALID_SOCKET || bind(g_Listener, (struct sockaddr *)&Address, sizeof(Address))
        || listen(g_Listener, 5) || getsockname(g_Listener, (struct sockaddr *)&Address, &Size))
    {
        ok(0, "no listener, %d\n", WSAGetLastError());
        return FALSE;
    }
    g_Port = ntohs(Address.sin_port);
    g_Tunnels = 0;
    g_Answers = Answers;
    CloseHandle(CreateThread(NULL, 0, Proxy, (void *)g_Listener, 0, NULL));
    return TRUE;
}

static HANDLE g_Done;
static DWORD g_Error;

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Info, DWORD Size)
{
    if (Status != INTERNET_STATUS_REQUEST_COMPLETE)
        return;
    g_Error = ((INTERNET_ASYNC_RESULT *)Info)->dwResult ? ERROR_SUCCESS : ((INTERNET_ASYNC_RESULT *)Info)->dwError;
    SetEvent(g_Done);
}

static DWORD Finish(BOOL Ret)
{
    if (Ret)
        return ERROR_SUCCESS;
    if (GetLastError() != ERROR_IO_PENDING)
        return GetLastError();
    ok(WaitForSingleObject(g_Done, 10000) == WAIT_OBJECT_0, "The call does not end\n");
    return g_Error;
}

static void CheckCookies(const char *Url, BOOL Server)
{
    char Cookies[200] = "";
    DWORD Size = sizeof(Cookies);

    InternetGetCookieA(Url, NULL, Cookies, &Size);
    ok(!strcmp(Cookies, Server ? "server=1" : ""), "The cookies are '%s'\n", Cookies);
}

/* Served: there is an entry with the page of the server, which has no date */
static void CheckCache(const char *Url, BOOL Served)
{
    union
    {
        INTERNET_CACHE_ENTRY_INFOA Info;
        char Buffer[2048];
    } Entry;
    DWORD Size = sizeof(Entry);
    ULARGE_INTEGER Now, Expires;
    BOOL Ret;

    memset(&Entry, 0, sizeof(Entry));
    SetLastError(0xdead);
    Ret = GetUrlCacheEntryInfoA(Url, &Entry.Info, &Size);
    if (!Served)
    {
        ok(!Ret && GetLastError() == ERROR_FILE_NOT_FOUND, "There is a cache entry: %d, %lu, %lu bytes\n",
           Ret, GetLastError(), Entry.Info.dwSizeLow);
        return;
    }
    ok(Ret, "GetUrlCacheEntryInfo: %lu\n", GetLastError());
    ok(Entry.Info.dwSizeLow == sizeof(SERVED) - 1, "The entry has %lu bytes\n", Entry.Info.dwSizeLow);
    ok(!Entry.Info.LastModifiedTime.dwLowDateTime && !Entry.Info.LastModifiedTime.dwHighDateTime, "Last modified: %08lx%08lx\n",
       Entry.Info.LastModifiedTime.dwHighDateTime, Entry.Info.LastModifiedTime.dwLowDateTime);
    GetSystemTimeAsFileTime((FILETIME *)&Now);
    Expires.LowPart = Entry.Info.ExpireTime.dwLowDateTime;
    Expires.HighPart = Entry.Info.ExpireTime.dwHighDateTime;
    ok(Expires.QuadPart < Now.QuadPart + 24 * 3600 * (ULONGLONG)10000000, "Expires: %08lx%08lx\n",
       Entry.Info.ExpireTime.dwHighDateTime, Entry.Info.ExpireTime.dwLowDateTime);
}

static void Send(HINTERNET Request, BOOL Extended, DWORD ExpectedStatus)
{
    static char Data[100];
    static DWORD Got;
    DWORD Error, Status = 0, Size = sizeof(Status), Total = 0;
    /* HttpEndRequest leaves nothing to read of the proxy's page */
    const char *Expected = ExpectedStatus == HTTP_STATUS_OK ? SERVED : Extended ? "" : "refused";
    char Page[200] = "";

    ResetEvent(g_Done);
    if (Extended)
    {
        Error = Finish(HttpSendRequestExA(Request, NULL, NULL, 0, 1));
        ok(Error == ERROR_SUCCESS, "HttpSendRequestEx: %lu\n", Error);
        ResetEvent(g_Done);
        Error = Finish(HttpEndRequestA(Request, NULL, 0, 1));
        ok(Error == ERROR_SUCCESS, "HttpEndRequest: %lu\n", Error);
    }
    else
    {
        Error = Finish(HttpSendRequestA(Request, NULL, 0, NULL, 0));
        ok(Error == ERROR_SUCCESS, "HttpSendRequest: %lu\n", Error);
    }
    HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
    ok(Status == ExpectedStatus, "The status is %lu\n", Status);

    do
    {
        Got = 0;
        ResetEvent(g_Done);
        Error = Finish(InternetReadFile(Request, Data, sizeof(Data) - 1, &Got));
        ok(Error == ERROR_SUCCESS, "InternetReadFile: %lu\n", Error);
        Data[Got] = 0;
        if (Total + Got < sizeof(Page))
            strcat(Page, Data);
        Total += Got;
    } while (Error == ERROR_SUCCESS && Got && Total < sizeof(Page));
    ok(!strcmp(Page, Expected), "The page is '%s'\n", Page);

    /* The next send does not get a tunnel that is about to close */
    if (ExpectedStatus == HTTP_STATUS_OK)
        ok(WaitForSingleObject(g_Closed, 10000) == WAIT_OBJECT_0, "The tunnel is not closed\n");
}

static void TestAnswers(BOOL Async, BOOL Extended)
{
    static const struct
    {
        const char *Name, *Answers;
        DWORD Statuses[3];          /* of up to three sends with one handle */
        BOOL Credentials;
    } Tests[] =
    {
        { "forbidden, open, forbidden", "fof", { 403, 200, 403 } },
        { "asks for credentials, open, asks", "aoa", { 407, 200, 407 } },
        { "credentials are known", "ao", { 200 }, TRUE },
        { "credentials are refused", "a", { 407 }, TRUE },
    };
    HINTERNET Session, Connection, Request;
    char Name[40], Server[40], Url[80];
    BOOL Served;
    DWORD Flags;
    UINT i, j;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartProxy(Tests[i].Answers))
            break;
        winetest_push_context("%s, %s, %s", Async ? "asynchronous" : "synchronous",
                              Extended ? "HttpSendRequestEx" : "HttpSendRequest", Tests[i].Name);
        sprintf(Name, "127.0.0.1:%u", g_Port);
        sprintf(Server, "proxyanswer%u%c%c.test", i, Async ? 'a' : 's', Extended ? 'e' : 'r');
        sprintf(Url, "https://%s/page", Server);
        DeleteUrlCacheEntryA(Url);  /* of a run that was stopped */

        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_PROXY, Name, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, Server, 443, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, "GET", "/page", NULL, NULL, NULL,
                                   INTERNET_FLAG_SECURE | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | INTERNET_FLAG_RELOAD, 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
        Flags = ACCEPT_ALL;
        ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)),
           "InternetSetOption: %lu\n", GetLastError());
        if (Tests[i].Credentials)
        {
            InternetSetOptionA(Request, INTERNET_OPTION_PROXY_USERNAME, "user", 4);
            InternetSetOptionA(Request, INTERNET_OPTION_PROXY_PASSWORD, "word", 4);
        }
        Served = FALSE;
        for (j = 0; j < 3 && Tests[i].Statuses[j]; j++)
        {
            winetest_push_context("send %u", j + 1);
            Send(Request, Extended, Tests[i].Statuses[j]);
            Served |= Tests[i].Statuses[j] == HTTP_STATUS_OK;
            CheckCookies(Url, Served);
            CheckCache(Url, Served);
            winetest_pop_context();
        }
        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener);

        CheckCache(Url, Served);
        ok(DeleteUrlCacheEntryA(Url) == Served, "DeleteUrlCacheEntry: %lu\n", GetLastError());
        CheckCache(Url, FALSE);
        InternetSetCookieA(Url, NULL, "server=; path=/; expires=Mon, 03 Jan 2005 10:00:00 GMT");
        InternetSetCookieA(Url, NULL, "proxy=; path=/; expires=Mon, 03 Jan 2005 10:00:00 GMT");
        CheckCookies(Url, FALSE);
        winetest_pop_context();
    }
}

START_TEST(ProxyAnswer)
{
    WSADATA Data;

    if (!is_reactos())
    {
        skip("Not run on Windows\n");
        return;
    }
    g_Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_Closed = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    TestAnswers(FALSE, FALSE);
    TestAnswers(FALSE, TRUE);
    TestAnswers(TRUE, FALSE);
    TestAnswers(TRUE, TRUE);
    WSACleanup();
}
