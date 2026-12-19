/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Module object count and the class factory table
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "mmcsnapin.h"

static LONG g_ModuleCount = 0;

void MmcModuleAddRef(void)
{
    InterlockedIncrement(&g_ModuleCount);
}

void MmcModuleRelease(void)
{
    InterlockedDecrement(&g_ModuleCount);
}

LONG MmcModuleCount(void)
{
    return g_ModuleCount;
}

HRESULT MmcCanUnloadNow(void)
{
    return (g_ModuleCount == 0) ? S_OK : S_FALSE;
}

class CMmcClassFactory : public IClassFactory
{
public:
    explicit CMmcClassFactory(MMCCREATEINSTANCE pfnCreate)
        : m_cRef(1), m_pfnCreate(pfnCreate)
    {
        MmcModuleAddRef();
    }

    virtual ~CMmcClassFactory()
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef()
    {
        return InterlockedIncrement(&m_cRef);
    }

    STDMETHODIMP_(ULONG) Release()
    {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0)
        {
            delete this;
            MmcModuleRelease();
        }
        return c;
    }

    STDMETHODIMP CreateInstance(IUnknown *pUnkOuter, REFIID riid, void **ppv)
    {
        if (!ppv)
            return E_POINTER;
        *ppv = NULL;
        if (pUnkOuter)
            return CLASS_E_NOAGGREGATION;
        return m_pfnCreate(NULL, riid, ppv);
    }

    STDMETHODIMP LockServer(BOOL fLock)
    {
        if (fLock)
            MmcModuleAddRef();
        else
            MmcModuleRelease();
        return S_OK;
    }

private:
    LONG              m_cRef;
    MMCCREATEINSTANCE m_pfnCreate;
};

HRESULT MmcGetClassObject(const MMCCLASSENTRY *pTable, UINT cEntries, REFCLSID rclsid, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    for (UINT i = 0; i < cEntries; i++)
    {
        if (!IsEqualCLSID(*pTable[i].pClsid, rclsid))
            continue;

        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IClassFactory))
            return E_NOINTERFACE;

        CMmcClassFactory *pFactory = new CMmcClassFactory(pTable[i].pfnCreate);
        if (!pFactory)
            return E_OUTOFMEMORY;
        HRESULT hr = pFactory->QueryInterface(riid, ppv);
        pFactory->Release();
        return hr;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
