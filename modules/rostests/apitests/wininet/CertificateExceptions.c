/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Certificate errors that a client accepts are accepted until the next redirection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1 that take TLS and clear connections. The certificate is made for the run and goes into no
 * store, so its issuer is not known.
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
    sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: %s://127.0.0.1:%u%s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            Path + 1, Path[5] == 't' ? "https" : "http", g_Port[Path[4] == 'o' ? !Which : Which], Path[6] ? Path + 6 : "/end");
}

static void Serve(int Which, SOCKET Client, TLS_CONNECTION *Tls)
{
    char Request[2048], Answer[256], Method[8] = "", Path[24] = "", Line[64];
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

    MakeAnswer(Which, Path, Answer);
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
    WSACleanup();
}
