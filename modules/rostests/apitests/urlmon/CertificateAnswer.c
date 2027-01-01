/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A client that accepts the certificate of a server is asked once, one that refuses it gets nothing
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A listener on 127.0.0.1 with TLS. The certificate is made for the run and goes into no store. Not run on Windows.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-31) with another program: the client is asked about
 * ERROR_INTERNET_INVALID_CA, with E_ABORT the binding ends with INET_E_INVALID_CERTIFICATE, with S_OK the page is loaded and
 * the client is not asked for the next two.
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

static SOCKET g_Listener;
static USHORT g_Port;
static BOOL g_Keep;
static LONG g_Requests;
static HRESULT g_Answer;
static DWORD g_Questions, g_Problem;

static DWORD WINAPI ClientThread(void *Argument)
{
    static const char Kept[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nContent-Length: 6\r\n"
                               "Connection: keep-alive\r\n\r\nserved";
    static const char Closed[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nContent-Length: 6\r\n"
                                 "Connection: close\r\n\r\nserved";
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
    return 0;
}

static DWORD WINAPI Server(void *Argument)
{
    SOCKET Listener = (SOCKET)Argument, Socket;

    while ((Socket = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
        CloseHandle(CreateThread(NULL, 0, ClientThread, (void *)Socket, 0, NULL));
    return 0;
}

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
    g_Requests = 0;
    CloseHandle(CreateThread(NULL, 0, Server, (void *)g_Listener, 0, NULL));
    return TRUE;
}

static HRESULT WINAPI Security_QueryInterface(IHttpSecurity *This, REFIID Iid, void **Object);
static ULONG WINAPI Security_AddRef(IHttpSecurity *This) { return 2; }
static ULONG WINAPI Security_Release(IHttpSecurity *This) { return 1; }
static HRESULT WINAPI Security_GetWindow(IHttpSecurity *This, REFGUID Reason, HWND *Window)
{
    *Window = NULL;
    return S_FALSE;
}
static HRESULT WINAPI Security_OnSecurityProblem(IHttpSecurity *This, DWORD Problem)
{
    g_Questions++;
    g_Problem = Problem;
    return g_Answer;
}
static const IHttpSecurityVtbl SecurityVtbl =
{
    Security_QueryInterface, Security_AddRef, Security_Release, Security_GetWindow, Security_OnSecurityProblem
};
static IHttpSecurity g_Security = { &SecurityVtbl };

static HRESULT WINAPI Callback_QueryInterface(IBindStatusCallback *This, REFIID Iid, void **Object);
static ULONG WINAPI Callback_AddRef(IBindStatusCallback *This) { return 2; }
static ULONG WINAPI Callback_Release(IBindStatusCallback *This) { return 1; }
static HRESULT WINAPI Callback_OnStartBinding(IBindStatusCallback *This, DWORD Reserved, IBinding *Binding) { return S_OK; }
static HRESULT WINAPI Callback_GetPriority(IBindStatusCallback *This, LONG *Priority) { return E_NOTIMPL; }
static HRESULT WINAPI Callback_OnLowResource(IBindStatusCallback *This, DWORD Reserved) { return S_OK; }
static HRESULT WINAPI Callback_OnProgress(IBindStatusCallback *This, ULONG Progress, ULONG Max, ULONG Code, LPCWSTR Text) { return S_OK; }
static HRESULT WINAPI Callback_OnStopBinding(IBindStatusCallback *This, HRESULT Result, LPCWSTR Error) { return S_OK; }
static HRESULT WINAPI Callback_GetBindInfo(IBindStatusCallback *This, DWORD *Flags, BINDINFO *Info)
{
    *Flags = BINDF_NO_UI | BINDF_NOWRITECACHE | BINDF_GETNEWESTVERSION | BINDF_PULLDATA;
    return S_OK;
}
static HRESULT WINAPI Callback_OnDataAvailable(IBindStatusCallback *This, DWORD Flags, DWORD Size, FORMATETC *Format, STGMEDIUM *Medium) { return S_OK; }
static HRESULT WINAPI Callback_OnObjectAvailable(IBindStatusCallback *This, REFIID Iid, IUnknown *Object) { return S_OK; }
static const IBindStatusCallbackVtbl CallbackVtbl =
{
    Callback_QueryInterface, Callback_AddRef, Callback_Release, Callback_OnStartBinding, Callback_GetPriority,
    Callback_OnLowResource, Callback_OnProgress, Callback_OnStopBinding, Callback_GetBindInfo, Callback_OnDataAvailable,
    Callback_OnObjectAvailable
};
static IBindStatusCallback g_Callback = { &CallbackVtbl };

static HRESULT WINAPI Callback_QueryInterface(IBindStatusCallback *This, REFIID Iid, void **Object)
{
    *Object = NULL;
    if (IsEqualGUID(Iid, &IID_IUnknown) || IsEqualGUID(Iid, &IID_IBindStatusCallback))
        *Object = &g_Callback;
    else if (IsEqualGUID(Iid, &IID_IHttpSecurity))
        *Object = &g_Security;
    return *Object ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI Security_QueryInterface(IHttpSecurity *This, REFIID Iid, void **Object)
{
    return Callback_QueryInterface(&g_Callback, Iid, Object);
}

static HRESULT Load(HRESULT Answer)
{
    IStream *Stream = NULL;
    IMoniker *Moniker = NULL;
    IBindCtx *Context = NULL;
    WCHAR Url[60];
    char Page[20] = "";
    ULONG Got = 0;
    HRESULT Result;

    g_Answer = Answer;
    g_Questions = g_Problem = 0;
    wsprintfW(Url, L"https://127.0.0.1:%u/page", g_Port);
    Result = CreateURLMoniker(NULL, Url, &Moniker);
    ok(Result == S_OK, "CreateURLMoniker: %lx\n", Result);
    Result = CreateAsyncBindCtx(0, &g_Callback, NULL, &Context);
    ok(Result == S_OK, "CreateAsyncBindCtx: %lx\n", Result);
    Result = IMoniker_BindToStorage(Moniker, Context, NULL, &IID_IStream, (void **)&Stream);
    IBindCtx_Release(Context);
    IMoniker_Release(Moniker);
    if (Stream)
    {
        if (SUCCEEDED(Result))
        {
            IStream_Read(Stream, Page, sizeof(Page) - 1, &Got);
            ok(!strcmp(Page, "served"), "The page is '%s'\n", Page);
        }
        IStream_Release(Stream);
    }
    return Result;
}

START_TEST(CertificateAnswer)
{
    WSADATA Data;
    HRESULT Result;
    UINT Keep, i;

    if (!is_reactos())
    {
        skip("Not run on Windows\n");
        return;
    }
    CoInitialize(NULL);
    if (WSAStartup(MAKEWORD(2, 2), &Data) || !TlsServerStart())
    {
        ok(0, "no TLS, %d\n", WSAGetLastError());
        return;
    }
    for (Keep = 0; Keep < 2; Keep++)
    {
        if (!StartServer(Keep))
            break;
        winetest_push_context(Keep ? "kept" : "not kept");
        for (i = 0; i < 4; i++)
        {
            static const HRESULT Answers[] = { E_ABORT, E_FAIL, S_FALSE, E_ABORT };

            winetest_push_context("refused, %u", i);
            Result = Load(Answers[i]);
            ok(Result == INET_E_INVALID_CERTIFICATE, "The result is %lx\n", Result);
            ok(g_Questions == 1 && g_Problem == ERROR_INTERNET_INVALID_CA, "%lu questions, %lu\n", g_Questions, g_Problem);
            ok(!g_Requests, "%ld requests\n", g_Requests);
            winetest_pop_context();
        }
        Result = Load(S_OK);
        ok(Result == S_OK, "accepted: %lx\n", Result);
        ok(g_Questions == 1 && g_Problem == ERROR_INTERNET_INVALID_CA, "accepted: %lu questions, %lu\n", g_Questions, g_Problem);
        ok(g_Requests == 1, "accepted: %ld requests\n", g_Requests);
        /* The rest of a page: pictures, scripts */
        for (i = 0; i < 3; i++)
        {
            Result = Load(E_ABORT);
            ok(Result == S_OK, "%u after it: %lx\n", i, Result);
            ok(!g_Questions, "%u after it: %lu questions, %lu\n", i, g_Questions, g_Problem);
        }
        ok(g_Requests == 4, "%ld requests\n", g_Requests);
        closesocket(g_Listener);
        winetest_pop_context();
    }
    WSACleanup();
    CoUninitialize();
}
