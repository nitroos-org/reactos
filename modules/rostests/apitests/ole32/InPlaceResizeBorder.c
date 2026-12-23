/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IOleInPlaceActiveObject::ResizeBorder reaches an object of another apartment with its window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Documented: a container calls ResizeBorder when the border space of its frame or document window changed; the
 * object negotiates its space again with the IOleInPlaceUIWindow it gets, and answers S_OK or an error. The last
 * parameter is TRUE for the frame window.
 *
 * The remote form of the call names the interface of the window, and the caller chooses that name. The last cases hand
 * a call with a wrong name to the stub: the object may only ever get the IOleInPlaceUIWindow of the window, or no call.
 * Windows makes no call and returns E_NOINTERFACE for all the wrong names (traced, not required).
 */

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <wine/test.h>

#define FRAME_HWND ((HWND)(ULONG_PTR)0x1234)

/* The window of the container: a frame, or a document window that is no frame */
typedef struct
{
    IOleInPlaceFrame Frame;
    IUnknown Unknown;   /* its identity, an interface of its own */
    LONG cRef;
    BOOL bFrame;
    BOOL bRefuse;       /* no longer gives its window interfaces */
    UINT cGetBorder, cRequest, cSet;
    RECT rcBorder;
    BORDERWIDTHS Widths;
    DWORD dwThread;
} WINDOWOBJECT;

typedef struct
{
    IOleInPlaceActiveObject Object;
    LONG cRef;
    HRESULT hrAnswer;
    UINT cCalls;
    RECT rcBorder;
    BOOL fFrameWindow, bWindow, bHasFrame;
    RECT rcGot;
    HRESULT hrGetBorder, hrRequest, hrSet, hrGetWindow;
    HWND hWnd;
    DWORD dwThread;
    BOOL bOnlyRecord;   /* the window pointer is not used, it may be of another type */
    PVOID pGot;
} ACTIVEOBJECT;

static WINDOWOBJECT g_Window;
static ACTIVEOBJECT g_Active;
static IStream *g_pStream;
static HANDLE g_hReady;

static HRESULT Window_Query(REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown))
        *ppv = &g_Window.Unknown;
    else if (!g_Window.bRefuse &&
             (IsEqualIID(riid, &IID_IOleWindow) || IsEqualIID(riid, &IID_IOleInPlaceUIWindow) ||
              (g_Window.bFrame && IsEqualIID(riid, &IID_IOleInPlaceFrame))))
        *ppv = &g_Window.Frame;
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&g_Window.cRef);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Unknown_QueryInterface(IUnknown *This, REFIID riid, void **ppv) { return Window_Query(riid, ppv); }
static ULONG STDMETHODCALLTYPE Unknown_AddRef(IUnknown *This) { return InterlockedIncrement(&g_Window.cRef); }
static ULONG STDMETHODCALLTYPE Unknown_Release(IUnknown *This) { return InterlockedDecrement(&g_Window.cRef); }
static IUnknownVtbl g_UnknownVtbl = { Unknown_QueryInterface, Unknown_AddRef, Unknown_Release };

static HRESULT STDMETHODCALLTYPE Window_QueryInterface(IOleInPlaceFrame *This, REFIID riid, void **ppv) { return Window_Query(riid, ppv); }
static ULONG STDMETHODCALLTYPE Window_AddRef(IOleInPlaceFrame *This) { return InterlockedIncrement(&g_Window.cRef); }
static ULONG STDMETHODCALLTYPE Window_Release(IOleInPlaceFrame *This) { return InterlockedDecrement(&g_Window.cRef); }
static HRESULT STDMETHODCALLTYPE Window_GetWindow(IOleInPlaceFrame *This, HWND *phWnd) { *phWnd = FRAME_HWND; return S_OK; }
static HRESULT STDMETHODCALLTYPE Window_ContextSensitiveHelp(IOleInPlaceFrame *This, BOOL fEnter) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE Window_GetBorder(IOleInPlaceFrame *This, LPRECT prc)
{
    g_Window.cGetBorder++;
    g_Window.dwThread = GetCurrentThreadId();
    *prc = g_Window.rcBorder;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Window_RequestBorderSpace(IOleInPlaceFrame *This, LPCBORDERWIDTHS pWidths)
{
    g_Window.cRequest++;
    return pWidths->top <= 26 ? S_OK : INPLACE_E_NOTOOLSPACE;
}

static HRESULT STDMETHODCALLTYPE Window_SetBorderSpace(IOleInPlaceFrame *This, LPCBORDERWIDTHS pWidths)
{
    g_Window.cSet++;
    g_Window.Widths = *pWidths;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Window_SetActiveObject(IOleInPlaceFrame *This, IOleInPlaceActiveObject *pObject, LPCOLESTR psz) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Window_InsertMenus(IOleInPlaceFrame *This, HMENU hMenu, LPOLEMENUGROUPWIDTHS pWidths) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Window_SetMenu(IOleInPlaceFrame *This, HMENU hMenu, HOLEMENU hOleMenu, HWND hWnd) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Window_RemoveMenus(IOleInPlaceFrame *This, HMENU hMenu) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Window_SetStatusText(IOleInPlaceFrame *This, LPCOLESTR psz) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Window_EnableModeless(IOleInPlaceFrame *This, BOOL fEnable) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Window_TranslateAccelerator(IOleInPlaceFrame *This, LPMSG pMsg, WORD wID) { return S_FALSE; }

static IOleInPlaceFrameVtbl g_WindowVtbl =
{
    Window_QueryInterface, Window_AddRef, Window_Release, Window_GetWindow, Window_ContextSensitiveHelp,
    Window_GetBorder, Window_RequestBorderSpace, Window_SetBorderSpace, Window_SetActiveObject,
    Window_InsertMenus, Window_SetMenu, Window_RemoveMenus, Window_SetStatusText, Window_EnableModeless,
    Window_TranslateAccelerator
};

static HRESULT STDMETHODCALLTYPE Active_QueryInterface(IOleInPlaceActiveObject *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IOleWindow) || IsEqualIID(riid, &IID_IOleInPlaceActiveObject))
    {
        *ppv = This;
        InterlockedIncrement(&g_Active.cRef);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Active_AddRef(IOleInPlaceActiveObject *This) { return InterlockedIncrement(&g_Active.cRef); }
static ULONG STDMETHODCALLTYPE Active_Release(IOleInPlaceActiveObject *This) { return InterlockedDecrement(&g_Active.cRef); }
static HRESULT STDMETHODCALLTYPE Active_GetWindow(IOleInPlaceActiveObject *This, HWND *phWnd) { *phWnd = NULL; return E_FAIL; }
static HRESULT STDMETHODCALLTYPE Active_ContextSensitiveHelp(IOleInPlaceActiveObject *This, BOOL fEnter) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Active_TranslateAccelerator(IOleInPlaceActiveObject *This, LPMSG pMsg) { return S_FALSE; }
static HRESULT STDMETHODCALLTYPE Active_OnFrameWindowActivate(IOleInPlaceActiveObject *This, BOOL fActivate) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Active_OnDocWindowActivate(IOleInPlaceActiveObject *This, BOOL fActivate) { return S_OK; }

static HRESULT STDMETHODCALLTYPE Active_ResizeBorder(IOleInPlaceActiveObject *This, LPCRECT prcBorder,
                                                     IOleInPlaceUIWindow *pUIWindow, BOOL fFrameWindow)
{
    BORDERWIDTHS Widths = { 0, 26, 0, 0 };
    IOleInPlaceFrame *pFrame = NULL;

    g_Active.cCalls++;
    g_Active.dwThread = GetCurrentThreadId();
    g_Active.rcBorder = *prcBorder;
    g_Active.fFrameWindow = fFrameWindow;
    g_Active.bWindow = pUIWindow != NULL;
    g_Active.pGot = pUIWindow;
    if (!pUIWindow || g_Active.bOnlyRecord)
        return g_Active.hrAnswer;

    /* The negotiation of a server that has tools at the top */
    g_Active.hrGetWindow = IOleInPlaceUIWindow_GetWindow(pUIWindow, &g_Active.hWnd);
    g_Active.hrGetBorder = IOleInPlaceUIWindow_GetBorder(pUIWindow, &g_Active.rcGot);
    g_Active.hrRequest = IOleInPlaceUIWindow_RequestBorderSpace(pUIWindow, &Widths);
    g_Active.hrSet = IOleInPlaceUIWindow_SetBorderSpace(pUIWindow, &Widths);
    g_Active.bHasFrame = SUCCEEDED(IOleInPlaceUIWindow_QueryInterface(pUIWindow, &IID_IOleInPlaceFrame, (void **)&pFrame));
    if (pFrame)
        IOleInPlaceFrame_Release(pFrame);
    return g_Active.hrAnswer;
}

static HRESULT STDMETHODCALLTYPE Active_EnableModeless(IOleInPlaceActiveObject *This, BOOL fEnable) { return S_OK; }

static IOleInPlaceActiveObjectVtbl g_ActiveVtbl =
{
    Active_QueryInterface, Active_AddRef, Active_Release, Active_GetWindow, Active_ContextSensitiveHelp,
    Active_TranslateAccelerator, Active_OnFrameWindowActivate, Active_OnDocWindowActivate, Active_ResizeBorder,
    Active_EnableModeless
};

static DWORD WINAPI ServerThread(LPVOID pParam)
{
    MSG Msg;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE);
    hr = CoMarshalInterThreadInterfaceInStream(&IID_IOleInPlaceActiveObject, (IUnknown *)&g_Active.Object, &g_pStream);
    ok(hr == S_OK, "CoMarshalInterThreadInterfaceInStream returned %#lx\n", hr);
    SetEvent(g_hReady);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    CoUninitialize();
    return 0;
}

/* The thread that ends releases what it still has of the windows, which are objects of this apartment: answer its calls */
static BOOL WaitForThread(HANDLE hThread, DWORD dwTimeout)
{
    DWORD dwStart = GetTickCount(), dwElapsed;
    MSG Msg;

    while ((dwElapsed = GetTickCount() - dwStart) < dwTimeout)
    {
        if (MsgWaitForMultipleObjects(1, &hThread, FALSE, dwTimeout - dwElapsed, QS_ALLINPUT) == WAIT_OBJECT_0)
            return TRUE;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    return FALSE;
}

static VOID Reset(BOOL bFrame, HRESULT hrAnswer, BOOL bOnlyRecord)
{
    ZeroMemory(&g_Window, sizeof(g_Window));
    g_Window.Frame.lpVtbl = &g_WindowVtbl;
    g_Window.Unknown.lpVtbl = &g_UnknownVtbl;
    g_Window.cRef = 1;
    g_Window.bFrame = bFrame;
    SetRect(&g_Window.rcBorder, 5, 6, 700, 800);
    g_Active.cCalls = 0;
    g_Active.hrAnswer = hrAnswer;
    g_Active.bWindow = g_Active.bHasFrame = FALSE;
    g_Active.fFrameWindow = 0x55;
    g_Active.bOnlyRecord = bOnlyRecord;
    g_Active.pGot = NULL;
}

/* A channel that hands what a proxy sent to a stub of the same thread, with another interface name in it */
static IRpcStubBuffer *g_pStub;
static const IID *g_piidSent, *g_piidPut;
static BOOL g_bRefuse;
static UINT g_cSent, g_cPut;
static HRESULT g_hrInvoke;

static HRESULT STDMETHODCALLTYPE Channel_QueryInterface(IRpcChannelBuffer *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRpcChannelBuffer))
    {
        *ppv = This;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Channel_AddRef(IRpcChannelBuffer *This) { return 2; }
static ULONG STDMETHODCALLTYPE Channel_Release(IRpcChannelBuffer *This) { return 1; }

static HRESULT STDMETHODCALLTYPE Channel_GetBuffer(IRpcChannelBuffer *This, RPCOLEMESSAGE *pMessage, REFIID riid)
{
    pMessage->Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pMessage->cbBuffer + 16);
    return pMessage->Buffer ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE Channel_FreeBuffer(IRpcChannelBuffer *This, RPCOLEMESSAGE *pMessage)
{
    HeapFree(GetProcessHeap(), 0, pMessage->Buffer);
    pMessage->Buffer = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Channel_SendReceive(IRpcChannelBuffer *This, RPCOLEMESSAGE *pMessage, ULONG *pStatus)
{
    RPCOLEMESSAGE Message = *pMessage;
    PBYTE pBuffer = pMessage->Buffer;
    ULONG i;

    if (pStatus)
        *pStatus = 0;
    g_cSent++;

    /* The first one is the parameter; the marshaled window has its own behind it, and the caller chooses both */
    for (i = 0; i + sizeof(IID) <= pMessage->cbBuffer; i += 4)
    {
        if (!memcmp(pBuffer + i, g_piidSent, sizeof(IID)))
        {
            memcpy(pBuffer + i, g_piidPut, sizeof(IID));
            g_cPut++;
        }
    }
    g_Window.bRefuse = g_bRefuse;

    /* What the runtime takes away on the way: a mark of the client in the method number */
    Message.iMethod &= ~RPC_FLAGS_VALID_BIT;
    Message.reserved1 = NULL;
    Message.dataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    g_hrInvoke = IRpcStubBuffer_Invoke(g_pStub, &Message, This);
    if (FAILED(g_hrInvoke))
        return g_hrInvoke;
    if (Message.Buffer == pBuffer)
        return RPC_E_INVALID_DATA;
    HeapFree(GetProcessHeap(), 0, pBuffer);
    pMessage->Buffer = Message.Buffer;
    pMessage->cbBuffer = Message.cbBuffer;
    pMessage->dataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Channel_GetDestCtx(IRpcChannelBuffer *This, DWORD *pdwContext, void **ppvContext)
{
    *pdwContext = MSHCTX_LOCAL;
    if (ppvContext)
        *ppvContext = NULL;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Channel_IsConnected(IRpcChannelBuffer *This) { return S_OK; }

static IRpcChannelBufferVtbl g_ChannelVtbl =
{
    Channel_QueryInterface, Channel_AddRef, Channel_Release, Channel_GetBuffer, Channel_SendReceive, Channel_FreeBuffer,
    Channel_GetDestCtx, Channel_IsConnected
};

static VOID TestInterfaceNames(VOID)
{
    static const struct { PCSTR pszWhat; BOOL bFrame; const IID *piid; BOOL bRefuse; } Cases[] =
    {
        { "The frame, unchanged", TRUE, &IID_IOleInPlaceFrame, FALSE },
        { "A document window, unchanged", FALSE, &IID_IOleInPlaceUIWindow, FALSE },
        { "The frame as IUnknown", TRUE, &IID_IUnknown, FALSE },
        { "A document window as IUnknown", FALSE, &IID_IUnknown, FALSE },
        { "The frame as IOleWindow", TRUE, &IID_IOleWindow, FALSE },
        { "IUnknown of something that is no window", TRUE, &IID_IUnknown, TRUE },
        { "The frame as an interface it does not have", TRUE, &IID_IOleInPlaceActiveObject, FALSE },
    };
    IRpcChannelBuffer Channel = { &g_ChannelVtbl };
    IOleInPlaceActiveObject *pObject = NULL;
    IPSFactoryBuffer *pFactory = NULL;
    IRpcProxyBuffer *pProxy = NULL;
    RECT rc = { 3, 38, 1003, 777 };
    CLSID clsid;
    HRESULT hr;
    UINT i;

    hr = CoGetPSClsid(&IID_IOleInPlaceActiveObject, &clsid);
    ok(hr == S_OK, "CoGetPSClsid returned %#lx\n", hr);
    if (hr == S_OK)
        hr = CoGetClassObject(&clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)&pFactory);
    ok(hr == S_OK && pFactory, "No proxy factory: %#lx\n", hr);
    if (!pFactory)
        return;
    hr = IPSFactoryBuffer_CreateProxy(pFactory, NULL, &IID_IOleInPlaceActiveObject, &pProxy, (void **)&pObject);
    ok(hr == S_OK && pProxy && pObject, "CreateProxy returned %#lx\n", hr);
    hr = IPSFactoryBuffer_CreateStub(pFactory, &IID_IOleInPlaceActiveObject, (IUnknown *)&g_Active.Object, &g_pStub);
    ok(hr == S_OK && g_pStub, "CreateStub returned %#lx\n", hr);
    if (pProxy && pObject && g_pStub)
    {
        hr = IRpcProxyBuffer_Connect(pProxy, &Channel);
        ok(hr == S_OK, "Connect returned %#lx\n", hr);

        for (i = 0; i < _countof(Cases); i++)
        {
            Reset(Cases[i].bFrame, S_OK, TRUE);
            g_piidSent = Cases[i].bFrame ? &IID_IOleInPlaceFrame : &IID_IOleInPlaceUIWindow;
            g_piidPut = Cases[i].piid;
            g_bRefuse = Cases[i].bRefuse;
            g_cSent = g_cPut = 0;
            g_hrInvoke = E_PENDING;

            hr = IOleInPlaceActiveObject_ResizeBorder(pObject, &rc, (IOleInPlaceUIWindow *)&g_Window.Frame, Cases[i].bFrame);
            ok(g_cSent == 1 && g_cPut == 2, "%s: %u calls sent, the name of the interface is in it %u times\n",
               Cases[i].pszWhat, g_cSent, g_cPut);
            if (!g_cSent || !g_cPut)
                continue;
            ok(g_hrInvoke != (HRESULT)EXCEPTION_ACCESS_VIOLATION, "%s: the stub crashed\n", Cases[i].pszWhat);
            trace("%s: ResizeBorder returned %#lx, the stub %#lx, the object was called %u times\n", Cases[i].pszWhat, hr,
                  g_hrInvoke, g_Active.cCalls);

            if (i < 2)
            {
                ok(hr == S_OK && g_Active.cCalls == 1, "%s: %#lx, %u calls\n", Cases[i].pszWhat, hr, g_Active.cCalls);
                ok(g_Window.cRef == 1, "%s: %ld references are left\n", Cases[i].pszWhat, g_Window.cRef);
            }
            ok(g_Active.cCalls ? SUCCEEDED(hr) : FAILED(hr), "%s: %#lx, %u calls\n", Cases[i].pszWhat, hr, g_Active.cCalls);
            ok(!g_Active.pGot || (g_Active.pGot == &g_Window.Frame && !Cases[i].bRefuse),
               "%s: the object got %s\n", Cases[i].pszWhat,
               g_Active.pGot == &g_Window.Unknown ? "the IUnknown" : "another pointer");
        }
        IRpcProxyBuffer_Disconnect(pProxy);
    }
    if (g_pStub)
    {
        IRpcStubBuffer_Disconnect(g_pStub);
        IRpcStubBuffer_Release(g_pStub);
    }
    if (pObject)
        IOleInPlaceActiveObject_Release(pObject);
    if (pProxy)
        IRpcProxyBuffer_Release(pProxy);
    IPSFactoryBuffer_Release(pFactory);
}

static VOID TestCall(PCSTR pszWhat, IOleInPlaceActiveObject *pObject, BOOL bWindow, BOOL bFrame, HRESULT hrAnswer,
                     DWORD dwServerThread)
{
    RECT rc = { 3, 38, 1003, 777 };
    HRESULT hr;

    Reset(bFrame, hrAnswer, FALSE);

    hr = IOleInPlaceActiveObject_ResizeBorder(pObject, &rc, bWindow ? (IOleInPlaceUIWindow *)&g_Window.Frame : NULL, bFrame);
    ok(hr == hrAnswer, "%s: ResizeBorder returned %#lx, expected %#lx\n", pszWhat, hr, hrAnswer);
    ok(g_Active.cCalls == 1, "%s: the object was called %u times\n", pszWhat, g_Active.cCalls);
    if (!g_Active.cCalls)
        return;
    ok(g_Active.dwThread == dwServerThread, "%s: called in thread %lx\n", pszWhat, g_Active.dwThread);
    ok(EqualRect(&g_Active.rcBorder, &rc), "%s: the border is %s\n", pszWhat, wine_dbgstr_rect(&g_Active.rcBorder));
    ok(g_Active.fFrameWindow == bFrame, "%s: fFrameWindow is %d\n", pszWhat, g_Active.fFrameWindow);
    ok(g_Active.bWindow == bWindow, "%s: the window pointer is %s\n", pszWhat, g_Active.bWindow ? "there" : "NULL");
    if (!bWindow)
        return;
    ok(g_Active.hrGetWindow == S_OK && g_Active.hWnd == FRAME_HWND, "%s: GetWindow: %#lx, %p\n", pszWhat,
       g_Active.hrGetWindow, g_Active.hWnd);
    ok(g_Active.hrGetBorder == S_OK && EqualRect(&g_Active.rcGot, &g_Window.rcBorder), "%s: GetBorder: %#lx, %s\n",
       pszWhat, g_Active.hrGetBorder, wine_dbgstr_rect(&g_Active.rcGot));
    ok(g_Window.dwThread == GetCurrentThreadId(), "%s: the window was called in thread %lx\n", pszWhat, g_Window.dwThread);
    ok(g_Active.hrRequest == S_OK && g_Active.hrSet == S_OK, "%s: the negotiation: %#lx, %#lx\n", pszWhat,
       g_Active.hrRequest, g_Active.hrSet);
    ok(g_Window.cGetBorder == 1 && g_Window.cRequest == 1 && g_Window.cSet == 1, "%s: calls of the window: %u %u %u\n",
       pszWhat, g_Window.cGetBorder, g_Window.cRequest, g_Window.cSet);
    ok(g_Window.Widths.top == 26 && !g_Window.Widths.left && !g_Window.Widths.right && !g_Window.Widths.bottom,
       "%s: the space is %s\n", pszWhat, wine_dbgstr_rect(&g_Window.Widths));
    ok(g_Active.bHasFrame == bFrame, "%s: the window is %s frame\n", pszWhat, g_Active.bHasFrame ? "a" : "no");
}

START_TEST(InPlaceResizeBorder)
{
    IOleInPlaceActiveObject *pProxy = NULL;
    HANDLE hThread;
    DWORD dwThread;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %#lx\n", hr);
    g_Active.Object.lpVtbl = &g_ActiveVtbl;
    g_Active.cRef = 1;

    g_hReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, ServerThread, NULL, 0, &dwThread);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    ok(WaitForSingleObject(g_hReady, 10000) == WAIT_OBJECT_0, "The object is not ready\n");
    hr = g_pStream ? CoGetInterfaceAndReleaseStream(g_pStream, &IID_IOleInPlaceActiveObject, (void **)&pProxy) : E_FAIL;
    ok(hr == S_OK, "CoGetInterfaceAndReleaseStream returned %#lx\n", hr);
    if (pProxy)
    {
        ok(pProxy != &g_Active.Object, "No proxy\n");
        TestCall("The frame", pProxy, TRUE, TRUE, S_OK, dwThread);
        TestCall("A document window", pProxy, TRUE, FALSE, S_OK, dwThread);
        TestCall("No window", pProxy, FALSE, FALSE, S_OK, dwThread);
        TestCall("The object fails", pProxy, TRUE, TRUE, INPLACE_E_NOTOOLSPACE, dwThread);
        TestCall("The object fails otherwise", pProxy, FALSE, TRUE, E_UNEXPECTED, dwThread);
        IOleInPlaceActiveObject_Release(pProxy);
    }
    PostThreadMessageW(dwThread, WM_QUIT, 0, 0);
    ok(WaitForThread(hThread, 10000), "The thread did not end\n");
    CloseHandle(hThread);
    CloseHandle(g_hReady);

    TestInterfaceNames();
    CoUninitialize();
}
