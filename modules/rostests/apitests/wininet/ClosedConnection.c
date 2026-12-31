/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A request after the server has closed the kept connection goes out on a new connection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is a listener on 127.0.0.1. It says that it keeps the connection, answers one request and closes. A TLS server
 * sends a last record, the close notify, before the end of the connection. Not run on Windows.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)

#define SERVED "served by the server"

#define TLS        0x01
#define KEEPS      0x02     /* the server does not close */
#define NOTIFY     0x04     /* the server sends the close notify */
#define LATE_BODY  0x08     /* the page and the end arrive together, when the headers have been read */
#define NOT_READ   0x10     /* the program does not read the first page */
#define NEW_HANDLE 0x20     /* the second request has a handle of its own */
#define POST       0x40

static SOCKET g_Listener;
static USHORT g_Port;
static DWORD g_Mode;
static LONG g_Connections, g_Requests, g_Bodies, g_Sent;
static HANDLE g_SendBody, g_Closed, g_Done;
static DWORD g_Error;

static int Read(SOCKET Socket, TLS_CONNECTION *Tls, char *Buffer, int Size)
{
    return Tls ? TlsRead(Tls, Buffer, Size) : recv(Socket, Buffer, Size, 0);
}

static void Write(SOCKET Socket, TLS_CONNECTION *Tls, const char *Data)
{
    if (Tls)
        TlsWrite(Tls, Data, (int)strlen(Data));
    else
        send(Socket, Data, (int)strlen(Data), 0);
}

static BOOL ReadRequest(SOCKET Socket, TLS_CONNECTION *Tls)
{
    char Request[2048] = "", Body[5] = "";
    int Length = 0;

    while (Length < (int)sizeof(Request) - 1 && !strstr(Request, "\r\n\r\n"))
    {
        if (Read(Socket, Tls, Request + Length, 1) != 1)
            return FALSE;
        Request[++Length] = 0;
    }
    if (!strncmp(Request, "POST ", 5))
    {
        for (Length = 0; Length < 4; Length++)
        {
            if (Read(Socket, Tls, Body + Length, 1) != 1)
                return FALSE;
        }
        if (!strcmp(Body, "body"))
            InterlockedIncrement(&g_Bodies);
    }
    return TRUE;
}

static DWORD WINAPI ClientThread(void *Argument)
{
    SOCKET Socket = (SOCKET)Argument;
    TLS_CONNECTION *Tls = NULL;
    DWORD Timeout = 5000;

    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    if (!(g_Mode & TLS) || (TlsIsWanted(Socket) && (Tls = TlsAccept(Socket)) != NULL))
    {
        while (ReadRequest(Socket, Tls))
        {
            InterlockedIncrement(&g_Requests);
            Write(Socket, Tls, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 20\r\nConnection: keep-alive\r\n\r\n");
            if (g_Mode & LATE_BODY)
                ok(WaitForSingleObject(g_SendBody, 5000) == WAIT_OBJECT_0, "The headers are not enough for the send\n");
            Write(Socket, Tls, SERVED);
            if (!(g_Mode & KEEPS))
                break;
        }
        if (!(g_Mode & NOTIFY))
            shutdown(Socket, SD_SEND);
        if (Tls)
            TlsClose(Tls);
    }
    closesocket(Socket);
    SetEvent(g_Closed);
    return 0;
}

static DWORD WINAPI Server(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Socket;

    while ((Socket = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        InterlockedIncrement(&g_Connections);
        CloseHandle(CreateThread(NULL, 0, ClientThread, (void *)Socket, 0, NULL));
    }
    return 0;
}

static BOOL StartServer(DWORD Mode)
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
    g_Mode = Mode;
    g_Connections = g_Requests = g_Bodies = g_Sent = 0;
    ResetEvent(g_SendBody);
    ResetEvent(g_Closed);
    CloseHandle(CreateThread(NULL, 0, Server, (void *)g_Listener, 0, NULL));
    return TRUE;
}

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Info, DWORD Size)
{
    if (Status == INTERNET_STATUS_REQUEST_SENT)
        InterlockedIncrement(&g_Sent);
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

static HINTERNET OpenRequest(HINTERNET Connection)
{
    HINTERNET Request;

    Request = HttpOpenRequestA(Connection, g_Mode & POST ? "POST" : "GET", "/page", NULL, NULL, NULL,
                               (g_Mode & TLS ? INTERNET_FLAG_SECURE : 0) | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI
                               | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES, 1);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    return Request;
}

/* Errors that are accepted after a send has failed with them are accepted for the later connections too */
static void AcceptCertificate(HINTERNET Request)
{
    DWORD Error, Flags = ACCEPT_ALL;

    ResetEvent(g_Done);
    Error = Finish(HttpSendRequestA(Request, NULL, 0, NULL, 0));
    ok(Error == ERROR_INTERNET_INVALID_CA, "HttpSendRequest: %lu\n", Error);
    ok(WaitForSingleObject(g_Closed, 10000) == WAIT_OBJECT_0, "The connection is not closed\n");
    ok(!g_Requests && !g_Sent, "%ld requests, %ld sent\n", g_Requests, g_Sent);
    g_Connections = 0;
    ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)), "InternetSetOption: %lu\n", GetLastError());
}

static void WaitForClose(void)
{
    if (g_Mode & KEEPS)
        return;
    ok(WaitForSingleObject(g_Closed, 10000) == WAIT_OBJECT_0, "The connection is not closed\n");
    Sleep(100); /* the end arrives */
}

static void Send(HINTERNET Request, BOOL First)
{
    static char Data[100];
    static DWORD Got;
    DWORD Error, Status = 0, Size = sizeof(Status);
    char Page[200] = "";

    ResetEvent(g_Done);
    Error = Finish(HttpSendRequestA(Request, NULL, 0, g_Mode & POST ? "body" : NULL, g_Mode & POST ? 4 : 0));
    ok(Error == ERROR_SUCCESS, "HttpSendRequest: %lu\n", Error);
    HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
    ok(Status == HTTP_STATUS_OK || Error, "The status is %lu\n", Status);
    if (g_Mode & LATE_BODY)
    {
        SetEvent(g_SendBody);
        if (!Error)
            WaitForClose();
    }
    if (Error || (First && (g_Mode & NOT_READ)))
        return;

    do
    {
        Got = 0;
        ResetEvent(g_Done);
        Error = Finish(InternetReadFile(Request, Data, sizeof(Data) - 1, &Got));
        ok(Error == ERROR_SUCCESS, "InternetReadFile: %lu\n", Error);
        Data[Got] = 0;
        if (strlen(Page) + Got < sizeof(Page))
            strcat(Page, Data);
    } while (Error == ERROR_SUCCESS && Got);
    ok(!strcmp(Page, SERVED), "The page is '%s'\n", Page);
    if (!(g_Mode & LATE_BODY))
        WaitForClose();
}

static void TestClosed(BOOL Async)
{
    static const struct
    {
        const char *Name;
        DWORD Mode;
    } Tests[] =
    {
        { "http, kept", KEEPS },
        { "http, closed", 0 },
        { "https, kept", TLS | KEEPS },
        { "https, kept, new handle", TLS | KEEPS | NEW_HANDLE },
        { "https, kept, first page not read", TLS | KEEPS | NOT_READ },
        { "https, closed without a close notify", TLS },
        { "https, closed", TLS | NOTIFY },
        { "https, closed, new handle", TLS | NOTIFY | NEW_HANDLE },
        { "https, closed, POST", TLS | NOTIFY | POST },
        { "https, page and end together", TLS | NOTIFY | LATE_BODY },
        { "https, page and end together, new handle", TLS | NOTIFY | LATE_BODY | NEW_HANDLE },
        { "https, page and end together, first page not read", TLS | NOTIFY | LATE_BODY | NOT_READ },
    };
    HINTERNET Session, Connection, Request;
    LONG Connections;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartServer(Tests[i].Mode))
            break;
        winetest_push_context("%s, %s", Async ? "asynchronous" : "synchronous", Tests[i].Name);
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, "127.0.0.1", g_Port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = OpenRequest(Connection);
        if (Tests[i].Mode & TLS)
            AcceptCertificate(Request);
        winetest_push_context("first send");
        Send(Request, TRUE);
        winetest_pop_context();
        if (Tests[i].Mode & NEW_HANDLE)
        {
            InternetCloseHandle(Request);
            Request = OpenRequest(Connection);
        }
        winetest_push_context("second send");
        Send(Request, FALSE);
        winetest_pop_context();

        Connections = Tests[i].Mode & KEEPS ? 1 : 2;
        ok(g_Connections == Connections, "%ld connections\n", g_Connections);
        /* None goes into the closed connection first */
        ok(g_Sent == 2, "%ld requests sent\n", g_Sent);
        ok(g_Requests == 2, "%ld requests\n", g_Requests);
        ok(g_Bodies == (Tests[i].Mode & POST ? 2 : 0), "%ld bodies\n", g_Bodies);
        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener);
        winetest_pop_context();
    }
}

START_TEST(ClosedConnection)
{
    WSADATA Data;

    if (!is_reactos())
    {
        skip("Not run on Windows\n");
        return;
    }
    g_Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_SendBody = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_Closed = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    TestClosed(FALSE);
    TestClosed(TRUE);
    WSACleanup();
}
