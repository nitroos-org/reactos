/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A small embeddable OLE object with in-place interfaces and one private interface
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The same object serves as a local (EXE) server and as an in-process server. Three methods tell the caller which
 * process ran them: they give back the process id of the server and a success code of their own.
 */

#pragma once

/* the class of the object */
static const CLSID CLSID_EmbeddedObject =
    { 0x6d1f4c52, 0x0a7e, 0x4b0b, { 0x9a, 0x51, 0x2f, 0x5e, 0x1c, 0x77, 0x90, 0x3d } };
/* an interface of our own with the methods of IDispatch, so that it can use IDispatch's proxy */
static const IID IID_IObjectPrivate =
    { 0x6d1f4c53, 0x0a7e, 0x4b0b, { 0x9a, 0x51, 0x2f, 0x5e, 0x1c, 0x77, 0x90, 0x3d } };
static const CLSID CLSID_PrivatePS =
    { 0x6d1f4c54, 0x0a7e, 0x4b0b, { 0x9a, 0x51, 0x2f, 0x5e, 0x1c, 0x77, 0x90, 0x3d } };

/* the success code of a method that ran in the object */
#define S_REACHED MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_ITF, 0x2a1)

typedef struct
{
    IOleObject IOleObject_iface;
    IPersistStorage IPersistStorage_iface;
    IDataObject IDataObject_iface;
    IOleInPlaceObject IOleInPlaceObject_iface;
    IOleInPlaceActiveObject IOleInPlaceActiveObject_iface;
    IDispatch Private_iface;
    LONG Ref;
    IOleClientSite *Site;
    IOleAdviseHolder *Advises;
} EMBEDDED_OBJECT;

static LONG EmbeddedObjects;

static HRESULT Object_Query(EMBEDDED_OBJECT *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IOleObject))
        *ppv = &This->IOleObject_iface;
    else if (IsEqualIID(riid, &IID_IPersist) || IsEqualIID(riid, &IID_IPersistStorage))
        *ppv = &This->IPersistStorage_iface;
    else if (IsEqualIID(riid, &IID_IDataObject))
        *ppv = &This->IDataObject_iface;
    else if (IsEqualIID(riid, &IID_IOleWindow) || IsEqualIID(riid, &IID_IOleInPlaceObject))
        *ppv = &This->IOleInPlaceObject_iface;
    else if (IsEqualIID(riid, &IID_IOleInPlaceActiveObject))
        *ppv = &This->IOleInPlaceActiveObject_iface;
    else if (IsEqualIID(riid, &IID_IObjectPrivate) || IsEqualIID(riid, &IID_IDispatch))
        *ppv = &This->Private_iface;
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->Ref);
    return S_OK;
}

static ULONG Object_Release(EMBEDDED_OBJECT *This)
{
    ULONG Ref = InterlockedDecrement(&This->Ref);

    if (!Ref)
    {
        if (This->Site) IOleClientSite_Release(This->Site);
        if (This->Advises) IOleAdviseHolder_Release(This->Advises);
        HeapFree(GetProcessHeap(), 0, This);
        InterlockedDecrement(&EmbeddedObjects);
    }
    return Ref;
}

#define OBJECT_UNKNOWN(Type) \
static HRESULT STDMETHODCALLTYPE Type##_QI(Type *iface, REFIID riid, void **ppv) \
{ return Object_Query(CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Type##_iface), riid, ppv); } \
static ULONG STDMETHODCALLTYPE Type##_Add(Type *iface) \
{ return InterlockedIncrement(&CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Type##_iface)->Ref); } \
static ULONG STDMETHODCALLTYPE Type##_Rel(Type *iface) \
{ return Object_Release(CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Type##_iface)); }

OBJECT_UNKNOWN(IOleObject)
OBJECT_UNKNOWN(IPersistStorage)
OBJECT_UNKNOWN(IDataObject)
OBJECT_UNKNOWN(IOleInPlaceObject)
OBJECT_UNKNOWN(IOleInPlaceActiveObject)

/* IOleObject */
static HRESULT STDMETHODCALLTYPE Ole_SetClientSite(IOleObject *iface, IOleClientSite *Site)
{
    EMBEDDED_OBJECT *This = CONTAINING_RECORD(iface, EMBEDDED_OBJECT, IOleObject_iface);

    if (Site) IOleClientSite_AddRef(Site);
    if (This->Site) IOleClientSite_Release(This->Site);
    This->Site = Site;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Ole_GetClientSite(IOleObject *iface, IOleClientSite **Site)
{ *Site = NULL; return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_SetHostNames(IOleObject *iface, LPCOLESTR App, LPCOLESTR Obj) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_Close(IOleObject *iface, DWORD Save)
{
    EMBEDDED_OBJECT *This = CONTAINING_RECORD(iface, EMBEDDED_OBJECT, IOleObject_iface);

    if (This->Advises) IOleAdviseHolder_SendOnClose(This->Advises);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Ole_SetMoniker(IOleObject *iface, DWORD Which, IMoniker *Mk) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_GetMoniker(IOleObject *iface, DWORD Assign, DWORD Which, IMoniker **Mk)
{ *Mk = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Ole_InitFromData(IOleObject *iface, IDataObject *Data, BOOL Creation, DWORD Res)
{ return S_FALSE; }
static HRESULT STDMETHODCALLTYPE Ole_GetClipboardData(IOleObject *iface, DWORD Res, IDataObject **Data)
{ *Data = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Ole_DoVerb(IOleObject *iface, LONG Verb, LPMSG Msg, IOleClientSite *Site, LONG Index,
                                            HWND Parent, LPCRECT Rect)
{ return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_EnumVerbs(IOleObject *iface, IEnumOLEVERB **Enum)
{ *Enum = NULL; return OLE_S_USEREG; }
static HRESULT STDMETHODCALLTYPE Ole_Update(IOleObject *iface) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_IsUpToDate(IOleObject *iface) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_GetUserClassID(IOleObject *iface, CLSID *Clsid)
{ *Clsid = CLSID_EmbeddedObject; return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_GetUserType(IOleObject *iface, DWORD Form, LPOLESTR *Type)
{ *Type = NULL; return OLE_S_USEREG; }
static HRESULT STDMETHODCALLTYPE Ole_SetExtent(IOleObject *iface, DWORD Aspect, SIZEL *Size) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_GetExtent(IOleObject *iface, DWORD Aspect, SIZEL *Size)
{ Size->cx = Size->cy = 2540; return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_Advise(IOleObject *iface, IAdviseSink *Sink, DWORD *Cookie)
{
    EMBEDDED_OBJECT *This = CONTAINING_RECORD(iface, EMBEDDED_OBJECT, IOleObject_iface);
    HRESULT hr = This->Advises ? S_OK : CreateOleAdviseHolder(&This->Advises);

    return FAILED(hr) ? hr : IOleAdviseHolder_Advise(This->Advises, Sink, Cookie);
}
static HRESULT STDMETHODCALLTYPE Ole_Unadvise(IOleObject *iface, DWORD Cookie)
{
    EMBEDDED_OBJECT *This = CONTAINING_RECORD(iface, EMBEDDED_OBJECT, IOleObject_iface);

    return This->Advises ? IOleAdviseHolder_Unadvise(This->Advises, Cookie) : OLE_E_NOCONNECTION;
}
static HRESULT STDMETHODCALLTYPE Ole_EnumAdvise(IOleObject *iface, IEnumSTATDATA **Enum)
{ *Enum = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Ole_GetMiscStatus(IOleObject *iface, DWORD Aspect, DWORD *Status)
{ *Status = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE Ole_SetColorScheme(IOleObject *iface, LOGPALETTE *Pal) { return E_NOTIMPL; }

static const IOleObjectVtbl OleVtbl =
{
    IOleObject_QI, IOleObject_Add, IOleObject_Rel, Ole_SetClientSite, Ole_GetClientSite, Ole_SetHostNames, Ole_Close,
    Ole_SetMoniker, Ole_GetMoniker, Ole_InitFromData, Ole_GetClipboardData, Ole_DoVerb, Ole_EnumVerbs, Ole_Update,
    Ole_IsUpToDate, Ole_GetUserClassID, Ole_GetUserType, Ole_SetExtent, Ole_GetExtent, Ole_Advise, Ole_Unadvise,
    Ole_EnumAdvise, Ole_GetMiscStatus, Ole_SetColorScheme
};

/* IPersistStorage */
static HRESULT STDMETHODCALLTYPE Stg_GetClassID(IPersistStorage *iface, CLSID *Clsid)
{ *Clsid = CLSID_EmbeddedObject; return S_OK; }
static HRESULT STDMETHODCALLTYPE Stg_IsDirty(IPersistStorage *iface) { return S_FALSE; }
static HRESULT STDMETHODCALLTYPE Stg_InitNew(IPersistStorage *iface, IStorage *Stg) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Stg_Load(IPersistStorage *iface, IStorage *Stg) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Stg_Save(IPersistStorage *iface, IStorage *Stg, BOOL Same) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Stg_SaveCompleted(IPersistStorage *iface, IStorage *Stg) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Stg_HandsOff(IPersistStorage *iface) { return S_OK; }

static const IPersistStorageVtbl StgVtbl =
{
    IPersistStorage_QI, IPersistStorage_Add, IPersistStorage_Rel, Stg_GetClassID, Stg_IsDirty, Stg_InitNew, Stg_Load,
    Stg_Save, Stg_SaveCompleted, Stg_HandsOff
};

/* IDataObject: no data */
static HRESULT STDMETHODCALLTYPE Data_GetData(IDataObject *iface, FORMATETC *Fmt, STGMEDIUM *Med)
{ return DV_E_FORMATETC; }
static HRESULT STDMETHODCALLTYPE Data_GetDataHere(IDataObject *iface, FORMATETC *Fmt, STGMEDIUM *Med)
{ return DV_E_FORMATETC; }
static HRESULT STDMETHODCALLTYPE Data_QueryGetData(IDataObject *iface, FORMATETC *Fmt) { return DV_E_FORMATETC; }
static HRESULT STDMETHODCALLTYPE Data_Canonical(IDataObject *iface, FORMATETC *In, FORMATETC *Out)
{ Out->ptd = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Data_SetData(IDataObject *iface, FORMATETC *Fmt, STGMEDIUM *Med, BOOL Release)
{ return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Data_EnumFormatEtc(IDataObject *iface, DWORD Dir, IEnumFORMATETC **Enum)
{ *Enum = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Data_DAdvise(IDataObject *iface, FORMATETC *Fmt, DWORD Flags, IAdviseSink *Sink,
                                              DWORD *Cookie)
{ *Cookie = 0; return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT STDMETHODCALLTYPE Data_DUnadvise(IDataObject *iface, DWORD Cookie) { return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT STDMETHODCALLTYPE Data_EnumDAdvise(IDataObject *iface, IEnumSTATDATA **Enum)
{ *Enum = NULL; return OLE_E_ADVISENOTSUPPORTED; }

static const IDataObjectVtbl DataVtbl =
{
    IDataObject_QI, IDataObject_Add, IDataObject_Rel, Data_GetData, Data_GetDataHere, Data_QueryGetData, Data_Canonical,
    Data_SetData, Data_EnumFormatEtc, Data_DAdvise, Data_DUnadvise, Data_EnumDAdvise
};

/* IOleInPlaceObject: the "window" is the process id */
static HRESULT STDMETHODCALLTYPE InPlace_GetWindow(IOleInPlaceObject *iface, HWND *Window)
{ *Window = (HWND)(ULONG_PTR)GetCurrentProcessId(); return S_REACHED; }
static HRESULT STDMETHODCALLTYPE InPlace_Help(IOleInPlaceObject *iface, BOOL Enter) { return S_OK; }
static HRESULT STDMETHODCALLTYPE InPlace_Deactivate(IOleInPlaceObject *iface) { return S_OK; }
static HRESULT STDMETHODCALLTYPE InPlace_UIDeactivate(IOleInPlaceObject *iface) { return S_OK; }
static HRESULT STDMETHODCALLTYPE InPlace_SetRects(IOleInPlaceObject *iface, LPCRECT Pos, LPCRECT Clip) { return S_OK; }
static HRESULT STDMETHODCALLTYPE InPlace_Undo(IOleInPlaceObject *iface) { return S_OK; }

static const IOleInPlaceObjectVtbl InPlaceVtbl =
{
    IOleInPlaceObject_QI, IOleInPlaceObject_Add, IOleInPlaceObject_Rel, InPlace_GetWindow, InPlace_Help,
    InPlace_Deactivate, InPlace_UIDeactivate, InPlace_SetRects, InPlace_Undo
};

/* IOleInPlaceActiveObject */
static HRESULT STDMETHODCALLTYPE Active_GetWindow(IOleInPlaceActiveObject *iface, HWND *Window)
{ *Window = (HWND)(ULONG_PTR)GetCurrentProcessId(); return S_REACHED; }
static HRESULT STDMETHODCALLTYPE Active_Help(IOleInPlaceActiveObject *iface, BOOL Enter) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Active_Accel(IOleInPlaceActiveObject *iface, LPMSG Msg) { return S_FALSE; }
static HRESULT STDMETHODCALLTYPE Active_Frame(IOleInPlaceActiveObject *iface, BOOL Active) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Active_Doc(IOleInPlaceActiveObject *iface, BOOL Active) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Active_Resize(IOleInPlaceActiveObject *iface, LPCRECT Border, IOleInPlaceUIWindow *Ui,
                                               BOOL Frame)
{ return S_OK; }
static HRESULT STDMETHODCALLTYPE Active_Modeless(IOleInPlaceActiveObject *iface, BOOL Enable) { return S_OK; }

static const IOleInPlaceActiveObjectVtbl ActiveVtbl =
{
    IOleInPlaceActiveObject_QI, IOleInPlaceActiveObject_Add, IOleInPlaceActiveObject_Rel, Active_GetWindow, Active_Help,
    Active_Accel, Active_Frame, Active_Doc, Active_Resize, Active_Modeless
};

/* the private interface: GetTypeInfoCount gives the process id */
static HRESULT STDMETHODCALLTYPE Private_QI(IDispatch *iface, REFIID riid, void **ppv)
{ return Object_Query(CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Private_iface), riid, ppv); }
static ULONG STDMETHODCALLTYPE Private_Add(IDispatch *iface)
{ return InterlockedIncrement(&CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Private_iface)->Ref); }
static ULONG STDMETHODCALLTYPE Private_Rel(IDispatch *iface)
{ return Object_Release(CONTAINING_RECORD(iface, EMBEDDED_OBJECT, Private_iface)); }
static HRESULT STDMETHODCALLTYPE Private_Pid(IDispatch *iface, UINT *Pid)
{ *Pid = GetCurrentProcessId(); return S_REACHED; }
static HRESULT STDMETHODCALLTYPE Private_TypeInfo(IDispatch *iface, UINT Info, LCID Lcid, ITypeInfo **Type)
{ *Type = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Private_Names(IDispatch *iface, REFIID riid, LPOLESTR *Names, UINT Count, LCID Lcid,
                                               DISPID *Ids)
{ return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Private_Invoke(IDispatch *iface, DISPID Id, REFIID riid, LCID Lcid, WORD Flags,
                                                DISPPARAMS *Params, VARIANT *Result, EXCEPINFO *Excep, UINT *Arg)
{ return E_NOTIMPL; }

static const IDispatchVtbl PrivateVtbl =
{
    Private_QI, Private_Add, Private_Rel, Private_Pid, Private_TypeInfo, Private_Names, Private_Invoke
};

/* the class factory of the object */
static HRESULT STDMETHODCALLTYPE Factory_QI(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Factory_Add(IClassFactory *iface) { return 2; }
static ULONG STDMETHODCALLTYPE Factory_Rel(IClassFactory *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE Factory_Create(IClassFactory *iface, IUnknown *Outer, REFIID riid, void **ppv)
{
    EMBEDDED_OBJECT *This;
    HRESULT hr;

    *ppv = NULL;
    if (Outer) return CLASS_E_NOAGGREGATION;
    This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));
    if (!This) return E_OUTOFMEMORY;
    This->IOleObject_iface.lpVtbl = (IOleObjectVtbl *)&OleVtbl;
    This->IPersistStorage_iface.lpVtbl = (IPersistStorageVtbl *)&StgVtbl;
    This->IDataObject_iface.lpVtbl = (IDataObjectVtbl *)&DataVtbl;
    This->IOleInPlaceObject_iface.lpVtbl = (IOleInPlaceObjectVtbl *)&InPlaceVtbl;
    This->IOleInPlaceActiveObject_iface.lpVtbl = (IOleInPlaceActiveObjectVtbl *)&ActiveVtbl;
    This->Private_iface.lpVtbl = (IDispatchVtbl *)&PrivateVtbl;
    This->Ref = 1;
    InterlockedIncrement(&EmbeddedObjects);
    hr = Object_Query(This, riid, ppv);
    Object_Release(This);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Factory_Lock(IClassFactory *iface, BOOL Lock) { return S_OK; }

static const IClassFactoryVtbl FactoryVtbl = { Factory_QI, Factory_Add, Factory_Rel, Factory_Create, Factory_Lock };
static IClassFactory EmbeddedFactory = { (IClassFactoryVtbl *)&FactoryVtbl };

/* the proxies and stubs of the private interface are those of IDispatch */
static IPSFactoryBuffer *DispatchPS;

static HRESULT STDMETHODCALLTYPE Ps_QI(IPSFactoryBuffer *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IPSFactoryBuffer))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Ps_Add(IPSFactoryBuffer *iface) { return 2; }
static ULONG STDMETHODCALLTYPE Ps_Rel(IPSFactoryBuffer *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE Ps_Proxy(IPSFactoryBuffer *iface, IUnknown *Outer, REFIID riid,
                                          IRpcProxyBuffer **Proxy, void **ppv)
{ return IPSFactoryBuffer_CreateProxy(DispatchPS, Outer, &IID_IDispatch, Proxy, ppv); }
static HRESULT STDMETHODCALLTYPE Ps_Stub(IPSFactoryBuffer *iface, REFIID riid, IUnknown *Server, IRpcStubBuffer **Stub)
{ return IPSFactoryBuffer_CreateStub(DispatchPS, &IID_IDispatch, Server, Stub); }

static const IPSFactoryBufferVtbl PsVtbl = { Ps_QI, Ps_Add, Ps_Rel, Ps_Proxy, Ps_Stub };
static IPSFactoryBuffer PrivatePS = { (IPSFactoryBufferVtbl *)&PsVtbl };

/* makes the private interface known to this process only (nothing is written to the registry) */
static HRESULT RegisterPrivateInterface(DWORD *Cookie)
{
    CLSID Clsid;
    HRESULT hr = CoGetPSClsid(&IID_IDispatch, &Clsid);

    if (SUCCEEDED(hr))
        hr = CoGetClassObject(&Clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)&DispatchPS);
    if (SUCCEEDED(hr))
        hr = CoRegisterClassObject(&CLSID_PrivatePS, (IUnknown *)&PrivatePS, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE,
                                   Cookie);
    if (SUCCEEDED(hr))
        hr = CoRegisterPSClsid(&IID_IObjectPrivate, &CLSID_PrivatePS);
    return hr;
}

/* The local server: gives its class out, sets READY, and ends when QUIT is set */
static int EmbeddedServer(HANDLE Ready, HANDLE Quit)
{
    DWORD Class = 0, Ps = 0;
    MSG msg;
    HRESULT hr = OleInitialize(NULL);

    if (FAILED(hr)) return 2;
    RegisterPrivateInterface(&Ps);
    hr = CoRegisterClassObject(&CLSID_EmbeddedObject, (IUnknown *)&EmbeddedFactory, CLSCTX_LOCAL_SERVER,
                               REGCLS_MULTIPLEUSE, &Class);
    if (FAILED(hr)) return 3;
    SetEvent(Ready);
    while (MsgWaitForMultipleObjects(1, &Quit, FALSE, 55000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    CoRevokeClassObject(Class);
    if (Ps) CoRevokeClassObject(Ps);
    OleUninitialize();
    return 0;
}

/* Calls the method of the interface RIID that tells the server's process id */
static HRESULT AskProcess(REFIID riid, IUnknown *Iface, DWORD *Pid)
{
    HWND Window = NULL;
    UINT Count = 0;
    HRESULT hr;

    if (IsEqualIID(riid, &IID_IObjectPrivate) || IsEqualIID(riid, &IID_IDispatch))
    {
        hr = IDispatch_GetTypeInfoCount((IDispatch *)Iface, &Count);
        *Pid = Count;
    }
    else /* IOleWindow and what derives from it */
    {
        hr = IOleWindow_GetWindow((IOleWindow *)Iface, &Window);
        *Pid = (DWORD)(ULONG_PTR)Window;
    }
    return hr;
}
