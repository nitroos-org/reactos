/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Certificate errors that a client accepts are accepted until the next redirection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1 that take TLS and clear connections. The certificate is made for the run and goes into no
 * store, so its issuer is not known.
 *
 * "/login" before a path asks for a login first and closes, so one send makes two connections to the first server.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-30 and 12-31), the same for 32 and 64 bit: after every redirection to
 * an https address, of the same server too, the request ends with ERROR_INTERNET_INVALID_CA and is not sent there.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)

static SOCKET g_Listener[2];
static USHORT g_Port[2];
static CRITICAL_SECTION g_Lock;
static char g_Requests[512];    /* server, kind, method and path of each one */

/* "/302ot" answers with a 302 to the other server ("s": to the same one) with TLS ("c": clear);
   "/302r" names only a path of the same server */
static void MakeAnswer(int Which, const char *Path, char *Answer)
{
    if (Path[1] != '3')
    {
        strcpy(Answer, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nContent-Length: 6\r\n"
               "Connection: close\r\n\r\nserved");
        return;
    }
    if (Path[4] == 'r')
    {
        sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: /end\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", Path + 1);
        return;
    }
    /* With "/body" the redirection itself has one, so the connection is kept until that is read */
    sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: %s://127.0.0.1:%u%s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s",
            Path + 1, Path[5] == 't' ? "https" : "http", g_Port[Path[4] == 'o' ? !Which : Which], Path[6] ? Path + 6 : "/end",
            strstr(Path, "/body") ? 6 : 0, strstr(Path, "/body") ? "moved!" : "");
}

static void Serve(int Which, SOCKET Client, TLS_CONNECTION *Tls)
{
    char Request[2048], Answer[300], Method[8] = "", Path[24] = "", Line[64];
    const char *Head = NULL, *Field;
    int Length = 0, Got, Size = 0;

    Request[0] = 0;
    while (Length < (int)sizeof(Request) - 1 && !(Head && (int)strlen(Head + 4) >= Size))
    {
        if (Tls)
            Got = TlsRead(Tls, Request + Length, sizeof(Request) - 1 - Length);
        else
            Got = recv(Client, Request + Length, sizeof(Request) - 1 - Length, 0);
        if (Got <= 0)
            break;
        Length += Got;
        Request[Length] = 0;
        if (!Head && (Head = strstr(Request, "\r\n\r\n")) && (Field = strstr(Request, "Content-Length: ")))
            Size = atoi(Field + 16);
    }
    if (sscanf(Request, "%7s %23s", Method, Path) != 2)
        return;

    sprintf(Line, "%d %s %s %s|", Which, Tls ? "tls" : "clear", Method, Path);
    EnterCriticalSection(&g_Lock);
    if (strlen(g_Requests) + strlen(Line) < sizeof(g_Requests))
        strcat(g_Requests, Line);
    LeaveCriticalSection(&g_Lock);

    if (strncmp(Path, "/login", 6))
        MakeAnswer(Which, Path, Answer);
    else if (strstr(Request, "\r\nAuthorization: Basic "))
        MakeAnswer(Which, Path + 6, Answer);
    else
        strcpy(Answer, "HTTP/1.0 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\nContent-Length: 0\r\n"
               "Connection: close\r\n\r\n");
    if (Tls)
        TlsWrite(Tls, Answer, (int)strlen(Answer));
    else
        send(Client, Answer, (int)strlen(Answer), 0);
}

static DWORD WINAPI Server(void *Argument)
{
    int Which = (int)(INT_PTR)Argument;
    SOCKET Listener = g_Listener[Which];
    DWORD Timeout = 4000;
    TLS_CONNECTION *Tls;
    SOCKET Client;
    char Rest[64];

    while ((Client = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        setsockopt(Client, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
        if (TlsIsWanted(Client))
        {
            Tls = TlsAccept(Client);
            if (Tls)
            {
                Serve(Which, Client, Tls);
                TlsClose(Tls);
            }
        }
        else
            Serve(Which, Client, NULL);
        shutdown(Client, SD_SEND);
        while (recv(Client, Rest, sizeof(Rest), 0) > 0)
            ;
        closesocket(Client);
    }
    return 0;
}

/* Each case has its own ports: what is accepted after an error holds for the server */
static BOOL StartServers(void)
{
    struct sockaddr_in Address;
    int i, Size;

    for (i = 0; i < 2; i++)
    {
        memset(&Address, 0, sizeof(Address));
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Size = sizeof(Address);
        g_Listener[i] = socket(AF_INET, SOCK_STREAM, 0);
        if (g_Listener[i] == INVALID_SOCKET || bind(g_Listener[i], (struct sockaddr *)&Address, sizeof(Address))
            || listen(g_Listener[i], 5) || getsockname(g_Listener[i], (struct sockaddr *)&Address, &Size))
        {
            ok(0, "no listener, %d\n", WSAGetLastError());
            return FALSE;
        }
        g_Port[i] = ntohs(Address.sin_port);
    }
    for (i = 0; i < 2; i++)
        CloseHandle(CreateThread(NULL, 0, Server, (void *)(INT_PTR)i, 0, NULL));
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

static DWORD SendRequest(HINTERNET Request, BOOL HasData)
{
    static char Data[] = "12345";

    ResetEvent(g_Done);
    if (HttpSendRequestA(Request, NULL, 0, HasData ? Data : NULL, HasData ? 5 : 0))
        return ERROR_SUCCESS;
    if (GetLastError() != ERROR_IO_PENDING)
        return GetLastError();
    ok(WaitForSingleObject(g_Done, 10000) == WAIT_OBJECT_0, "The request does not end\n");
    return g_Error;
}

typedef struct
{
    const char *Name;
    const char *Method, *Path;
    BOOL Tls;               /* the first address is https */
    DWORD Error;
    const char *Requests;
    BOOL Again;             /* accept the certificate and send again */
    const char *After;      /* the requests after that */
} CERTIFICATE_TEST;

static void TestExceptions(BOOL Async)
{
    static const CERTIFICATE_TEST Tests[] =
    {
        { "no redirection", "GET", "/end", TRUE, ERROR_SUCCESS, "0 tls GET /end|" },
        { "https, https, GET 302", "GET", "/302ot", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /302ot|", TRUE, "1 tls GET /end|" },
        { "https, https, GET 301", "GET", "/301ot", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /301ot|" },
        { "https, https, GET 307", "GET", "/307ot", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /307ot|" },
        { "https, https, POST 302", "POST", "/302ot", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls POST /302ot|" },
        { "https, http", "GET", "/302oc", TRUE, ERROR_SUCCESS, "0 tls GET /302oc|1 clear GET /end|" },
        { "http, https", "GET", "/302ot", FALSE, ERROR_INTERNET_INVALID_CA, "0 clear GET /302ot|", TRUE, "1 tls GET /end|" },
        { "https, http, https", "GET", "/302oc/302ot", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /302oc/302ot|1 clear GET /302ot|" },
        { "https, same server, GET 302", "GET", "/302st", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /302st|", TRUE, "0 tls GET /end|" },
        { "https, same server, GET 307", "GET", "/307st", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /307st|" },
        { "https, relative, GET 302", "GET", "/302r", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /302r|", TRUE, "0 tls GET /end|" },
        { "https, relative, GET 307", "GET", "/307r", TRUE, ERROR_INTERNET_INVALID_CA, "0 tls GET /307r|" },
    };
    HINTERNET Session, Connection, Request;
    DWORD Error, Flags, Size;
    BOOL Ret;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartServers())
            return;
        winetest_push_context("%s, %s", Tests[i].Name, Async ? "asynchronous" : "synchronous");
        g_Requests[0] = 0;
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        ok(Session != NULL, "InternetOpen: %lu\n", GetLastError());
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, "127.0.0.1", g_Port[0], NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, Tests[i].Method, Tests[i].Path, NULL, NULL, NULL,
                                   (Tests[i].Tls ? INTERNET_FLAG_SECURE : 0) | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES
                                   | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());

        Flags = ACCEPT_ALL;
        Ret = InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
        ok(Ret, "InternetSetOption: %lu\n", GetLastError());
        Error = SendRequest(Request, Tests[i].Method[0] == 'P');
        ok(Error == Tests[i].Error, "The error is %lu\n", Error);
        ok(!strcmp(g_Requests, Tests[i].Requests), "The servers got '%s'\n", g_Requests);

        if (Error)
        {
            Size = sizeof(Flags);
            Ret = InternetQueryOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, &Size);
            ok(Ret && !(Flags & SECURITY_FLAG_IGNORE_UNKNOWN_CA), "The flags are %lx\n", Flags);

            /* Without a new answer it stays an error */
            g_Requests[0] = 0;
            Error = SendRequest(Request, FALSE);
            ok(Error == ERROR_INTERNET_INVALID_CA, "The error is %lu\n", Error);
            ok(!g_Requests[0], "The servers got '%s'\n", g_Requests);
        }
        if (Tests[i].Again)
        {
            /* The client accepts the certificate again. That Windows refuses it here is measured. */
            Flags = ACCEPT_ALL;
            InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
            Error = SendRequest(Request, FALSE);
            ok(Error == ERROR_SUCCESS || broken(Error == ERROR_INTERNET_INVALID_CA), "The error is %lu\n", Error);
            ok(!strcmp(g_Requests, Tests[i].After) || broken(!g_Requests[0]), "The servers got '%s'\n", g_Requests);
        }
        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener[0]);
        closesocket(g_Listener[1]);
        winetest_pop_context();
    }
}

/* A redirection that needs the client's yes. Measured in the same way: errors that are accepted together with the yes do
   not count for the next server. */
static void TestConfirmation(BOOL Async)
{
    HINTERNET Session, Connection, Request;
    DWORD Error, Flags, Status, Size;
    BOOL Tls;

    for (Tls = FALSE; Tls <= TRUE; Tls++)
    {
        if (!StartServers())
            return;
        winetest_push_context("%s, https, POST 307, %s", Tls ? "https" : "http", Async ? "asynchronous" : "synchronous");
        g_Requests[0] = 0;
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
        InternetSetStatusCallbackA(Session, StatusCallback);
        Connection = InternetConnectA(Session, "127.0.0.1", g_Port[0], NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, "POST", "/307ot", NULL, NULL, NULL,
                                   (Tls ? INTERNET_FLAG_SECURE : 0) | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES
                                   | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 1);
        ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());

        Flags = ACCEPT_ALL;
        InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
        Error = SendRequest(Request, TRUE);
        ok(Error == ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, "The error is %lu\n", Error);
        ok(!strcmp(g_Requests, Tls ? "0 tls POST /307ot|" : "0 clear POST /307ot|"), "The servers got '%s'\n", g_Requests);

        g_Requests[0] = 0;
        InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
        Error = SendRequest(Request, TRUE);
        ok(Error == ERROR_INTERNET_INVALID_CA, "Sent again, the error is %lu\n", Error);
        ok(!g_Requests[0], "Sent again, the servers got '%s'\n", g_Requests);
        Status = 0xdead;
        Size = sizeof(Status);
        HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
        ok(!Status, "Sent again, the status is %lu\n", Status);

        InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
        Error = SendRequest(Request, TRUE);
        ok(Error == ERROR_SUCCESS || broken(Error == ERROR_INTERNET_INVALID_CA), "Accepted, the error is %lu\n", Error);
        ok(!strcmp(g_Requests, "1 tls POST /end|") || broken(!g_Requests[0]), "Accepted, the servers got '%s'\n", g_Requests);

        InternetCloseHandle(Request);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
        closesocket(g_Listener[0]);
        closesocket(g_Listener[1]);
        winetest_pop_context();
    }
}

static HINTERNET OpenRequest(HINTERNET *Session, const char *Server, const char *Method, const char *Path, BOOL Async)
{
    HINTERNET Connection, Request;
    DWORD Flags = ACCEPT_ALL;

    g_Requests[0] = 0;
    *Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Async ? INTERNET_FLAG_ASYNC : 0);
    InternetSetStatusCallbackA(*Session, StatusCallback);
    Connection = InternetConnectA(*Session, Server, g_Port[0], "user", "word", INTERNET_SERVICE_HTTP, 0, 1);
    Request = HttpOpenRequestA(Connection, Method, Path, NULL, NULL, NULL,
                               INTERNET_FLAG_SECURE | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES
                               | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 1);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
    return Request;
}

static void CloseServers(HINTERNET Request, HINTERNET Session)
{
    InternetCloseHandle(Request);
    InternetCloseHandle(Session);
    closesocket(g_Listener[0]);
    closesocket(g_Listener[1]);
}

/* What was accepted counts for the login on a second connection of the send, but not after a redirection in it, where the
   certificate is the same one */
static void TestLogin(BOOL Async)
{
    static const struct
    {
        const char *Method, *Path, *Requests;
        BOOL Confirm;
    } Tests[] =
    {
        { "GET", "/login/302ot", "0 tls GET /login/302ot|0 tls GET /login/302ot|" },
        { "GET", "/login/302st", "0 tls GET /login/302st|0 tls GET /login/302st|" },
        { "POST", "/login/307ot", "0 tls POST /login/307ot|0 tls POST /login/307ot|", TRUE },
        { "POST", "/login/307st", "0 tls POST /login/307st|0 tls POST /login/307st|", TRUE },
    };
    HINTERNET Session, Request;
    DWORD Error, Flags = ACCEPT_ALL;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartServers())
            return;
        winetest_push_context("%s %s, %s", Tests[i].Method, Tests[i].Path, Async ? "asynchronous" : "synchronous");
        Request = OpenRequest(&Session, "127.0.0.1", Tests[i].Method, Tests[i].Path, Async);
        Error = SendRequest(Request, Tests[i].Confirm);
        ok(!strcmp(g_Requests, Tests[i].Requests), "The servers got '%s'\n", g_Requests);
        if (Tests[i].Confirm)
        {
            ok(Error == ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, "The error is %lu\n", Error);
            g_Requests[0] = 0;
            InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags));
            Error = SendRequest(Request, TRUE);
            ok(!g_Requests[0], "Sent again, the servers got '%s'\n", g_Requests);
        }
        ok(Error == ERROR_INTERNET_INVALID_CA, "The error is %lu\n", Error);
        CloseServers(Request, Session);
        winetest_pop_context();
    }
}

/* The name of the first server is wrong too, that of the second one is not */
static void TestErrorsOfNextServer(BOOL Async)
{
    static const char *Methods[] = { "GET", "POST", "POST" };
    static const char *Paths[] = { "/307ot/body", "/307ot/body", "/307ot" };
    DWORD Error, Flags, Size, Mask = INTERNET_ERROR_MASK_COMBINED_SEC_CERT;
    HINTERNET Session, Request;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Methods); i++)
    {
        if (!StartServers())
            return;
        winetest_push_context("localhost, %s %s, %s", Methods[i], Paths[i], Async ? "asynchronous" : "synchronous");
        Request = OpenRequest(&Session, "localhost", Methods[i], Paths[i], Async);
        ok(InternetSetOptionA(Request, INTERNET_OPTION_ERROR_MASK, &Mask, sizeof(Mask)), "InternetSetOption: %lu\n", GetLastError());
        Error = SendRequest(Request, i > 0);
        if (i > 0)
        {
            ok(Error == ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, "The error is %lu\n", Error);
            Error = SendRequest(Request, TRUE);
        }
        ok(Error == ERROR_INTERNET_SEC_CERT_ERRORS, "The error is %lu\n", Error);
        Flags = 0xdeadbeef;
        Size = sizeof(Flags);
        InternetQueryOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, &Size);
        ok(Flags == 0x01000000, "The flags are %lx\n", Flags);     /* the unknown issuer only */
        CloseServers(Request, Session);
        winetest_pop_context();
    }
}

START_TEST(CertificateExceptions)
{
    WSADATA Data;

    InitializeCriticalSection(&g_Lock);
    g_Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS server, %d\n", WSAGetLastError());
        return;
    }
    TestExceptions(FALSE);
    TestExceptions(TRUE);
    TestConfirmation(FALSE);
    TestConfirmation(TRUE);
    if (is_reactos())
    {
        TestLogin(FALSE);
        TestLogin(TRUE);
        TestErrorsOfNextServer(FALSE);
        TestErrorsOfNextServer(TRUE);
    }
    else
        skip("A login before the redirection and the error bits after it are not measured on Windows\n");
    WSACleanup();
}
