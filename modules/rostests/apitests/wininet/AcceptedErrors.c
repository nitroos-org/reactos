/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Certificate errors that a client accepts count for the request handle that accepted them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A listener on 127.0.0.1 with TLS. The certificate is made for the run and goes into no store, so its issuer is not known.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-31), the same for 32 and 64 bit: TestHandles and TestSteps.
 * - Errors that are accepted before the first send count for the first connection of the handle. Accepting them again before
 *   the next send does not help, accepting them after the error does.
 * - After an error they are accepted for the server, so for new handles too.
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
static HANDLE g_Ready;          /* the server has its certificate */

static DWORD WINAPI ClientThread(void *Argument)
{
    static const char Kept[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: keep-alive\r\n\r\nserved";
    static const char Closed[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nserved";
    static const char Login[] = "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\n"
                                "Content-Length: 0\r\nConnection: close\r\n\r\n";
    static const char Moved[] = "HTTP/1.1 302 Found\r\nLocation: /page\r\nContent-Length: 0\r\nConnection: keep-alive\r\n\r\n";
    const char *Answer;
    SOCKET Socket = (SOCKET)Argument;
    TLS_CONNECTION *Tls;
    DWORD Timeout = 5000;
    char Request[2048];
    BOOL Change = FALSE;
    int Length;

    WaitForSingleObject(g_Ready, 10000);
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
            Answer = strstr(Request, " /moved") ? Moved : g_Keep ? Kept : Closed;
            if (strstr(Request, " /login") && !strstr(Request, "\r\nAuthorization: Basic "))
            {
                Answer = Login;
                Change = strstr(Request, " /login-change") != NULL;
                if (Change)
                    ResetEvent(g_Ready);
            }
            TlsWrite(Tls, Answer, (int)strlen(Answer));
        } while (g_Keep);
        TlsClose(Tls);
        if (Change)
        {
            TlsServerStop();
            ok(TlsServerStart(), "no new certificate\n");
            SetEvent(g_Ready);
        }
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

static HINTERNET OpenFlags(const char *Path, BOOL Mask, DWORD Flags)
{
    DWORD Value = INTERNET_ERROR_MASK_COMBINED_SEC_CERT;
    HINTERNET Request;

    Request = HttpOpenRequestA(g_Connect, "GET", Path, NULL, NULL, NULL,
                               INTERNET_FLAG_SECURE | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | INTERNET_FLAG_RELOAD
                               | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | Flags, 0);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    if (Mask)
        ok(InternetSetOptionA(Request, INTERNET_OPTION_ERROR_MASK, &Value, sizeof(Value)), "InternetSetOption: %lu\n", GetLastError());
    return Request;
}

static HINTERNET OpenPath(const char *Path, BOOL Mask)
{
    return OpenFlags(Path, Mask, 0);
}

static HINTERNET OpenRequest(BOOL Mask)
{
    return OpenPath("/page", Mask);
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

/* Of the last send, not of one before */
static DWORD Status(HINTERNET Request)
{
    DWORD Status = 0xdeadbeef, Size = sizeof(Status);

    ok(HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL),
       "HttpQueryInfo: %lu\n", GetLastError());
    return Status;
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
        if (Second == SAME && Keep)
        {
            ok(Error == ERROR_SUCCESS, "The second request: %lu\n", Error);
            ok(g_Requests == 2, "%ld requests\n", g_Requests);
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

/* a: accept the errors, 0: set the flags to 0, s: send, n: close the handle and open a new one */
static void TestSteps(void)
{
    static const struct
    {
        const char *Steps, *Results;    /* of each send: + sent, - certificate error */
        BOOL Keep;
        LONG Connections, Requests;
        const char *Path;
    } Tests[] =
    {
        { "asasas", "+-+", FALSE, 3, 2, "/page" },
        { "assasas", "+-++", FALSE, 4, 3, "/page" },
        { "as0asas", "+-+", FALSE, 3, 2, "/page" },
        { "asnasnas", "+++", FALSE, 3, 3, "/page" },
        { "sassns", "-+++", FALSE, 4, 3, "/page" },
        { "sassns", "-+++", TRUE, 2, 3, "/page" },
        { "asnas", "++", TRUE, 2, 2, "/page" },
        { "asas", "++", TRUE, 1, 3, "/moved" },
    };
    const DWORD Strength = SECURITY_FLAG_STRENGTH_WEAK | SECURITY_FLAG_STRENGTH_MEDIUM | SECURITY_FLAG_STRENGTH_STRONG;
    DWORD Error, Expected, Flags, Failed;
    const char *Step, *Result;
    HINTERNET Request;
    UINT i, Mask;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    for (Mask = 0; Mask < 2; Mask++)
    {
        if (!StartServer(Tests[i].Keep))
            return;
        winetest_push_context("%s, %s, %s, %s", Tests[i].Steps, Tests[i].Path, Tests[i].Keep ? "kept" : "not kept", Mask ? "mask" : "no mask");
        OpenSession("127.0.0.1");
        Request = OpenPath(Tests[i].Path, Mask);
        Failed = 0;
        Result = Tests[i].Results;
        for (Step = Tests[i].Steps; *Step; Step++)
        {
            if (*Step == 'a')
                Accept(Request, ACCEPT_ALL);
            else if (*Step == '0')
                Accept(Request, 0);
            else if (*Step == 'n')
            {
                InternetCloseHandle(Request);
                Request = OpenPath(Tests[i].Path, Mask);
            }
            else
            {
                winetest_push_context("send %u", (UINT)(Result - Tests[i].Results) + 1);
                Error = Send(Request);
                Flags = SecurityFlags(Request);
                ok(Status(Request) == (*Result == '+' ? HTTP_STATUS_OK : 0), "The status is %lu\n", Status(Request));
                if (*Result == '+')
                {
                    ok(Error == ERROR_SUCCESS, "%lu\n", Error);
                    Expected = ACCEPT_ALL | SECURITY_FLAG_SECURE | Failed;
                    ok((Flags & ~Strength) == Expected, "The flags are %lx\n", Flags);
                }
                else
                {
                    Expected = Mask ? ERROR_INTERNET_SEC_CERT_ERRORS : ERROR_INTERNET_INVALID_CA;
                    ok(Error == Expected, "%lu\n", Error);
                    Failed = Mask ? CERT_INVALID_CA : 0;
                    ok(Flags == Failed, "The flags are %lx\n", Flags);
                }
                if (!Tests[i].Keep)
                    WaitForClose();
                Result++;
                winetest_pop_context();
            }
        }
        ok(g_Connections == Tests[i].Connections, "%ld connections\n", g_Connections);
        ok(g_Requests == Tests[i].Requests, "%ld requests\n", g_Requests);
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

static void ChangeCertificate(void)
{
    WaitForClose();
    TlsServerStop();
    ok(TlsServerStart(), "no new certificate\n");
}

/* The request fails, then the errors are accepted. The answer holds for the server while it has that certificate. */
static void TestAnswer(void)
{
    static const struct
    {
        const char *Name;
        BOOL Keep, Mask, Dialog;
        enum { SAME_CERTIFICATE, NEW_AFTER, NEW_BEFORE } Certificate;   /* another one after or before the second send */
        DWORD Error;            /* of a new handle that accepts nothing */
    } Tests[] =
    {
        { "kept, mask", TRUE, TRUE, FALSE, SAME_CERTIFICATE, ERROR_SUCCESS },
        { "not kept, mask", FALSE, TRUE, FALSE, SAME_CERTIFICATE, ERROR_SUCCESS },
        { "kept, no mask", TRUE, FALSE, FALSE, SAME_CERTIFICATE, ERROR_SUCCESS },
        { "not kept, no mask", FALSE, FALSE, FALSE, SAME_CERTIFICATE, ERROR_SUCCESS },
        { "not kept, mask, dialog", FALSE, TRUE, TRUE, SAME_CERTIFICATE, ERROR_SUCCESS },
        { "not kept, mask, another certificate", FALSE, TRUE, FALSE, NEW_AFTER, ERROR_INTERNET_INVALID_CA },
        { "not kept, no mask, another certificate", FALSE, FALSE, FALSE, NEW_AFTER, ERROR_INTERNET_INVALID_CA },
        { "not kept, mask, not the certificate that was asked about", FALSE, TRUE, FALSE, NEW_BEFORE, ERROR_INTERNET_INVALID_CA },
        { "not kept, no mask, not the certificate that was asked about", FALSE, FALSE, FALSE, NEW_BEFORE, ERROR_INTERNET_INVALID_CA },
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
        if (Tests[i].Certificate == NEW_BEFORE)
            ChangeCertificate();
        Error = Send(Request);
        ok(Error == ERROR_SUCCESS, "The second send: %lu\n", Error);
        InternetCloseHandle(Request);

        if (Tests[i].Certificate == NEW_AFTER)
            ChangeCertificate();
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

/* The name is wrong too. A yes is remembered only for the errors that the client did not accept before it was asked. */
static void TestQuestions(void)
{
    enum { NAME = SECURITY_FLAG_IGNORE_CERT_CN_INVALID, ISSUER = SECURITY_FLAG_IGNORE_UNKNOWN_CA };
    static const struct
    {
        const char *Name;
        DWORD Open, Before, Yes[2];     /* flag of HttpOpenRequest, accepted before the first send, after each error */
        DWORD Error;                    /* of a new handle that accepts nothing */
    } Tests[] =
    {
        { "name by HttpOpenRequest", INTERNET_FLAG_IGNORE_CERT_CN_INVALID, 0, { ISSUER }, ERROR_INTERNET_SEC_CERT_CN_INVALID },
        { "name before the send", 0, NAME, { ISSUER }, ERROR_INTERNET_SEC_CERT_CN_INVALID },
        { "issuer before the send", 0, ISSUER, { NAME }, ERROR_INTERNET_INVALID_CA },
        { "issuer, then name", 0, 0, { ISSUER, NAME }, ERROR_SUCCESS },
        { "both at once", 0, 0, { ISSUER | NAME }, ERROR_SUCCESS },
    };
    HINTERNET Request;
    DWORD Error;
    UINT i, j, Mask;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    for (Mask = 0; Mask < 2; Mask++)
    {
        if (!StartServer(FALSE))
            return;
        winetest_push_context("questions, %s, %s", Tests[i].Name, Mask ? "mask" : "no mask");
        OpenSession("localhost");
        Request = OpenFlags("/page", Mask, Tests[i].Open);
        if (Tests[i].Before)
            Accept(Request, Tests[i].Before);
        for (j = 0; j < 2 && Tests[i].Yes[j]; j++)
        {
            Error = Send(Request);
            ok(Error != ERROR_SUCCESS && !g_Requests, "Send %u: %lu, %ld requests\n", j, Error, g_Requests);
            Accept(Request, Tests[i].Yes[j]);
        }
        Error = Send(Request);
        ok(Error == ERROR_SUCCESS, "The last send: %lu\n", Error);
        InternetCloseHandle(Request);

        for (j = 0; j < 2; j++)
        {
            Request = OpenRequest(j);
            Error = Send(Request);
            ok(Error == Tests[i].Error || (j && Tests[i].Error == ERROR_INTERNET_INVALID_CA && Error == ERROR_INTERNET_SEC_CERT_ERRORS),
               "New handle %u: %lu\n", j, Error);
            if (!j)
                InternetCloseHandle(Request);
        }
        ok(g_Requests == (Tests[i].Error ? 1 : 3), "%ld requests\n", g_Requests);
        EndCase(Request);
    }
}

/* The server asks for a login and closes: one send makes two connections. What was accepted before the send counts for
   both, when the certificate is the same. */
static void TestLogin(void)
{
    HINTERNET Request;
    DWORD Error, Expected, Flags;
    UINT Change, Mask;

    for (Change = 0; Change < 2; Change++)
    for (Mask = 0; Mask < 2; Mask++)
    {
        if (!StartServer(FALSE))
            return;
        winetest_push_context("login, %s, %s", Change ? "another certificate" : "same certificate", Mask ? "mask" : "no mask");
        g_Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
        g_Connect = InternetConnectA(g_Session, "127.0.0.1", g_Port, "user", "word", INTERNET_SERVICE_HTTP, 0, 0);
        Request = OpenPath(Change ? "/login-change" : "/login", Mask);
        Accept(Request, ACCEPT_ALL);
        Expected = Mask ? ERROR_INTERNET_SEC_CERT_ERRORS : ERROR_INTERNET_INVALID_CA;
        Error = Send(Request);
        ok(Error == (Change ? Expected : ERROR_SUCCESS), "The send: %lu\n", Error);
        ok(Status(Request) == (Change ? 0 : HTTP_STATUS_OK), "The status is %lu\n", Status(Request));
        ok(g_Connections == 2, "%ld connections\n", g_Connections);
        ok(g_Requests == (Change ? 1 : 2), "%ld requests\n", g_Requests);
        Flags = SecurityFlags(Request);
        if (Change)
            ok(Flags == (Mask ? CERT_INVALID_CA : 0), "The flags are %lx\n", Flags);
        else
            ok((Flags & ACCEPT_ALL) == ACCEPT_ALL, "The flags are %lx\n", Flags);
        WaitForClose();

        /* The next send is another one */
        g_Requests = 0;
        Error = Send(Request);
        ok(Error == Expected, "The next send: %lu\n", Error);
        ok(!g_Requests, "The next send: %ld requests\n", g_Requests);
        EndCase(Request);
    }
}

/* A kept connection with accepted errors, the unknown issuer and the wrong name, is not for another handle */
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
        ok(g_Connections == 2, "%ld connections\n", g_Connections);
        ok(g_Requests == (Tests[i].Error ? 1 : 2), "%ld requests\n", g_Requests);
        EndCase(Request);
    }
}

static BOOL Start(void)
{
    WSADATA Data;

    g_Ready = CreateEventW(NULL, TRUE, TRUE, NULL);
    if (!WSAStartup(MAKEWORD(2, 2), &Data) && TlsServerStart())
        return TRUE;
    ok(0, "no TLS, %d\n", WSAGetLastError());
    return FALSE;
}

START_TEST(AcceptedErrors)
{
    if (!Start())
        return;
    TestHandles();
    TestSteps();
    WSACleanup();
}

START_TEST(CertificateQuestions)
{
    if (!is_reactos())
    {
        skip("Answers, logins and other flags are not measured on Windows\n");
        return;
    }
    if (!Start())
        return;
    TestAnswer();
    TestQuestions();
    TestLogin();
    TestSameErrors();
    WSACleanup();
}
