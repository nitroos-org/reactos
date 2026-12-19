/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ISnapinAbout implementation driven by a table
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "mmcsnapin.h"

static LPWSTR CoCopyString(LPCWSTR psz)
{
    if (!psz)
        return NULL;
    SIZE_T cb = (lstrlenW(psz) + 1) * sizeof(WCHAR);
    LPWSTR pCopy = (LPWSTR)CoTaskMemAlloc(cb);
    if (pCopy)
        memcpy(pCopy, psz, cb);
    return pCopy;
}

CMmcSnapinAbout::CMmcSnapinAbout()
    : m_cRef(1), m_pszStrings(NULL), m_pszDescription(NULL), m_pszProvider(NULL), m_pszVersion(NULL)
{
    ZeroMemory(&m_Info, sizeof(m_Info));
    MmcModuleAddRef();
}

CMmcSnapinAbout::~CMmcSnapinAbout()
{
    HeapFree(GetProcessHeap(), 0, m_pszStrings);
    MmcModuleRelease();
}

HRESULT CMmcSnapinAbout::Create(const MMCABOUT_INFO *pInfo, REFIID riid, void **ppv)
{
    if (!pInfo || !ppv)
        return E_INVALIDARG;
    *ppv = NULL;

    CMmcSnapinAbout *p = new CMmcSnapinAbout();
    if (!p)
        return E_OUTOFMEMORY;

    /* one block for the three strings */
    LPCWSTR pszIn[3] = { pInfo->pszDescription, pInfo->pszProvider, pInfo->pszVersion };
    SIZE_T cch = 0;
    for (int i = 0; i < 3; i++)
        cch += pszIn[i] ? lstrlenW(pszIn[i]) + 1 : 0;
    p->m_pszStrings = (LPWSTR)HeapAlloc(GetProcessHeap(), 0, (cch + 1) * sizeof(WCHAR));
    if (!p->m_pszStrings)
    {
        p->Release();
        return E_OUTOFMEMORY;
    }

    LPWSTR pDst = p->m_pszStrings;
    LPCWSTR *ppOut[3] = { &p->m_pszDescription, &p->m_pszProvider, &p->m_pszVersion };
    for (int i = 0; i < 3; i++)
    {
        if (!pszIn[i])
            continue;
        SIZE_T len = lstrlenW(pszIn[i]) + 1;
        memcpy(pDst, pszIn[i], len * sizeof(WCHAR));
        *ppOut[i] = pDst;
        pDst += len;
    }

    p->m_Info = *pInfo;
    p->m_Info.pszDescription = p->m_pszDescription;
    p->m_Info.pszProvider = p->m_pszProvider;
    p->m_Info.pszVersion = p->m_pszVersion;

    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}

STDMETHODIMP CMmcSnapinAbout::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ISnapinAbout))
    {
        *ppv = static_cast<ISnapinAbout *>(this);
        AddRef();
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CMmcSnapinAbout::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CMmcSnapinAbout::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0)
        delete this;
    return c;
}

STDMETHODIMP CMmcSnapinAbout::GetSnapinDescription(LPOLESTR *lpDescription)
{
    if (!lpDescription)
        return E_POINTER;
    *lpDescription = CoCopyString(m_pszDescription);
    return *lpDescription ? S_OK : (m_pszDescription ? E_OUTOFMEMORY : E_NOTIMPL);
}

STDMETHODIMP CMmcSnapinAbout::GetProvider(LPOLESTR *lpName)
{
    if (!lpName)
        return E_POINTER;
    *lpName = CoCopyString(m_pszProvider);
    return *lpName ? S_OK : (m_pszProvider ? E_OUTOFMEMORY : E_NOTIMPL);
}

STDMETHODIMP CMmcSnapinAbout::GetSnapinVersion(LPOLESTR *lpVersion)
{
    if (!lpVersion)
        return E_POINTER;
    *lpVersion = CoCopyString(m_pszVersion);
    return *lpVersion ? S_OK : (m_pszVersion ? E_OUTOFMEMORY : E_NOTIMPL);
}

STDMETHODIMP CMmcSnapinAbout::GetSnapinImage(HICON *hAppIcon)
{
    if (!hAppIcon)
        return E_POINTER;
    *hAppIcon = NULL;
    if (!m_Info.hInstance || !m_Info.idIcon)
        return E_NOTIMPL;
    *hAppIcon = (HICON)LoadImageW(m_Info.hInstance, MAKEINTRESOURCEW(m_Info.idIcon), IMAGE_ICON, 0, 0,
                                  LR_DEFAULTCOLOR | LR_DEFAULTSIZE);
    return *hAppIcon ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

STDMETHODIMP CMmcSnapinAbout::GetStaticFolderImage(HBITMAP *hSmallImage, HBITMAP *hSmallImageOpen,
                                                   HBITMAP *hLargeImage, COLORREF *cMask)
{
    if (!hSmallImage || !hSmallImageOpen || !hLargeImage || !cMask)
        return E_POINTER;
    *hSmallImage = *hSmallImageOpen = *hLargeImage = NULL;
    *cMask = m_Info.crMask;

    if (!m_Info.hInstance || !m_Info.idFolderSmall || !m_Info.idFolderSmallOpen || !m_Info.idFolderLarge)
        return E_NOTIMPL;

    *hSmallImage = (HBITMAP)LoadImageW(m_Info.hInstance, MAKEINTRESOURCEW(m_Info.idFolderSmall), IMAGE_BITMAP, 0, 0, 0);
    *hSmallImageOpen = (HBITMAP)LoadImageW(m_Info.hInstance, MAKEINTRESOURCEW(m_Info.idFolderSmallOpen), IMAGE_BITMAP, 0, 0, 0);
    *hLargeImage = (HBITMAP)LoadImageW(m_Info.hInstance, MAKEINTRESOURCEW(m_Info.idFolderLarge), IMAGE_BITMAP, 0, 0, 0);
    if (!*hSmallImage || !*hSmallImageOpen || !*hLargeImage)
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        if (*hSmallImage)
            DeleteObject(*hSmallImage);
        if (*hSmallImageOpen)
            DeleteObject(*hSmallImageOpen);
        if (*hLargeImage)
            DeleteObject(*hLargeImage);
        *hSmallImage = *hSmallImageOpen = *hLargeImage = NULL;
        return FAILED(hr) ? hr : E_FAIL;
    }
    return S_OK;
}
