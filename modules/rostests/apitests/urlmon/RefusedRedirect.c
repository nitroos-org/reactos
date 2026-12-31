/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a client can do when an answer redirects it, and whether the other server is asked then
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Two listeners on 127.0.0.1: the first one redirects, the second one is the other server.
 *
 * Measured on Windows 10 22H2 (build 19045, 2026-12-30), the same for 32 and 64 bit: a request that is closed in the
 * callback of the redirection ends with 12017 and the other server is not asked. A URL moniker ignores what OnProgress and
 * IBindCallbackRedirect::Redirect return; only the cancel flag ends the binding. With
 * BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS an Abort in OnProgress does not keep the other server from being asked, but
 * the binding ends with E_ABORT.
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>

#include <winsock2.h>
#include <ole2.h>
#include <urlmon.h>
#include <wininet.h>
#include <stdio.h>

static SOCKET g_Listener[2];
static USHORT g_Port[2];
static LONG g_Asked[2];

static DWORD WINAPI Server(void *Argument)
{
    int Which = (int)(INT_PTR)Argument, Length, Got, Size;
    char Request[2048], Answer[512];
    const char *Head, *Field, *Status;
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
        if (Length)
            InterlockedIncrement(&g_Asked[Which]);

        Status = strstr(Request, " /r302 ") ? "302 Found" : strstr(Request, " /r307 ") ? "307 Temporary Redirect" : NULL;
        if (Status)
            sprintf(Answer, "HTTP/1.0 %s\r\nLocation: http://127.0.0.1:%u/end\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                    Status, g_Port[1]);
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

/* Both servers were asked once, or only the first one */
static void ExpectAsked(int Line, const char *Name, BOOL Second)
{
    DWORD Start;

    /* A request may still be on its way */
    for (Start = GetTickCount(); GetTickCount() - Start < 300 && !g_Asked[1]; Sleep(10))
        ;
    ok_(__FILE__, Line)(g_Asked[0] == 1, "%s: the first server was asked %ld times\n", Name, g_Asked[0]);
    ok_(__FILE__, Line)(g_Asked[1] == (Second ? 1 : 0), "%s: the second server was asked %ld times\n", Name, g_Asked[1]);
}

/* WinINet: the callback closes the request when it hears of the redirection */

static BOOL g_Close;
static LONG g_Redirects;
static HANDLE g_Complete, g_Closing;
static DWORD g_CompleteError;

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Info, DWORD Length)
{
    if (Context != 2)
        return;
    if (Status == INTERNET_STATUS_REDIRECT)
    {
        g_Redirects++;
        if (g_Close)
            ok(InternetCloseHandle(Handle), "InternetCloseHandle failed, %lu\n", GetLastError());
    }
    else if (Status == INTERNET_STATUS_REQUEST_COMPLETE)
    {
        g_CompleteError = ((INTERNET_ASYNC_RESULT *)Info)->dwError;
        SetEvent(g_Complete);
    }
    else if (Status == INTERNET_STATUS_HANDLE_CLOSING)
        SetEvent(g_Closing);
}

static void TestRequest(void)
{
    static const struct
    {
        const char *Name, *Method, *Path;
        BOOL Async, Close;
    } Tests[] =
    {
        { "synchronous", "GET", "/r302", FALSE, FALSE },
        { "synchronous, closed", "GET", "/r302", FALSE, TRUE },
        { "asynchronous", "GET", "/r302", TRUE, FALSE },
        { "asynchronous, closed", "GET", "/r302", TRUE, TRUE },
        { "asynchronous, POST and 307, closed", "POST", "/r307", TRUE, TRUE },
    };
    HINTERNET Session, Connection, Request;
    char Body[] = "12345";
    DWORD Error;
    BOOL Ret;
    UINT i;

    g_Complete = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_Closing = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        g_Asked[0] = g_Asked[1] = g_Redirects = 0;
        g_Close = Tests[i].Close;
        g_CompleteError = ERROR_SUCCESS;
        Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, Tests[i].Async ? INTERNET_FLAG_ASYNC : 0);
        Connection = InternetConnectA(Session, "127.0.0.1", g_Port[0], NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
        Request = HttpOpenRequestA(Connection, Tests[i].Method, Tests[i].Path, NULL, NULL, NULL,
                                   INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 2);
        ok(Request != NULL, "%s: no request, %lu\n", Tests[i].Name, GetLastError());
        InternetSetStatusCallbackA(Request, StatusCallback);

        Ret = HttpSendRequestA(Request, NULL, 0, Tests[i].Method[0] == 'P' ? Body : NULL, Tests[i].Method[0] == 'P' ? 5 : 0);
        Error = Ret ? ERROR_SUCCESS : GetLastError();
        if (Tests[i].Async)
        {
            ok(Error == ERROR_IO_PENDING, "%s: error %lu\n", Tests[i].Name, Error);
            ok(WaitForSingleObject(g_Complete, 5000) == WAIT_OBJECT_0, "%s: not complete\n", Tests[i].Name);
            Error = g_CompleteError;
        }
        ok(Error == (g_Close ? ERROR_INTERNET_OPERATION_CANCELLED : ERROR_SUCCESS), "%s: error %lu\n", Tests[i].Name, Error);
        ok(g_Redirects == 1, "%s: %ld redirections\n", Tests[i].Name, g_Redirects);
        ExpectAsked(__LINE__, Tests[i].Name, !g_Close);

        if (!g_Close)
            InternetCloseHandle(Request);
        ok(WaitForSingleObject(g_Closing, 5000) == WAIT_OBJECT_0, "%s: not closed\n", Tests[i].Name);
        InternetCloseHandle(Connection);
        InternetCloseHandle(Session);
    }
    CloseHandle(g_Complete);
    CloseHandle(g_Closing);
}

/* URL monikers: the callback object */

typedef struct
{
    const char *Name;
    BOOL Async;
    BOOL Option;       /* BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS, and there is an IBindCallbackRedirect */
    BOOL Cancel;       /* Redirect() cancels */
    HRESULT Redirect;  /* Redirect() returns this */
    HRESULT Progress;  /* OnProgress() returns this for the redirection */
    BOOL Abort;        /* OnProgress() calls IBinding::Abort for the redirection */
    HRESULT Result;
} BIND_TEST;

static const BIND_TEST *g_Test;
static IBinding *g_Binding;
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
    if (g_Test->Cancel)
        *Cancel = VARIANT_TRUE;
    return g_Test->Redirect;
}

static const IBindCallbackRedirectVtbl g_RedirectVtbl =
{
    Redirect_QueryInterface, Redirect_AddRef, Redirect_AddRef, Redirect_Redirect
};
static IBindCallbackRedirect g_Redirect = { (IBindCallbackRedirectVtbl *)&g_RedirectVtbl };

static HRESULT WINAPI Bsc_OnStartBinding(IBindStatusCallback *This, DWORD Reserved, IBinding *Binding)
{
    g_Binding = Binding;
    IBinding_AddRef(Binding);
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
    HRESULT hr;

    if (Code != BINDSTATUS_REDIRECTING)
        return S_OK;
    g_Redirects++;
    if (g_Test->Abort)
    {
        hr = IBinding_Abort(g_Binding);
        ok(hr == S_OK, "%s: Abort returned 0x%lx\n", g_Test->Name, hr);
    }
    return g_Test->Progress;
}

static HRESULT WINAPI Bsc_OnStopBinding(IBindStatusCallback *This, HRESULT Result, LPCWSTR Error)
{
    ok(!g_Stopped, "%s: stopped twice\n", g_Test->Name);
    g_Stopped = TRUE;
    g_Result = Result;
    if (g_Binding)
        IBinding_Release(g_Binding);
    g_Binding = NULL;
    return S_OK;
}

static HRESULT WINAPI Bsc_GetBindInfo(IBindStatusCallback *This, DWORD *Flags, BINDINFO *Info)
{
    *Flags = BINDF_NOWRITECACHE | BINDF_GETNEWESTVERSION | (g_Test->Async ? BINDF_ASYNCHRONOUS | BINDF_ASYNCSTORAGE : 0);
    if (g_Test->Option)
        Info->dwOptions = BINDINFO_OPTIONS_DISABLEAUTOREDIRECTS;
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

static void TestBinding(void)
{
    static const BIND_TEST Tests[] =
    {
        { "synchronous", FALSE },
        { "asynchronous", TRUE },
        { "synchronous, OnProgress fails", FALSE, .Progress = E_ABORT },
        { "asynchronous, OnProgress fails", TRUE, .Progress = E_ABORT },
        { "synchronous, asked, allowed", FALSE, TRUE },
        { "asynchronous, asked, allowed", TRUE, TRUE },
        { "synchronous, asked, cancelled", FALSE, TRUE, .Cancel = TRUE, .Result = INET_E_REDIRECT_FAILED },
        { "asynchronous, asked, cancelled", TRUE, TRUE, .Cancel = TRUE, .Result = INET_E_REDIRECT_FAILED },
        { "asynchronous, asked, Redirect fails", TRUE, TRUE, .Redirect = E_ABORT },
        { "asynchronous, asked, OnProgress fails", TRUE, TRUE, .Progress = E_ABORT },
        { "synchronous, asked, aborted", FALSE, TRUE, .Abort = TRUE, .Result = E_ABORT },
        { "asynchronous, asked, aborted", TRUE, TRUE, .Abort = TRUE, .Result = E_ABORT },
    };
    IMoniker *Moniker;
    IStream *Stream;
    IBindCtx *Context;
    WCHAR Url[64];
    DWORD Start;
    HRESULT hr;
    MSG Msg;
    UINT i;

    wsprintfW(Url, L"http://127.0.0.1:%u/r302", g_Port[0]);
    for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
    {
        g_Test = &Tests[i];
        g_Asked[0] = g_Asked[1] = g_Redirects = 0;
        g_Stopped = FALSE;
        g_Result = E_PENDING;
        Stream = NULL;
        hr = CreateURLMoniker(NULL, Url, &Moniker);
        ok(hr == S_OK, "CreateURLMoniker returned 0x%lx\n", hr);
        hr = CreateAsyncBindCtx(0, &g_Bsc, NULL, &Context);
        ok(hr == S_OK, "CreateAsyncBindCtx returned 0x%lx\n", hr);
        hr = IMoniker_BindToStorage(Moniker, Context, NULL, &IID_IStream, (void **)&Stream);
        if (!g_Test->Async)
            ok(hr == g_Test->Result, "%s: BindToStorage returned 0x%lx\n", g_Test->Name, hr);
        for (Start = GetTickCount(); !g_Stopped && GetTickCount() - Start < 5000; )
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
        ok(g_Stopped, "%s: not stopped\n", g_Test->Name);
        ok(g_Result == g_Test->Result, "%s: stopped with 0x%lx\n", g_Test->Name, g_Result);
        ok(g_Redirects == (g_Test->Cancel ? 0 : 1), "%s: %ld redirections\n", g_Test->Name, g_Redirects);
        ExpectAsked(__LINE__, g_Test->Name, !g_Test->Cancel);
        if (Stream)
            IStream_Release(Stream);
        IBindCtx_Release(Context);
        IMoniker_Release(Moniker);
    }
}

START_TEST(RefusedRedirect)
{
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data) || !StartServers())
    {
        skip("no listener, %d\n", WSAGetLastError());
        return;
    }
    CoInitialize(NULL);
    TestRequest();
    TestBinding();
    CoUninitialize();
    closesocket(g_Listener[0]);
    closesocket(g_Listener[1]);
    WSACleanup();
}
