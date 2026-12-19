/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The console interfaces a snap-in gets for its IComponentData
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

#define CHECK_CONNECTED() \
    do { if (m_pOwner == NULL || m_pOwner->IsShutdown()) return E_UNEXPECTED; } while (0)

CConsoleObj::CConsoleObj(CSnapinInstance *pOwner)
    : m_Ref(1)
    , m_pOwner(pOwner)
    , m_pImageList(NULL)
{
}

CConsoleObj::~CConsoleObj()
{
    if (m_pOwner)
        m_pOwner->ForgetConsole(this);

    if (m_pImageList)
    {
        m_pImageList->Disconnect();
        m_pImageList->Release();
    }
}

void
CConsoleObj::Disconnect()
{
    m_pOwner = NULL;
    if (m_pImageList)
        m_pImageList->Disconnect();
}

STDMETHODIMP
CConsoleObj::QueryInterface(REFIID riid, void **ppvObject)
{
    if (ppvObject == NULL)
        return E_POINTER;

    *ppvObject = NULL;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IConsole) || IsEqualIID(riid, IID_IConsole2))
        *ppvObject = static_cast<IConsole2 *>(this);
    else if (IsEqualIID(riid, IID_IConsoleNameSpace) || IsEqualIID(riid, IID_IConsoleNameSpace2))
        *ppvObject = static_cast<IConsoleNameSpace2 *>(this);
    else
        return E_NOINTERFACE;

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CConsoleObj::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CConsoleObj::Release()
{
    LONG Ref = InterlockedDecrement(&m_Ref);
    if (Ref == 0)
        delete this;
    return (ULONG)Ref;
}

/* IConsole */

/* The result pane belongs to the views, not to the console of the IComponentData */
STDMETHODIMP
CConsoleObj::SetHeader(LPHEADERCTRL pHeader)
{
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

STDMETHODIMP
CConsoleObj::SetToolbar(LPTOOLBAR pToolbar)
{
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

STDMETHODIMP
CConsoleObj::QueryResultView(LPUNKNOWN *pUnknown)
{
    if (pUnknown == NULL)
        return E_POINTER;
    *pUnknown = NULL;
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

STDMETHODIMP
CConsoleObj::QueryScopeImageList(LPIMAGELIST *ppImageList)
{
    if (ppImageList == NULL)
        return E_POINTER;

    *ppImageList = NULL;
    CHECK_CONNECTED();

    if (m_pImageList == NULL)
    {
        m_pImageList = new CScopeImageList(m_pOwner);
        if (m_pImageList == NULL)
            return E_OUTOFMEMORY;
    }

    m_pImageList->AddRef();
    *ppImageList = m_pImageList;
    return S_OK;
}

STDMETHODIMP
CConsoleObj::QueryResultImageList(LPIMAGELIST *ppImageList)
{
    if (ppImageList == NULL)
        return E_POINTER;
    *ppImageList = NULL;
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

STDMETHODIMP
CConsoleObj::UpdateAllViews(LPDATAOBJECT lpDataObject, LPARAM data, LONG_PTR hint)
{
    CHECK_CONNECTED();

    IScopeHost *pHost = m_pOwner->Host();
    return pHost ? pHost->UpdateAllViews(lpDataObject, data, hint) : S_OK;
}

STDMETHODIMP
CConsoleObj::MessageBox(LPCWSTR lpszText, LPCWSTR lpszTitle, UINT fuStyle, int *piRetval)
{
    if (piRetval == NULL)
        return E_POINTER;

    *piRetval = 0;

    if (lpszText == NULL || lpszTitle == NULL)
        return E_POINTER;

    CHECK_CONNECTED();

    IScopeHost *pHost = m_pOwner->Host();
    if (pHost == NULL)
        return E_FAIL;

    *piRetval = pHost->ShowMessage(lpszText, lpszTitle, fuStyle);
    return S_OK;
}

STDMETHODIMP
CConsoleObj::QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb)
{
    if (ppConsoleVerb == NULL)
        return E_POINTER;
    *ppConsoleVerb = NULL;
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

STDMETHODIMP
CConsoleObj::SelectScopeItem(HSCOPEITEM hScopeItem)
{
    CHECK_CONNECTED();

    CScopeNode *pNode = m_pOwner->Tree()->Find((LONG_PTR)hScopeItem);
    if (pNode == NULL || pNode->Owner != m_pOwner)
        return E_INVALIDARG;

    IScopeHost *pHost = m_pOwner->Host();
    if (pHost)
        pHost->NodeSelectRequest(pNode);
    return S_OK;
}

STDMETHODIMP
CConsoleObj::GetMainWindow(HWND *phwnd)
{
    if (phwnd == NULL)
        return E_POINTER;

    *phwnd = NULL;
    CHECK_CONNECTED();

    IScopeHost *pHost = m_pOwner->Host();
    *phwnd = pHost ? pHost->GetMainWindow() : NULL;
    return S_OK;
}

STDMETHODIMP
CConsoleObj::NewWindow(HSCOPEITEM hScopeItem, ULONG lOptions)
{
    CHECK_CONNECTED();

    CScopeNode *pNode = m_pOwner->Tree()->Find((LONG_PTR)hScopeItem);
    if (pNode == NULL || pNode->Owner != m_pOwner)
        return E_INVALIDARG;

    IScopeHost *pHost = m_pOwner->Host();
    return pHost ? pHost->NewWindow(pNode, lOptions) : E_NOTIMPL;
}

/* IConsole2 */

STDMETHODIMP
CConsoleObj::Expand(HSCOPEITEM hItem, BOOL bExpand)
{
    CHECK_CONNECTED();

    CScopeNode *pNode = m_pOwner->Tree()->Find((LONG_PTR)hItem);
    if (pNode == NULL || pNode->Owner != m_pOwner)
        return E_INVALIDARG;

    IScopeHost *pHost = m_pOwner->Host();
    if (pHost)
        pHost->NodeExpandRequest(pNode, bExpand);
    return S_OK;
}

STDMETHODIMP
CConsoleObj::IsTaskpadViewPreferred()
{
    CHECK_CONNECTED();
    return S_FALSE;
}

STDMETHODIMP
CConsoleObj::SetStatusText(LPOLESTR pszStatusText)
{
    if (pszStatusText == NULL)
        return E_POINTER;

    CHECK_CONNECTED();

    IScopeHost *pHost = m_pOwner->Host();
    if (pHost)
        pHost->SetStatusText(pszStatusText);
    return S_OK;
}

/* IConsoleNameSpace */

STDMETHODIMP
CConsoleObj::InsertItem(LPSCOPEDATAITEM item)
{
    CHECK_CONNECTED();
    return m_pOwner->Tree()->InsertItem(m_pOwner, item);
}

STDMETHODIMP
CConsoleObj::DeleteItem(HSCOPEITEM hItem, LONG fDeleteThis)
{
    CHECK_CONNECTED();
    return m_pOwner->Tree()->DeleteItem(m_pOwner, (LONG_PTR)hItem, fDeleteThis != 0);
}

STDMETHODIMP
CConsoleObj::SetItem(LPSCOPEDATAITEM item)
{
    CHECK_CONNECTED();
    return m_pOwner->Tree()->SetItem(m_pOwner, item);
}

STDMETHODIMP
CConsoleObj::GetItem(LPSCOPEDATAITEM item)
{
    CHECK_CONNECTED();
    return m_pOwner->Tree()->GetItem(m_pOwner, item);
}

STDMETHODIMP
CConsoleObj::GetChildItem(HSCOPEITEM item, HSCOPEITEM *pItemChild, MMC_COOKIE *plCookie)
{
    if (pItemChild == NULL || plCookie == NULL)
        return E_POINTER;
    CHECK_CONNECTED();
    return m_pOwner->Tree()->GetChildItem(m_pOwner, (LONG_PTR)item, pItemChild, plCookie);
}

STDMETHODIMP
CConsoleObj::GetNextItem(HSCOPEITEM item, HSCOPEITEM *pItemNext, MMC_COOKIE *plCookie)
{
    if (pItemNext == NULL || plCookie == NULL)
        return E_POINTER;
    CHECK_CONNECTED();
    return m_pOwner->Tree()->GetNextItem(m_pOwner, (LONG_PTR)item, pItemNext, plCookie);
}

STDMETHODIMP
CConsoleObj::GetParentItem(HSCOPEITEM item, HSCOPEITEM *pItemParent, MMC_COOKIE *plCookie)
{
    if (pItemParent == NULL || plCookie == NULL)
        return E_POINTER;
    CHECK_CONNECTED();
    return m_pOwner->Tree()->GetParentItem(m_pOwner, (LONG_PTR)item, pItemParent, plCookie);
}

/* IConsoleNameSpace2 */

STDMETHODIMP
CConsoleObj::Expand(HSCOPEITEM hItem)
{
    CHECK_CONNECTED();

    CScopeNode *pNode = m_pOwner->Tree()->Find((LONG_PTR)hItem);
    if (pNode == NULL || pNode->Owner != m_pOwner)
        return E_INVALIDARG;

    return m_pOwner->Expand((LONG_PTR)hItem);
}

/* Extension snap-ins are not supported yet */
STDMETHODIMP
CConsoleObj::AddExtension(HSCOPEITEM hItem, LPCLSID lpClsid)
{
    if (lpClsid == NULL)
        return E_POINTER;
    CHECK_CONNECTED();
    return E_NOTIMPL;
}

/* The scope image list */

CScopeImageList::CScopeImageList(CSnapinInstance *pOwner)
    : m_Ref(1)
    , m_pOwner(pOwner)
{
}

CScopeImageList::~CScopeImageList()
{
}

void
CScopeImageList::Disconnect()
{
    m_pOwner = NULL;
}

STDMETHODIMP
CScopeImageList::QueryInterface(REFIID riid, void **ppvObject)
{
    if (ppvObject == NULL)
        return E_POINTER;

    *ppvObject = NULL;

    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IImageList))
        return E_NOINTERFACE;

    *ppvObject = static_cast<IImageList *>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CScopeImageList::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CScopeImageList::Release()
{
    LONG Ref = InterlockedDecrement(&m_Ref);
    if (Ref == 0)
        delete this;
    return (ULONG)Ref;
}

STDMETHODIMP
CScopeImageList::ImageListSetIcon(LONG_PTR *Icon, LONG nLoc)
{
    if (Icon == NULL)
        return E_POINTER;

    if (m_pOwner == NULL || m_pOwner->IsShutdown())
        return E_UNEXPECTED;

    return m_pOwner->SetImage(nLoc, (HICON)Icon);
}

STDMETHODIMP
CScopeImageList::ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, LONG nStartLoc, COLORREF cMask)
{
    if (BMapSm == NULL)
        return E_POINTER;

    if (m_pOwner == NULL || m_pOwner->IsShutdown())
        return E_UNEXPECTED;

    /* The scope pane uses the small images; the large bitmap is not needed */
    return m_pOwner->SetImageStrip((HBITMAP)BMapSm, nStartLoc, cMask);
}
