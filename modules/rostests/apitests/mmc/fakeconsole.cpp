/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A strict in-process MMC host ("mini-host") for testing snap-ins without mmc.exe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "fakeconsole.h"
#include <commctrl.h>
#include <stdio.h>
#include <stdarg.h>

/* ------------------------------------------------------------------------------------------------
 * helpers
 * --------------------------------------------------------------------------------------------- */

static CAtlStringA Fmt(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    return CAtlStringA(buf);
}

static CAtlStringA Narrow(LPCWSTR psz)
{
    if (!psz)
        return CAtlStringA("(null)");
    if (psz == (LPCWSTR)-1)
        return CAtlStringA("MMC_CALLBACK");
    char buf[512];
    int n = WideCharToMultiByte(CP_ACP, 0, psz, -1, buf, sizeof(buf) - 1, NULL, NULL);
    if (n <= 0)
        buf[0] = '\0';
    else
        buf[sizeof(buf) - 1] = '\0';
    return Fmt("'%s'", buf);
}

/* One call record: opened on entry (so nested calls follow it), closed with the result. */
class CCallScope
{
public:
    CCallScope(CFakeHost *pHost, BOOL toHost, const char *iface, const char *method, const CAtlStringA &args);
    HRESULT Done(HRESULT hr);
    ~CCallScope();
private:
    CFakeHost *m_pHost;
    size_t     m_idx;
    BOOL       m_bDone;
};

/* ------------------------------------------------------------------------------------------------
 * The consoles handed to the snap-in
 * --------------------------------------------------------------------------------------------- */

/* IImageList of the scope pane (one per host) and of the result pane (one per view) */
class CFakeImageList : public IImageList
{
public:
    CFakeImageList(CFakeHost *pHost, const char *which) : m_cRef(1), m_pHost(pHost), m_which(which), m_cIcons(0), m_cStrips(0) { }
    virtual ~CFakeImageList() { }
    void Detach() { m_pHost = NULL; }
    int IconCount() const { return m_cIcons; }
    int StripCount() const { return m_cStrips; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }
    STDMETHODIMP ImageListSetIcon(LONG_PTR *Icon, long nLoc);
    STDMETHODIMP ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, long nStartLoc, COLORREF cMask);

private:
    LONG       m_cRef;
    CFakeHost *m_pHost;
    const char *m_which;
    int        m_cIcons;
    int        m_cStrips;
};

class CFakeVerb : public IConsoleVerb
{
public:
    explicit CFakeVerb(CFakeView *pView) : m_cRef(1), m_pView(pView) { }
    virtual ~CFakeVerb() { }
    void Detach() { m_pView = NULL; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }
    STDMETHODIMP GetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL *pState);
    STDMETHODIMP SetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL bState);
    STDMETHODIMP SetDefaultVerb(MMC_CONSOLE_VERB eCmdID);
    STDMETHODIMP GetDefaultVerb(MMC_CONSOLE_VERB *peCmdID);

private:
    LONG       m_cRef;
    CFakeView *m_pView;
};

#define RESULT_SIZE 0
enum CONSOLE_KIND { ConsoleScope, ConsoleView };

/* The console object. The scope kind answers IConsole2 and IConsoleNameSpace2; the view kind answers
 * IConsole2, IHeaderCtrl2 and IResultData2. */
class CFakeConsole : public IConsole2, public IConsoleNameSpace2, public IHeaderCtrl2, public IResultData2
{
public:
    CFakeConsole(CFakeHost *pHost, CFakeView *pView, CONSOLE_KIND kind)
        : m_cRef(1), m_pHost(pHost), m_pView(pView), m_kind(kind), m_bConnected(TRUE) { }
    virtual ~CFakeConsole() { }

    void Disconnect() { m_bConnected = FALSE; }
    void DetachHost() { m_pHost = NULL; m_pView = NULL; }
    void DetachView() { m_pView = NULL; }
    CFakeView *View() const { return m_pView; }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    /* IConsole */
    STDMETHODIMP SetHeader(LPHEADERCTRL pHeader);
    STDMETHODIMP SetToolbar(LPTOOLBAR pToolbar);
    STDMETHODIMP QueryResultView(LPUNKNOWN *pUnknown);
    STDMETHODIMP QueryScopeImageList(LPIMAGELIST *ppImageList);
    STDMETHODIMP QueryResultImageList(LPIMAGELIST *ppImageList);
    STDMETHODIMP UpdateAllViews(LPDATAOBJECT lpDataObject, LPARAM data, LONG_PTR hint);
    STDMETHODIMP MessageBox(LPCWSTR lpszText, LPCWSTR lpszTitle, UINT fuStyle, int *piRetval);
    STDMETHODIMP QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb);
    STDMETHODIMP SelectScopeItem(HSCOPEITEM hScopeItem);
    STDMETHODIMP GetMainWindow(HWND *phwnd);
    STDMETHODIMP NewWindow(HSCOPEITEM hScopeItem, ULONG lOptions);
    /* IConsole2 */
    STDMETHODIMP Expand(HSCOPEITEM hItem, BOOL bExpand);
    STDMETHODIMP IsTaskpadViewPreferred();
    STDMETHODIMP SetStatusText(LPOLESTR pszStatusText);

    /* IConsoleNameSpace */
    STDMETHODIMP InsertItem(LPSCOPEDATAITEM item);
    STDMETHODIMP DeleteItem(HSCOPEITEM hItem, long fDeleteThis);
    STDMETHODIMP SetItem(LPSCOPEDATAITEM item);
    STDMETHODIMP GetItem(LPSCOPEDATAITEM item);
    STDMETHODIMP GetChildItem(HSCOPEITEM item, HSCOPEITEM *pItemChild, MMC_COOKIE *plCookie);
    STDMETHODIMP GetNextItem(HSCOPEITEM item, HSCOPEITEM *pItemNext, MMC_COOKIE *plCookie);
    STDMETHODIMP GetParentItem(HSCOPEITEM item, HSCOPEITEM *pItemParent, MMC_COOKIE *plCookie);
    /* IConsoleNameSpace2 */
    STDMETHODIMP Expand(HSCOPEITEM hItem);
    STDMETHODIMP AddExtension(HSCOPEITEM hItem, LPCLSID lpClsid);

    /* IHeaderCtrl */
    STDMETHODIMP InsertColumn(int nCol, LPCWSTR title, int nFormat, int nWidth);
    STDMETHODIMP DeleteColumn(int nCol);
    STDMETHODIMP SetColumnText(int nCol, LPCWSTR title);
    STDMETHODIMP GetColumnText(int nCol, LPOLESTR *pText);
    STDMETHODIMP SetColumnWidth(int nCol, int nWidth);
    STDMETHODIMP GetColumnWidth(int nCol, int *pWidth);
    /* IHeaderCtrl2 */
    STDMETHODIMP SetChangeTimeOut(ULONG uTimeout);
    STDMETHODIMP SetColumnFilter(UINT nColumn, DWORD dwType, MMC_FILTERDATA *pFilterData);
    STDMETHODIMP GetColumnFilter(UINT nColumn, DWORD *pdwType, MMC_FILTERDATA *pFilterData);

    /* IResultData */
    STDMETHODIMP InsertItem(RESULTDATAITEM *item);
    STDMETHODIMP DeleteItem(HRESULTITEM itemID, int nCol);
    STDMETHODIMP FindItemByLParam(LPARAM lParam, HRESULTITEM *pItemID);
    STDMETHODIMP DeleteAllRsltItems();
    STDMETHODIMP SetItem(RESULTDATAITEM *item);
    STDMETHODIMP GetItem(RESULTDATAITEM *item);
    STDMETHODIMP GetNextItem(RESULTDATAITEM *item);
    STDMETHODIMP ModifyItemState(int nIndex, HRESULTITEM itemID, UINT uAdd, UINT uRemove);
    STDMETHODIMP ModifyViewStyle(MMC_RESULT_VIEW_STYLE add, MMC_RESULT_VIEW_STYLE remove);
    STDMETHODIMP SetViewMode(long lViewMode);
    STDMETHODIMP GetViewMode(long *lViewMode);
    STDMETHODIMP UpdateItem(HRESULTITEM itemID);
    STDMETHODIMP Sort(int nColumn, DWORD dwSortOptions, LPARAM lUserParam);
    STDMETHODIMP SetDescBarText(LPOLESTR DescText);
    STDMETHODIMP SetItemCount(int nItemCount, DWORD dwOptions);
    /* IResultData2 */
    STDMETHODIMP RenameResultItem(HRESULTITEM itemID);

private:
    /* common entry checks: thread, connection. Returns S_OK or the failure to return. */
    HRESULT Enter(const char *what);
    BOOL IsView() const { return m_kind == ConsoleView; }
    HRESULT ViewOnly(const char *what);
    HRESULT ScopeOnly(const char *what);
    BOOL ItemSlot(HRESULTITEM id, UINT *pSlot);

    LONG          m_cRef;
    CFakeHost    *m_pHost;
    CFakeView    *m_pView;
    CONSOLE_KIND  m_kind;
    BOOL          m_bConnected;
};

/* IContextMenuCallback(2) for one AddMenuItems call */
class CFakeMenuCallback : public IContextMenuCallback2, public IContextMenuCallback
{
public:
    CFakeMenuCallback(CFakeHost *pHost, long allowed, TVec<FAKEMENUITEM> *pItems, BOOL bOffer2)
        : m_cRef(1), m_pHost(pHost), m_allowed(allowed), m_pItems(pItems), m_bOffer2(bOffer2), m_bActive(TRUE) { }
    virtual ~CFakeMenuCallback() { }
    void Deactivate() { m_bActive = FALSE; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }
    STDMETHODIMP AddItem(CONTEXTMENUITEM2 *pItem);
    STDMETHODIMP AddItem(CONTEXTMENUITEM *pItem);

private:
    HRESULT Add(LPCWSTR name, LPCWSTR status, LPCWSTR lang, LONG cmd, LONG ip, LONG flags, LONG special, BOOL v2);

    LONG                 m_cRef;
    CFakeHost           *m_pHost;
    long                 m_allowed;
    TVec<FAKEMENUITEM>  *m_pItems;
    BOOL                 m_bOffer2;
    BOOL                 m_bActive;
};

/* ------------------------------------------------------------------------------------------------
 * recording
 * --------------------------------------------------------------------------------------------- */

CCallScope::CCallScope(CFakeHost *pHost, BOOL toHost, const char *iface, const char *method, const CAtlStringA &args)
    : m_pHost(pHost), m_idx((size_t)-1), m_bDone(FALSE)
{
    if (pHost)
    {
        pHost->Record(toHost, iface, method, args, NULL);
        m_idx = pHost->m_Calls.GetCount() - 1;
    }
}

HRESULT CCallScope::Done(HRESULT hr)
{
    if (m_pHost && !m_bDone && m_idx != (size_t)-1)
    {
        m_pHost->m_Calls[m_idx].hr = hr;
        m_pHost->m_Calls[m_idx].hasHr = TRUE;
    }
    m_bDone = TRUE;
    return hr;
}

CCallScope::~CCallScope()
{
}

void CFakeHost::Record(BOOL toHost, const char *iface, const char *method, const CAtlStringA &args, const HRESULT *phr)
{
    size_t i = m_Calls.AddEmpty();
    if (i == (size_t)-1)
        return;
    FAKECALL &c = m_Calls[i];
    c.seq = m_Seq++;
    c.toHost = toHost;
    c.iface = iface;
    c.method = method;
    c.args = args;
    c.hr = phr ? *phr : S_OK;
    c.hasHr = phr != NULL;
}

void CFakeHost::Violate(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    m_Violations.Add(CAtlStringA(buf));
    Record(TRUE, "violation", "rule", CAtlStringA(buf), NULL);
}

BOOL CFakeHost::CheckThread(const char *what)
{
    if (GetCurrentThreadId() == m_dwThread)
        return TRUE;
    Violate("%s called from thread %lu, the host lives on thread %lu (no marshalling)", what,
            GetCurrentThreadId(), m_dwThread);
    return FALSE;
}

UINT CFakeHost::CountCalls(const char *pszIfaceMethod, int toHost) const
{
    UINT n = 0;
    for (size_t i = 0; i < m_Calls.GetCount(); i++)
    {
        const FAKECALL &c = m_Calls[i];
        if (toHost >= 0 && (int)c.toHost != toHost)
            continue;
        CAtlStringA name(c.iface);
        name += "::";
        name += c.method;
        if (name == pszIfaceMethod)
            n++;
    }
    return n;
}

int CFakeHost::FindCall(const char *pszIfaceMethod, UINT nth, int toHost) const
{
    for (size_t i = 0; i < m_Calls.GetCount(); i++)
    {
        const FAKECALL &c = m_Calls[i];
        if (toHost >= 0 && (int)c.toHost != toHost)
            continue;
        CAtlStringA name(c.iface);
        name += "::";
        name += c.method;
        if (name == pszIfaceMethod && nth-- == 0)
            return (int)i;
    }
    return -1;
}

CAtlStringA CFakeHost::ViolationText() const
{
    CAtlStringA all;
    for (size_t i = 0; i < m_Violations.GetCount(); i++)
    {
        all += m_Violations[i];
        all += "; ";
    }
    return all;
}

BOOL CFakeHost::WriteLog(LPCWSTR pszPath) const
{
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    for (size_t i = 0; i < m_Calls.GetCount(); i++)
    {
        const FAKECALL &c = m_Calls[i];
        char hr[24];
        if (c.hasHr)
            sprintf(hr, "0x%08lX", (unsigned long)c.hr);
        else
            strcpy(hr, "-");
        CAtlStringA line = Fmt("%u\t%s\t%s::%s\t%s\t%s\r\n", c.seq, c.toHost ? "S>H" : "H>S",
                               (const char *)c.iface, (const char *)c.method, (const char *)c.args, hr);
        DWORD cb;
        WriteFile(h, (const char *)line, line.GetLength(), &cb, NULL);
    }
    CloseHandle(h);
    return TRUE;
}

/* ------------------------------------------------------------------------------------------------
 * CFakeHost: construction, handle table
 * --------------------------------------------------------------------------------------------- */

CFakeHost::CFakeHost()
    : m_hModule(NULL), m_pConsole(NULL), m_hRoot(0), m_dwThread(GetCurrentThreadId()), m_bOpen(FALSE),
      m_bInitialized(FALSE), m_bClosing(FALSE), m_bCloseRequested(FALSE), m_hwndMain(NULL),
      m_MessageBoxResult(IDOK), m_UpdateCount(0), m_Seq(1), m_bOfferCallback2(TRUE), m_MbCount(0),
      m_MbStyle(0), m_bClsidKnown(FALSE)
{
    ZeroMemory(&m_SnapinClsid, sizeof(m_SnapinClsid));

    /* the static node: always slot 0; its name is the snap-in's to give (GetDisplayInfo) */
    size_t i = m_Nodes.AddEmpty();
    SCOPENODE &n = m_Nodes[i];
    n.inUse = TRUE;
    n.gen = 1;
    n.parent = n.firstChild = n.lastChild = n.next = n.prev = -1;
    n.nameCallback = TRUE;
    n.image = n.openImage = -1;
    n.state = 0;
    n.cChildren = 1;
    n.cookie = 0;
    n.expandedOnce = FALSE;
    m_hRoot = MakeHandle(0);
}

CFakeHost::~CFakeHost()
{
    if (m_bOpen)
        Close();
    if (m_pConsole)
    {
        m_pConsole->DetachHost();
        m_pConsole->Release();
        m_pConsole = NULL;
    }
    for (size_t i = 0; i < m_Views.GetCount(); i++)
        delete m_Views[i];
    m_Views.RemoveAll();
    for (size_t i = 0; i < m_Pending.GetCount(); i++)
    {
        if (m_Pending[i].pDataObject)
            m_Pending[i].pDataObject->Release();
    }
    m_Pending.RemoveAll();
    m_pComponentData.Release();
    if (m_hwndMain)
        DestroyWindow(m_hwndMain);
    if (m_hModule)
        FreeLibrary(m_hModule);
}

HSCOPEITEM CFakeHost::MakeHandle(UINT slot) const
{
    return (HSCOPEITEM)(((ULONG_PTR)(m_Nodes[slot].gen & 0xFFFF) << 16) | (slot + 1));
}

BOOL CFakeHost::SlotOf(HSCOPEITEM h, UINT *pSlot) const
{
    ULONG_PTR v = (ULONG_PTR)h;
    if (!v || ((v >> 16) >> 16))
        return FALSE;
    UINT slot = (UINT)(v & 0xFFFF);
    UINT gen = (UINT)(v >> 16) & 0xFFFF;
    if (!slot || slot > m_Nodes.GetCount())
        return FALSE;
    slot--;
    if (!m_Nodes[slot].inUse || (m_Nodes[slot].gen & 0xFFFF) != gen)
        return FALSE;
    *pSlot = slot;
    return TRUE;
}

BOOL CFakeHost::IsValidScopeItem(HSCOPEITEM h) const
{
    UINT slot;
    return SlotOf(h, &slot);
}

UINT CFakeHost::NewNode()
{
    for (size_t i = 1; i < m_Nodes.GetCount(); i++)
    {
        if (!m_Nodes[i].inUse)
        {
            UINT gen = m_Nodes[i].gen + 1;
            if (!(gen & 0xFFFF))
                gen++;
            m_Nodes[i].gen = gen;
            m_Nodes[i].inUse = TRUE;
            return (UINT)i;
        }
    }
    size_t i = m_Nodes.AddEmpty();
    m_Nodes[i].gen = 1;
    m_Nodes[i].inUse = TRUE;
    return (UINT)i;
}

void CFakeHost::Unlink(UINT slot)
{
    SCOPENODE &n = m_Nodes[slot];
    if (n.parent < 0)
        return;
    SCOPENODE &p = m_Nodes[n.parent];
    if (n.prev >= 0)
        m_Nodes[n.prev].next = n.next;
    else
        p.firstChild = n.next;
    if (n.next >= 0)
        m_Nodes[n.next].prev = n.prev;
    else
        p.lastChild = n.prev;
    n.parent = n.next = n.prev = -1;
}

void CFakeHost::FreeSubtree(UINT slot, BOOL bFreeSelf)
{
    int c = m_Nodes[slot].firstChild;
    while (c >= 0)
    {
        int next = m_Nodes[c].next;
        FreeSubtree((UINT)c, TRUE);
        c = next;
    }
    m_Nodes[slot].firstChild = m_Nodes[slot].lastChild = -1;
    if (bFreeSelf)
    {
        Unlink(slot);
        m_Nodes[slot].inUse = FALSE;
        m_Nodes[slot].name.Empty();
    }
}

int CFakeHost::FindNodeByCookie(MMC_COOKIE cookie) const
{
    for (size_t i = 0; i < m_Nodes.GetCount(); i++)
    {
        if (m_Nodes[i].inUse && m_Nodes[i].cookie == cookie)
            return (int)i;
    }
    return -1;
}

UINT CFakeHost::ScopeChildCount(HSCOPEITEM h) const
{
    UINT slot, n = 0;
    if (!SlotOf(h, &slot))
        return 0;
    for (int c = m_Nodes[slot].firstChild; c >= 0; c = m_Nodes[c].next)
        n++;
    return n;
}

HSCOPEITEM CFakeHost::ScopeChild(HSCOPEITEM h, UINT index) const
{
    UINT slot;
    if (!SlotOf(h, &slot))
        return 0;
    int c = m_Nodes[slot].firstChild;
    while (c >= 0 && index--)
        c = m_Nodes[c].next;
    return c >= 0 ? MakeHandle((UINT)c) : 0;
}

HSCOPEITEM CFakeHost::ScopeParent(HSCOPEITEM h) const
{
    UINT slot;
    if (!SlotOf(h, &slot) || m_Nodes[slot].parent < 0)
        return 0;
    return MakeHandle((UINT)m_Nodes[slot].parent);
}

MMC_COOKIE CFakeHost::ScopeCookie(HSCOPEITEM h) const
{
    UINT slot;
    return SlotOf(h, &slot) ? m_Nodes[slot].cookie : 0;
}

int CFakeHost::ScopeChildrenHint(HSCOPEITEM h) const
{
    UINT slot;
    return SlotOf(h, &slot) ? m_Nodes[slot].cChildren : -1;
}

BOOL CFakeHost::WasExpanded(HSCOPEITEM h) const
{
    UINT slot;
    return SlotOf(h, &slot) && m_Nodes[slot].expandedOnce;
}

HRESULT CFakeHost::ScopeName(HSCOPEITEM h, CAtlStringW &name)
{
    UINT slot;
    if (!SlotOf(h, &slot))
        return E_INVALIDARG;
    if (!m_Nodes[slot].nameCallback)
    {
        name = m_Nodes[slot].name;
        return S_OK;
    }
    if (!m_pComponentData)
        return E_UNEXPECTED;

    SCOPEDATAITEM sdi;
    ZeroMemory(&sdi, sizeof(sdi));
    sdi.mask = SDI_STR;
    sdi.ID = h;
    sdi.lParam = m_Nodes[slot].cookie;
    CCallScope cs(this, FALSE, "IComponentData", "GetDisplayInfo", Fmt("id=0x%lX cookie=%ld mask=SDI_STR", (long)h, (long)sdi.lParam));
    HRESULT hr = m_pComponentData->GetDisplayInfo(&sdi);
    cs.Done(hr);
    if (SUCCEEDED(hr) && (sdi.mask & SDI_STR) && sdi.displayname && sdi.displayname != (LPOLESTR)-1)
    {
        name = sdi.displayname;
        return S_OK;
    }
    name.Empty();
    return FAILED(hr) ? hr : E_FAIL;
}

/* ------------------------------------------------------------------------------------------------
 * CFakeHost: the snap-in and its lifecycle
 * --------------------------------------------------------------------------------------------- */

HRESULT CFakeHost::AttachSnapin(IComponentData *pComponentData)
{
    if (!pComponentData || m_pComponentData)
        return E_INVALIDARG;
    m_pComponentData = pComponentData;
    return S_OK;
}

HRESULT CFakeHost::CreateSnapin(REFCLSID clsid)
{
    if (m_pComponentData)
        return E_UNEXPECTED;
    CComPtr<IComponentData> p;
    HRESULT hr = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, IID_IComponentData, (void **)&p);
    if (FAILED(hr))
        return hr;
    m_pComponentData = p;
    m_SnapinClsid = clsid;
    m_bClsidKnown = TRUE;
    return S_OK;
}

HRESULT CFakeHost::CreateSnapinFromModule(LPCWSTR pszDll, REFCLSID clsid)
{
    typedef HRESULT (WINAPI *PFN_GETCLASSOBJECT)(REFCLSID, REFIID, void **);

    if (m_pComponentData)
        return E_UNEXPECTED;
    HMODULE hMod = LoadLibraryW(pszDll);
    if (!hMod)
        return HRESULT_FROM_WIN32(GetLastError());
    PFN_GETCLASSOBJECT pfn = (PFN_GETCLASSOBJECT)GetProcAddress(hMod, "DllGetClassObject");
    if (!pfn)
    {
        FreeLibrary(hMod);
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    CComPtr<IClassFactory> pFactory;
    HRESULT hr = pfn(clsid, IID_IClassFactory, (void **)&pFactory);
    if (SUCCEEDED(hr))
        hr = pFactory->CreateInstance(NULL, IID_IComponentData, (void **)&m_pComponentData);
    if (FAILED(hr))
    {
        pFactory.Release();
        FreeLibrary(hMod);
        return hr;
    }
    m_hModule = hMod;
    m_SnapinClsid = clsid;
    m_bClsidKnown = TRUE;
    return S_OK;
}

HRESULT CFakeHost::Open(const BYTE *pbSaved, ULONG cbSaved)
{
    HRESULT hr = Initialize();
    if (FAILED(hr))
        return hr;
    if (pbSaved)
        return LoadBytes(pbSaved, cbSaved);
    return InitNew();
}

HRESULT CFakeHost::Initialize()
{
    if (!m_pComponentData || m_bInitialized)
        return E_UNEXPECTED;

    m_pConsole = new CFakeConsole(this, NULL, ConsoleScope);
    if (!m_pConsole)
        return E_OUTOFMEMORY;

    CComPtr<IUnknown> pUnk;
    m_pConsole->QueryInterface(IID_IUnknown, (void **)&pUnk);

    CCallScope cs(this, FALSE, "IComponentData", "Initialize", CAtlStringA("console=scope"));
    HRESULT hr = m_pComponentData->Initialize(pUnk);
    cs.Done(hr);
    if (SUCCEEDED(hr))
    {
        m_bInitialized = TRUE;
        m_bOpen = TRUE;
    }
    return hr;
}

HRESULT CFakeHost::InitNew()
{
    CComPtr<IPersistStreamInit> p;
    if (!m_pComponentData || FAILED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&p)))
        return S_FALSE;         /* no IPersistStreamInit: nothing to initialize */
    CCallScope cs(this, FALSE, "IPersistStreamInit", "InitNew", CAtlStringA(""));
    return cs.Done(p->InitNew());
}

HRESULT CFakeHost::LoadBytes(const void *pv, ULONG cb)
{
    if (!m_pComponentData)
        return E_UNEXPECTED;

    CComPtr<IPersistStreamInit> pInit;
    CComPtr<IPersistStream> pStream;
    if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&pInit)))
    {
        pInit.Release();
        if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStream, (void **)&pStream)))
            return E_NOINTERFACE;
    }

    CComPtr<IStream> pStm;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &pStm);
    if (FAILED(hr))
        return hr;
    ULONG cbWritten;
    hr = pStm->Write(pv, cb, &cbWritten);
    if (FAILED(hr) || cbWritten != cb)
        return FAILED(hr) ? hr : E_FAIL;
    LARGE_INTEGER zero = { { 0, 0 } };
    pStm->Seek(zero, STREAM_SEEK_SET, NULL);

    CCallScope cs(this, FALSE, pInit ? "IPersistStreamInit" : "IPersistStream", "Load", Fmt("bytes=%lu", (unsigned long)cb));
    hr = pInit ? pInit->Load(pStm) : pStream->Load(pStm);
    return cs.Done(hr);
}

HRESULT CFakeHost::SaveBytes(TVec<BYTE> &data, BOOL bClearDirty)
{
    data.RemoveAll();
    if (!m_pComponentData)
        return E_UNEXPECTED;

    CComPtr<IPersistStreamInit> pInit;
    CComPtr<IPersistStream> pStream;
    if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&pInit)))
    {
        pInit.Release();
        if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStream, (void **)&pStream)))
            return E_NOINTERFACE;
    }

    CComPtr<IStream> pStm;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &pStm);
    if (FAILED(hr))
        return hr;

    CCallScope cs(this, FALSE, pInit ? "IPersistStreamInit" : "IPersistStream", "Save", Fmt("clearDirty=%d", bClearDirty));
    hr = pInit ? pInit->Save(pStm, bClearDirty) : pStream->Save(pStm, bClearDirty);
    cs.Done(hr);
    if (FAILED(hr))
        return hr;

    ULARGE_INTEGER pos;
    LARGE_INTEGER zero = { { 0, 0 } };
    pStm->Seek(zero, STREAM_SEEK_CUR, &pos);
    HGLOBAL hMem;
    if (FAILED(GetHGlobalFromStream(pStm, &hMem)))
        return E_FAIL;
    const BYTE *p = (const BYTE *)GlobalLock(hMem);
    if (!p)
        return E_OUTOFMEMORY;
    for (ULONG i = 0; i < pos.LowPart; i++)
        data.Add(p[i]);
    GlobalUnlock(hMem);
    return hr;
}

HRESULT CFakeHost::IsDirty()
{
    CComPtr<IPersistStreamInit> pInit;
    CComPtr<IPersistStream> pStream;
    if (!m_pComponentData)
        return E_UNEXPECTED;
    if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&pInit)))
    {
        pInit.Release();
        if (FAILED(m_pComponentData->QueryInterface(IID_IPersistStream, (void **)&pStream)))
            return S_FALSE;
    }
    CCallScope cs(this, FALSE, pInit ? "IPersistStreamInit" : "IPersistStream", "IsDirty", CAtlStringA(""));
    return cs.Done(pInit ? pInit->IsDirty() : pStream->IsDirty());
}

HRESULT CFakeHost::CheckDataObject(IDataObject *pDataObject, const char *where)
{
    if (!pDataObject)
    {
        Violate("%s: the snap-in returned S_OK with a NULL data object", where);
        return E_UNEXPECTED;
    }
    if (IS_SPECIAL_DATAOBJECT(pDataObject))
        return S_OK;

    static const WCHAR *const s_Required[] = { CCF_NODETYPE, CCF_SZNODETYPE, CCF_SNAPIN_CLASSID };
    GUID nodeType = GUID_NULL, snapin = GUID_NULL;
    HRESULT hr = S_OK;

    for (UINT i = 0; i < _countof(s_Required); i++)
    {
        FORMATETC fe;
        fe.cfFormat = (CLIPFORMAT)RegisterClipboardFormatW(s_Required[i]);
        fe.ptd = NULL;
        fe.dwAspect = DVASPECT_CONTENT;
        fe.lindex = -1;
        fe.tymed = TYMED_HGLOBAL;

        STGMEDIUM sm;
        ZeroMemory(&sm, sizeof(sm));
        sm.tymed = TYMED_HGLOBAL;
        sm.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 128);
        HRESULT hrGet = pDataObject->GetDataHere(&fe, &sm);
        if (FAILED(hrGet))
        {
            Violate("%s: the data object does not answer %ls through GetDataHere (0x%08lX)", where, s_Required[i],
                    (unsigned long)hrGet);
            hr = E_UNEXPECTED;
        }
        else
        {
            const BYTE *p = (const BYTE *)GlobalLock(sm.hGlobal);
            if (p)
            {
                if (i == 0)
                    memcpy(&nodeType, p, sizeof(GUID));
                else if (i == 2)
                    memcpy(&snapin, p, sizeof(GUID));
                else
                {
                    GUID g;
                    if (FAILED(CLSIDFromString((LPOLESTR)p, &g)) || !IsEqualGUID(g, nodeType))
                    {
                        Violate("%s: CCF_SZNODETYPE is not the string form of CCF_NODETYPE", where);
                        hr = E_UNEXPECTED;
                    }
                }
                GlobalUnlock(sm.hGlobal);
            }
        }
        GlobalFree(sm.hGlobal);
    }

    if (SUCCEEDED(hr) && IsEqualGUID(nodeType, GUID_NULL))
    {
        Violate("%s: CCF_NODETYPE is the null GUID", where);
        hr = E_UNEXPECTED;
    }
    if (SUCCEEDED(hr) && m_bClsidKnown && !IsEqualGUID(snapin, m_SnapinClsid))
    {
        Violate("%s: CCF_SNAPIN_CLASSID is not the CLSID of the snap-in", where);
        hr = E_UNEXPECTED;
    }
    return hr;
}

HRESULT CFakeHost::QueryScopeDataObject(HSCOPEITEM h, IDataObject **ppDataObject)
{
    UINT slot;
    if (!ppDataObject || !SlotOf(h, &slot) || !m_pComponentData)
        return E_INVALIDARG;
    *ppDataObject = NULL;

    MMC_COOKIE cookie = m_Nodes[slot].cookie;
    CCallScope cs(this, FALSE, "IComponentData", "QueryDataObject", Fmt("cookie=%ld type=CCT_SCOPE", (long)cookie));
    HRESULT hr = m_pComponentData->QueryDataObject(cookie, CCT_SCOPE, ppDataObject);
    cs.Done(hr);
    if (FAILED(hr))
        return hr;
    hr = CheckDataObject(*ppDataObject, "IComponentData::QueryDataObject");
    if (FAILED(hr) && *ppDataObject)
    {
        (*ppDataObject)->Release();
        *ppDataObject = NULL;
    }
    return hr;
}

HRESULT CFakeHost::DoNotify(IDataObject *pDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param)
{
    CCallScope cs(this, FALSE, "IComponentData", "Notify",
                  Fmt("event=0x%X arg=0x%lX param=0x%lX", (unsigned)event, (long)arg, (long)param));
    return cs.Done(m_pComponentData->Notify(pDataObject, event, arg, param));
}

HRESULT CFakeHost::Preload()
{
    CComPtr<IDataObject> pdo;
    HRESULT hr = QueryScopeDataObject(m_hRoot, &pdo);
    if (FAILED(hr))
        return hr;
    return DoNotify(pdo, MMCN_PRELOAD, 0, (LPARAM)m_hRoot);
}

HRESULT CFakeHost::Expand(HSCOPEITEM h)
{
    UINT slot;
    if (!SlotOf(h, &slot) || !m_bOpen)
        return E_INVALIDARG;
    if (m_Nodes[slot].expandedOnce)
        return S_FALSE;
    m_Nodes[slot].expandedOnce = TRUE;

    CComPtr<IDataObject> pdo;
    HRESULT hr = QueryScopeDataObject(h, &pdo);
    if (FAILED(hr))
        return hr;
    return DoNotify(pdo, MMCN_EXPAND, TRUE, (LPARAM)h);
}

HRESULT CFakeHost::RemoveChildren(HSCOPEITEM h)
{
    UINT slot;
    if (!SlotOf(h, &slot) || !m_bOpen)
        return E_INVALIDARG;

    CComPtr<IDataObject> pdo;
    HRESULT hr = QueryScopeDataObject(h, &pdo);
    if (FAILED(hr))
        return hr;
    hr = DoNotify(pdo, MMCN_REMOVE_CHILDREN, 0, (LPARAM)h);
    if (SlotOf(h, &slot))
    {
        FreeSubtree(slot, FALSE);
        m_Nodes[slot].expandedOnce = FALSE;
    }
    return hr;
}

HRESULT CFakeHost::RunPendingRequests(CFakeView *pView)
{
    HRESULT hrAll = S_OK;
    while (m_Requests.GetCount())
    {
        REQUEST r = m_Requests[0];
        m_Requests.RemoveAt(0);
        HRESULT hr = S_OK;
        if (r.kind == RequestSelect)
        {
            if (pView)
                hr = pView->SelectScope(r.item);
        }
        else if (r.bExpand)
        {
            hr = Expand(r.item);
            if (hr == S_FALSE)
                hr = S_OK;
        }
        if (FAILED(hr))
            hrAll = hr;
    }
    return hrAll;
}

HWND CFakeHost::MainWindow()
{
    if (!m_hwndMain)
    {
        m_hwndMain = CreateWindowExW(0, L"STATIC", L"mini-host", WS_POPUP, 0, 0, 100, 100, NULL, NULL,
                                     GetModuleHandleW(NULL), NULL);
    }
    return m_hwndMain;
}

HRESULT CFakeHost::Close()
{
    if (!m_bOpen)
        return S_FALSE;
    m_bClosing = TRUE;

    /* each IComponent: Destroy, Release; then IComponentData: Destroy, Release; then the consoles are cut off */
    for (size_t i = m_Views.GetCount(); i > 0; i--)
    {
        CFakeView *pView = m_Views[i - 1];
        if (!pView->m_bDestroyed && pView->m_pComponent)
        {
            CCallScope cs(this, FALSE, "IComponent", "Destroy", CAtlStringA("cookie=0"));
            cs.Done(pView->m_pComponent->Destroy(0));
            pView->m_bDestroyed = TRUE;
            pView->m_pComponent.Release();
        }
        if (pView->m_pConsole)
            pView->m_pConsole->Disconnect();
    }
    if (m_pComponentData)
    {
        CCallScope cs(this, FALSE, "IComponentData", "Destroy", CAtlStringA(""));
        cs.Done(m_pComponentData->Destroy());
        m_pComponentData.Release();
    }
    if (m_pConsole)
        m_pConsole->Disconnect();

    /* views drop what they hold of the snap-in */
    for (size_t i = 0; i < m_Views.GetCount(); i++)
        m_Views[i]->m_pOcx.Release();

    m_bOpen = FALSE;
    m_bClosing = FALSE;
    return S_OK;
}

/* ------------------------------------------------------------------------------------------------
 * CFakeHost: views
 * --------------------------------------------------------------------------------------------- */

extern "C" HRESULT WINAPI AtlAxCreateControlEx(LPCOLESTR, HWND, IStream *, IUnknown **, IUnknown **, REFIID, IUnknown *);
extern "C" BOOL WINAPI AtlAxWinInit(void);

CFakeView::CFakeView(CFakeHost *pHost)
    : m_pHost(pHost), m_pConsole(NULL), m_bDestroyed(FALSE), m_hShown(0), m_ViewKind(FakeViewList),
      m_ViewOptions(0), m_ViewMode(MMCLV_VIEWSTYLE_REPORT), m_SortColumn(-1), m_SortOptions(0),
      m_DefaultVerb(MMC_VERB_NONE), m_bHeaderSet(FALSE), m_bToolbarSet(FALSE), m_hwndOcx(NULL), m_bInMenu(FALSE),
      m_InNotify(0), m_pVerb(NULL), m_pImages(NULL)
{
    ZeroMemory(m_Verbs, sizeof(m_Verbs));
}

CFakeView::~CFakeView()
{
    if (m_pConsole)
    {
        m_pConsole->DetachHost();
        m_pConsole->Release();
    }
    if (m_pVerb)
    {
        m_pVerb->Detach();
        m_pVerb->Release();
    }
    if (m_pImages)
    {
        m_pImages->Detach();
        m_pImages->Release();
    }
    if (m_hwndOcx)
        DestroyWindow(m_hwndOcx);
}

CFakeView *CFakeHost::NewView()
{
    if (!m_bOpen || !m_pComponentData)
        return NULL;

    CComPtr<IComponent> pComponent;
    CCallScope cs(this, FALSE, "IComponentData", "CreateComponent", CAtlStringA(""));
    HRESULT hr = m_pComponentData->CreateComponent(&pComponent);
    cs.Done(hr);
    if (FAILED(hr) || !pComponent)
    {
        if (SUCCEEDED(hr))
            Violate("IComponentData::CreateComponent returned S_OK with a NULL component");
        return NULL;
    }

    CFakeView *pView = new CFakeView(this);
    if (!pView)
        return NULL;
    pView->m_pComponent = pComponent;
    pView->m_pConsole = new CFakeConsole(this, pView, ConsoleView);
    pView->m_pVerb = new CFakeVerb(pView);
    pView->m_pImages = new CFakeImageList(this, "result");
    m_Views.Add(pView);

    CCallScope cs2(this, FALSE, "IComponent", "Initialize", CAtlStringA("console=view"));
    hr = pComponent->Initialize(static_cast<IConsole *>(static_cast<IConsole2 *>(pView->m_pConsole)));
    cs2.Done(hr);
    if (FAILED(hr))
    {
        DestroyView(pView);
        return NULL;
    }
    return pView;
}

HRESULT CFakeHost::CreateOcxView(CFakeView *pView, HWND hwndParent, const RECT *prc)
{
    if (!pView || pView->m_ViewKind != FakeViewOcx || pView->m_ViewString.IsEmpty() || !hwndParent)
        return E_INVALIDARG;
    if (pView->m_hwndOcx)
        return E_UNEXPECTED;

    RECT rc = { 0, 0, 400, 300 };
    if (prc)
        rc = *prc;
    AtlAxWinInit();
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, rc.left, rc.top,
                                rc.right - rc.left, rc.bottom - rc.top, hwndParent, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd)
        return HRESULT_FROM_WIN32(GetLastError());

    CComPtr<IUnknown> pContainer, pControl;
    CCallScope cs(this, FALSE, "host", "AtlAxCreateControlEx", Fmt("clsid=%s", (const char *)Narrow(pView->m_ViewString)));
    HRESULT hr = AtlAxCreateControlEx(pView->m_ViewString, hwnd, NULL, &pContainer, &pControl, IID_NULL, NULL);
    cs.Done(hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return hr;
    }
    pView->m_hwndOcx = hwnd;
    pView->m_pOcx = pControl;

    /* MMCN_INITOCX: param = the IUnknown of the control (the data object is the shown item's: host choice) */
    CComPtr<IDataObject> pdo;
    UINT slot;
    if (SlotOf(pView->m_hShown, &slot))
        pView->QueryDataObject(m_Nodes[slot].cookie, CCT_SCOPE, &pdo);
    pView->Notify(pdo, MMCN_INITOCX, 0, (LPARAM)(IUnknown *)pControl);
    return S_OK;
}

HRESULT CFakeHost::DestroyView(CFakeView *pView)
{
    for (size_t i = 0; i < m_Views.GetCount(); i++)
    {
        if (m_Views[i] != pView)
            continue;
        if (!pView->m_bDestroyed && pView->m_pComponent)
        {
            CCallScope cs(this, FALSE, "IComponent", "Destroy", CAtlStringA("cookie=0"));
            cs.Done(pView->m_pComponent->Destroy(0));
            pView->m_bDestroyed = TRUE;
            pView->m_pComponent.Release();
        }
        if (pView->m_pConsole)
            pView->m_pConsole->Disconnect();
        m_Views.RemoveAt(i);
        delete pView;
        return S_OK;
    }
    return E_INVALIDARG;
}

HRESULT CFakeView::QueryDataObject(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, IDataObject **ppDataObject)
{
    if (!m_pComponent)
        return E_UNEXPECTED;
    *ppDataObject = NULL;
    CCallScope cs(m_pHost, FALSE, "IComponent", "QueryDataObject", Fmt("cookie=%ld type=0x%X", (long)cookie, (unsigned)type));
    HRESULT hr = m_pComponent->QueryDataObject(cookie, type, ppDataObject);
    cs.Done(hr);
    if (FAILED(hr))
        return hr;
    hr = m_pHost->CheckDataObject(*ppDataObject, "IComponent::QueryDataObject");
    if (FAILED(hr) && *ppDataObject)
    {
        (*ppDataObject)->Release();
        *ppDataObject = NULL;
    }
    return hr;
}

HRESULT CFakeView::Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param)
{
    if (!m_pComponent)
        return E_UNEXPECTED;

    /* a Notify for a view whose previous Notify has not returned is queued and sent when it has */
    if (m_InNotify)
    {
        CFakeHost::PENDINGNOTIFY p;
        p.pView = this;
        p.pDataObject = pDataObject;
        if (pDataObject && !IS_SPECIAL_DATAOBJECT(pDataObject))
            pDataObject->AddRef();
        p.event = event;
        p.arg = arg;
        p.param = param;
        m_pHost->m_Pending.Add(p);
        m_pHost->Record(FALSE, "IComponent", "Notify", Fmt("event=0x%X queued (re-entrant)", (unsigned)event), NULL);
        return S_OK;
    }

    m_InNotify++;
    HRESULT hr;
    {
        CCallScope cs(m_pHost, FALSE, "IComponent", "Notify",
                      Fmt("event=0x%X arg=0x%lX param=0x%lX", (unsigned)event, (long)arg, (long)param));
        hr = cs.Done(m_pComponent->Notify(pDataObject, event, arg, param));
    }

    /* drain what was queued for this view meanwhile */
    for (size_t i = 0; i < m_pHost->m_Pending.GetCount();)
    {
        CFakeHost::PENDINGNOTIFY p = m_pHost->m_Pending[i];
        if (p.pView != this)
        {
            i++;
            continue;
        }
        m_pHost->m_Pending.RemoveAt(i);
        {
            CCallScope cs(m_pHost, FALSE, "IComponent", "Notify",
                          Fmt("event=0x%X arg=0x%lX param=0x%lX (was queued)", (unsigned)p.event, (long)p.arg, (long)p.param));
            cs.Done(m_pComponent->Notify(p.pDataObject, p.event, p.arg, p.param));
        }
        if (p.pDataObject && !IS_SPECIAL_DATAOBJECT(p.pDataObject))
            p.pDataObject->Release();
    }
    m_InNotify--;
    return hr;
}

HRESULT CFakeView::SelectScope(HSCOPEITEM hItem)
{
    CFakeHost *h = m_pHost;
    UINT slot;
    if (!h->SlotOf(hItem, &slot) || !m_pComponent)
        return E_INVALIDARG;

    /* leave the item shown before */
    if (m_hShown && m_hShown != hItem)
    {
        UINT oldSlot;
        if (h->SlotOf(m_hShown, &oldSlot))
        {
            CComPtr<IDataObject> pdoOld;
            if (SUCCEEDED(QueryDataObject(h->m_Nodes[oldSlot].cookie, CCT_SCOPE, &pdoOld)))
                Notify(pdoOld, MMCN_SHOW, FALSE, (LPARAM)m_hShown);
        }
        m_Columns.RemoveAll();
        m_Items.RemoveAll();
        m_DescBar.Empty();
        m_pOcx.Release();
        if (m_hwndOcx)
        {
            DestroyWindow(m_hwndOcx);
            m_hwndOcx = NULL;
        }
    }

    MMC_COOKIE cookie = h->m_Nodes[slot].cookie;
    CComPtr<IDataObject> pdo;
    HRESULT hr = QueryDataObject(cookie, CCT_SCOPE, &pdo);
    if (FAILED(hr))
        return hr;

    /* the view type the snap-in wants for this item (IComponent2 first, when the snap-in has it) */
    m_ViewKind = FakeViewList;
    m_ViewString.Empty();
    m_ViewOptions = 0;
    BOOL bGot = FALSE;
    CComPtr<IComponent2> pComponent2;
    if (SUCCEEDED(m_pComponent->QueryInterface(IID_IComponent2, (void **)&pComponent2)))
    {
        RESULT_VIEW_TYPE_INFO rvti;
        ZeroMemory(&rvti, sizeof(rvti));
        CCallScope cs(h, FALSE, "IComponent2", "GetResultViewType2", Fmt("cookie=%ld", (long)cookie));
        HRESULT hrView = cs.Done(pComponent2->GetResultViewType2(cookie, &rvti));
        if (SUCCEEDED(hrView) && hrView != S_FALSE)
        {
            bGot = TRUE;
            m_ViewOptions = rvti.dwMiscOptions;
            if (rvti.eViewType == MMC_VIEW_TYPE_HTML)
            {
                m_ViewKind = FakeViewHtml;
                if (rvti.pstrURL)
                    m_ViewString = rvti.pstrURL;
                CoTaskMemFree(rvti.pstrURL);
            }
            else if (rvti.eViewType == MMC_VIEW_TYPE_OCX)
            {
                m_ViewKind = FakeViewOcx;
                m_pOcx = rvti.pUnkControl;
                if (rvti.pUnkControl)
                    rvti.pUnkControl->Release();
            }
            CoTaskMemFree(rvti.pstrPersistableViewDescription);
        }
    }
    if (!bGot)
    {
        LPOLESTR pszType = NULL;
        long lOptions = 0;
        CCallScope cs(h, FALSE, "IComponent", "GetResultViewType", Fmt("cookie=%ld", (long)cookie));
        HRESULT hrView = cs.Done(m_pComponent->GetResultViewType(cookie, &pszType, &lOptions));
        m_ViewOptions = (DWORD)lOptions;
        if (SUCCEEDED(hrView) && hrView != S_FALSE && pszType)
        {
            m_ViewString = pszType;
            m_ViewKind = (pszType[0] == L'{') ? FakeViewOcx : FakeViewHtml;
        }
        CoTaskMemFree(pszType);
    }

    m_hShown = hItem;
    Notify(pdo, MMCN_SHOW, TRUE, (LPARAM)hItem);
    Notify(pdo, MMCN_SELECT, MAKELPARAM(TRUE, TRUE), 0);
    return S_OK;
}

HRESULT CFakeView::SelectResultItem(UINT slot, BOOL bSelect)
{
    if (slot >= m_Items.GetCount() || !m_Items[slot].inUse)
        return E_INVALIDARG;
    CComPtr<IDataObject> pdo;
    HRESULT hr = QueryDataObject(m_Items[slot].lParam, CCT_RESULT, &pdo);
    if (FAILED(hr))
        return hr;
    if (bSelect)
        m_Items[slot].state |= LVIS_SELECTED;
    else
        m_Items[slot].state &= ~LVIS_SELECTED;
    return Notify(pdo, MMCN_SELECT, MAKELPARAM(FALSE, bSelect), 0);
}

UINT CFakeView::ItemCount() const
{
    UINT n = 0;
    for (size_t i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].inUse)
            n++;
    }
    return n;
}

BOOL CFakeView::ItemAt(UINT index, UINT *pSlot) const
{
    for (size_t i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].inUse && index-- == 0)
        {
            *pSlot = (UINT)i;
            return TRUE;
        }
    }
    return FALSE;
}

HRESULT CFakeView::FindItemByParam(LPARAM lParam, UINT *pSlot) const
{
    for (size_t i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].inUse && m_Items[i].lParam == lParam)
        {
            *pSlot = (UINT)i;
            return S_OK;
        }
    }
    return E_FAIL;
}

HRESULT CFakeView::ItemText(UINT slot, int col, CAtlStringW &text)
{
    if (slot >= m_Items.GetCount() || !m_Items[slot].inUse)
        return E_INVALIDARG;
    const FAKERESULTITEM &it = m_Items[slot];
    if (col == 0 && !it.strCallback)
    {
        text = it.str;
        return S_OK;
    }
    if (!m_pComponent)
        return E_UNEXPECTED;

    RESULTDATAITEM rdi;
    ZeroMemory(&rdi, sizeof(rdi));
    rdi.mask = RDI_STR;
    rdi.bScopeItem = FALSE;
    rdi.itemID = (HRESULTITEM)(slot + 1);
    rdi.nIndex = (int)slot;
    rdi.nCol = col;
    rdi.lParam = it.lParam;
    CCallScope cs(m_pHost, FALSE, "IComponent", "GetDisplayInfo", Fmt("mask=RDI_STR item=%u col=%d lParam=%ld", slot, col, (long)it.lParam));
    HRESULT hr = cs.Done(m_pComponent->GetDisplayInfo(&rdi));
    if (SUCCEEDED(hr) && (rdi.mask & RDI_STR) && rdi.str && rdi.str != (LPOLESTR)-1)
    {
        text = rdi.str;
        return S_OK;
    }
    text.Empty();
    return FAILED(hr) ? hr : E_FAIL;
}

/* verb state: one bit mask per verb, index = verb - MMC_VERB_OPEN */
static int VerbIndex(MMC_CONSOLE_VERB v)
{
    if (v < MMC_VERB_OPEN || v > MMC_VERB_CUT)
        return -1;
    return (int)v - (int)MMC_VERB_OPEN;
}

BOOL CFakeView::VerbEnabled(MMC_CONSOLE_VERB verb) const
{
    int i = VerbIndex(verb);
    return i >= 0 && (m_Verbs[i] & ENABLED) && !(m_Verbs[i] & HIDDEN);
}

BOOL CFakeView::VerbHidden(MMC_CONSOLE_VERB verb) const
{
    int i = VerbIndex(verb);
    return i >= 0 && (m_Verbs[i] & HIDDEN);
}

/* ------------------------------------------------------------------------------------------------
 * menus
 * --------------------------------------------------------------------------------------------- */

STDMETHODIMP CFakeMenuCallback::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IContextMenuCallback))
        *ppv = static_cast<IContextMenuCallback *>(this);
    else if (IsEqualIID(riid, IID_IContextMenuCallback2) && m_bOffer2)
        *ppv = static_cast<IContextMenuCallback2 *>(this);
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP CFakeMenuCallback::AddItem(CONTEXTMENUITEM2 *pItem)
{
    if (!pItem)
        return E_POINTER;
    return Add(pItem->strName, pItem->strStatusBarText, pItem->strLanguageIndependentName, pItem->lCommandID,
               pItem->lInsertionPointID, pItem->fFlags, pItem->fSpecialFlags, TRUE);
}

STDMETHODIMP CFakeMenuCallback::AddItem(CONTEXTMENUITEM *pItem)
{
    if (!pItem)
        return E_POINTER;
    return Add(pItem->strName, pItem->strStatusBarText, NULL, pItem->lCommandID, pItem->lInsertionPointID,
               pItem->fFlags, pItem->fSpecialFlags, FALSE);
}

HRESULT CFakeMenuCallback::Add(LPCWSTR name, LPCWSTR status, LPCWSTR lang, LONG cmd, LONG ip, LONG flags,
                               LONG special, BOOL v2)
{
    CCallScope cs(m_pHost, TRUE, v2 ? "IContextMenuCallback2" : "IContextMenuCallback", "AddItem",
                  Fmt("name=%s cmd=%ld ip=0x%lX flags=0x%lX special=0x%lX", (const char *)Narrow(name), (long)cmd,
                      (unsigned long)ip, (unsigned long)flags, (unsigned long)special));

    if (!m_bActive)
    {
        m_pHost->Violate("IContextMenuCallback::AddItem called after AddMenuItems returned");
        return cs.Done(E_UNEXPECTED);
    }
    if (!m_pHost->CheckThread("IContextMenuCallback::AddItem"))
        return cs.Done(RPC_E_WRONG_THREAD);

    BOOL bSeparator = (special & CCM_SPECIAL_SEPARATOR) != 0;
    if (special & ~(CCM_SPECIAL_SEPARATOR | CCM_SPECIAL_SUBMENU | CCM_SPECIAL_DEFAULT_ITEM |
                    CCM_SPECIAL_INSERTION_POINT | CCM_SPECIAL_TESTONLY))
    {
        m_pHost->Violate("AddItem: unknown fSpecialFlags bits 0x%lX", (unsigned long)special);
        return cs.Done(E_INVALIDARG);
    }
    if (!bSeparator && (!name || !name[0]))
    {
        m_pHost->Violate("AddItem: an item that is not a separator needs a name");
        return cs.Done(E_INVALIDARG);
    }
    if (!bSeparator && (cmd & (LONG)CCM_COMMANDID_MASK_RESERVED) && cmd != MMCC_STANDARD_VIEW_SELECT)
    {
        m_pHost->Violate("AddItem: command id 0x%lX uses the high word that is reserved for MMC", (unsigned long)cmd);
        return cs.Done(E_INVALIDARG);
    }

    /* the insertion point: one of the four primary points that the host allows, or a submenu added before */
    BOOL bOk = FALSE;
    switch ((ULONG)ip)
    {
        case CCM_INSERTIONPOINTID_PRIMARY_TOP: bOk = (m_allowed & CCM_INSERTIONALLOWED_TOP) != 0; break;
        case CCM_INSERTIONPOINTID_PRIMARY_NEW: bOk = (m_allowed & CCM_INSERTIONALLOWED_NEW) != 0; break;
        case CCM_INSERTIONPOINTID_PRIMARY_TASK: bOk = (m_allowed & CCM_INSERTIONALLOWED_TASK) != 0; break;
        case CCM_INSERTIONPOINTID_PRIMARY_VIEW: bOk = (m_allowed & CCM_INSERTIONALLOWED_VIEW) != 0; break;
        default:
            for (size_t i = 0; i < m_pItems->GetCount() && !bOk; i++)
            {
                if (((*m_pItems)[i].special & CCM_SPECIAL_SUBMENU) && (*m_pItems)[i].cmd == ip)
                    bOk = TRUE;
            }
            break;
    }
    if (!bOk)
    {
        m_pHost->Violate("AddItem: insertion point 0x%lX is not allowed (allowed mask 0x%lX) and no submenu has that id",
                         (unsigned long)ip, (unsigned long)m_allowed);
        return cs.Done(E_INVALIDARG);
    }

    FAKEMENUITEM item;
    item.name = bSeparator ? L"" : name;
    item.status = status ? status : L"";
    item.langIndependent = lang ? lang : L"";
    item.cmd = cmd;
    item.insertionPoint = ip;
    item.flags = flags;
    item.special = special;
    item.v2 = v2;
    if (!(special & CCM_SPECIAL_TESTONLY))
        m_pItems->Add(item);
    return cs.Done(S_OK);
}

HRESULT CFakeView::GetMenu(IDataObject *pDataObject, BOOL bScope, long allowed, TVec<FAKEMENUITEM> &items)
{
    items.RemoveAll();
    CComPtr<IExtendContextMenu> pExt;
    HRESULT hr;
    if (bScope)
        hr = m_pHost->m_pComponentData ? m_pHost->m_pComponentData->QueryInterface(IID_IExtendContextMenu, (void **)&pExt) : E_UNEXPECTED;
    else
        hr = m_pComponent ? m_pComponent->QueryInterface(IID_IExtendContextMenu, (void **)&pExt) : E_UNEXPECTED;
    if (FAILED(hr))
        return S_FALSE;         /* a snap-in without context menu items */

    CFakeMenuCallback *pCb = new CFakeMenuCallback(m_pHost, allowed, &items, m_pHost->m_bOfferCallback2);
    CComPtr<IContextMenuCallback> pCallback;
    pCb->QueryInterface(IID_IContextMenuCallback, (void **)&pCallback);
    pCb->Release();

    long lAllowed = allowed;
    m_bInMenu = TRUE;
    CCallScope cs(m_pHost, FALSE, "IExtendContextMenu", "AddMenuItems", Fmt("scope=%d allowed=0x%lX", bScope, (unsigned long)allowed));
    hr = cs.Done(pExt->AddMenuItems(pDataObject, pCallback, &lAllowed));
    m_bInMenu = FALSE;
    static_cast<CFakeMenuCallback *>(static_cast<IContextMenuCallback *>(pCallback))->Deactivate();
    return hr;
}

HRESULT CFakeView::InvokeCommand(IDataObject *pDataObject, BOOL bScope, LONG lCommandID)
{
    CComPtr<IExtendContextMenu> pExt;
    HRESULT hr;
    if (bScope)
        hr = m_pHost->m_pComponentData ? m_pHost->m_pComponentData->QueryInterface(IID_IExtendContextMenu, (void **)&pExt) : E_UNEXPECTED;
    else
        hr = m_pComponent ? m_pComponent->QueryInterface(IID_IExtendContextMenu, (void **)&pExt) : E_UNEXPECTED;
    if (FAILED(hr))
        return E_NOINTERFACE;
    CCallScope cs(m_pHost, FALSE, "IExtendContextMenu", "Command", Fmt("cmd=%ld scope=%d", (long)lCommandID, bScope));
    return cs.Done(pExt->Command(lCommandID, pDataObject));
}

/* ------------------------------------------------------------------------------------------------
 * CFakeConsole
 * --------------------------------------------------------------------------------------------- */

STDMETHODIMP CFakeConsole::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IConsole2))
        *ppv = static_cast<IConsole2 *>(this);
    else if (IsEqualIID(riid, IID_IConsole))
        *ppv = static_cast<IConsole *>(static_cast<IConsole2 *>(this));
    else if (!IsView() && IsEqualIID(riid, IID_IConsoleNameSpace2))
        *ppv = static_cast<IConsoleNameSpace2 *>(this);
    else if (!IsView() && IsEqualIID(riid, IID_IConsoleNameSpace))
        *ppv = static_cast<IConsoleNameSpace *>(static_cast<IConsoleNameSpace2 *>(this));
    else if (IsView() && IsEqualIID(riid, IID_IHeaderCtrl2))
        *ppv = static_cast<IHeaderCtrl2 *>(this);
    else if (IsView() && IsEqualIID(riid, IID_IHeaderCtrl))
        *ppv = static_cast<IHeaderCtrl *>(static_cast<IHeaderCtrl2 *>(this));
    else if (IsView() && IsEqualIID(riid, IID_IResultData2))
        *ppv = static_cast<IResultData2 *>(this);
    else if (IsView() && IsEqualIID(riid, IID_IResultData))
        *ppv = static_cast<IResultData *>(static_cast<IResultData2 *>(this));
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

HRESULT CFakeConsole::Enter(const char *what)
{
    if (!m_pHost)
        return E_UNEXPECTED;
    if (!m_bConnected)
    {
        m_pHost->Violate("%s called after the console was disconnected (the snap-in kept a pointer past Destroy)", what);
        return E_UNEXPECTED;
    }
    if (!m_pHost->CheckThread(what))
        return RPC_E_WRONG_THREAD;
    return S_OK;
}

HRESULT CFakeConsole::ViewOnly(const char *what)
{
    if (IsView() && m_pView)
        return S_OK;
    m_pHost->Record(TRUE, "host", "note", Fmt("%s is for the result pane (IComponent) only", what), NULL);
    return E_UNEXPECTED;
}

HRESULT CFakeConsole::ScopeOnly(const char *what)
{
    return S_OK;
}

#define ENTER(iface, method, args) \
    CCallScope cs_(m_pHost, TRUE, iface, method, args); \
    { HRESULT hrEnter_ = Enter(iface "::" method); if (FAILED(hrEnter_)) return cs_.Done(hrEnter_); }

STDMETHODIMP CFakeConsole::SetHeader(LPHEADERCTRL pHeader)
{
    ENTER("IConsole", "SetHeader", CAtlStringA(""));
    HRESULT hr = ViewOnly("IConsole::SetHeader");
    if (FAILED(hr))
        return cs_.Done(hr);
    CComPtr<IUnknown> pA, pB;
    if (!pHeader || FAILED(pHeader->QueryInterface(IID_IUnknown, (void **)&pA)))
    {
        m_pHost->Violate("IConsole::SetHeader: no IHeaderCtrl");
        return cs_.Done(E_INVALIDARG);
    }
    QueryInterface(IID_IUnknown, (void **)&pB);
    if (pA != pB)
    {
        m_pHost->Violate("IConsole::SetHeader: the pointer is not the IHeaderCtrl of this console");
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_bHeaderSet = TRUE;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetToolbar(LPTOOLBAR pToolbar)
{
    ENTER("IConsole", "SetToolbar", CAtlStringA(""));
    HRESULT hr = ViewOnly("IConsole::SetToolbar");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!pToolbar)
        return cs_.Done(E_INVALIDARG);
    m_pView->m_bToolbarSet = TRUE;      /* toolbars are not modelled */
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::QueryResultView(LPUNKNOWN *pUnknown)
{
    ENTER("IConsole", "QueryResultView", CAtlStringA(""));
    if (!pUnknown)
        return cs_.Done(E_POINTER);
    *pUnknown = NULL;
    HRESULT hr = ViewOnly("IConsole::QueryResultView");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!m_pView->m_pOcx)
        return cs_.Done(E_FAIL);        /* only an OCX or HTML view has an object to give */
    *pUnknown = m_pView->m_pOcx;
    (*pUnknown)->AddRef();
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::QueryScopeImageList(LPIMAGELIST *ppImageList)
{
    ENTER("IConsole", "QueryScopeImageList", CAtlStringA(""));
    if (!ppImageList)
        return cs_.Done(E_POINTER);
    CFakeImageList *p = new CFakeImageList(m_pHost, "scope");
    *ppImageList = p;
    return cs_.Done(p ? S_OK : E_OUTOFMEMORY);
}

STDMETHODIMP CFakeConsole::QueryResultImageList(LPIMAGELIST *ppImageList)
{
    ENTER("IConsole", "QueryResultImageList", CAtlStringA(""));
    if (!ppImageList)
        return cs_.Done(E_POINTER);
    *ppImageList = NULL;
    HRESULT hr = ViewOnly("IConsole::QueryResultImageList");
    if (FAILED(hr))
        return cs_.Done(hr);
    *ppImageList = m_pView->m_pImages;
    (*ppImageList)->AddRef();
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::UpdateAllViews(LPDATAOBJECT lpDataObject, LPARAM data, LONG_PTR hint)
{
    ENTER("IConsole", "UpdateAllViews", Fmt("data=0x%lX hint=0x%lX", (long)data, (long)hint));
    if (!lpDataObject)
    {
        m_pHost->Violate("IConsole::UpdateAllViews: no data object");
        return cs_.Done(E_INVALIDARG);
    }
    m_pHost->m_UpdateCount++;
    for (size_t i = 0; i < m_pHost->m_Views.GetCount(); i++)
    {
        CFakeView *pView = m_pHost->m_Views[i];
        if (!pView->m_bDestroyed)
            pView->Notify(lpDataObject, MMCN_VIEW_CHANGE, data, hint);
    }
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::MessageBox(LPCWSTR lpszText, LPCWSTR lpszTitle, UINT fuStyle, int *piRetval)
{
    ENTER("IConsole", "MessageBox", Fmt("text=%s style=0x%X", (const char *)Narrow(lpszText), fuStyle));
    if (!lpszText || !piRetval)
    {
        m_pHost->Violate("IConsole::MessageBox: text and result pointer are required");
        return cs_.Done(E_INVALIDARG);
    }
    /* never shown: a modal box would stop an unattended test */
    m_pHost->m_MbCount++;
    m_pHost->m_MbText = lpszText;
    m_pHost->m_MbStyle = fuStyle;
    *piRetval = m_pHost->m_MessageBoxResult;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb)
{
    ENTER("IConsole", "QueryConsoleVerb", CAtlStringA(""));
    if (!ppConsoleVerb)
        return cs_.Done(E_POINTER);
    *ppConsoleVerb = NULL;
    HRESULT hr = ViewOnly("IConsole::QueryConsoleVerb");
    if (FAILED(hr))
        return cs_.Done(hr);
    *ppConsoleVerb = m_pView->m_pVerb;
    (*ppConsoleVerb)->AddRef();
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SelectScopeItem(HSCOPEITEM hScopeItem)
{
    ENTER("IConsole", "SelectScopeItem", Fmt("item=0x%lX", (long)hScopeItem));
    if (!m_pHost->IsValidScopeItem(hScopeItem))
    {
        m_pHost->Violate("IConsole::SelectScopeItem: 0x%lX is not a valid scope item", (long)hScopeItem);
        return cs_.Done(E_INVALIDARG);
    }
    CFakeHost::REQUEST r;
    r.kind = CFakeHost::RequestSelect;
    r.item = hScopeItem;
    r.bExpand = FALSE;
    m_pHost->m_Requests.Add(r);         /* carried out by RunPendingRequests */
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetMainWindow(HWND *phwnd)
{
    ENTER("IConsole", "GetMainWindow", CAtlStringA(""));
    if (!phwnd)
        return cs_.Done(E_POINTER);
    *phwnd = m_pHost->MainWindow();
    return cs_.Done(*phwnd ? S_OK : E_FAIL);
}

STDMETHODIMP CFakeConsole::NewWindow(HSCOPEITEM, ULONG)
{
    ENTER("IConsole", "NewWindow", CAtlStringA(""));
    return cs_.Done(E_NOTIMPL);
}

STDMETHODIMP CFakeConsole::Expand(HSCOPEITEM hItem, BOOL bExpand)
{
    ENTER("IConsole2", "Expand", Fmt("item=0x%lX expand=%d", (long)hItem, bExpand));
    if (!m_pHost->IsValidScopeItem(hItem))
    {
        m_pHost->Violate("IConsole2::Expand: 0x%lX is not a valid scope item", (long)hItem);
        return cs_.Done(E_INVALIDARG);
    }
    CFakeHost::REQUEST r;
    r.kind = CFakeHost::RequestExpand;
    r.item = hItem;
    r.bExpand = bExpand;
    m_pHost->m_Requests.Add(r);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::IsTaskpadViewPreferred()
{
    ENTER("IConsole2", "IsTaskpadViewPreferred", CAtlStringA(""));
    return cs_.Done(S_FALSE);
}

STDMETHODIMP CFakeConsole::SetStatusText(LPOLESTR pszStatusText)
{
    ENTER("IConsole2", "SetStatusText", Fmt("text=%s", (const char *)Narrow(pszStatusText)));
    m_pHost->m_StatusText = pszStatusText ? pszStatusText : L"";
    return cs_.Done(S_OK);
}

/* ---- IConsoleNameSpace ---- */

STDMETHODIMP CFakeConsole::InsertItem(LPSCOPEDATAITEM item)
{
    ENTER("IConsoleNameSpace", "InsertItem", Fmt("mask=0x%lX name=%s relative=0x%lX lParam=%ld",
          item ? (unsigned long)item->mask : 0, item ? (const char *)Narrow((item->mask & SDI_STR) ? item->displayname : NULL) : "",
          item ? (long)item->relativeID : 0, item ? (long)item->lParam : 0));
    if (!item)
        return cs_.Done(E_POINTER);
    CFakeHost *h = m_pHost;

    UINT relSlot;
    if (!h->SlotOf(item->relativeID, &relSlot))
    {
        h->Violate("IConsoleNameSpace::InsertItem: relativeID 0x%lX is not a valid scope item", (long)item->relativeID);
        return cs_.Done(E_INVALIDARG);
    }
    if ((item->mask & SDI_STR) && !item->displayname)
    {
        h->Violate("IConsoleNameSpace::InsertItem: SDI_STR with a NULL displayname");
        return cs_.Done(E_INVALIDARG);
    }

    int parent, before = -1, after = -1;      /* insert after 'after' (or first when -1) in 'parent' */
    BOOL bFirst = FALSE;
    if (item->mask & SDI_PREVIOUS)
    {
        parent = h->m_Nodes[relSlot].parent;
        before = (int)relSlot;
    }
    else if (item->mask & SDI_NEXT)
    {
        parent = h->m_Nodes[relSlot].parent;
        after = (int)relSlot;
    }
    else
    {
        parent = (int)relSlot;
        if (item->mask & SDI_FIRST)
            bFirst = TRUE;
        else
            after = h->m_Nodes[relSlot].lastChild;
    }
    if (parent < 0)
    {
        h->Violate("IConsoleNameSpace::InsertItem: a sibling of the static node is not possible");
        return cs_.Done(E_INVALIDARG);
    }

    UINT slot = h->NewNode();
    CFakeHost::SCOPENODE &n = h->m_Nodes[slot];
    n.parent = parent;
    n.firstChild = n.lastChild = n.next = n.prev = -1;
    n.nameCallback = FALSE;
    n.name.Empty();
    if (item->mask & SDI_STR)
    {
        if (item->displayname == (LPOLESTR)-1)
            n.nameCallback = TRUE;
        else
            n.name = item->displayname;
    }
    n.image = (item->mask & SDI_IMAGE) ? item->nImage : -1;
    n.openImage = (item->mask & SDI_OPENIMAGE) ? item->nOpenImage : -1;
    n.state = (item->mask & SDI_STATE) ? item->nState : 0;
    n.cChildren = (item->mask & SDI_CHILDREN) ? item->cChildren : 0;
    n.cookie = (item->mask & SDI_PARAM) ? item->lParam : 0;
    n.expandedOnce = FALSE;

    /* link into the parent's child list */
    CFakeHost::SCOPENODE &p = h->m_Nodes[parent];
    if (before >= 0)
    {
        n.next = before;
        n.prev = h->m_Nodes[before].prev;
        h->m_Nodes[before].prev = (int)slot;
        if (n.prev >= 0)
            h->m_Nodes[n.prev].next = (int)slot;
        else
            p.firstChild = (int)slot;
    }
    else if (bFirst || after < 0)
    {
        n.prev = -1;
        n.next = p.firstChild;
        if (p.firstChild >= 0)
            h->m_Nodes[p.firstChild].prev = (int)slot;
        else
            p.lastChild = (int)slot;
        p.firstChild = (int)slot;
    }
    else
    {
        n.prev = after;
        n.next = h->m_Nodes[after].next;
        h->m_Nodes[after].next = (int)slot;
        if (n.next >= 0)
            h->m_Nodes[n.next].prev = (int)slot;
        else
            p.lastChild = (int)slot;
    }

    item->ID = h->MakeHandle(slot);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::DeleteItem(HSCOPEITEM hItem, long fDeleteThis)
{
    ENTER("IConsoleNameSpace", "DeleteItem", Fmt("item=0x%lX deleteThis=%ld", (long)hItem, fDeleteThis));
    CFakeHost *h = m_pHost;
    UINT slot;
    if (!h->SlotOf(hItem, &slot))
    {
        h->Violate("IConsoleNameSpace::DeleteItem: 0x%lX is not a valid scope item", (long)hItem);
        return cs_.Done(E_INVALIDARG);
    }
    if (fDeleteThis && slot == 0)
    {
        h->Violate("IConsoleNameSpace::DeleteItem: the static node cannot be deleted");
        return cs_.Done(E_INVALIDARG);
    }
    h->FreeSubtree(slot, fDeleteThis != 0);

    /* a view that showed a deleted item shows nothing now */
    for (size_t i = 0; i < h->m_Views.GetCount(); i++)
    {
        UINT s;
        if (h->m_Views[i]->m_hShown && !h->SlotOf(h->m_Views[i]->m_hShown, &s))
            h->m_Views[i]->m_hShown = 0;
    }
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetItem(LPSCOPEDATAITEM item)
{
    ENTER("IConsoleNameSpace", "SetItem", Fmt("mask=0x%lX id=0x%lX", item ? (unsigned long)item->mask : 0, item ? (long)item->ID : 0));
    if (!item)
        return cs_.Done(E_POINTER);
    CFakeHost *h = m_pHost;
    UINT slot;
    if (!h->SlotOf(item->ID, &slot))
    {
        h->Violate("IConsoleNameSpace::SetItem: 0x%lX is not a valid scope item", (long)item->ID);
        return cs_.Done(E_INVALIDARG);
    }
    CFakeHost::SCOPENODE &n = h->m_Nodes[slot];
    if (item->mask & SDI_STR)
    {
        if (!item->displayname)
        {
            h->Violate("IConsoleNameSpace::SetItem: SDI_STR with a NULL displayname");
            return cs_.Done(E_INVALIDARG);
        }
        if (item->displayname == (LPOLESTR)-1)
        {
            n.nameCallback = TRUE;
        }
        else
        {
            n.nameCallback = FALSE;
            n.name = item->displayname;
        }
    }
    if (item->mask & SDI_IMAGE)
        n.image = item->nImage;
    if (item->mask & SDI_OPENIMAGE)
        n.openImage = item->nOpenImage;
    if (item->mask & SDI_STATE)
        n.state = item->nState;
    if (item->mask & SDI_CHILDREN)
        n.cChildren = item->cChildren;
    if (item->mask & SDI_PARAM)
        n.cookie = item->lParam;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetItem(LPSCOPEDATAITEM item)
{
    ENTER("IConsoleNameSpace", "GetItem", Fmt("mask=0x%lX id=0x%lX", item ? (unsigned long)item->mask : 0, item ? (long)item->ID : 0));
    if (!item)
        return cs_.Done(E_POINTER);
    CFakeHost *h = m_pHost;
    UINT slot;
    if (!h->SlotOf(item->ID, &slot))
    {
        h->Violate("IConsoleNameSpace::GetItem: 0x%lX is not a valid scope item", (long)item->ID);
        return cs_.Done(E_INVALIDARG);
    }
    CFakeHost::SCOPENODE &n = h->m_Nodes[slot];
    if (item->mask & SDI_STR)
        item->displayname = n.nameCallback ? (LPOLESTR)-1 : (LPOLESTR)(LPCWSTR)n.name;
    if (item->mask & SDI_IMAGE)
        item->nImage = n.image;
    if (item->mask & SDI_OPENIMAGE)
        item->nOpenImage = n.openImage;
    if (item->mask & SDI_STATE)
        item->nState = n.state;
    if (item->mask & SDI_CHILDREN)
        item->cChildren = n.cChildren;
    if (item->mask & SDI_PARAM)
        item->lParam = n.cookie;
    return cs_.Done(S_OK);
}

static HRESULT Relative(CFakeHost *h, HSCOPEITEM item, int which, HSCOPEITEM *pOut, MMC_COOKIE *pCookie)
{
    /* which: 0 = first child, 1 = next sibling, 2 = parent */
    if (!pOut || !pCookie)
        return E_POINTER;
    *pOut = 0;
    *pCookie = 0;
    HSCOPEITEM r = 0;
    if (which == 0)
        r = h->ScopeChild(item, 0);
    else if (which == 2)
        r = h->ScopeParent(item);
    else
    {
        HSCOPEITEM par = h->ScopeParent(item);
        if (par)
        {
            UINT n = h->ScopeChildCount(par);
            for (UINT i = 0; i + 1 < n; i++)
            {
                if (h->ScopeChild(par, i) == item)
                {
                    r = h->ScopeChild(par, i + 1);
                    break;
                }
            }
        }
    }
    *pOut = r;
    if (r)
        *pCookie = h->ScopeCookie(r);
    return S_OK;
}

STDMETHODIMP CFakeConsole::GetChildItem(HSCOPEITEM item, HSCOPEITEM *pItemChild, MMC_COOKIE *plCookie)
{
    ENTER("IConsoleNameSpace", "GetChildItem", Fmt("item=0x%lX", (long)item));
    if (!m_pHost->IsValidScopeItem(item))
    {
        m_pHost->Violate("IConsoleNameSpace::GetChildItem: 0x%lX is not a valid scope item", (long)item);
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(Relative(m_pHost, item, 0, pItemChild, plCookie));
}

STDMETHODIMP CFakeConsole::GetNextItem(HSCOPEITEM item, HSCOPEITEM *pItemNext, MMC_COOKIE *plCookie)
{
    ENTER("IConsoleNameSpace", "GetNextItem", Fmt("item=0x%lX", (long)item));
    if (!m_pHost->IsValidScopeItem(item))
    {
        m_pHost->Violate("IConsoleNameSpace::GetNextItem: 0x%lX is not a valid scope item", (long)item);
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(Relative(m_pHost, item, 1, pItemNext, plCookie));
}

STDMETHODIMP CFakeConsole::GetParentItem(HSCOPEITEM item, HSCOPEITEM *pItemParent, MMC_COOKIE *plCookie)
{
    ENTER("IConsoleNameSpace", "GetParentItem", Fmt("item=0x%lX", (long)item));
    if (!m_pHost->IsValidScopeItem(item))
    {
        m_pHost->Violate("IConsoleNameSpace::GetParentItem: 0x%lX is not a valid scope item", (long)item);
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(Relative(m_pHost, item, 2, pItemParent, plCookie));
}

STDMETHODIMP CFakeConsole::Expand(HSCOPEITEM hItem)
{
    ENTER("IConsoleNameSpace2", "Expand", Fmt("item=0x%lX", (long)hItem));
    if (!m_pHost->IsValidScopeItem(hItem))
    {
        m_pHost->Violate("IConsoleNameSpace2::Expand: 0x%lX is not a valid scope item", (long)hItem);
        return cs_.Done(E_INVALIDARG);
    }
    CFakeHost::REQUEST r;
    r.kind = CFakeHost::RequestExpand;
    r.item = hItem;
    r.bExpand = TRUE;
    m_pHost->m_Requests.Add(r);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::AddExtension(HSCOPEITEM, LPCLSID)
{
    ENTER("IConsoleNameSpace2", "AddExtension", CAtlStringA(""));
    return cs_.Done(E_NOTIMPL);         /* extension snap-ins are a later stage */
}

/* ---- IHeaderCtrl ---- */

STDMETHODIMP CFakeConsole::InsertColumn(int nCol, LPCWSTR title, int nFormat, int nWidth)
{
    ENTER("IHeaderCtrl", "InsertColumn", Fmt("col=%d title=%s format=%d width=%d", nCol, (const char *)Narrow(title), nFormat, nWidth));
    HRESULT hr = ViewOnly("IHeaderCtrl::InsertColumn");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!title)
    {
        m_pHost->Violate("IHeaderCtrl::InsertColumn: a NULL title");
        return cs_.Done(E_INVALIDARG);
    }
    CFakeView *v = m_pView;
    if (nCol < 0 || (size_t)nCol > v->m_Columns.GetCount())
    {
        m_pHost->Violate("IHeaderCtrl::InsertColumn: column %d, the view has %u (columns are inserted without gaps)",
                         nCol, (unsigned)v->m_Columns.GetCount());
        return cs_.Done(E_INVALIDARG);
    }
    if (nWidth < 0 && nWidth != AUTO_WIDTH && nWidth != HIDE_COLUMN)
    {
        m_pHost->Violate("IHeaderCtrl::InsertColumn: width %d is neither a size, AUTO_WIDTH nor HIDE_COLUMN", nWidth);
        return cs_.Done(E_INVALIDARG);
    }
    FAKECOLUMN c;
    c.title = title;
    c.format = nFormat;
    c.width = nWidth;
    if ((size_t)nCol == v->m_Columns.GetCount())
    {
        v->m_Columns.Add(c);
    }
    else
    {
        v->m_Columns.Add(c);
        for (size_t i = v->m_Columns.GetCount() - 1; i > (size_t)nCol; i--)
        {
            /* shift by value: swap through a copy */
            FAKECOLUMN t = v->m_Columns[i - 1];
            v->m_Columns[i - 1] = v->m_Columns[i];
            v->m_Columns[i] = t;
        }
    }
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::DeleteColumn(int nCol)
{
    ENTER("IHeaderCtrl", "DeleteColumn", Fmt("col=%d", nCol));
    HRESULT hr = ViewOnly("IHeaderCtrl::DeleteColumn");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (nCol < 0 || (size_t)nCol >= m_pView->m_Columns.GetCount())
    {
        m_pHost->Violate("IHeaderCtrl::DeleteColumn: no column %d", nCol);
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_Columns.RemoveAt(nCol);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetColumnText(int nCol, LPCWSTR title)
{
    ENTER("IHeaderCtrl", "SetColumnText", Fmt("col=%d title=%s", nCol, (const char *)Narrow(title)));
    HRESULT hr = ViewOnly("IHeaderCtrl::SetColumnText");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!title || nCol < 0 || (size_t)nCol >= m_pView->m_Columns.GetCount())
    {
        m_pHost->Violate("IHeaderCtrl::SetColumnText: column %d or title invalid", nCol);
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_Columns[nCol].title = title;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetColumnText(int nCol, LPOLESTR *pText)
{
    ENTER("IHeaderCtrl", "GetColumnText", Fmt("col=%d", nCol));
    HRESULT hr = ViewOnly("IHeaderCtrl::GetColumnText");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!pText || nCol < 0 || (size_t)nCol >= m_pView->m_Columns.GetCount())
    {
        m_pHost->Violate("IHeaderCtrl::GetColumnText: column %d or pointer invalid", nCol);
        return cs_.Done(E_INVALIDARG);
    }
    const CAtlStringW &t = m_pView->m_Columns[nCol].title;
    SIZE_T cb = (t.GetLength() + 1) * sizeof(WCHAR);
    *pText = (LPOLESTR)CoTaskMemAlloc(cb);
    if (!*pText)
        return cs_.Done(E_OUTOFMEMORY);
    memcpy(*pText, (LPCWSTR)t, cb);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetColumnWidth(int nCol, int nWidth)
{
    ENTER("IHeaderCtrl", "SetColumnWidth", Fmt("col=%d width=%d", nCol, nWidth));
    HRESULT hr = ViewOnly("IHeaderCtrl::SetColumnWidth");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (nCol < 0 || (size_t)nCol >= m_pView->m_Columns.GetCount() || (nWidth < 0 && nWidth != AUTO_WIDTH && nWidth != HIDE_COLUMN))
    {
        m_pHost->Violate("IHeaderCtrl::SetColumnWidth: column %d or width %d invalid", nCol, nWidth);
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_Columns[nCol].width = nWidth;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetColumnWidth(int nCol, int *pWidth)
{
    ENTER("IHeaderCtrl", "GetColumnWidth", Fmt("col=%d", nCol));
    HRESULT hr = ViewOnly("IHeaderCtrl::GetColumnWidth");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!pWidth || nCol < 0 || (size_t)nCol >= m_pView->m_Columns.GetCount())
    {
        m_pHost->Violate("IHeaderCtrl::GetColumnWidth: column %d or pointer invalid", nCol);
        return cs_.Done(E_INVALIDARG);
    }
    *pWidth = m_pView->m_Columns[nCol].width;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetChangeTimeOut(ULONG uTimeout)
{
    ENTER("IHeaderCtrl2", "SetChangeTimeOut", Fmt("timeout=%lu", uTimeout));
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetColumnFilter(UINT nColumn, DWORD dwType, MMC_FILTERDATA *pFilterData)
{
    ENTER("IHeaderCtrl2", "SetColumnFilter", Fmt("col=%u type=%lu", nColumn, dwType));
    return cs_.Done(S_OK);              /* filters are not modelled */
}

STDMETHODIMP CFakeConsole::GetColumnFilter(UINT nColumn, DWORD *pdwType, MMC_FILTERDATA *pFilterData)
{
    ENTER("IHeaderCtrl2", "GetColumnFilter", Fmt("col=%u", nColumn));
    return cs_.Done(S_OK);
}

/* ---- IResultData ---- */

BOOL CFakeConsole::ItemSlot(HRESULTITEM id, UINT *pSlot)
{
    ULONG_PTR v = (ULONG_PTR)id;
    if (!m_pView || !v || v > m_pView->m_Items.GetCount() || !m_pView->m_Items[v - 1].inUse)
        return FALSE;
    *pSlot = (UINT)(v - 1);
    return TRUE;
}

STDMETHODIMP CFakeConsole::InsertItem(RESULTDATAITEM *item)
{
    ENTER("IResultData", "InsertItem", Fmt("mask=0x%lX str=%s lParam=%ld", item ? (unsigned long)item->mask : 0,
          item ? (const char *)Narrow((item->mask & RDI_STR) ? item->str : NULL) : "", item ? (long)item->lParam : 0));
    HRESULT hr = ViewOnly("IResultData::InsertItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!item)
        return cs_.Done(E_POINTER);
    if (item->bScopeItem)
    {
        m_pHost->Violate("IResultData::InsertItem: bScopeItem is for the items MMC adds itself");
        return cs_.Done(E_INVALIDARG);
    }
    if ((item->mask & RDI_STR) && !item->str)
    {
        m_pHost->Violate("IResultData::InsertItem: RDI_STR with a NULL string");
        return cs_.Done(E_INVALIDARG);
    }

    size_t i = m_pView->m_Items.AddEmpty();
    FAKERESULTITEM &r = m_pView->m_Items[i];
    r.inUse = TRUE;
    r.gen = 1;
    r.strCallback = FALSE;
    r.imageCallback = FALSE;
    r.image = -1;
    r.state = 0;
    r.lParam = 0;
    r.indent = 0;
    if (item->mask & RDI_STR)
    {
        if (item->str == (LPOLESTR)-1)
            r.strCallback = TRUE;
        else
            r.str = item->str;
    }
    if (item->mask & RDI_IMAGE)
    {
        if (item->nImage == MMC_IMAGECALLBACK)
            r.imageCallback = TRUE;
        else
            r.image = item->nImage;
    }
    if (item->mask & RDI_STATE)
        r.state = item->nState;
    if (item->mask & RDI_PARAM)
        r.lParam = item->lParam;
    if (item->mask & RDI_INDENT)
        r.indent = item->iIndent;
    item->itemID = (HRESULTITEM)(i + 1);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::DeleteItem(HRESULTITEM itemID, int nCol)
{
    ENTER("IResultData", "DeleteItem", Fmt("item=0x%lX col=%d", (long)itemID, nCol));
    HRESULT hr = ViewOnly("IResultData::DeleteItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    UINT slot;
    if (nCol != 0 || !ItemSlot(itemID, &slot))
    {
        m_pHost->Violate("IResultData::DeleteItem: item 0x%lX column %d invalid", (long)itemID, nCol);
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_Items[slot].inUse = FALSE;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::FindItemByLParam(LPARAM lParam, HRESULTITEM *pItemID)
{
    ENTER("IResultData", "FindItemByLParam", Fmt("lParam=%ld", (long)lParam));
    HRESULT hr = ViewOnly("IResultData::FindItemByLParam");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!pItemID)
        return cs_.Done(E_POINTER);
    *pItemID = 0;
    UINT slot;
    if (FAILED(m_pView->FindItemByParam(lParam, &slot)))
        return cs_.Done(E_FAIL);
    *pItemID = (HRESULTITEM)(slot + 1);
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::DeleteAllRsltItems()
{
    ENTER("IResultData", "DeleteAllRsltItems", CAtlStringA(""));
    HRESULT hr = ViewOnly("IResultData::DeleteAllRsltItems");
    if (FAILED(hr))
        return cs_.Done(hr);
    for (size_t i = 0; i < m_pView->m_Items.GetCount(); i++)
        m_pView->m_Items[i].inUse = FALSE;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetItem(RESULTDATAITEM *item)
{
    ENTER("IResultData", "SetItem", Fmt("mask=0x%lX item=0x%lX", item ? (unsigned long)item->mask : 0, item ? (long)item->itemID : 0));
    HRESULT hr = ViewOnly("IResultData::SetItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!item)
        return cs_.Done(E_POINTER);
    UINT slot;
    if (!ItemSlot(item->itemID, &slot))
    {
        m_pHost->Violate("IResultData::SetItem: item 0x%lX is not a valid result item", (long)item->itemID);
        return cs_.Done(E_INVALIDARG);
    }
    FAKERESULTITEM &r = m_pView->m_Items[slot];
    if ((item->mask & RDI_STR) && item->nCol == 0)
    {
        if (!item->str)
        {
            m_pHost->Violate("IResultData::SetItem: RDI_STR with a NULL string");
            return cs_.Done(E_INVALIDARG);
        }
        r.strCallback = item->str == (LPOLESTR)-1;
        if (!r.strCallback)
            r.str = item->str;
    }
    if (item->mask & RDI_IMAGE)
    {
        r.imageCallback = item->nImage == MMC_IMAGECALLBACK;
        r.image = r.imageCallback ? -1 : item->nImage;
    }
    if (item->mask & RDI_STATE)
        r.state = item->nState;
    if (item->mask & RDI_PARAM)
        r.lParam = item->lParam;
    if (item->mask & RDI_INDENT)
        r.indent = item->iIndent;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetItem(RESULTDATAITEM *item)
{
    ENTER("IResultData", "GetItem", Fmt("mask=0x%lX item=0x%lX", item ? (unsigned long)item->mask : 0, item ? (long)item->itemID : 0));
    HRESULT hr = ViewOnly("IResultData::GetItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!item)
        return cs_.Done(E_POINTER);
    UINT slot;
    if (!ItemSlot(item->itemID, &slot))
    {
        m_pHost->Violate("IResultData::GetItem: item 0x%lX is not a valid result item", (long)item->itemID);
        return cs_.Done(E_INVALIDARG);
    }
    FAKERESULTITEM &r = m_pView->m_Items[slot];
    if (item->mask & RDI_STR)
        item->str = r.strCallback ? (LPOLESTR)-1 : (LPOLESTR)(LPCWSTR)r.str;
    if (item->mask & RDI_IMAGE)
        item->nImage = r.imageCallback ? MMC_IMAGECALLBACK : r.image;
    if (item->mask & RDI_STATE)
        item->nState = r.state;
    if (item->mask & RDI_PARAM)
        item->lParam = r.lParam;
    if (item->mask & RDI_INDENT)
        item->iIndent = r.indent;
    item->nIndex = (int)slot;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetNextItem(RESULTDATAITEM *item)
{
    ENTER("IResultData", "GetNextItem", Fmt("index=%d mask=0x%lX", item ? item->nIndex : 0, item ? (unsigned long)item->mask : 0));
    HRESULT hr = ViewOnly("IResultData::GetNextItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!item)
        return cs_.Done(E_POINTER);
    /* the next item after nIndex (-1 = from the start) whose state has the bits asked for in nState;
     * with none left: nIndex = -1, itemID = 0, S_OK (host choice, the documentation does not say) */
    for (int i = item->nIndex + 1; i >= 0 && (size_t)i < m_pView->m_Items.GetCount(); i++)
    {
        FAKERESULTITEM &r = m_pView->m_Items[i];
        if (!r.inUse)
            continue;
        if ((item->mask & RDI_STATE) && item->nState && (r.state & item->nState) != item->nState)
            continue;
        item->nIndex = i;
        item->itemID = (HRESULTITEM)(i + 1);
        item->lParam = r.lParam;
        item->nState = r.state;
        return cs_.Done(S_OK);
    }
    item->nIndex = -1;
    item->itemID = 0;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::ModifyItemState(int nIndex, HRESULTITEM itemID, UINT uAdd, UINT uRemove)
{
    ENTER("IResultData", "ModifyItemState", Fmt("index=%d item=0x%lX add=0x%X remove=0x%X", nIndex, (long)itemID, uAdd, uRemove));
    HRESULT hr = ViewOnly("IResultData::ModifyItemState");
    if (FAILED(hr))
        return cs_.Done(hr);
    UINT slot;
    if (itemID)
    {
        if (!ItemSlot(itemID, &slot))
        {
            m_pHost->Violate("IResultData::ModifyItemState: item 0x%lX is not a valid result item", (long)itemID);
            return cs_.Done(E_INVALIDARG);
        }
    }
    else
    {
        if (nIndex < 0 || (size_t)nIndex >= m_pView->m_Items.GetCount() || !m_pView->m_Items[nIndex].inUse)
        {
            m_pHost->Violate("IResultData::ModifyItemState: no item at index %d", nIndex);
            return cs_.Done(E_INVALIDARG);
        }
        slot = (UINT)nIndex;
    }
    m_pView->m_Items[slot].state = (m_pView->m_Items[slot].state | uAdd) & ~uRemove;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::ModifyViewStyle(MMC_RESULT_VIEW_STYLE add, MMC_RESULT_VIEW_STYLE remove)
{
    ENTER("IResultData", "ModifyViewStyle", Fmt("add=0x%X remove=0x%X", add, remove));
    return cs_.Done(ViewOnly("IResultData::ModifyViewStyle"));
}

STDMETHODIMP CFakeConsole::SetViewMode(long lViewMode)
{
    ENTER("IResultData", "SetViewMode", Fmt("mode=%ld", lViewMode));
    HRESULT hr = ViewOnly("IResultData::SetViewMode");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (lViewMode < MMCLV_VIEWSTYLE_ICON || lViewMode > MMCLV_VIEWSTYLE_LIST)
    {
        m_pHost->Violate("IResultData::SetViewMode: %ld is not one of the four view styles", lViewMode);
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_ViewMode = lViewMode;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::GetViewMode(long *lViewMode)
{
    ENTER("IResultData", "GetViewMode", CAtlStringA(""));
    HRESULT hr = ViewOnly("IResultData::GetViewMode");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (!lViewMode)
        return cs_.Done(E_POINTER);
    *lViewMode = m_pView->m_ViewMode;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::UpdateItem(HRESULTITEM itemID)
{
    ENTER("IResultData", "UpdateItem", Fmt("item=0x%lX", (long)itemID));
    HRESULT hr = ViewOnly("IResultData::UpdateItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    UINT slot;
    if (!ItemSlot(itemID, &slot))
    {
        m_pHost->Violate("IResultData::UpdateItem: item 0x%lX is not a valid result item", (long)itemID);
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::Sort(int nColumn, DWORD dwSortOptions, LPARAM lUserParam)
{
    ENTER("IResultData", "Sort", Fmt("col=%d options=0x%lX", nColumn, dwSortOptions));
    HRESULT hr = ViewOnly("IResultData::Sort");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (nColumn < 0 || (size_t)nColumn >= m_pView->m_Columns.GetCount())
    {
        m_pHost->Violate("IResultData::Sort: column %d, the view has %u", nColumn, (unsigned)m_pView->m_Columns.GetCount());
        return cs_.Done(E_INVALIDARG);
    }
    m_pView->m_SortColumn = nColumn;        /* recorded; the items are not reordered by the mini-host */
    m_pView->m_SortOptions = dwSortOptions;
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetDescBarText(LPOLESTR DescText)
{
    ENTER("IResultData", "SetDescBarText", Fmt("text=%s", (const char *)Narrow(DescText)));
    HRESULT hr = ViewOnly("IResultData::SetDescBarText");
    if (FAILED(hr))
        return cs_.Done(hr);
    m_pView->m_DescBar = DescText ? DescText : L"";
    return cs_.Done(S_OK);
}

STDMETHODIMP CFakeConsole::SetItemCount(int nItemCount, DWORD dwOptions)
{
    ENTER("IResultData", "SetItemCount", Fmt("count=%d options=0x%lX", nItemCount, dwOptions));
    HRESULT hr = ViewOnly("IResultData::SetItemCount");
    if (FAILED(hr))
        return cs_.Done(hr);
    if (nItemCount < 0 || !(m_pView->m_ViewOptions & MMC_VIEW_OPTIONS_OWNERDATALIST))
    {
        m_pHost->Violate("IResultData::SetItemCount: %d items, and the view is %sa virtual list", nItemCount,
                         (m_pView->m_ViewOptions & MMC_VIEW_OPTIONS_OWNERDATALIST) ? "" : "not ");
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(S_OK);              /* virtual lists are a later stage */
}

STDMETHODIMP CFakeConsole::RenameResultItem(HRESULTITEM itemID)
{
    ENTER("IResultData2", "RenameResultItem", Fmt("item=0x%lX", (long)itemID));
    HRESULT hr = ViewOnly("IResultData2::RenameResultItem");
    if (FAILED(hr))
        return cs_.Done(hr);
    UINT slot;
    if (!ItemSlot(itemID, &slot))
    {
        m_pHost->Violate("IResultData2::RenameResultItem: item 0x%lX is not a valid result item", (long)itemID);
        return cs_.Done(E_INVALIDARG);
    }
    return cs_.Done(S_OK);
}

/* ------------------------------------------------------------------------------------------------
 * image lists and verbs
 * --------------------------------------------------------------------------------------------- */

STDMETHODIMP CFakeImageList::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IImageList))
    {
        *ppv = static_cast<IImageList *>(this);
        AddRef();
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP CFakeImageList::ImageListSetIcon(LONG_PTR *Icon, long nLoc)
{
    CCallScope cs(m_pHost, TRUE, "IImageList", m_which[0] == 's' ? "ImageListSetIcon(scope)" : "ImageListSetIcon(result)",
                  Fmt("loc=%ld", nLoc));
    if (!m_pHost)
        return cs.Done(E_UNEXPECTED);
    if (!m_pHost->CheckThread("IImageList::ImageListSetIcon"))
        return cs.Done(RPC_E_WRONG_THREAD);
    if (!Icon || nLoc < 0)
    {
        m_pHost->Violate("IImageList::ImageListSetIcon: icon or index %ld invalid", nLoc);
        return cs.Done(E_INVALIDARG);
    }
    if (nLoc + 1 > m_cIcons)
        m_cIcons = (int)nLoc + 1;
    return cs.Done(S_OK);
}

STDMETHODIMP CFakeImageList::ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, long nStartLoc, COLORREF cMask)
{
    CCallScope cs(m_pHost, TRUE, "IImageList", m_which[0] == 's' ? "ImageListSetStrip(scope)" : "ImageListSetStrip(result)",
                  Fmt("start=%ld", nStartLoc));
    if (!m_pHost)
        return cs.Done(E_UNEXPECTED);
    if (!m_pHost->CheckThread("IImageList::ImageListSetStrip"))
        return cs.Done(RPC_E_WRONG_THREAD);
    if (!BMapSm || !BMapLg || nStartLoc < 0)
    {
        m_pHost->Violate("IImageList::ImageListSetStrip: bitmaps or start index %ld invalid", nStartLoc);
        return cs.Done(E_INVALIDARG);
    }
    m_cStrips++;
    return cs.Done(S_OK);
}

STDMETHODIMP CFakeVerb::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IConsoleVerb))
    {
        *ppv = static_cast<IConsoleVerb *>(this);
        AddRef();
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP CFakeVerb::GetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL *pState)
{
    if (!m_pView || !pState)
        return m_pView ? E_POINTER : E_UNEXPECTED;
    CCallScope cs(m_pView->m_pHost, TRUE, "IConsoleVerb", "GetVerbState", Fmt("verb=0x%X state=0x%X", eCmdID, nState));
    int i = VerbIndex(eCmdID);
    if (i < 0 || !(nState == ENABLED || nState == CHECKED || nState == HIDDEN || nState == INDETERMINATE || nState == BUTTONPRESSED))
    {
        m_pView->m_pHost->Violate("IConsoleVerb::GetVerbState: verb 0x%X or state 0x%X is not defined", eCmdID, nState);
        return cs.Done(E_INVALIDARG);
    }
    *pState = (m_pView->m_Verbs[i] & nState) != 0;
    return cs.Done(S_OK);
}

STDMETHODIMP CFakeVerb::SetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL bState)
{
    if (!m_pView)
        return E_UNEXPECTED;
    CCallScope cs(m_pView->m_pHost, TRUE, "IConsoleVerb", "SetVerbState", Fmt("verb=0x%X state=0x%X value=%d", eCmdID, nState, bState));
    if (!m_pView->m_pHost->CheckThread("IConsoleVerb::SetVerbState"))
        return cs.Done(RPC_E_WRONG_THREAD);
    int i = VerbIndex(eCmdID);
    if (i < 0 || !(nState == ENABLED || nState == CHECKED || nState == HIDDEN || nState == INDETERMINATE || nState == BUTTONPRESSED))
    {
        m_pView->m_pHost->Violate("IConsoleVerb::SetVerbState: verb 0x%X or state 0x%X is not defined", eCmdID, nState);
        return cs.Done(E_INVALIDARG);
    }
    if (bState)
        m_pView->m_Verbs[i] |= nState;
    else
        m_pView->m_Verbs[i] &= ~(UINT)nState;
    return cs.Done(S_OK);
}

STDMETHODIMP CFakeVerb::SetDefaultVerb(MMC_CONSOLE_VERB eCmdID)
{
    if (!m_pView)
        return E_UNEXPECTED;
    CCallScope cs(m_pView->m_pHost, TRUE, "IConsoleVerb", "SetDefaultVerb", Fmt("verb=0x%X", eCmdID));
    if (eCmdID != MMC_VERB_NONE && VerbIndex(eCmdID) < 0)
    {
        m_pView->m_pHost->Violate("IConsoleVerb::SetDefaultVerb: verb 0x%X is not defined", eCmdID);
        return cs.Done(E_INVALIDARG);
    }
    m_pView->m_DefaultVerb = eCmdID;
    return cs.Done(S_OK);
}

STDMETHODIMP CFakeVerb::GetDefaultVerb(MMC_CONSOLE_VERB *peCmdID)
{
    if (!m_pView || !peCmdID)
        return m_pView ? E_POINTER : E_UNEXPECTED;
    *peCmdID = m_pView->m_DefaultVerb;
    return S_OK;
}
