/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that an interface stub refuses a method number that its interface does not have, or whose
 *              method is local, and that it hands the methods of a base interface to the stub of that.
 *              The server functions of the RPC runtime refuse such a number when they are called directly, too
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The channel of a proxy is what IRpcProxyBuffer::Connect receives. To get it, the test puts its own
 * proxy factory for two interfaces in front of the system one, in this process only.
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <objbase.h>
#include <rpcproxy.h>
#include <pseh/pseh2.h>
#include <shobjidl.h>

#define CALL_TIMEOUT 20000
#define REFUSED HRESULT_FROM_WIN32(RPC_S_PROCNUM_OUT_OF_RANGE)

/* IUnknown, CreateInstance and LockServer */
#define CLASSFACTORY_METHODS 5

/* IUnknown, AddDataBlock, CopyDataBlock, RemoveDataBlock, GetFlags and SetFlags */
#define DATALIST_METHODS 8
#define DATALIST_GETFLAGS 6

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

/* GetClassID comes from IPersist, which IPersistFolder2 reaches through IPersistFolder */
static HRESULT WINAPI Folder_QueryInterface(IPersistFolder2 *iface, REFIID riid, void **ppv)
{
    return Factory_QueryInterface(&g_factory, riid, ppv);
}

static ULONG WINAPI Folder_AddRef(IPersistFolder2 *iface) { return 2; }
static ULONG WINAPI Folder_Release(IPersistFolder2 *iface) { return 1; }

static HRESULT WINAPI Folder_GetClassID(IPersistFolder2 *iface, CLSID *clsid)
{
    *clsid = IID_IPersistFolder2;
    return S_OK;
}

static HRESULT WINAPI Folder_Initialize(IPersistFolder2 *iface, PCIDLIST_ABSOLUTE pidl)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Folder_GetCurFolder(IPersistFolder2 *iface, PIDLIST_ABSOLUTE *pidl)
{
    *pidl = NULL;
    return S_FALSE;
}

static IPersistFolder2Vtbl Folder_Vtbl =
{
    Folder_QueryInterface,
    Folder_AddRef,
    Folder_Release,
    Folder_GetClassID,
    Folder_Initialize,
    Folder_GetCurFolder
};
static IPersistFolder2 g_folder = { &Folder_Vtbl };

/* The first two methods of this interface are local */
static LONG g_local_calls;
static DWORD g_flags;

static HRESULT WINAPI DataList_QueryInterface(IShellLinkDataList *iface, REFIID riid, void **ppv)
{
    return Factory_QueryInterface(&g_factory, riid, ppv);
}

static ULONG WINAPI DataList_AddRef(IShellLinkDataList *iface) { return 2; }
static ULONG WINAPI DataList_Release(IShellLinkDataList *iface) { return 1; }

static HRESULT WINAPI DataList_AddDataBlock(IShellLinkDataList *iface, void *block)
{
    InterlockedIncrement(&g_local_calls);
    return E_NOTIMPL;
}

static HRESULT WINAPI DataList_CopyDataBlock(IShellLinkDataList *iface, DWORD signature, void **block)
{
    InterlockedIncrement(&g_local_calls);
    return E_NOTIMPL;
}

static HRESULT WINAPI DataList_RemoveDataBlock(IShellLinkDataList *iface, DWORD signature)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI DataList_GetFlags(IShellLinkDataList *iface, DWORD *flags)
{
    *flags = g_flags;
    return S_OK;
}

static HRESULT WINAPI DataList_SetFlags(IShellLinkDataList *iface, DWORD flags)
{
    g_flags = flags;
    return S_OK;
}

static IShellLinkDataListVtbl DataList_Vtbl =
{
    DataList_QueryInterface,
    DataList_AddRef,
    DataList_Release,
    DataList_AddDataBlock,
    DataList_CopyDataBlock,
    DataList_RemoveDataBlock,
    DataList_GetFlags,
    DataList_SetFlags
};
static IShellLinkDataList g_datalist = { &DataList_Vtbl };

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
        *ppv = &g_factory;
    else if (IsEqualIID(riid, &IID_IPersist))
        *ppv = &g_persist;
    else if (IsEqualIID(riid, &IID_IPersistFolder2))
        *ppv = &g_folder;
    else if (IsEqualIID(riid, &IID_IShellLinkDataList))
        *ppv = &g_datalist;
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

/* The proxy factory ************************************************************/

/* An interface whose proxies the test makes: the factory of the system, and the channel of the last proxy */
typedef struct
{
    const IID *iid;
    IPSFactoryBuffer *system_factory;
    IRpcChannelBuffer *channel;
} Route;

static Route g_routes[] = { { &IID_IClassFactory }, { &IID_IShellLinkDataList } };
#define CLASSFACTORY (&g_routes[0])
#define DATALIST (&g_routes[1])

static Route *find_route(REFIID riid)
{
    return IsEqualIID(riid, DATALIST->iid) ? DATALIST : CLASSFACTORY;
}

typedef struct
{
    IRpcProxyBuffer IRpcProxyBuffer_iface;
    IRpcProxyBuffer *inner;
    Route *route;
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
    impl_from_ProxyBuffer(iface)->route->channel = channel;
    return IRpcProxyBuffer_Connect(impl_from_ProxyBuffer(iface)->inner, channel);
}

static void WINAPI Buffer_Disconnect(IRpcProxyBuffer *iface)
{
    impl_from_ProxyBuffer(iface)->route->channel = NULL;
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

    buffer->route = find_route(riid);
    hr = IPSFactoryBuffer_CreateProxy(buffer->route->system_factory, outer, riid, &buffer->inner, ppv);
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
    return IPSFactoryBuffer_CreateStub(find_route(riid)->system_factory, riid, server, stub);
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
static HRESULT raw_call(const Route *route, ULONG method)
{
    RPCOLEMESSAGE message;
    ULONG status = 0;
    HRESULT hr;

    memset(&message, 0, sizeof(message));
    message.iMethod = method;
    message.cbBuffer = 8;
    hr = IRpcChannelBuffer_GetBuffer(route->channel, &message, route->iid);
    ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
    if (FAILED(hr))
        return hr;
    memset(message.Buffer, 0, message.cbBuffer);

    hr = IRpcChannelBuffer_SendReceive(route->channel, &message, &status);
    IRpcChannelBuffer_FreeBuffer(route->channel, &message);
    return hr;
}

/* Methods that the proxy file has no description for */
static void test_undescribed(IClassFactory *proxy, const char *name)
{
    IPersistFolder2 *folder = NULL;
    IShellLinkDataList *list = NULL;
    PIDLIST_ABSOLUTE pidl = NULL;
    DWORD flags;
    CLSID clsid;
    HRESULT hr;
    ULONG method;

    /* one of a base interface is served by the stub of that */
    hr = IClassFactory_QueryInterface(proxy, &IID_IPersistFolder2, (void **)&folder);
    ok(hr == S_OK, "%s: QueryInterface returned %08lx\n", name, hr);
    if (hr == S_OK)
    {
        memset(&clsid, 0, sizeof(clsid));
        hr = IPersistFolder2_GetClassID(folder, &clsid);
        ok(hr == S_OK, "%s: GetClassID returned %08lx\n", name, hr);
        ok(IsEqualCLSID(&clsid, &IID_IPersistFolder2), "%s: wrong CLSID\n", name);
        hr = IPersistFolder2_GetCurFolder(folder, &pidl);
        ok(hr == S_FALSE, "%s: GetCurFolder returned %08lx\n", name, hr);
        IPersistFolder2_Release(folder);
    }

    /* a local one is refused, and the others go on working */
    hr = IClassFactory_QueryInterface(proxy, &IID_IShellLinkDataList, (void **)&list);
    ok(hr == S_OK, "%s: QueryInterface returned %08lx\n", name, hr);
    ok(DATALIST->channel != NULL, "%s: the proxy was not created by the test factory\n", name);
    if (hr == S_OK && DATALIST->channel)
    {
        g_local_calls = 0;
        for (method = 3; method < 5; method++)
        {
            hr = raw_call(DATALIST, method);
            ok(hr == REFUSED, "%s: local method %lu returned %08lx\n", name, method, hr);
        }
        ok(g_local_calls == 0, "%s: the object was called %ld times\n", name, g_local_calls);
        hr = IShellLinkDataList_SetFlags(list, 0x1234);
        ok(hr == S_OK, "%s: SetFlags returned %08lx\n", name, hr);
        flags = 0;
        hr = IShellLinkDataList_GetFlags(list, &flags);
        ok(hr == S_OK, "%s: GetFlags returned %08lx\n", name, hr);
        ok(flags == 0x1234, "%s: flags %lx\n", name, flags);
    }
    if (list)
        IShellLinkDataList_Release(list);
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
    ok(CLASSFACTORY->channel != NULL, "%s: the proxy was not created by the test factory\n", name);
    if (hr == S_OK && CLASSFACTORY->channel)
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
            hr = raw_call(CLASSFACTORY, bad[i]);
            ok(hr == REFUSED, "%s: method %lu returned %08lx\n", name, bad[i], hr);
        }

        hr = IClassFactory_CreateInstance(proxy, NULL, &IID_IUnknown, &object);
        ok(hr == CLASS_E_CLASSNOTAVAILABLE, "%s: CreateInstance returned %08lx\n", name, hr);
        ok(g_calls == calls + 2, "%s: the object was called %ld times\n", name, g_calls - calls);

        test_undescribed(proxy, name);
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

/* Direct calls of the server functions *******************************************/

/* The channel of a direct call: the reply goes into a buffer of the test */
static DWORD g_reply[64];

static HRESULT WINAPI Channel_QueryInterface(IRpcChannelBuffer *iface, REFIID riid, void **ppv)
{
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Channel_AddRef(IRpcChannelBuffer *iface) { return 2; }
static ULONG WINAPI Channel_Release(IRpcChannelBuffer *iface) { return 1; }

static HRESULT WINAPI Channel_GetBuffer(IRpcChannelBuffer *iface, RPCOLEMESSAGE *message, REFIID riid)
{
    if (message->cbBuffer > sizeof(g_reply))
        return E_OUTOFMEMORY;
    memset(g_reply, 0, sizeof(g_reply));
    message->Buffer = g_reply;
    return S_OK;
}

static HRESULT WINAPI Channel_SendReceive(IRpcChannelBuffer *iface, RPCOLEMESSAGE *message, ULONG *status)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Channel_FreeBuffer(IRpcChannelBuffer *iface, RPCOLEMESSAGE *message)
{
    return S_OK;
}

static HRESULT WINAPI Channel_GetDestCtx(IRpcChannelBuffer *iface, DWORD *context, void **data)
{
    *context = MSHCTX_INPROC;
    if (data)
        *data = NULL;
    return S_OK;
}

static HRESULT WINAPI Channel_IsConnected(IRpcChannelBuffer *iface) { return S_OK; }

static IRpcChannelBufferVtbl Channel_Vtbl =
{
    Channel_QueryInterface,
    Channel_AddRef,
    Channel_Release,
    Channel_GetBuffer,
    Channel_SendReceive,
    Channel_FreeBuffer,
    Channel_GetDestCtx,
    Channel_IsConnected
};
static IRpcChannelBuffer g_channel = { &Channel_Vtbl };

typedef enum { StubCall2, StubCall, ServerCall2, AsyncServerCall } SERVER_FUNCTION;

/* The exception of a call with an empty argument buffer, 0 for none */
static DWORD direct_call(SERVER_FUNCTION function, IRpcStubBuffer *stub, void *server_if, ULONG number)
{
    static DWORD arguments[64];
    RPC_MESSAGE message;
    DWORD phase = STUB_UNMARSHAL, code = 0;

    memset(arguments, 0, sizeof(arguments));
    memset(&message, 0, sizeof(message));
    message.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    message.Buffer = arguments;
    message.BufferLength = sizeof(arguments);
    message.ProcNum = number;
    message.RpcInterfaceInformation = server_if;

    _SEH2_TRY
    {
        switch (function)
        {
            case StubCall2: NdrStubCall2(stub, &g_channel, &message, &phase); break;
            case StubCall: NdrStubCall(stub, &g_channel, &message, &phase); break;
            case ServerCall2: NdrServerCall2(&message); break;
            case AsyncServerCall: NdrAsyncServerCall(&message); break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        code = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return code;
}

static LONG g_procedure_calls;
static LONG __cdecl procedure(void)
{
    InterlockedIncrement(&g_procedure_calls);
    return 0;
}

static void test_direct_calls(void)
{
    static const ULONG bad[] = { 0, 1, 2, 3, 4, DATALIST_METHODS, DATALIST_METHODS + 1, 1000, 0x7FFFFFFF, 0xFFFFFFFF };
    static const ULONG bad_procedures[] = { 2, 3, 1000, 0x7FFFFFFF, 0xFFFFFFFF };
    /* a procedure without arguments and result: FC_AUTO_HANDLE, no flags, stack size 0, then the Oif header */
    static const unsigned char format[] = { 0x33, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0 };
    static const unsigned short offsets[] = { 0, 0 };
    static const unsigned char types[] = { 0, 0, 0 };
    static const SERVER_ROUTINE routines[] = { (SERVER_ROUTINE)procedure, (SERVER_ROUTINE)procedure };
    static RPC_DISPATCH_FUNCTION functions[] = { NdrServerCall2, NdrServerCall2 };
    static RPC_DISPATCH_TABLE table = { ARRAY_SIZE(functions), functions };
    MIDL_STUB_DESC desc;
    MIDL_SERVER_INFO info;
    RPC_SERVER_INTERFACE server_if;
    IRpcStubBuffer *stub = NULL;
    const CInterfaceStubVtbl *vtbl;
    HRESULT hr;
    DWORD code;
    unsigned int i;

    /* an interface stub */
    hr = IPSFactoryBuffer_CreateStub(DATALIST->system_factory, DATALIST->iid, (IUnknown *)&g_datalist, &stub);
    ok(hr == S_OK, "CreateStub returned %08lx\n", hr);
    if (hr != S_OK)
        return;
    vtbl = CONTAINING_RECORD(stub->lpVtbl, CInterfaceStubVtbl, Vtbl);
    ok(vtbl->header.DispatchTableCount == DATALIST_METHODS, "%lu methods\n", vtbl->header.DispatchTableCount);
    ok(vtbl->header.pServerInfo != NULL, "the stub is not interpreted\n");
    if (vtbl->header.DispatchTableCount == DATALIST_METHODS && vtbl->header.pServerInfo)
    {
        g_local_calls = 0;
        for (i = 0; i < ARRAY_SIZE(bad); i++)
        {
            code = direct_call(StubCall2, stub, NULL, bad[i]);
            ok(code == RPC_S_PROCNUM_OUT_OF_RANGE, "NdrStubCall2, method %lu: exception %lx\n", bad[i], code);
            code = direct_call(StubCall, stub, NULL, bad[i]);
            ok(code == RPC_S_PROCNUM_OUT_OF_RANGE, "NdrStubCall, method %lu: exception %lx\n", bad[i], code);
        }
        ok(g_local_calls == 0, "the object was called %ld times\n", g_local_calls);

        /* a described one reaches the object */
        g_flags = 0x5678;
        code = direct_call(StubCall2, stub, NULL, DATALIST_GETFLAGS);
        ok(code == 0, "GetFlags: exception %lx\n", code);
        ok(g_reply[0] == 0x5678 && g_reply[1] == S_OK, "GetFlags: reply %lx %lx\n", g_reply[0], g_reply[1]);
    }
    IRpcStubBuffer_Release(stub);

    /* a server interface */
    memset(&desc, 0, sizeof(desc));
    desc.pfnAllocate = CoTaskMemAlloc;
    desc.pfnFree = CoTaskMemFree;
    desc.pFormatTypes = types;
    desc.fCheckBounds = 1;
    desc.Version = 0x50002;
    desc.MIDLVersion = 0x50100a4;
    desc.mFlags = 1;
    memset(&info, 0, sizeof(info));
    info.pStubDesc = &desc;
    info.DispatchTable = routines;
    info.ProcString = format;
    info.FmtStringOffset = offsets;
    memset(&server_if, 0, sizeof(server_if));
    server_if.Length = sizeof(server_if);
    server_if.DispatchTable = &table;
    server_if.InterpreterInfo = &info;

    for (i = 0; i < ARRAY_SIZE(bad_procedures); i++)
    {
        code = direct_call(ServerCall2, NULL, &server_if, bad_procedures[i]);
        ok(code == RPC_S_PROCNUM_OUT_OF_RANGE, "NdrServerCall2, %lu: exception %lx\n", bad_procedures[i], code);
        code = direct_call(AsyncServerCall, NULL, &server_if, bad_procedures[i]);
        ok(code == RPC_S_PROCNUM_OUT_OF_RANGE, "NdrAsyncServerCall, %lu: exception %lx\n", bad_procedures[i], code);
    }
    ok(g_procedure_calls == 0, "the procedure was called %ld times\n", g_procedure_calls);
}

START_TEST(StubMethodNumber)
{
    CLSID system_clsid;
    DWORD cookie;
    HRESULT hr;
    unsigned int i;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %08lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(g_routes); i++)
    {
        hr = CoGetPSClsid(g_routes[i].iid, &system_clsid);
        ok(hr == S_OK, "%u: CoGetPSClsid returned %08lx\n", i, hr);
        hr = CoGetClassObject(&system_clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer,
                              (void **)&g_routes[i].system_factory);
        ok(hr == S_OK, "%u: CoGetClassObject returned %08lx\n", i, hr);
        if (FAILED(hr))
            return;
    }
    hr = CoRegisterClassObject(&CLSID_TestProxyFactory, (IUnknown *)&g_proxy_factory,
                               CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookie);
    ok(hr == S_OK, "CoRegisterClassObject returned %08lx\n", hr);
    for (i = 0; i < ARRAY_SIZE(g_routes); i++)
    {
        hr = CoRegisterPSClsid(g_routes[i].iid, &CLSID_TestProxyFactory);
        ok(hr == S_OK, "%u: CoRegisterPSClsid returned %08lx\n", i, hr);
    }

    /* a server in a single-threaded apartment is called by a window message, one in the
     * multithreaded apartment through the RPC runtime */
    test_server(COINIT_APARTMENTTHREADED, "STA");
    test_server(COINIT_MULTITHREADED, "MTA");

    test_direct_calls();

    CoRevokeClassObject(cookie);
    for (i = 0; i < ARRAY_SIZE(g_routes); i++)
        IPSFactoryBuffer_Release(g_routes[i].system_factory);
    CoUninitialize();
}
