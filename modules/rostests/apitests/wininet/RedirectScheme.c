/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A request uses a connection of its own scheme: https never a clear one, http never one with TLS
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * One listener on 127.0.0.1 takes TLS and clear connections on the same port and keeps them open. For each connection it
 * notes the handshake and the requests. After it has sent a client to the other scheme it reads nothing more from that
 * connection and only notes whether something arrives. Not measured on Windows.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)

static SOCKET g_Listener;
static USHORT g_Port;
static LONG g_Connections;
static CRITICAL_SECTION g_Lock;
static char g_Log[512];     /* number of the connection, "tls" or "clear", then "hello", "more" or method and path */

typedef struct
{
    SOCKET Socket;
    LONG Number;
} CLIENT;

static void Note(LONG Number, BOOL Tls, const char *Method, const char *Path)
{
    char Line[80];

    sprintf(Line, "%ld %s %s%s%s|", Number, Tls ? "tls" : "clear", Method, *Path ? " " : "", Path);
    EnterCriticalSection(&g_Lock);
    if (strlen(g_Log) + strlen(Line) < sizeof(g_Log))
        strcat(g_Log, Line);
    LeaveCriticalSection(&g_Lock);
}

/* TRUE: the connection goes on with the same scheme. "/302t" answers with a 302 to https, "/302c" to http, both on the
   port of the listener. A proxy request for a tunnel is refused. */
static BOOL ServeOne(const CLIENT *Client, TLS_CONNECTION *Tls)
{
    char Request[2048], Answer[256], Method[8] = "", Path[32] = "";
    int Length = 0, Got;
    BOOL GoOn = TRUE;

    Request[0] = 0;
    while (Length < (int)sizeof(Request) - 1 && !strstr(Request, "\r\n\r\n"))
    {
        if (Tls)
            Got = TlsRead(Tls, Request + Length, sizeof(Request) - 1 - Length);
        else
            Got = recv(Client->Socket, Request + Length, sizeof(Request) - 1 - Length, 0);
        if (Got <= 0)
            return FALSE;
        Length += Got;
        Request[Length] = 0;
    }
    if (sscanf(Request, "%7s %31s", Method, Path) != 2)
        return FALSE;
    Note(Client->Number, Tls != NULL, Method, Path);

    if (!strcmp(Method, "CONNECT"))
    {
        strcpy(Answer, "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
               "Content-Length: 0\r\n\r\n");
    }
    else if (!strncmp(Path, "/302", 4))
    {
        sprintf(Answer, "HTTP/1.1 302 Found\r\nLocation: %s://127.0.0.1:%u/end\r\nContent-Length: 0\r\n\r\n",
                Path[4] == 't' ? "https" : "http", g_Port);
        GoOn = ((Path[4] == 't') == (Tls != NULL));
    }
    else
    {
        strcpy(Answer, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nContent-Length: 6\r\n\r\nserved");
    }
    if (Tls)
        TlsWrite(Tls, Answer, (int)strlen(Answer));
    else
        send(Client->Socket, Answer, (int)strlen(Answer), 0);

    if (!GoOn)
    {
        struct timeval Timeout = { 2, 0 };
        u_long Size = 0;
        fd_set Set;

        FD_ZERO(&Set);
        FD_SET(Client->Socket, &Set);
        if (select(0, &Set, NULL, NULL, &Timeout) == 1 && !ioctlsocket(Client->Socket, FIONREAD, &Size) && Size)
            Note(Client->Number, Tls != NULL, "more", "");
    }
    return GoOn;
}

static DWORD WINAPI ClientThread(void *Argument)
{
    CLIENT *Client = Argument;
    TLS_CONNECTION *Tls = NULL;
    DWORD Timeout = 4000;
    BOOL WantsTls;

    setsockopt(Client->Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    WantsTls = TlsIsWanted(Client->Socket);
    if (WantsTls)
    {
        Note(Client->Number, TRUE, "hello", "");
        Tls = TlsAccept(Client->Socket);
    }
    if (Tls || !WantsTls)
    {
        while (ServeOne(Client, Tls))
            ;
    }
    if (Tls)
        TlsClose(Tls);
    closesocket(Client->Socket);
    free(Client);
    return 0;
}

static DWORD WINAPI Server(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Socket;
    CLIENT *Client;

    while ((Socket = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        Client = malloc(sizeof(*Client));
        Client->Socket = Socket;
        Client->Number = InterlockedIncrement(&g_Connections);
        CloseHandle(CreateThread(NULL, 0, ClientThread, Client, 0, NULL));
    }
    return 0;
}

/* A new port for each case: no connection is left from the one before */
static BOOL StartServer(void)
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
    g_Connections = 0;
    g_Log[0] = 0;
    CloseHandle(CreateThread(NULL, 0, Server, (void *)g_Listener, 0, NULL));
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

static DWORD SendRequest(HINTERNET Request)
{
    ResetEvent(g_Done);
    if (HttpSendRequestA(Request, NULL, 0, NULL, 0))
        return ERROR_SUCCESS;
    if (GetLastError() != ERROR_IO_PENDING)
        return GetLastError();
    ok(WaitForSingleObject(g_Done, 10000) == WAIT_OBJECT_0, "The request does not end\n");
    return g_Error;
}

static void AcceptCertificate(HINTERNET Request)
{
    DWORD Flags = ACCEPT_ALL;

    ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)),
       "InternetSetOption: %lu\n", GetLastError());
}

#define REQUEST_FLAGS (INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | \
                       INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD)

static void TestRedirect(BOOL Async)
{
    static const struct
    {
        const char *Name, *Path;
        BOOL Tls;               /* the first address is https */
        DWORD Error;            /* of the request; the certificate is accepted after an error */
        const char *Log, *After;
    } Tests[] =
    {
        { "http to https", "/302t", FALSE, ERROR_INTERNET_INVALID_CA, "1 clear GET /302t|2 tls hello|", "3 tls hello|3 tls GET /end|" },
        { "https to http", "/302c", TRUE, ERROR_SUCCESS, "1 tls hello|1 tls GET /302c|2 clear GET /end|", "" },
        { "http to http", "/302c", FALSE, ERROR_SUCCESS, "1 clear GET /302c|1 clear GET /end|", "" },
    };
    HINTERNET Session, Connection, Request;
    DWORD Error;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        winetest_push_context("%s, %s", Tests[i].Name, Async ? "asynchronous" : "synchronous");
        if (!StartServer())
            break;
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, "127.0.0.1", g_Port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, "GET", Tests[i].Path, NULL, NULL, NULL,
                                   REQUEST_FLAGS | (Tests[i].Tls ? INTERNET_FLAG_SECURE : 0), 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());

        if (Tests[i].Tls)
            AcceptCertificate(Request);
        Error = SendRequest(Request);
        ok(Error == Tests[i].Error, "The error is %lu\n", Error);
        ok(!strcmp(g_Log, Tests[i].Log), "The server got '%s'\n", g_Log);
        if (Error)
        {
            g_Log[0] = 0;
            AcceptCertificate(Request);
            Error = SendRequest(Request);
            ok(Error == ERROR_SUCCESS, "The error is %lu\n", Error);
            ok(!strcmp(g_Log, Tests[i].After), "The server got '%s'\n", g_Log);
        }
        /* What would come late on the connection that was left */
        Sleep(200);
        ok(!strstr(g_Log, "more"), "The server got '%s'\n", g_Log);

        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener);
        winetest_pop_context();
    }
}

/* The proxy refuses the tunnel and keeps the connection. The request sent again asks for the tunnel again. */
static void TestRefusedTunnel(BOOL Async)
{
    HINTERNET Session, Connection, Request;
    DWORD Error, Status, Size;
    char Proxy[40];
    int i;

    winetest_push_context("tunnel, %s", Async ? "asynchronous" : "synchronous");
    if (StartServer())
    {
        sprintf(Proxy, "127.0.0.1:%u", g_Port);
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_PROXY, Proxy, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, "server.test", 443, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, "GET", "/end", NULL, NULL, NULL, REQUEST_FLAGS | INTERNET_FLAG_SECURE, 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
        for (i = 0; i < 2; i++)
        {
            Error = SendRequest(Request);
            ok(Error == ERROR_SUCCESS, "%d: the error is %lu\n", i, Error);
            Status = 0;
            Size = sizeof(Status);
            HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
            ok(Status == HTTP_STATUS_PROXY_AUTH_REQ, "%d: the status is %lu\n", i, Status);
        }
        ok(!strcmp(g_Log, "1 clear CONNECT server.test:443|1 clear CONNECT server.test:443|"), "The proxy got '%s'\n", g_Log);
        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener);
    }
    winetest_pop_context();
}

START_TEST(RedirectScheme)
{
    WSADATA Data;

    if (!is_reactos())
    {
        skip("Not measured\n");
        return;
    }
    InitializeCriticalSection(&g_Lock);
    g_Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    TestRedirect(FALSE);
    TestRedirect(TRUE);
    TestRefusedTunnel(FALSE);
    TestRefusedTunnel(TRUE);
    WSACleanup();
}
