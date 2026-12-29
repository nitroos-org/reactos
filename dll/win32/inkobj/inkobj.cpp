/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ink objects: class factories
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "inkobj_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(inkobj);

LONG g_objects;
CRITICAL_SECTION g_lock;

extern const IID IID_CInk        = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x01 } };
extern const IID IID_CStroke     = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x02 } };
extern const IID IID_CStrokes    = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x03 } };
extern const IID IID_CAttributes = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x04 } };
extern const IID IID_CProperties = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x05 } };
extern const IID IID_CProperty   = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x06 } };
extern const IID IID_CRectangle  = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x07 } };
extern const IID IID_CTransform  = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x08 } };
extern const IID IID_CRenderer   = { 0x5d0c1c11, 0x3a5e, 0x4b0f, { 0x9a, 0x21, 0x6c, 0x0e, 0x52, 0x7a, 0x10, 0x09 } };

template <class C>
struct CFactory : public IClassFactory
{
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **ppv)
    {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        if (outer) return CLASS_E_NOAGGREGATION;

        C *obj = new C;
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->IsValid() ? obj->QueryInterface(riid, ppv) : E_OUTOFMEMORY;
        obj->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock)
    {
        if (lock) InterlockedIncrement(&g_objects);
        else InterlockedDecrement(&g_objects);
        return S_OK;
    }
};

static CFactory<CInk> g_ink;
static CFactory<CAttributes> g_attributes;
static CFactory<CRectangle> g_rectangle;
static CFactory<CTransform> g_transform;
static CFactory<CRenderer> g_renderer;

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv)
{
    static const struct
    {
        const CLSID *clsid;
        IClassFactory *factory;
    } classes[] =
    {
        { &CLSID_InkDisp, &g_ink },
        { &CLSID_InkDrawingAttributes, &g_attributes },
        { &CLSID_InkRectangle, &g_rectangle },
        { &CLSID_InkTransform, &g_transform },
        { &CLSID_InkRenderer, &g_renderer },
    };

    TRACE("(%s %s %p)\n", debugstr_guid(&rclsid), debugstr_guid(&riid), ppv);

    if (!ppv) return E_POINTER;
    for (UINT i = 0; i < ARRAY_SIZE(classes); i++)
    {
        if (IsEqualCLSID(rclsid, *classes[i].clsid)) return classes[i].factory->QueryInterface(riid, ppv);
    }
    *ppv = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow(void)
{
    return g_objects ? S_FALSE : S_OK;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    switch (reason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(instance);
            InitializeCriticalSection(&g_lock);
            break;
        case DLL_PROCESS_DETACH:
            if (!reserved) DeleteCriticalSection(&g_lock);
            break;
    }
    return TRUE;
}
