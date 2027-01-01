/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The body of an https request that InternetWriteFile sends goes through the tunnel of the proxy or nowhere
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The proxy is a listener on 127.0.0.1, which is also the server behind the tunnel. It looks at the first byte of what
 * comes, without taking it from the socket, and reads on only for a CONNECT request or for TLS inside the tunnel.
 * Anything else is noted as "clear" and is not read. The errors and the status are the same as on Windows.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)

#define REQUEST_FLAGS (INTERNET_FLAG_SECURE | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | \
                       INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD)

#define BODY "0123456789"
#define TUNNEL "1 CONNECT|"
#define SERVED "1 hello|1 tls POST /up, length 10, got 10|"
/* After a refusal that HttpEndRequest has returned, on a new connection */
#define TUNNEL2 "2 CONNECT|"
#define SERVED2 "2 hello|2 tls POST /up, length 10, got 10|"

static SOCKET g_Listener;
static USHORT g_Port;
static LONG g_Connections, g_Tunnels;
static const char *g_Answers;       /* one letter for each CONNECT request, see AnswerTunnel */
static CRITICAL_SECTION g_Lock;
static char g_Log[512];

static void Note(LONG Number, const char *Text)
{
    char Line[100];

    sprintf(Line, "%ld %s|", Number, Text);
    EnterCriticalSection(&g_Lock);
    if (strlen(g_Log) + strlen(Line) < sizeof(g_Log))
        strcat(g_Log, Line);
    LeaveCriticalSection(&g_Lock);
}

static BOOL ReadHeaders(SOCKET Socket, TLS_CONNECTION *Tls, char *Request, int Size)
{
    int Length = 0;

    /* Byte by byte: nothing after the headers is taken */
    Request[0] = 0;
    while (Length < Size - 1 && !strstr(Request, "\r\n\r\n"))
    {
        if ((Tls ? TlsRead(Tls, Request + Length, 1) : recv(Socket, Request + Length, 1, 0)) != 1)
            return FALSE;
        Request[++Length] = 0;
    }
    return TRUE;
}

/* 'o': open, 'f': forbidden, 'a': asks for credentials, 'c': the same and closes, 'r': redirection, 'x': no answer.
   Returns 1 when the tunnel is open, 0 when it is refused and -1 when the connection ends. */
static int AnswerTunnel(SOCKET Socket, LONG Number)
{
    char Request[2048], Answer[200];
    LONG Index;
    char Letter;

    if (!ReadHeaders(Socket, NULL, Request, sizeof(Request)))
        return -1;
    if (strncmp(Request, "CONNECT server", 14))
    {
        Note(Number, "CONNECT to another server");
        return -1;
    }
    /* The headers of the application are for the server only */
    Note(Number, strstr(Request, "\r\nX-Test:") || strstr(Request, "\r\nConnection:") || strstr(Request, "\r\nCache-Control:")
                 || !strstr(Request, "\r\nProxy-Connection: Keep-Alive\r\n") ? "CONNECT with other headers" : "CONNECT");

    Index = InterlockedIncrement(&g_Tunnels) - 1;
    Letter = g_Answers[min(Index, (LONG)strlen(g_Answers) - 1)];
    if (Letter == 'x')
        return -1;
    if (Letter == 'o')
        strcpy(Answer, "HTTP/1.1 200 Connection established\r\n\r\n");
    else if (Letter == 'a')
        strcpy(Answer, "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
               "Content-Length: 0\r\n\r\n");
    else if (Letter == 'c')     /* the text of the answer is missing */
        strcpy(Answer, "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\n"
               "Content-Length: 5\r\n\r\n");
    else if (Letter == 'r')
        sprintf(Answer, "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%u/end\r\nContent-Length: 0\r\n\r\n", g_Port);
    else
        strcpy(Answer, "HTTP/1.1 403 Forbidden\r\nContent-Length: 7\r\n\r\nrefused");
    send(Socket, Answer, (int)strlen(Answer), 0);
    return Letter == 'c' ? -1 : Letter == 'o';
}

static BOOL ServeInTunnel(TLS_CONNECTION *Tls, LONG Number)
{
    static const char Answer[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\n"
                                 "Content-Length: 6\r\n\r\nserved";
    char Request[2048], Text[90], Method[8] = "", Path[16] = "", Body[32];
    const char *Header;
    int Length = -1, Got = 0, Ret;

    if (!ReadHeaders(INVALID_SOCKET, Tls, Request, sizeof(Request)) || sscanf(Request, "%7s %15s", Method, Path) != 2)
        return FALSE;
    Header = strstr(Request, "\r\nContent-Length: ");
    if (Header)
        Length = atoi(Header + 18);
    while (Got < Length && Got < (int)sizeof(Body) && (Ret = TlsRead(Tls, Body + Got, sizeof(Body) - Got)) > 0)
        Got += Ret;
    sprintf(Text, "tls %s %s, length %d, got %d%s%s", Method, Path, Length, Got,
            Got == 10 && memcmp(Body, BODY, 10) ? " other" : "", strstr(Request, "\r\nX-Test: 1\r\n") ? "" : " without X-Test");
    Note(Number, Text);
    return TlsWrite(Tls, Answer, sizeof(Answer) - 1) > 0;
}

static DWORD WINAPI ClientThread(void *Argument)
{
    SOCKET Socket = (SOCKET)Argument;
    LONG Number = InterlockedIncrement(&g_Connections);
    TLS_CONNECTION *Tls;
    DWORD Timeout = 4000;
    int Tunnel = 0;
    char First;

    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    while (!Tunnel && recv(Socket, &First, 1, MSG_PEEK) == 1)
    {
        if (First != 'C')
        {
            Note(Number, "clear");
            break;
        }
        Tunnel = AnswerTunnel(Socket, Number);
    }
    if (Tunnel == 1 && recv(Socket, &First, 1, MSG_PEEK) == 1)
    {
        if (TlsIsWanted(Socket))
        {
            Note(Number, "hello");
            Tls = TlsAccept(Socket);
            if (Tls)
            {
                while (ServeInTunnel(Tls, Number))
                    ;
                TlsClose(Tls);
            }
        }
        else
        {
            Note(Number, "clear");
        }
    }
    closesocket(Socket);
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
    g_Connections = g_Tunnels = 0;
    g_Answers = Answers;
    g_Log[0] = 0;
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

typedef struct
{
    DWORD Error;            /* of HttpSendRequestEx */
    DWORD Status;           /* 0: HttpEndRequest fails, 200: the body is sent, others: it is not */
    const char *Log;
} SEND;

/* First the start of the body with HttpSendRequestEx, the rest with InternetWriteFile. OwnLength: the application gives
   the length in a header and the whole body with InternetWriteFile. */
static void SendBody(HINTERNET Request, const SEND *Expected, BOOL OwnLength)
{
    INTERNET_BUFFERSA Buffers = { sizeof(Buffers) };
    DWORD Error, Status = 0, Size = sizeof(Status), Written, Start = OwnLength ? 0 : 4;
    BOOL Ret;

    g_Log[0] = 0;
    Buffers.lpcszHeader = OwnLength ? "X-Test: 1\r\nContent-Length: 10\r\n" : "X-Test: 1\r\n";
    Buffers.dwHeadersLength = (DWORD)strlen(Buffers.lpcszHeader);
    if (!OwnLength)
    {
        Buffers.lpvBuffer = (void *)BODY;
        Buffers.dwBufferLength = Start;
        Buffers.dwBufferTotal = 10;
    }

    ResetEvent(g_Done);
    Error = Finish(HttpSendRequestExA(Request, &Buffers, NULL, 0, 1));
    ok(Error == Expected->Error, "HttpSendRequestEx: %lu\n", Error);

    Written = 0xdead;
    SetLastError(0xdead);
    Ret = InternetWriteFile(Request, BODY + Start, 10 - Start, &Written);
    if (Expected->Status == HTTP_STATUS_OK)
        ok(Ret && Written == 10 - Start, "InternetWriteFile: %d, %lu, %lu\n", Ret, Written, GetLastError());
    else
        ok(!Ret && !Written && GetLastError() == ERROR_INTERNET_INCORRECT_HANDLE_STATE,
           "InternetWriteFile: %d, %lu, %lu\n", Ret, Written, GetLastError());

    ResetEvent(g_Done);
    Error = Finish(HttpEndRequestA(Request, NULL, 0, 1));
    ok((Error == ERROR_SUCCESS) == (Expected->Status != 0), "HttpEndRequest: %lu\n", Error);
    if (Expected->Status && Expected->Status != HTTP_STATUS_OK)
    {
        /* The page of the proxy is not given to the application */
        static char Page[20];
        static DWORD Got;

        Got = 0;
        ResetEvent(g_Done);
        Error = Finish(InternetReadFile(Request, Page, sizeof(Page), &Got));
        ok(Error == ERROR_SUCCESS && !Got, "InternetReadFile: %lu, %lu bytes\n", Error, Got);
    }
    if (Expected->Status)
    {
        HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
        ok(Status == Expected->Status, "The status is %lu\n", Status);
    }
    /* What would come late */
    Sleep(100);
    ok(!strcmp(g_Log, Expected->Log), "The proxy got '%s'\n", g_Log);
}

static void TestTunnel(BOOL Async)
{
    static const struct
    {
        const char *Name, *Answers;
        SEND Sends[2];
        BOOL OwnLength, Strict;         /* Strict: the certificate is not accepted */
        int Credentials;                /* given before the send of this number, from 1 */
    } Tests[] =
    {
        { "open", "o", { { 0, 200, TUNNEL SERVED }, { 0, 200, "1 tls POST /up, length 10, got 10|" } } },
        { "length from the application", "o", { { 0, 200, TUNNEL SERVED } }, TRUE },
        { "forbidden, then open", "fo", { { 0, 403, TUNNEL }, { 0, 200, TUNNEL2 SERVED2 } } },
        { "forbidden, then open, length from the application", "fo", { { 0, 403, TUNNEL }, { 0, 200, TUNNEL2 SERVED2 } }, TRUE },
        { "forbidden twice", "ff", { { 0, 403, TUNNEL }, { 0, 403, TUNNEL2 } } },
        { "credentials after the refusal", "aao", { { 0, 407, TUNNEL }, { 0, 200, TUNNEL2 TUNNEL2 SERVED2 } }, FALSE, FALSE, 2 },
        { "credentials before", "ao", { { 0, 200, TUNNEL TUNNEL SERVED } }, FALSE, FALSE, 1 },
        { "redirection", "r", { { ERROR_HTTP_INVALID_SERVER_RESPONSE, 302, TUNNEL } } },
        { "no answer", "x", { { ERROR_HTTP_INVALID_SERVER_RESPONSE, 0, TUNNEL } } },
        { "certificate", "o", { { ERROR_INTERNET_INVALID_CA, 0, TUNNEL "1 hello|" } }, FALSE, TRUE },
    };
    HINTERNET Session, Connection, Request;
    char Name[40], Server[40];
    DWORD Flags;
    UINT i;
    int j;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartProxy(Tests[i].Answers))
            break;
        sprintf(Name, "127.0.0.1:%u", g_Port);
        /* A name for each case: an open tunnel is kept for the next request to the same server */
        sprintf(Server, "server%u%s.test", i, Async ? "a" : "s");
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_PROXY, Name, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, Server, 443, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, "POST", "/up", NULL, NULL, NULL, REQUEST_FLAGS, 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
        for (j = 0; j < 2 && Tests[i].Sends[j].Log; j++)
        {
            winetest_push_context("%s, %s, send %d", Async ? "asynchronous" : "synchronous", Tests[i].Name, j + 1);
            if (!Tests[i].Strict)
            {
                Flags = ACCEPT_ALL;
                ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)),
                   "InternetSetOption: %lu\n", GetLastError());
            }
            if (Tests[i].Credentials == j + 1)
            {
                InternetSetOptionA(Request, INTERNET_OPTION_PROXY_USERNAME, "user", 4);
                InternetSetOptionA(Request, INTERNET_OPTION_PROXY_PASSWORD, "word", 4);
            }
            SendBody(Request, &Tests[i].Sends[j], Tests[i].OwnLength);
            winetest_pop_context();
        }
        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener);
    }
}

static void Accept(HINTERNET Request)
{
    DWORD Flags = ACCEPT_ALL;

    ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)),
       "InternetSetOption: %lu\n", GetLastError());
}

static HINTERNET OpenRequest(HINTERNET *Session, const char *Server, BOOL Async)
{
    HINTERNET Connection, Request;
    char Name[40];

    sprintf(Name, "127.0.0.1:%u", g_Port);
    *Session = InternetOpenA("test", INTERNET_OPEN_TYPE_PROXY, Name, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
    InternetSetStatusCallbackA(*Session, StatusCallback);
    Connection = InternetConnectA(*Session, Server, 443, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
    Request = HttpOpenRequestA(Connection, "POST", "/up", NULL, NULL, NULL, REQUEST_FLAGS, 1);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    return Request;
}

static void SendAtOnce(HINTERNET Request, DWORD ExpectedError, DWORD ExpectedStatus, const char *Log)
{
    DWORD Error, Status = 0, Size = sizeof(Status);

    g_Log[0] = 0;
    ResetEvent(g_Done);
    Error = Finish(HttpSendRequestA(Request, "X-Test: 1\r\n", 11, (void *)BODY, 10));
    ok(Error == ExpectedError, "HttpSendRequest: %lu\n", Error);
    HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
    ok(Status == ExpectedStatus, "The status is %lu\n", Status);
    Sleep(100);
    ok(!strcmp(g_Log, Log), "The proxy got '%s'\n", g_Log);
}

/* The proxy closes the connection of the first request while the tunnel of the second one to the same server is kept.
   That tunnel is for other requests too, because its certificate is accepted after the error.
   The first request goes on in that tunnel as it is: no CONNECT request arrives there. */
static void TestKeptTunnel(BOOL Async)
{
    static const SEND Other = { 0, 200, "3 CONNECT|3 hello|3 tls POST /up, length 10, got 10|" };
    const char *Server = Async ? "serverka.test" : "serverks.test";
    HINTERNET Sessions[2], Requests[2];

    if (!StartProxy("aooc"))
        return;
    winetest_push_context("%s, kept tunnel", Async ? "asynchronous" : "synchronous");
    Requests[0] = OpenRequest(&Sessions[0], Server, Async);
    Accept(Requests[0]);
    SendAtOnce(Requests[0], ERROR_SUCCESS, 407, TUNNEL);
    Requests[1] = OpenRequest(&Sessions[1], Server, Async);
    SendAtOnce(Requests[1], ERROR_INTERNET_INVALID_CA, 0, TUNNEL2 "2 hello|");
    Accept(Requests[1]);
    SendBody(Requests[1], &Other, FALSE);
    InternetCloseHandle(Requests[1]);
    InternetSetOptionA(Requests[0], INTERNET_OPTION_PROXY_USERNAME, "user", 4);
    InternetSetOptionA(Requests[0], INTERNET_OPTION_PROXY_PASSWORD, "word", 4);
    SendAtOnce(Requests[0], ERROR_SUCCESS, 200, TUNNEL "3 tls POST /up, length 10, got 10|");
    InternetCloseHandle(Requests[0]);
    InternetCloseHandle(Sessions[0]);
    InternetCloseHandle(Sessions[1]);
    closesocket(g_Listener);
    winetest_pop_context();
}

/* HttpSendRequest: a redirection as answer to the tunnel request is an error, the next send asks for the tunnel again */
static void TestRedirection(BOOL Async)
{
    HINTERNET Session, Request;

    if (!StartProxy("ro"))
        return;
    winetest_push_context("%s, HttpSendRequest, redirection", Async ? "asynchronous" : "synchronous");
    Request = OpenRequest(&Session, Async ? "serverra.test" : "serverrs.test", Async);
    Accept(Request);
    SendAtOnce(Request, ERROR_HTTP_INVALID_SERVER_RESPONSE, 302, TUNNEL);
    SendAtOnce(Request, ERROR_SUCCESS, 200, TUNNEL SERVED);
    InternetCloseHandle(Request);
    InternetCloseHandle(Session);
    closesocket(g_Listener);
    winetest_pop_context();
}

START_TEST(RequestBodyTunnel)
{
    WSADATA Data;

    if (!is_reactos())
    {
        skip("Not run on Windows\n");
        return;
    }
    InitializeCriticalSection(&g_Lock);
    g_Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    TestTunnel(FALSE);
    TestTunnel(TRUE);
    TestKeptTunnel(FALSE);
    TestKeptTunnel(TRUE);
    TestRedirection(FALSE);
    TestRedirection(TRUE);
    WSACleanup();
}
