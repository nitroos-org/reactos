/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Method and data of the next request when the answer redirects a request with data
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1: the first one redirects, the second one is the other server.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-30), the same for 32 and 64 bit. With
 * BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS a POST goes on as a GET without data after a 301, 302 and 303, and with its
 * data after a 307 and 308. PUT and other methods go on as they are.
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>

#include <winsock2.h>
#include <ole2.h>
#include <urlmon.h>
#include <stdio.h>

static const char g_Data[] = "12345";

static SOCKET g_Listener[2];
static USHORT g_Port[2];
static LONG g_Asked[2];
static char g_Request[2][64];   /* method, path and data of the last request */

static DWORD WINAPI Server(void *Argument)
{
    int Which = (int)(INT_PTR)Argument, Length, Got, Size;
    char Request[2048], Answer[512], Method[8], Path[16];
    const char *Head, *Field, *Target;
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
        sscanf(Request, "%7s %15s", Method, Path);
        _snprintf(g_Request[Which], sizeof(g_Request[Which]) - 1, "%s %s %s", Method, Path, Head ? Head + 4 : "");
        InterlockedIncrement(&g_Asked[Which]);

        Target = !strcmp(Path, "/302-307") ? "/307" : "/end";
        if (Path[1] == '3')
        {
            sprintf(Answer, "HTTP/1.0 %.3s Redirect\r\nLocation: http://127.0.0.1:%u%s\r\nContent-Length: 0\r\n"
                    "Connection: close\r\n\r\n", Path + 1, g_Port[1], Target);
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

typedef struct
{
    const char *Name, *Path;
    BOOL Async;
    BOOL Option;       /* BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS, and there is an IBindCallbackRedirect */
    BOOL Stream;       /* the data is in a stream */
    const WCHAR *Verb; /* not a POST */
    LONG Asked;        /* requests to the other server */
    const char *Last;  /* the last one of them */
} POST_TEST;

static const POST_TEST *g_Test;
static BOOL g_Stopped;
static HRESULT g_Result;

static HRESULT WINAPI Bsc_QueryInterface(IBindStatusCallback *This, REFIID Iid, void **Object);

static ULONG WINAPI Bsc_AddRef(IBindStatusCallback *This)
{
    return 2;
}

static HRESULT WINAPI Redirect_QueryInterface(IBindCallbackRedirect *This, REFIID Iid, void **Object)
{
    return Bsc_QueryInterface(NULL, Iid, Object);
}

static ULONG WINAPI Redirect_AddRef(IBindCallbackRedirect *This)
{
    return 2;
}

static HRESULT WINAPI Redirect_Redirect(IBindCallbackRedirect *This, LPCWSTR Url, VARIANT_BOOL *Cancel)
{
    return S_OK;
}

static const IBindCallbackRedirectVtbl g_RedirectVtbl =
{
    Redirect_QueryInterface, Redirect_AddRef, Redirect_AddRef, Redirect_Redirect
};
static IBindCallbackRedirect g_Redirect = { (IBindCallbackRedirectVtbl *)&g_RedirectVtbl };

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
    HGLOBAL Data;
    HRESULT hr;

    *Flags = BINDF_NOWRITECACHE | BINDF_GETNEWESTVERSION | BINDF_SILENTOPERATION | BINDF_NO_UI
           | (g_Test->Async ? BINDF_ASYNCHRONOUS | BINDF_ASYNCSTORAGE : 0);
    if (g_Test->Option)
        Info->dwOptions = BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS;
    Info->dwBindVerb = !g_Test->Verb ? BINDVERB_POST : !wcscmp(g_Test->Verb, L"PUT") ? BINDVERB_PUT : BINDVERB_CUSTOM;
    if (Info->dwBindVerb == BINDVERB_CUSTOM)
    {
        Info->szCustomVerb = CoTaskMemAlloc((wcslen(g_Test->Verb) + 1) * sizeof(WCHAR));
        wcscpy(Info->szCustomVerb, g_Test->Verb);
    }
    Info->cbstgmedData = sizeof(g_Data) - 1;
    Data = GlobalAlloc(GPTR, sizeof(g_Data) - 1);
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
    else if (IsEqualIID(Iid, &IID_IBindCallbackRedirect) && g_Test->Option)
        *Object = &g_Redirect;
    return *Object ? S_OK : E_NOINTERFACE;
}

static void TestPost(void)
{
    static const POST_TEST Tests[] =
    {
        { "302", "/302", TRUE, FALSE, FALSE, NULL, 1, "GET /end " },
        { "301", "/301", TRUE, FALSE, FALSE, NULL, 1, "GET /end " },
        { "303", "/303", TRUE, FALSE, FALSE, NULL, 1, "GET /end " },
        { "302, asked", "/302", TRUE, TRUE, FALSE, NULL, 1, "GET /end " },
        { "301, asked", "/301", TRUE, TRUE, FALSE, NULL, 1, "GET /end " },
        { "303, asked", "/303", TRUE, TRUE, FALSE, NULL, 1, "GET /end " },
        { "307, asked", "/307", TRUE, TRUE, FALSE, NULL, 1, "POST /end 12345" },
        { "308, asked", "/308", TRUE, TRUE, FALSE, NULL, 1, "POST /end 12345" },
        { "302, asked, synchronous", "/302", FALSE, TRUE, FALSE, NULL, 1, "GET /end " },
        { "302, asked, stream", "/302", TRUE, TRUE, TRUE, NULL, 1, "GET /end " },
        { "307, asked, stream", "/307", TRUE, TRUE, TRUE, NULL, 1, "POST /end 12345" },
        { "302 and 307, asked", "/302-307", TRUE, TRUE, FALSE, NULL, 2, "GET /end " },
        { "302, asked, PUT", "/302", TRUE, TRUE, FALSE, L"PUT", 1, "PUT /end 12345" },
        { "303, asked, PUT", "/303", TRUE, TRUE, FALSE, L"PUT", 1, "PUT /end 12345" },
        { "302, asked, PATCH", "/302", TRUE, TRUE, FALSE, L"PATCH", 1, "PATCH /end 12345" },
        { "303, asked, PATCH", "/303", TRUE, TRUE, FALSE, L"PATCH", 1, "PATCH /end 12345" },
    };
    char First[64];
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
        g_Asked[0] = g_Asked[1] = 0;
        memset(g_Request, 0, sizeof(g_Request));
        g_Stopped = FALSE;
        g_Result = E_PENDING;
        Stream = NULL;
        wsprintfW(Url, L"http://127.0.0.1:%u%S", g_Port[0], g_Test->Path);
        hr = CreateURLMoniker(NULL, Url, &Moniker);
        ok(hr == S_OK, "CreateURLMoniker returned 0x%lx\n", hr);
        hr = CreateAsyncBindCtx(0, &g_Bsc, NULL, &Context);
        ok(hr == S_OK, "CreateAsyncBindCtx returned 0x%lx\n", hr);
        hr = IMoniker_BindToStorage(Moniker, Context, NULL, &IID_IStream, (void **)&Stream);
        ok(SUCCEEDED(hr), "%s: BindToStorage returned 0x%lx\n", g_Test->Name, hr);
        for (Start = GetTickCount(); !g_Stopped && GetTickCount() - Start < 5000; )
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
        ok(g_Stopped, "%s: not stopped\n", g_Test->Name);
        ok(g_Result == S_OK, "%s: stopped with 0x%lx\n", g_Test->Name, g_Result);

        sprintf(First, "%S %s %s", g_Test->Verb ? g_Test->Verb : L"POST", g_Test->Path, g_Data);
        ok(g_Asked[0] == 1, "%s: the first server was asked %ld times\n", g_Test->Name, g_Asked[0]);
        ok(!strcmp(g_Request[0], First), "%s: the first server got '%s'\n", g_Test->Name, g_Request[0]);
        ok(g_Asked[1] == g_Test->Asked, "%s: the second server was asked %ld times\n", g_Test->Name, g_Asked[1]);
        ok(!strcmp(g_Request[1], g_Test->Last), "%s: the second server got '%s'\n", g_Test->Name, g_Request[1]);
        if (Stream)
            IStream_Release(Stream);
        IBindCtx_Release(Context);
        IMoniker_Release(Moniker);
    }
}

START_TEST(RedirectedPost)
{
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data) || !StartServers())
    {
        skip("no listener, %d\n", WSAGetLastError());
        return;
    }
    CoInitialize(NULL);
    TestPost();
    CoUninitialize();
    closesocket(g_Listener[0]);
    closesocket(g_Listener[1]);
    WSACleanup();
}
