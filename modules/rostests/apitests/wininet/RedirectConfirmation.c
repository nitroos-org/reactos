/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Redirections that are only followed when the user agrees
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1: the first one redirects, the second one is the other server.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-30), the same for 32 and 64 bit. A request that goes on with its
 * method ends with ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, with or without data. The answer can still be read. When the
 * client sends the request again, it goes to the other server.
 * An Authorization header of the application is for the first server only, also when the client agrees.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>
#include <string.h>

typedef struct
{
    const char *Method;
    DWORD Code;             /* the answer of the first server */
    BOOL Async;
    BOOL Data;
    BOOL End;               /* HttpSendRequestEx and HttpEndRequest */
    DWORD Flags;
    DWORD Error;            /* of the request */
    DWORD Status;           /* what the client can query afterwards */
    const char *Last;       /* what the second server got, NULL when it is not asked */
} REDIRECT_TEST;

static char g_Data[] = "12345";

static SOCKET g_Listener[2];
static USHORT g_Port[2];
static LONG g_Asked[2];
static BOOL g_Authorization[2]; /* the last request had the header */
static char g_Request[2][64];   /* method, path and data of the last request */

static HANDLE g_Done;
static DWORD g_Error;
static LONG g_Redirects;

static DWORD WINAPI Server(void *Argument)
{
    int Which = (int)(INT_PTR)Argument, Length, Got, Size;
    char Request[2048], Answer[512], Method[16], Path[16];
    const char *Head, *Field;
    SOCKET Client;

    while ((Client = accept(g_Listener[Which], NULL, NULL)) != INVALID_SOCKET)
    {
        Length = Size = 0;
        Request[0] = 0;
        Head = NULL;
        while (Length < (int)sizeof(Request) - 1)
        {
            if (Head && (int)strlen(Head + 4) >= Size)
                break;
            Got = recv(Client, Request + Length, sizeof(Request) - 1 - Length, 0);
            if (Got <= 0)
                break;
            Length += Got;
            Request[Length] = 0;
            if (!Head && (Head = strstr(Request, "\r\n\r\n")) && (Field = strstr(Request, "Content-Length: ")))
                Size = atoi(Field + 16);
        }
        Method[0] = Path[0] = 0;
        sscanf(Request, "%15s %15s", Method, Path);
        _snprintf(g_Request[Which], sizeof(g_Request[Which]) - 1, "%s %s %s", Method, Path, Head ? Head + 4 : "");
        g_Authorization[Which] = strstr(Request, "\r\nAuthorization:") != NULL;
        InterlockedIncrement(&g_Asked[Which]);

        if (Path[1] == '3')
        {
            sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: http://127.0.0.1:%u/end\r\nContent-Length: 6\r\n"
                    "Connection: close\r\n\r\nmoved!", Path + 1, g_Port[1]);
        }
        else
            strcpy(Answer, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 6\r\nConnection: close\r\n\r\nserved");
        send(Client, Answer, (int)strlen(Answer), 0);
        shutdown(Client, SD_SEND);
        while (recv(Client, Answer, sizeof(Answer), 0) > 0)
            ;
        closesocket(Client);
    }
    return 0;
}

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
            return FALSE;
        }
        g_Port[i] = ntohs(Address.sin_port);
        CloseHandle(CreateThread(NULL, 0, Server, (void *)(INT_PTR)i, 0, NULL));
    }
    return TRUE;
}

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Info, DWORD Length)
{
    if (Status == INTERNET_STATUS_REDIRECT)
        InterlockedIncrement(&g_Redirects);
    if (Status == INTERNET_STATUS_REQUEST_COMPLETE)
    {
        g_Error = ((INTERNET_ASYNC_RESULT *)Info)->dwError;
        SetEvent(g_Done);
    }
}

static DWORD Send(const REDIRECT_TEST *Test, HINTERNET Request)
{
    DWORD Size = Test->Data ? sizeof(g_Data) - 1 : 0, Written = 0, Error;
    INTERNET_BUFFERSA Buffers = { sizeof(Buffers) };
    BOOL Ret;

    ResetEvent(g_Done);
    SetLastError(0);
    if (Test->End)
    {
        Buffers.dwBufferTotal = Size;
        Ret = HttpSendRequestExA(Request, &Buffers, NULL, 0, 0) && InternetWriteFile(Request, g_Data, Size, &Written);
        ok(Ret && Written == Size, "%s %lu: the data was not sent, %lu\n", Test->Method, Test->Code, GetLastError());
        Ret = HttpEndRequestA(Request, NULL, 0, 0);
    }
    else
        Ret = HttpSendRequestA(Request, NULL, 0, Size ? g_Data : NULL, Size);
    Error = Ret ? ERROR_SUCCESS : GetLastError();
    if (Test->Async && Error == ERROR_IO_PENDING)
    {
        ok(WaitForSingleObject(g_Done, 5000) == WAIT_OBJECT_0, "%s %lu: not complete\n", Test->Method, Test->Code);
        Error = g_Error;
    }
    return Error;
}

static void CheckAnswer(const char *Name, HINTERNET Request, DWORD Expected, const char *Body)
{
    DWORD Status = 0, Size = sizeof(Status), Read = 0;
    char Buffer[32] = "";
    BOOL Ret;

    Ret = HttpQueryInfoA(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
    ok(Ret && Status == Expected, "%s: status %lu\n", Name, Status);
    ResetEvent(g_Done);
    Ret = InternetReadFile(Request, Buffer, sizeof(Buffer) - 1, &Read);
    if (!Ret && GetLastError() == ERROR_IO_PENDING)
        Ret = WaitForSingleObject(g_Done, 5000) == WAIT_OBJECT_0 && !g_Error;
    ok(Ret, "%s: InternetReadFile failed, %lu\n", Name, GetLastError());
    ok(!strcmp(Buffer, Body), "%s: read '%s'\n", Name, Buffer);
}

static void TestRedirect(const REDIRECT_TEST *Test)
{
    HINTERNET Session, Connect, Request;
    char Name[64], Path[16], First[64];
    DWORD Error;

    g_Asked[0] = g_Asked[1] = 0;
    memset(g_Request, 0, sizeof(g_Request));
    g_Authorization[0] = g_Authorization[1] = FALSE;
    g_Error = ERROR_IO_PENDING;
    g_Redirects = 0;
    sprintf(Name, "%s %lu%s%s%s%s", Test->Method, Test->Code, Test->Async ? "" : ", synchronous", Test->End ? ", HttpEndRequest" : "",
            Test->Data ? "" : ", no data",
            Test->Flags ? ", flags" : "");
    sprintf(Path, "/%lu", Test->Code);

    Session = InternetOpenA("apitest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Test->Async ? INTERNET_FLAG_ASYNC : 0);
    ok(Session != NULL, "%s: InternetOpen failed, %lu\n", Name, GetLastError());
    Connect = InternetConnectA(Session, "127.0.0.1", g_Port[0], NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
    ok(Connect != NULL, "%s: InternetConnect failed, %lu\n", Name, GetLastError());
    Request = HttpOpenRequestA(Connect, Test->Method, Path, NULL, NULL, NULL,
                               Test->Flags | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_COOKIES, 2);
    ok(Request != NULL, "%s: HttpOpenRequest failed, %lu\n", Name, GetLastError());
    InternetSetStatusCallbackA(Request, StatusCallback);
    ok(HttpAddRequestHeadersA(Request, "Authorization: Basic dGVzdDp0ZXN0\r\n", ~0u, HTTP_ADDREQ_FLAG_ADD),
       "%s: HttpAddRequestHeaders failed, %lu\n", Name, GetLastError());

    Error = Send(Test, Request);
    ok(Error == Test->Error, "%s: the request ended with %lu\n", Name, Error);
    CheckAnswer(Name, Request, Test->Status, Test->Status == 200 ? "served" : "moved!");
    ok(g_Redirects == !(Test->Flags & INTERNET_FLAG_NO_AUTO_REDIRECT), "%s: %ld redirections reported\n", Name, g_Redirects);

    sprintf(First, "%s %s %s", Test->Method, Path, Test->Data ? g_Data : "");
    ok(g_Asked[0] == 1, "%s: the first server was asked %ld times\n", Name, g_Asked[0]);
    ok(!strcmp(g_Request[0], First), "%s: the first server got '%s'\n", Name, g_Request[0]);
    ok(g_Authorization[0], "%s: the first server got no Authorization header\n", Name);
    ok(!g_Authorization[1], "%s: the second server got the Authorization header\n", Name);
    ok(g_Asked[1] == !!Test->Last, "%s: the second server was asked %ld times\n", Name, g_Asked[1]);
    ok(!strcmp(g_Request[1], Test->Last ? Test->Last : ""), "%s: the second server got '%s'\n", Name, g_Request[1]);

    if (Test->Error)
    {
        /* the client agrees */
        Error = Send(Test, Request);
        ok(Error == ERROR_SUCCESS, "%s: sent again, the request ended with %lu\n", Name, Error);
        CheckAnswer(Name, Request, 200, "served");
        sprintf(First, "%s /end %s", Test->Method, Test->Data ? g_Data : "");
        ok(g_Asked[0] == 1, "%s: sent again, the first server was asked %ld times\n", Name, g_Asked[0]);
        ok(g_Asked[1] == 1, "%s: sent again, the second server was asked %ld times\n", Name, g_Asked[1]);
        ok(!g_Authorization[1], "%s: sent again, the second server got the Authorization header\n", Name);
        ok(!strcmp(g_Request[1], First), "%s: sent again, the second server got '%s'\n", Name, g_Request[1]);
    }

    InternetCloseHandle(Request);
    InternetCloseHandle(Connect);
    InternetCloseHandle(Session);
}

START_TEST(RedirectConfirmation)
{
    static const REDIRECT_TEST Tests[] =
    {
        { "GET", 302, TRUE, FALSE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "GET", 302, FALSE, FALSE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "GET", 307, TRUE, FALSE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "GET", 308, TRUE, FALSE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "GET", 302, FALSE, FALSE, FALSE, INTERNET_FLAG_NO_AUTO_REDIRECT, ERROR_SUCCESS, 302, NULL },
        { "POST", 307, TRUE, TRUE, FALSE, INTERNET_FLAG_NO_AUTO_REDIRECT, ERROR_SUCCESS, 307, NULL },
        { "POST", 302, TRUE, TRUE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "POST", 302, FALSE, TRUE, TRUE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "POST", 307, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "POST", 308, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "POST", 307, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "POST", 308, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "POST", 307, FALSE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "POST", 308, FALSE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "POST", 307, FALSE, TRUE, TRUE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "POST", 308, FALSE, TRUE, TRUE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "PUT", 301, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 301, NULL },
        { "PUT", 302, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "PUT", 303, TRUE, TRUE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "PUT", 307, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "PUT", 308, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "PATCH", 301, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 301, NULL },
        { "PATCH", 302, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "PATCH", 303, TRUE, TRUE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "PATCH", 307, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "PATCH", 308, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "PUT", 302, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "PUT", 302, FALSE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "PUT", 302, FALSE, TRUE, TRUE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "DELETE", 301, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 301, NULL },
        { "DELETE", 302, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "DELETE", 303, TRUE, FALSE, FALSE, 0, ERROR_SUCCESS, 200, "GET /end " },
        { "DELETE", 307, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 307, NULL },
        { "DELETE", 308, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 308, NULL },
        { "DELETE", 302, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "OPTIONS", 302, TRUE, FALSE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
        { "PROPFIND", 302, TRUE, TRUE, FALSE, 0, ERROR_HTTP_REDIRECT_NEEDS_CONFIRMATION, 302, NULL },
    };
    WSADATA Data;
    UINT i;

    if (WSAStartup(MAKEWORD(2, 2), &Data) || !StartServers())
    {
        skip("no listener, %d\n", WSAGetLastError());
        return;
    }
    g_Done = CreateEventA(NULL, FALSE, FALSE, NULL);
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
        TestRedirect(&Tests[i]);
    CloseHandle(g_Done);
    closesocket(g_Listener[0]);
    closesocket(g_Listener[1]);
    WSACleanup();
}
