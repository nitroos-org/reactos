/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A POST that is redirected from https to http goes on only when the client says so
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1 that take TLS and clear connections. The certificate is made for the run and goes into no
 * store, the client accepts it in IHttpSecurity::OnSecurityProblem.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-30) is the error of wininet, 12052 for a POST that a 307 sends from
 * https to http. What urlmon does with it is not measured: the binding must not send the data in clear by itself.
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>

#include <winsock2.h>
#include <ole2.h>
#include <urlmon.h>
#include <wininet.h>
#include <stdio.h>

#include <tlsserver.h>

#define PROBLEM_TO_HTTP 12052 /* ERROR_INTERNET_HTTPS_HTTP_SUBMIT_REDIR */

static const char g_Data[] = "12345";

static SOCKET g_Listener[2];
static USHORT g_Port[2];
static CRITICAL_SECTION g_Lock;
static char g_Requests[512];    /* server, kind, method, path and data of each one */
static LONG g_EncodingFields;       /* in the last one */

/* "/307ct" sends to the other server: the first letter is the kind of the next address, clear or TLS, and the rest is
   for that server */
static void MakeAnswer(int Which, const char *Path, char *Answer)
{
    char Next[32];

    if (Path[1] != '3')
    {
        strcpy(Answer, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 6\r\nConnection: close\r\n\r\nserved");
        return;
    }
    if (Path[5])
        sprintf(Next, "/%.3s%s", Path + 1, Path + 5);
    else
        strcpy(Next, "/end");
    sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: %s://127.0.0.1:%u%s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            Path + 1, Path[4] == 't' ? "https" : "http", g_Port[!Which], Next);
}

static void Serve(int Which, SOCKET Client, TLS_CONNECTION *Tls)
{
    char Request[2048], Answer[256], Method[8] = "", Path[16] = "", Line[128];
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
    if (sscanf(Request, "%7s %15s", Method, Path) != 2)
        return;

    _snprintf(Line, sizeof(Line) - 1, "%d %s %s %s %s|", Which, Tls ? "tls" : "clear", Method, Path, Head ? Head + 4 : "");
    Line[sizeof(Line) - 1] = 0;
    EnterCriticalSection(&g_Lock);
    if (strlen(g_Requests) + strlen(Line) < sizeof(g_Requests))
        strcat(g_Requests, Line);
    g_EncodingFields = 0;
    for (Field = Request; (Field = strstr(Field, "Accept-Encoding:")); Field++)
        g_EncodingFields++;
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
    DWORD Timeout = 4000;
    TLS_CONNECTION *Tls;
    SOCKET Client;
    char Rest[64];

    while ((Client = accept(g_Listener[Which], NULL, NULL)) != INVALID_SOCKET)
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
    }
    for (i = 0; i < 2; i++)
        CloseHandle(CreateThread(NULL, 0, Server, (void *)(INT_PTR)i, 0, NULL));
    return TRUE;
}

#define NO_SECURITY E_NOINTERFACE /* there is no IHttpSecurity to ask */

typedef struct
{
    const char *Name;
    const char *Scheme, *Path;
    BOOL Stream;            /* the data is in a stream */
    HRESULT Answer;         /* to the redirection to http */
    HRESULT Result;
    const char *Requests;
} SECURE_TEST;

static const SECURE_TEST *g_Test;
static BOOL g_Stopped;
static HRESULT g_Result;
static LONG g_ToHttp;           /* questions about the redirection to http */

static HRESULT WINAPI Bsc_QueryInterface(IBindStatusCallback *This, REFIID Iid, void **Object);

static ULONG WINAPI Bsc_AddRef(IBindStatusCallback *This)
{
    return 2;
}

static HRESULT WINAPI Security_QueryInterface(IHttpSecurity *This, REFIID Iid, void **Object)
{
    return Bsc_QueryInterface(NULL, Iid, Object);
}

static ULONG WINAPI Security_AddRef(IHttpSecurity *This)
{
    return 2;
}

static HRESULT WINAPI Security_GetWindow(IHttpSecurity *This, REFGUID Reason, HWND *Window)
{
    *Window = NULL;
    return S_FALSE;
}

static HRESULT WINAPI Security_OnSecurityProblem(IHttpSecurity *This, DWORD Problem)
{
    switch (Problem)
    {
        case ERROR_INTERNET_INVALID_CA:
        case ERROR_INTERNET_SEC_CERT_CN_INVALID:
        case ERROR_INTERNET_SEC_CERT_DATE_INVALID:
            return S_OK;
        case ERROR_INTERNET_SEC_CERT_REV_FAILED:
            return RPC_E_RETRY;
        case PROBLEM_TO_HTTP:
            return ++g_ToHttp == 1 ? g_Test->Answer : E_ABORT;
    }
    ok(0, "%s: problem %lu\n", g_Test->Name, Problem);
    return E_ABORT;
}

static const IHttpSecurityVtbl g_SecurityVtbl =
{
    Security_QueryInterface, Security_AddRef, Security_AddRef, Security_GetWindow, Security_OnSecurityProblem
};
static IHttpSecurity g_Security = { (IHttpSecurityVtbl *)&g_SecurityVtbl };

static HRESULT WINAPI Provider_QueryInterface(IServiceProvider *This, REFIID Iid, void **Object)
{
    return Bsc_QueryInterface(NULL, Iid, Object);
}

static ULONG WINAPI Provider_AddRef(IServiceProvider *This)
{
    return 2;
}

static HRESULT WINAPI Provider_QueryService(IServiceProvider *This, REFGUID Service, REFIID Iid, void **Object)
{
    *Object = NULL;
    if (!IsEqualIID(Iid, &IID_IHttpSecurity))
        return E_NOINTERFACE;
    /* The certificate needs an answer, so it is there until the first server has answered */
    if (g_Test->Answer == NO_SECURITY && g_Requests[0])
        return E_NOINTERFACE;
    *Object = &g_Security;
    return S_OK;
}

static const IServiceProviderVtbl g_ProviderVtbl =
{
    Provider_QueryInterface, Provider_AddRef, Provider_AddRef, Provider_QueryService
};
static IServiceProvider g_Provider = { (IServiceProviderVtbl *)&g_ProviderVtbl };

static HRESULT WINAPI Bsc_OnStartBinding(IBindStatusCallback *This, DWORD Reserved, IBinding *Binding)
{
    return S_OK;
}

static HRESULT WINAPI Bsc_GetPriority(IBindStatusCallback *This, LONG *Priority)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Bsc_OnLowResource(IBindStatusCallback *This, DWORD Reserved)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Bsc_OnProgress(IBindStatusCallback *This, ULONG Progress, ULONG Max, ULONG Code, LPCWSTR Text)
{
    return S_OK;
}

static HRESULT WINAPI Bsc_OnStopBinding(IBindStatusCallback *This, HRESULT Result, LPCWSTR Error)
{
    g_Stopped = TRUE;
    g_Result = Result;
    return S_OK;
}

static HRESULT WINAPI Bsc_GetBindInfo(IBindStatusCallback *This, DWORD *Flags, BINDINFO *Info)
{
    HGLOBAL Data = GlobalAlloc(GPTR, sizeof(g_Data) - 1);
    HRESULT hr;

    *Flags = BINDF_NOWRITECACHE | BINDF_GETNEWESTVERSION | BINDF_SILENTOPERATION | BINDF_NO_UI
           | BINDF_ASYNCHRONOUS | BINDF_ASYNCSTORAGE;
    Info->dwBindVerb = BINDVERB_POST;
    Info->cbstgmedData = sizeof(g_Data) - 1;
    memcpy(Data, g_Data, sizeof(g_Data) - 1);
    if (g_Test->Stream)
    {
        Info->stgmedData.tymed = TYMED_ISTREAM;
        hr = CreateStreamOnHGlobal(Data, TRUE, &Info->stgmedData.pstm);
        ok(hr == S_OK, "%s: no stream, 0x%lx\n", g_Test->Name, hr);
    }
    else
    {
        Info->stgmedData.tymed = TYMED_HGLOBAL;
        Info->stgmedData.hGlobal = Data;
    }
    return S_OK;
}

static HRESULT WINAPI Bsc_OnDataAvailable(IBindStatusCallback *This, DWORD Flags, DWORD Size, FORMATETC *Format, STGMEDIUM *Medium)
{
    return S_OK;
}

static HRESULT WINAPI Bsc_OnObjectAvailable(IBindStatusCallback *This, REFIID Iid, IUnknown *Object)
{
    return E_NOTIMPL;
}

static const IBindStatusCallbackVtbl g_BscVtbl =
{
    Bsc_QueryInterface, Bsc_AddRef, Bsc_AddRef, Bsc_OnStartBinding, Bsc_GetPriority, Bsc_OnLowResource, Bsc_OnProgress,
    Bsc_OnStopBinding, Bsc_GetBindInfo, Bsc_OnDataAvailable, Bsc_OnObjectAvailable
};
static IBindStatusCallback g_Bsc = { (IBindStatusCallbackVtbl *)&g_BscVtbl };

static HRESULT WINAPI Bsc_QueryInterface(IBindStatusCallback *This, REFIID Iid, void **Object)
{
    *Object = NULL;
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IBindStatusCallback))
        *Object = &g_Bsc;
    else if (IsEqualIID(Iid, &IID_IServiceProvider))
        *Object = &g_Provider;
    return *Object ? S_OK : E_NOINTERFACE;
}

static void TestPost(void)
{
    static const SECURE_TEST Tests[] =
    {
        { "307, nobody to ask", "https", "/307c", FALSE, NO_SECURITY, INET_E_SECURITY_PROBLEM, "0 tls POST /307c 12345|" },
        { "308, nobody to ask", "https", "/308c", FALSE, NO_SECURITY, INET_E_SECURITY_PROBLEM, "0 tls POST /308c 12345|" },
        { "307, no answer", "https", "/307c", FALSE, S_FALSE, INET_E_SECURITY_PROBLEM, "0 tls POST /307c 12345|" },
        { "307, client aborts", "https", "/307c", FALSE, E_ABORT, E_ABORT, "0 tls POST /307c 12345|" },
        { "307, client allows", "https", "/307c", FALSE, S_OK, S_OK, "0 tls POST /307c 12345|1 clear POST /end 12345|" },
        { "307, stream, nobody to ask", "https", "/307c", TRUE, NO_SECURITY, INET_E_SECURITY_PROBLEM, "0 tls POST /307c 12345|" },
        { "http, https, http, stream, no answer", "http", "/307tc", TRUE, S_FALSE, INET_E_SECURITY_PROBLEM,
          "0 clear POST /307tc 12345|1 tls POST /307c 12345|" },
        { "302, no question", "https", "/302c", FALSE, E_ABORT, S_OK, "0 tls POST /302c 12345|1 clear GET /end |" },
    };
    IMoniker *Moniker;
    IStream *Stream;
    IBindCtx *Context;
    WCHAR Url[64];
    DWORD Start;
    HRESULT hr;
    MSG Msg;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        g_Test = &Tests[i];
        g_Requests[0] = 0;
        g_ToHttp = 0;
        g_Stopped = FALSE;
        g_Result = E_PENDING;
        Stream = NULL;
        wsprintfW(Url, L"%S://127.0.0.1:%u%S", g_Test->Scheme, g_Port[0], g_Test->Path);
        hr = CreateURLMoniker(NULL, Url, &Moniker);
        ok(hr == S_OK, "CreateURLMoniker returned 0x%lx\n", hr);
        hr = CreateAsyncBindCtx(0, &g_Bsc, NULL, &Context);
        ok(hr == S_OK, "CreateAsyncBindCtx returned 0x%lx\n", hr);
        hr = IMoniker_BindToStorage(Moniker, Context, NULL, &IID_IStream, (void **)&Stream);
        ok(SUCCEEDED(hr), "%s: BindToStorage returned 0x%lx\n", g_Test->Name, hr);
        for (Start = GetTickCount(); !g_Stopped && GetTickCount() - Start < 10000; )
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
        ok(g_Stopped, "%s: not stopped\n", g_Test->Name);
        ok(g_Result == g_Test->Result, "%s: stopped with 0x%lx\n", g_Test->Name, g_Result);
        ok(!strcmp(g_Requests, g_Test->Requests), "%s: the servers got '%s'\n", g_Test->Name, g_Requests);
        ok(g_EncodingFields == 1, "%s: %ld times Accept-Encoding\n", g_Test->Name, g_EncodingFields);
        if (Stream)
            IStream_Release(Stream);
        IBindCtx_Release(Context);
        IMoniker_Release(Moniker);
    }
}

START_TEST(SecureRedirect)
{
    WSADATA Data;

    InitializeCriticalSection(&g_Lock);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart() || !StartServers())
    {
        ok(0, "no listener, %d\n", WSAGetLastError());
        return;
    }
    CoInitialize(NULL);
    TestPost();
    CoUninitialize();
    closesocket(g_Listener[0]);
    closesocket(g_Listener[1]);
    WSACleanup();
}
