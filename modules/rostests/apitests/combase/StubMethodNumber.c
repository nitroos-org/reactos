/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that an interface stub refuses a method number that its interface does not have
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The channel of a proxy is what IRpcProxyBuffer::Connect receives. To get it, the test puts its own
 * proxy factory for IClassFactory in front of the system one, in this process only.
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <objbase.h>

#define CALL_TIMEOUT 20000
#define REFUSED HRESULT_FROM_WIN32(RPC_S_PROCNUM_OUT_OF_RANGE)

/* IUnknown, CreateInstance and LockServer */
#define CLASSFACTORY_METHODS 5

static const CLSID CLSID_TestProxyFactory =
    { 0x6e0c51a2, 0x2f0b, 0x4c5e, { 0x9a, 0x3d, 0x51, 0x8e, 0x0b, 0x77, 0x24, 0x19 } };

/* The object *******************************************************************/

static LONG g_calls;

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv);
static ULONG WINAPI Factory_AddRef(IClassFactory *iface) { return 2; }
static ULONG WINAPI Factory_Release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI Factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **ppv)
{
    InterlockedIncrement(&g_calls);
    *ppv = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

static HRESULT WINAPI Factory_LockServer(IClassFactory *iface, BOOL lock)
{
    return S_OK;
}

static IClassFactoryVtbl Factory_Vtbl =
{
    Factory_QueryInterface,
    Factory_AddRef,
    Factory_Release,
    Factory_CreateInstance,
    Factory_LockServer
};
static IClassFactory g_factory = { &Factory_Vtbl };

static HRESULT WINAPI Persist_QueryInterface(IPersist *iface, REFIID riid, void **ppv)
{
    return Factory_QueryInterface(&g_factory, riid, ppv);
}

static ULONG WINAPI Persist_AddRef(IPersist *iface) { return 2; }
static ULONG WINAPI Persist_Release(IPersist *iface) { return 1; }

static HRESULT WINAPI Persist_GetClassID(IPersist *iface, CLSID *clsid)
{
    *clsid = CLSID_TestProxyFactory;
    return S_OK;
}

static IPersistVtbl Persist_Vtbl =
{
    Persist_QueryInterface,
    Persist_AddRef,
    Persist_Release,
    Persist_GetClassID
};
static IPersist g_persist = { &Persist_Vtbl };

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
        *ppv = &g_factory;
    else if (IsEqualIID(riid, &IID_IPersist))
        *ppv = &g_persist;
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

/* The proxy factory ************************************************************/

static IPSFactoryBuffer *g_system_factory;
static IRpcChannelBuffer *g_channel;

typedef struct
{
    IRpcProxyBuffer IRpcProxyBuffer_iface;
    IRpcProxyBuffer *inner;
    LONG refs;
} ProxyBuffer;

static ProxyBuffer *impl_from_ProxyBuffer(IRpcProxyBuffer *iface)
{
    return CONTAINING_RECORD(iface, ProxyBuffer, IRpcProxyBuffer_iface);
}

static HRESULT WINAPI Buffer_QueryInterface(IRpcProxyBuffer *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRpcProxyBuffer))
    {
        IRpcProxyBuffer_AddRef(iface);
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Buffer_AddRef(IRpcProxyBuffer *iface)
{
    return InterlockedIncrement(&impl_from_ProxyBuffer(iface)->refs);
}

static ULONG WINAPI Buffer_Release(IRpcProxyBuffer *iface)
{
    ProxyBuffer *buffer = impl_from_ProxyBuffer(iface);
    ULONG refs = InterlockedDecrement(&buffer->refs);

    if (!refs)
    {
        IRpcProxyBuffer_Release(buffer->inner);
        HeapFree(GetProcessHeap(), 0, buffer);
    }
    return refs;
}

static HRESULT WINAPI Buffer_Connect(IRpcProxyBuffer *iface, IRpcChannelBuffer *channel)
{
    g_channel = channel;
    return IRpcProxyBuffer_Connect(impl_from_ProxyBuffer(iface)->inner, channel);
}

static void WINAPI Buffer_Disconnect(IRpcProxyBuffer *iface)
{
    g_channel = NULL;
    IRpcProxyBuffer_Disconnect(impl_from_ProxyBuffer(iface)->inner);
}

static IRpcProxyBufferVtbl Buffer_Vtbl =
{
    Buffer_QueryInterface,
    Buffer_AddRef,
    Buffer_Release,
    Buffer_Connect,
    Buffer_Disconnect
};

static HRESULT WINAPI PSFactory_QueryInterface(IPSFactoryBuffer *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IPSFactoryBuffer))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI PSFactory_AddRef(IPSFactoryBuffer *iface) { return 2; }
static ULONG WINAPI PSFactory_Release(IPSFactoryBuffer *iface) { return 1; }

static HRESULT WINAPI PSFactory_CreateProxy(IPSFactoryBuffer *iface, IUnknown *outer, REFIID riid,
                                            IRpcProxyBuffer **proxy, void **ppv)
{
    ProxyBuffer *buffer;
    HRESULT hr;

    buffer = HeapAlloc(GetProcessHeap(), 0, sizeof(*buffer));
    if (!buffer)
        return E_OUTOFMEMORY;

    hr = IPSFactoryBuffer_CreateProxy(g_system_factory, outer, riid, &buffer->inner, ppv);
    if (FAILED(hr))
    {
        HeapFree(GetProcessHeap(), 0, buffer);
        return hr;
    }
    buffer->IRpcProxyBuffer_iface.lpVtbl = &Buffer_Vtbl;
    buffer->refs = 1;
    *proxy = &buffer->IRpcProxyBuffer_iface;
    return hr;
}

static HRESULT WINAPI PSFactory_CreateStub(IPSFactoryBuffer *iface, REFIID riid, IUnknown *server,
                                           IRpcStubBuffer **stub)
{
    return IPSFactoryBuffer_CreateStub(g_system_factory, riid, server, stub);
}

static IPSFactoryBufferVtbl PSFactory_Vtbl =
{
    PSFactory_QueryInterface,
    PSFactory_AddRef,
    PSFactory_Release,
    PSFactory_CreateProxy,
    PSFactory_CreateStub
};
static IPSFactoryBuffer g_proxy_factory = { &PSFactory_Vtbl };

/* The server *******************************************************************/

typedef struct
{
    DWORD model;
    HANDLE ready, quit;
    IStream *stream;
    HRESULT hr;
} Server;

static DWORD WINAPI server_thread(void *param)
{
    Server *server = param;
    DWORD cookie = 0;
    MSG msg;

    server->hr = CoInitializeEx(NULL, server->model);
    if (SUCCEEDED(server->hr))
    {
        /* the factory of the process is looked up in the apartment that makes the stub, too */
        server->hr = CoRegisterClassObject(&CLSID_TestProxyFactory, (IUnknown *)&g_proxy_factory,
                                           CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookie);
    }
    if (SUCCEEDED(server->hr))
    {
        server->hr = CoMarshalInterface(server->stream, &IID_IClassFactory, (IUnknown *)&g_factory,
                                        MSHCTX_INPROC, NULL, MSHLFLAGS_NORMAL);
    }
    SetEvent(server->ready);

    while (MsgWaitForMultipleObjects(1, &server->quit, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }

    if (cookie)
        CoRevokeClassObject(cookie);
    CoUninitialize();
    return 0;
}

/* The client *******************************************************************/

/* A call of the given method with an empty argument buffer, through the channel of the proxy */
static HRESULT raw_call(ULONG method)
{
    RPCOLEMESSAGE message;
    ULONG status = 0;
    HRESULT hr;

    memset(&message, 0, sizeof(message));
    message.iMethod = method;
    message.cbBuffer = 8;
    hr = IRpcChannelBuffer_GetBuffer(g_channel, &message, &IID_IClassFactory);
    ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
    if (FAILED(hr))
        return hr;
    memset(message.Buffer, 0, message.cbBuffer);

    hr = IRpcChannelBuffer_SendReceive(g_channel, &message, &status);
    IRpcChannelBuffer_FreeBuffer(g_channel, &message);
    return hr;
}

static void test_server(DWORD model, const char *name)
{
    static const ULONG bad[] = { CLASSFACTORY_METHODS, CLASSFACTORY_METHODS + 1, 1000, 0, 1, 2 };
    LARGE_INTEGER zero = { { 0 } };
    IClassFactory *proxy = NULL;
    IPersist *persist = NULL;
    IUnknown *unknown = NULL;
    Server server;
    HANDLE thread;
    CLSID clsid;
    HRESULT hr;
    unsigned int i;
    void *object;
    LONG calls;

    server.model = model;
    server.ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    server.quit = CreateEventW(NULL, FALSE, FALSE, NULL);
    hr = CreateStreamOnHGlobal(NULL, TRUE, &server.stream);
    ok(hr == S_OK, "%s: CreateStreamOnHGlobal returned %08lx\n", name, hr);

    thread = CreateThread(NULL, 0, server_thread, &server, 0, NULL);
    ok(thread != NULL, "%s: CreateThread failed: %lu\n", name, GetLastError());
    if (!thread)
        return;
    WaitForSingleObject(server.ready, CALL_TIMEOUT);
    ok(server.hr == S_OK, "%s: the server returned %08lx\n", name, server.hr);

    IStream_Seek(server.stream, zero, STREAM_SEEK_SET, NULL);
    hr = CoUnmarshalInterface(server.stream, &IID_IClassFactory, (void **)&proxy);
    ok(hr == S_OK, "%s: CoUnmarshalInterface returned %08lx\n", name, hr);
    ok(g_channel != NULL, "%s: the proxy was not created by the test factory\n", name);
    if (hr == S_OK && g_channel)
    {
        /* The IUnknown methods of a proxy */
        hr = IClassFactory_QueryInterface(proxy, &IID_IPersist, (void **)&persist);
        ok(hr == S_OK, "%s: QueryInterface returned %08lx\n", name, hr);
        if (hr == S_OK)
        {
            memset(&clsid, 0, sizeof(clsid));
            hr = IPersist_GetClassID(persist, &clsid);
            ok(hr == S_OK, "%s: GetClassID returned %08lx\n", name, hr);
            ok(IsEqualCLSID(&clsid, &CLSID_TestProxyFactory), "%s: wrong CLSID\n", name);
            IPersist_AddRef(persist);
            IPersist_Release(persist);
            IPersist_Release(persist);
        }
        hr = IClassFactory_QueryInterface(proxy, &IID_IStream, (void **)&unknown);
        ok(hr == E_NOINTERFACE, "%s: QueryInterface returned %08lx\n", name, hr);

        /* a method of the interface itself reaches the object, before and after the refused calls */
        calls = g_calls;
        hr = IClassFactory_CreateInstance(proxy, NULL, &IID_IUnknown, &object);
        ok(hr == CLASS_E_CLASSNOTAVAILABLE, "%s: CreateInstance returned %08lx\n", name, hr);

        for (i = 0; i < ARRAY_SIZE(bad); i++)
        {
            hr = raw_call(bad[i]);
            ok(hr == REFUSED, "%s: method %lu returned %08lx\n", name, bad[i], hr);
        }

        hr = IClassFactory_CreateInstance(proxy, NULL, &IID_IUnknown, &object);
        ok(hr == CLASS_E_CLASSNOTAVAILABLE, "%s: CreateInstance returned %08lx\n", name, hr);
        ok(g_calls == calls + 2, "%s: the object was called %ld times\n", name, g_calls - calls);
    }
    if (proxy)
        IClassFactory_Release(proxy);

    SetEvent(server.quit);
    ok(WaitForSingleObject(thread, CALL_TIMEOUT) == WAIT_OBJECT_0, "%s: the server did not end\n", name);
    CloseHandle(thread);
    CloseHandle(server.ready);
    CloseHandle(server.quit);
    IStream_Release(server.stream);
}

START_TEST(StubMethodNumber)
{
    CLSID system_clsid;
    DWORD cookie;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %08lx\n", hr);

    hr = CoGetPSClsid(&IID_IClassFactory, &system_clsid);
    ok(hr == S_OK, "CoGetPSClsid returned %08lx\n", hr);
    hr = CoGetClassObject(&system_clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer,
                          (void **)&g_system_factory);
    ok(hr == S_OK, "CoGetClassObject returned %08lx\n", hr);
    if (FAILED(hr))
        return;
    hr = CoRegisterClassObject(&CLSID_TestProxyFactory, (IUnknown *)&g_proxy_factory,
                               CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookie);
    ok(hr == S_OK, "CoRegisterClassObject returned %08lx\n", hr);
    hr = CoRegisterPSClsid(&IID_IClassFactory, &CLSID_TestProxyFactory);
    ok(hr == S_OK, "CoRegisterPSClsid returned %08lx\n", hr);

    /* a server in a single-threaded apartment is called by a window message, one in the
     * multithreaded apartment through the RPC runtime */
    test_server(COINIT_APARTMENTTHREADED, "STA");
    test_server(COINIT_MULTITHREADED, "MTA");

    CoRevokeClassObject(cookie);
    IPSFactoryBuffer_Release(g_system_factory);
    CoUninitialize();
}
