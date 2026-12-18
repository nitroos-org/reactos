/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Snap-in data object with the documented clipboard formats
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "mmcsnapin.h"

/* Our own interface, only to recognise our objects in the same module: it hands out the object pointer
 * through QueryInterface and is not a documented MMC interface. {6e3c5a4c-8f4c-4d0b-9a1f-3f2b3c8d7a10} */
static const GUID IID_IMmcSnapinDataObjectPrivate =
    { 0x6e3c5a4c, 0x8f4c, 0x4d0b, { 0x9a, 0x1f, 0x3f, 0x2b, 0x3c, 0x8d, 0x7a, 0x10 } };

UINT MmcClipFormat(LPCWSTR pszName)
{
    return RegisterClipboardFormatW(pszName);
}

BOOL MmcIsSpecialDataObject(IDataObject *pDataObject)
{
    return IS_SPECIAL_DATAOBJECT(pDataObject);
}

/* ------------------------------------------------------------------------------------------------
 * Format enumerator
 * --------------------------------------------------------------------------------------------- */

class CMmcFormatEnum : public IEnumFORMATETC
{
public:
    CMmcFormatEnum(const UINT *pcf, UINT cCount, UINT uPos)
        : m_cRef(1), m_cCount(cCount), m_uPos(uPos)
    {
        if (cCount > _countof(m_cf))
            m_cCount = _countof(m_cf);
        memcpy(m_cf, pcf, m_cCount * sizeof(UINT));
        MmcModuleAddRef();
    }

    virtual ~CMmcFormatEnum()
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumFORMATETC))
        {
            *ppv = static_cast<IEnumFORMATETC *>(this);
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

    STDMETHODIMP Next(ULONG celt, FORMATETC *rgelt, ULONG *pceltFetched)
    {
        ULONG n = 0;
        if (!rgelt || (!pceltFetched && celt != 1))
            return E_INVALIDARG;
        while (n < celt && m_uPos < m_cCount)
        {
            rgelt[n].cfFormat = (CLIPFORMAT)m_cf[m_uPos++];
            rgelt[n].ptd = NULL;
            rgelt[n].dwAspect = DVASPECT_CONTENT;
            rgelt[n].lindex = -1;
            rgelt[n].tymed = TYMED_HGLOBAL;
            n++;
        }
        if (pceltFetched)
            *pceltFetched = n;
        return (n == celt) ? S_OK : S_FALSE;
    }

    STDMETHODIMP Skip(ULONG celt)
    {
        if (m_uPos + celt > m_cCount)
        {
            m_uPos = m_cCount;
            return S_FALSE;
        }
        m_uPos += celt;
        return S_OK;
    }

    STDMETHODIMP Reset()
    {
        m_uPos = 0;
        return S_OK;
    }

    STDMETHODIMP Clone(IEnumFORMATETC **ppenum)
    {
        if (!ppenum)
            return E_POINTER;
        *ppenum = new CMmcFormatEnum(m_cf, m_cCount, m_uPos);
        return *ppenum ? S_OK : E_OUTOFMEMORY;
    }

private:
    LONG m_cRef;
    UINT m_cf[32];
    UINT m_cCount;
    UINT m_uPos;
};

/* ------------------------------------------------------------------------------------------------
 * CMmcDataObject
 * --------------------------------------------------------------------------------------------- */

CMmcDataObject::CMmcDataObject()
    : m_cRef(1), m_pszDisplayName(NULL), m_pExtra(NULL), m_cExtra(0)
{
    ZeroMemory(&m_Info, sizeof(m_Info));
    MmcModuleAddRef();
}

CMmcDataObject::~CMmcDataObject()
{
    HeapFree(GetProcessHeap(), 0, m_pszDisplayName);
    for (UINT i = 0; i < m_cExtra; i++)
        HeapFree(GetProcessHeap(), 0, m_pExtra[i].pData);
    HeapFree(GetProcessHeap(), 0, m_pExtra);
    MmcModuleRelease();
}

HRESULT CMmcDataObject::Create(const MMCDATAOBJECT_INFO *pInfo, CMmcDataObject **ppObject)
{
    if (!pInfo || !ppObject)
        return E_INVALIDARG;
    *ppObject = NULL;

    CMmcDataObject *p = new CMmcDataObject();
    if (!p)
        return E_OUTOFMEMORY;
    p->m_Info = *pInfo;
    p->m_Info.pszDisplayName = NULL;
    if (pInfo->pszDisplayName)
    {
        HRESULT hr = p->SetDisplayName(pInfo->pszDisplayName);
        if (FAILED(hr))
        {
            p->Release();
            return hr;
        }
    }
    *ppObject = p;
    return S_OK;
}

CMmcDataObject *CMmcDataObject::FromDataObject(IDataObject *pDataObject)
{
    if (!pDataObject || IS_SPECIAL_DATAOBJECT(pDataObject))
        return NULL;
    void *pv = NULL;
    if (FAILED(pDataObject->QueryInterface(IID_IMmcSnapinDataObjectPrivate, &pv)) || !pv)
        return NULL;
    CMmcDataObject *p = static_cast<CMmcDataObject *>(pv);
    p->Release();           /* QueryInterface added a reference; the caller holds one already */
    return p;
}

HRESULT CMmcDataObject::SetDisplayName(LPCWSTR pszName)
{
    LPWSTR pszCopy = NULL;
    if (pszName)
    {
        SIZE_T cb = (lstrlenW(pszName) + 1) * sizeof(WCHAR);
        pszCopy = (LPWSTR)HeapAlloc(GetProcessHeap(), 0, cb);
        if (!pszCopy)
            return E_OUTOFMEMORY;
        memcpy(pszCopy, pszName, cb);
    }
    HeapFree(GetProcessHeap(), 0, m_pszDisplayName);
    m_pszDisplayName = pszCopy;
    m_Info.pszDisplayName = pszCopy;
    return S_OK;
}

HRESULT CMmcDataObject::AddFormat(UINT cf, const void *pvData, ULONG cbData)
{
    if (!cf || (!pvData && cbData))
        return E_INVALIDARG;

    /* the four built-in formats cannot be replaced */
    if (cf == MmcClipFormat(CCF_NODETYPE) || cf == MmcClipFormat(CCF_SZNODETYPE) ||
        cf == MmcClipFormat(CCF_DISPLAY_NAME) || cf == MmcClipFormat(CCF_SNAPIN_CLASSID))
        return E_INVALIDARG;

    BYTE *pCopy = (BYTE *)HeapAlloc(GetProcessHeap(), 0, cbData ? cbData : 1);
    if (!pCopy)
        return E_OUTOFMEMORY;
    if (cbData)
        memcpy(pCopy, pvData, cbData);

    for (UINT i = 0; i < m_cExtra; i++)
    {
        if (m_pExtra[i].cf == cf)
        {
            HeapFree(GetProcessHeap(), 0, m_pExtra[i].pData);
            m_pExtra[i].pData = pCopy;
            m_pExtra[i].cbData = cbData;
            return S_OK;
        }
    }

    if (m_cExtra >= 16)
    {
        HeapFree(GetProcessHeap(), 0, pCopy);
        return E_OUTOFMEMORY;
    }
    EXTRAFORMAT *pNew = (EXTRAFORMAT *)(m_pExtra
        ? HeapReAlloc(GetProcessHeap(), 0, m_pExtra, (m_cExtra + 1) * sizeof(EXTRAFORMAT))
        : HeapAlloc(GetProcessHeap(), 0, sizeof(EXTRAFORMAT)));
    if (!pNew)
    {
        HeapFree(GetProcessHeap(), 0, pCopy);
        return E_OUTOFMEMORY;
    }
    m_pExtra = pNew;
    m_pExtra[m_cExtra].cf = cf;
    m_pExtra[m_cExtra].pData = pCopy;
    m_pExtra[m_cExtra].cbData = cbData;
    m_cExtra++;
    return S_OK;
}

STDMETHODIMP CMmcDataObject::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject))
    {
        *ppv = static_cast<IDataObject *>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IMmcSnapinDataObjectPrivate))
    {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CMmcDataObject::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CMmcDataObject::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0)
        delete this;
    return c;
}

/* The bytes that a format stands for. pbTemp (cbTemp bytes) holds the computed ones. */
BOOL CMmcDataObject::GetFormatBytes(UINT cf, const void **ppData, ULONG *pcb, BYTE *pbTemp, ULONG cbTemp) const
{
    if (cf == MmcClipFormat(CCF_NODETYPE))
    {
        *ppData = &m_Info.nodeType;
        *pcb = sizeof(GUID);
        return TRUE;
    }
    if (cf == MmcClipFormat(CCF_SNAPIN_CLASSID))
    {
        *ppData = &m_Info.snapinClsid;
        *pcb = sizeof(CLSID);
        return TRUE;
    }
    if (cf == MmcClipFormat(CCF_SZNODETYPE))
    {
        WCHAR sz[39];
        StringFromGUID2(m_Info.nodeType, sz, _countof(sz));
        if (cbTemp < sizeof(sz))
            return FALSE;
        memcpy(pbTemp, sz, sizeof(sz));
        *ppData = pbTemp;
        *pcb = sizeof(sz);
        return TRUE;
    }
    if (cf == MmcClipFormat(CCF_DISPLAY_NAME))
    {
        if (!m_pszDisplayName)
            return FALSE;
        *ppData = m_pszDisplayName;
        *pcb = (lstrlenW(m_pszDisplayName) + 1) * sizeof(WCHAR);
        return TRUE;
    }
    for (UINT i = 0; i < m_cExtra; i++)
    {
        if (m_pExtra[i].cf == cf)
        {
            *ppData = m_pExtra[i].pData;
            *pcb = m_pExtra[i].cbData;
            return TRUE;
        }
    }
    return FALSE;
}

UINT CMmcDataObject::Formats(UINT *pcf, UINT cMax) const
{
    UINT n = 0;
    if (n < cMax)
        pcf[n++] = MmcClipFormat(CCF_NODETYPE);
    if (n < cMax)
        pcf[n++] = MmcClipFormat(CCF_SZNODETYPE);
    if (n < cMax && m_pszDisplayName)
        pcf[n++] = MmcClipFormat(CCF_DISPLAY_NAME);
    if (n < cMax)
        pcf[n++] = MmcClipFormat(CCF_SNAPIN_CLASSID);
    for (UINT i = 0; i < m_cExtra && n < cMax; i++)
        pcf[n++] = m_pExtra[i].cf;
    return n;
}

HRESULT CMmcDataObject::CheckFormat(const FORMATETC *pfe, UINT *pcf) const
{
    if (!pfe)
        return E_INVALIDARG;
    if (pfe->dwAspect != DVASPECT_CONTENT)
        return DV_E_DVASPECT;
    if (pfe->lindex != -1)
        return DV_E_LINDEX;

    BYTE abTemp[sizeof(WCHAR) * 39];
    const void *pData;
    ULONG cb;
    if (!GetFormatBytes(pfe->cfFormat, &pData, &cb, abTemp, sizeof(abTemp)))
        return DV_E_FORMATETC;
    if (!(pfe->tymed & TYMED_HGLOBAL))
        return DV_E_TYMED;
    *pcf = pfe->cfFormat;
    return S_OK;
}

STDMETHODIMP CMmcDataObject::GetData(FORMATETC *pformatetcIn, STGMEDIUM *pmedium)
{
    UINT cf;
    if (!pmedium)
        return E_INVALIDARG;
    HRESULT hr = CheckFormat(pformatetcIn, &cf);
    if (FAILED(hr))
        return hr;

    BYTE abTemp[sizeof(WCHAR) * 39];
    const void *pData;
    ULONG cb;
    GetFormatBytes(cf, &pData, &cb, abTemp, sizeof(abTemp));

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, cb ? cb : 1);
    if (!hMem)
        return E_OUTOFMEMORY;
    void *p = GlobalLock(hMem);
    if (!p)
    {
        GlobalFree(hMem);
        return E_OUTOFMEMORY;
    }
    if (cb)
        memcpy(p, pData, cb);
    GlobalUnlock(hMem);

    pmedium->tymed = TYMED_HGLOBAL;
    pmedium->hGlobal = hMem;
    pmedium->pUnkForRelease = NULL;
    return S_OK;
}

STDMETHODIMP CMmcDataObject::GetDataHere(FORMATETC *pformatetc, STGMEDIUM *pmedium)
{
    UINT cf;
    if (!pmedium)
        return E_INVALIDARG;
    HRESULT hr = CheckFormat(pformatetc, &cf);
    if (FAILED(hr))
        return hr;
    if (pmedium->tymed != TYMED_HGLOBAL)
        return DV_E_TYMED;
    if (!pmedium->hGlobal)
        return E_INVALIDARG;

    BYTE abTemp[sizeof(WCHAR) * 39];
    const void *pData;
    ULONG cb;
    GetFormatBytes(cf, &pData, &cb, abTemp, sizeof(abTemp));

    if (GlobalSize(pmedium->hGlobal) < cb)
        return STG_E_MEDIUMFULL;

    void *p = GlobalLock(pmedium->hGlobal);
    if (!p)
        return E_OUTOFMEMORY;
    if (cb)
        memcpy(p, pData, cb);
    GlobalUnlock(pmedium->hGlobal);
    return S_OK;
}

STDMETHODIMP CMmcDataObject::QueryGetData(FORMATETC *pformatetc)
{
    UINT cf;
    return CheckFormat(pformatetc, &cf);
}

STDMETHODIMP CMmcDataObject::GetCanonicalFormatEtc(FORMATETC *pformatectIn, FORMATETC *pformatetcOut)
{
    if (pformatetcOut)
        pformatetcOut->ptd = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP CMmcDataObject::SetData(FORMATETC *, STGMEDIUM *, BOOL)
{
    return E_NOTIMPL;
}

STDMETHODIMP CMmcDataObject::EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC **ppenumFormatEtc)
{
    if (!ppenumFormatEtc)
        return E_POINTER;
    *ppenumFormatEtc = NULL;
    if (dwDirection != DATADIR_GET)
        return E_NOTIMPL;

    UINT cf[32];
    UINT n = Formats(cf, _countof(cf));
    *ppenumFormatEtc = new CMmcFormatEnum(cf, n, 0);
    return *ppenumFormatEtc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CMmcDataObject::DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

STDMETHODIMP CMmcDataObject::DUnadvise(DWORD)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

STDMETHODIMP CMmcDataObject::EnumDAdvise(IEnumSTATDATA **)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

/* ------------------------------------------------------------------------------------------------
 * Reading a format from any data object
 * --------------------------------------------------------------------------------------------- */

static HRESULT GetHere(IDataObject *pDataObject, LPCWSTR pszFormatName, void *pBuffer, SIZE_T cb)
{
    if (!pDataObject || IS_SPECIAL_DATAOBJECT(pDataObject) || !pszFormatName)
        return E_INVALIDARG;

    FORMATETC fe;
    fe.cfFormat = (CLIPFORMAT)MmcClipFormat(pszFormatName);
    fe.ptd = NULL;
    fe.dwAspect = DVASPECT_CONTENT;
    fe.lindex = -1;
    fe.tymed = TYMED_HGLOBAL;

    STGMEDIUM sm;
    ZeroMemory(&sm, sizeof(sm));
    sm.tymed = TYMED_HGLOBAL;
    sm.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, cb);
    if (!sm.hGlobal)
        return E_OUTOFMEMORY;

    HRESULT hr = pDataObject->GetDataHere(&fe, &sm);
    if (SUCCEEDED(hr))
    {
        void *p = GlobalLock(sm.hGlobal);
        if (p)
        {
            memcpy(pBuffer, p, cb);
            GlobalUnlock(sm.hGlobal);
        }
        else
        {
            hr = E_OUTOFMEMORY;
        }
    }
    GlobalFree(sm.hGlobal);
    return hr;
}

HRESULT MmcGetDataObjectGuid(IDataObject *pDataObject, LPCWSTR pszFormatName, GUID *pGuid)
{
    if (!pGuid)
        return E_INVALIDARG;
    return GetHere(pDataObject, pszFormatName, pGuid, sizeof(GUID));
}

HRESULT MmcGetDataObjectString(IDataObject *pDataObject, LPCWSTR pszFormatName, WCHAR *pszBuffer, UINT cchBuffer)
{
    if (!pszBuffer || !cchBuffer)
        return E_INVALIDARG;
    pszBuffer[0] = L'\0';
    HRESULT hr = GetHere(pDataObject, pszFormatName, pszBuffer, cchBuffer * sizeof(WCHAR));
    if (SUCCEEDED(hr))
        pszBuffer[cchBuffer - 1] = L'\0';   /* GetDataHere fills the whole block, the terminator is inside */
    return hr;
}
