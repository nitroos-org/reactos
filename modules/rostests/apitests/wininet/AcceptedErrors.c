/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Certificate errors that a client accepts count for the request handle that accepted them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A listener on 127.0.0.1 with TLS. The certificate is made for the run and goes into no store, so its issuer is not known.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-31), the same for 32 and 64 bit: TestHandles. A new handle does not have
 * the accepted errors and does not get the kept connection.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define ACCEPT_ALL (SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | \
                    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_REVOCATION)
#define CERT_INVALID_CA 0x01000000

static SOCKET g_Listener;
static USHORT g_Port;
static BOOL g_Keep;             /* the server keeps its connections */
static LONG g_Connections, g_Requests, g_Open;

static DWORD WINAPI ClientThread(void *Argument)
{
    static const char Kept[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: keep-alive\r\n\r\nserved";
    static const char Closed[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nserved";
    SOCKET Socket = (SOCKET)Argument;
    TLS_CONNECTION *Tls;
    DWORD Timeout = 5000;
    char Request[2048];
    int Length;

    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    if (TlsIsWanted(Socket) && (Tls = TlsAccept(Socket)) != NULL)
    {
        do
        {
            Request[Length = 0] = 0;
            while (Length < (int)sizeof(Request) - 1 && !strstr(Request, "\r\n\r\n") && TlsRead(Tls, Request + Length, 1) == 1)
                Request[++Length] = 0;
            if (!strstr(Request, "\r\n\r\n"))
                break;
            InterlockedIncrement(&g_Requests);
            TlsWrite(Tls, g_Keep ? Kept : Closed, (int)strlen(g_Keep ? Kept : Closed));
        } while (g_Keep);
        TlsClose(Tls);
    }
    closesocket(Socket);
    InterlockedDecrement(&g_Open);
    return 0;
}

static DWORD WINAPI Server(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Socket;

    while ((Socket = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        InterlockedIncrement(&g_Connections);
        InterlockedIncrement(&g_Open);
        CloseHandle(CreateThread(NULL, 0, ClientThread, (void *)Socket, 0, NULL));
    }
    return 0;
}

/* Each case has a port, so a server, of its own */
static BOOL StartServer(BOOL Keep)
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
    g_Keep = Keep;
    g_Connections = g_Requests = 0;
    CloseHandle(CreateThread(NULL, 0, Server, (void *)g_Listener, 0, NULL));
    return TRUE;
}

static HINTERNET g_Session, g_Connect;

static void OpenSession(const char *Name)
{
    g_Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    g_Connect = InternetConnectA(g_Session, Name, g_Port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    ok(g_Connect != NULL, "InternetConnect: %lu\n", GetLastError());
}

static void CloseSession(void)
{
    InternetCloseHandle(g_Connect);
    InternetCloseHandle(g_Session);
}

static HINTERNET OpenRequest(BOOL Mask)
{
    DWORD Value = INTERNET_ERROR_MASK_COMBINED_SEC_CERT;
    HINTERNET Request;

    Request = HttpOpenRequestA(g_Connect, "GET", "/page", NULL, NULL, NULL,
                               INTERNET_FLAG_SECURE | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | INTERNET_FLAG_RELOAD
                               | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES, 0);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    if (Mask)
        ok(InternetSetOptionA(Request, INTERNET_OPTION_ERROR_MASK, &Value, sizeof(Value)), "InternetSetOption: %lu\n", GetLastError());
    return Request;
}

static void Accept(HINTERNET Request, DWORD Flags)
{
    ok(InternetSetOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, sizeof(Flags)), "InternetSetOption: %lu\n", GetLastError());
}

static DWORD SecurityFlags(HINTERNET Request)
{
    DWORD Flags = 0xdeadbeef, Size = sizeof(Flags);

    ok(InternetQueryOptionA(Request, INTERNET_OPTION_SECURITY_FLAGS, &Flags, &Size), "InternetQueryOption: %lu\n", GetLastError());
    return Flags;
}

static DWORD Send(HINTERNET Request)
{
    char Page[20];
    DWORD Got;

    if (!HttpSendRequestA(Request, NULL, 0, NULL, 0))
        return GetLastError();
    while (InternetReadFile(Request, Page, sizeof(Page), &Got) && Got)
        ;
    return ERROR_SUCCESS;
}

/* The end of the connections that the server does not keep has arrived */
static void WaitForClose(void)
{
    int i;

    for (i = 0; i < 100 && g_Open; i++)
        Sleep(50);
    ok(!g_Open, "%ld open connections\n", g_Open);
    Sleep(100);
}

static void EndCase(HINTERNET Request)
{
    InternetCloseHandle(Request);
    CloseSession();
    closesocket(g_Listener);
    winetest_pop_context();
}

/* The first request accepts the errors before it is sent, the second one accepts nothing */
static void TestHandles(void)
{
    enum { SAME, NEW, FIRST_CLOSED, NEW_SESSION };
    static const char *Names[] = { "same handle", "new handle, first one open", "new handle, first one closed", "new session" };
    HINTERNET Request, First;
    DWORD Error, Expected, Flags;
    UINT Keep, Second, Mask;

    for (Keep = 0; Keep < 2; Keep++)
    for (Second = SAME; Second <= NEW_SESSION; Second++)
    for (Mask = 0; Mask < 3; Mask++)        /* 2: on the first handle only */
    {
        if (Mask == 2 && Second == SAME)
            continue;
        if (!StartServer(Keep))
            return;
        winetest_push_context("%s, %s, %s", Keep ? "kept" : "not kept", Names[Second],
                              Mask == 0 ? "no mask" : Mask == 1 ? "mask" : "mask on the first");
        OpenSession("127.0.0.1");
        Request = OpenRequest(Mask != 0);
        Accept(Request, ACCEPT_ALL);
        Error = Send(Request);
        ok(Error == ERROR_SUCCESS, "The first request: %lu\n", Error);
        if (!Keep)
            WaitForClose();
        First = NULL;
        if (Second == NEW)
            First = Request;
        else if (Second != SAME)
            InternetCloseHandle(Request);
        if (Second == NEW_SESSION)
        {
            CloseSession();
            OpenSession("127.0.0.1");
        }
        if (Second != SAME)
        {
            Request = OpenRequest(Mask == 1);
            Flags = SecurityFlags(Request);
            ok(!Flags, "The flags of the new handle are %lx\n", Flags);
        }

        Error = Send(Request);
        Expected = Mask == 1 ? ERROR_INTERNET_SEC_CERT_ERRORS : ERROR_INTERNET_INVALID_CA;
        Flags = SecurityFlags(Request);
        if (Second == SAME)
        {
            /* A new connection of the same handle: Windows asks again */
            ok(Error == ERROR_SUCCESS || broken(!Keep && Error == Expected), "The second request: %lu\n", Error);
            ok(g_Requests == 2 || broken(!Keep && g_Requests == 1), "%ld requests\n", g_Requests);
        }
        else
        {
            ok(Error == Expected, "The second request: %lu\n", Error);
            ok(Flags == (Mask == 1 ? CERT_INVALID_CA : 0), "The flags are %lx\n", Flags);
            ok(g_Requests == 1, "%ld requests\n", g_Requests);
        }
        ok(g_Connections == (Keep && Second == SAME ? 1 : 2), "%ld connections\n", g_Connections);
        if (First)
            InternetCloseHandle(First);
        EndCase(Request);
    }
}

static DWORD WINAPI YesThread(void *Argument)
{
    HWND Dialog = NULL;
    int i;

    /* Only a dialog that belongs to the test's own window */
    for (i = 0; i < 200 && !Dialog; i++)
    {
        Sleep(50);
        Dialog = GetWindow((HWND)Argument, GW_ENABLEDPOPUP);
        if (Dialog == (HWND)Argument || !GetDlgItem(Dialog, IDOK))
            Dialog = NULL;
    }
    ok(Dialog != NULL, "no dialog\n");
    if (Dialog)
        PostMessageW(Dialog, WM_COMMAND, IDOK, 0);
    return 0;
}

/* The request fails, then the errors are accepted. With the mask the answer holds for the server while it has that certificate. */
static void TestAnswer(void)
{
    static const struct
    {
        const char *Name;
        BOOL Keep, Mask, Dialog, NewCertificate;
        DWORD Error;            /* of a new handle that accepts nothing */
    } Tests[] =
    {
        { "kept, mask", TRUE, TRUE, FALSE, FALSE, ERROR_SUCCESS },
        { "not kept, mask", FALSE, TRUE, FALSE, FALSE, ERROR_SUCCESS },
        { "kept, no mask", TRUE, FALSE, FALSE, FALSE, ERROR_INTERNET_INVALID_CA },
        { "not kept, no mask", FALSE, FALSE, FALSE, FALSE, ERROR_INTERNET_INVALID_CA },
        { "not kept, mask, dialog", FALSE, TRUE, TRUE, FALSE, ERROR_SUCCESS },
        { "not kept, mask, another certificate", FALSE, TRUE, FALSE, TRUE, ERROR_INTERNET_INVALID_CA },
    };
    HINTERNET Request;
    DWORD Error, Expected;
    HANDLE Thread;
    HWND Window;
    UINT i, j;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartServer(Tests[i].Keep))
            return;
        winetest_push_context("answer, %s", Tests[i].Name);
        OpenSession("127.0.0.1");
        Request = OpenRequest(Tests[i].Mask);
        Error = Send(Request);
        Expected = Tests[i].Mask ? ERROR_INTERNET_SEC_CERT_ERRORS : ERROR_INTERNET_INVALID_CA;
        ok(Error == Expected, "The first send: %lu\n", Error);
        ok(!g_Requests, "%ld requests\n", g_Requests);
        if (Tests[i].Dialog)
        {
            Window = CreateWindowW(L"static", L"test", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, NULL, NULL, NULL, NULL);
            Thread = CreateThread(NULL, 0, YesThread, Window, 0, NULL);
            Error = InternetErrorDlg(Window, Request, Error, FLAGS_ERROR_UI_FLAGS_CHANGE_OPTIONS, NULL);
            ok(Error == ERROR_SUCCESS, "InternetErrorDlg: %lu\n", Error);
            WaitForSingleObject(Thread, INFINITE);
            CloseHandle(Thread);
            DestroyWindow(Window);
        }
        else
            Accept(Request, ACCEPT_ALL);
        Error = Send(Request);
        ok(Error == ERROR_SUCCESS, "The second send: %lu\n", Error);
        InternetCloseHandle(Request);

        if (Tests[i].NewCertificate)
        {
            WaitForClose();
            TlsServerStop();
            ok(TlsServerStart(), "no new certificate\n");
        }
        for (j = 0; j < 2; j++)     /* the second one with the mask */
        {
            Request = OpenRequest(j);
            Error = Send(Request);
            Expected = Tests[i].Error == ERROR_INTERNET_INVALID_CA && j ? ERROR_INTERNET_SEC_CERT_ERRORS : Tests[i].Error;
            ok(Error == Expected, "New handle %u: %lu\n", j, Error);
            if (!j)
                InternetCloseHandle(Request);
        }
        ok(g_Requests == (Tests[i].Error ? 1 : 3), "%ld requests\n", g_Requests);
        EndCase(Request);
    }
}

/* A kept connection is for a request that accepts the same errors: the unknown issuer and the wrong name */
static void TestSameErrors(void)
{
    static const struct
    {
        const char *Name;
        DWORD Flags, Error;
    } Tests[] =
    {
        { "both", ACCEPT_ALL, ERROR_SUCCESS },
        { "issuer only", ACCEPT_ALL & ~SECURITY_FLAG_IGNORE_CERT_CN_INVALID, ERROR_INTERNET_SEC_CERT_CN_INVALID },
        { "name only", ACCEPT_ALL & ~SECURITY_FLAG_IGNORE_UNKNOWN_CA, ERROR_INTERNET_INVALID_CA },
        { "nothing", 0, ERROR_INTERNET_INVALID_CA },
    };
    HINTERNET Request;
    DWORD Error;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        if (!StartServer(TRUE))
            return;
        winetest_push_context("localhost, the second accepts: %s", Tests[i].Name);
        OpenSession("localhost");
        Request = OpenRequest(FALSE);
        Accept(Request, ACCEPT_ALL);
        Error = Send(Request);
        ok(Error == ERROR_SUCCESS, "The first request: %lu\n", Error);
        InternetCloseHandle(Request);

        Request = OpenRequest(FALSE);
        if (Tests[i].Flags)
            Accept(Request, Tests[i].Flags);
        Error = Send(Request);
        ok(Error == Tests[i].Error, "The second request: %lu\n", Error);
        ok(g_Connections == (Error ? 2 : 1), "%ld connections\n", g_Connections);
        ok(g_Requests == (Tests[i].Error ? 1 : 2), "%ld requests\n", g_Requests);
        EndCase(Request);
    }
}

START_TEST(AcceptedErrors)
{
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    TestHandles();
    if (is_reactos())
    {
        TestAnswer();
        TestSameErrors();
    }
    else
        skip("Answers and other flags are not measured on Windows\n");
    WSACleanup();
}
