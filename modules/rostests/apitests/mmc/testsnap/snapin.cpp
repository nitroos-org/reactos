/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: IComponentData, IComponent, ISnapinAbout, menus and persistence
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testsnap.h"
#include <stdlib.h>

/* ------------------------------------------------------------------------------------------------
 * logging proxy for IContextMenuCallback(2)
 * --------------------------------------------------------------------------------------------- */

class CLoggingCallback : public IContextMenuCallback2, public IContextMenuCallback
{
public:
    explicit CLoggingCallback(IContextMenuCallback *pReal) : m_cRef(1), m_pReal(pReal)
    {
        m_pReal->AddRef();
        m_pReal->QueryInterface(IID_IContextMenuCallback2, (void **)&m_pReal2);
        MmcModuleAddRef();
    }
    virtual ~CLoggingCallback()
    {
        m_pReal->Release();
        if (m_pReal2)
            m_pReal2->Release();
        MmcModuleRelease();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IContextMenuCallback))
            *ppv = static_cast<IContextMenuCallback *>(this);
        else if (IsEqualIID(riid, IID_IContextMenuCallback2) && m_pReal2)
            *ppv = static_cast<IContextMenuCallback2 *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    STDMETHODIMP AddItem(CONTEXTMENUITEM2 *pItem)
    {
        CLogScope ls(1, "IContextMenuCallback2::AddItem", Describe(pItem->strName, pItem->lCommandID, pItem->lInsertionPointID,
                                                                    pItem->fFlags, pItem->fSpecialFlags));
        return ls.Done(m_pReal2->AddItem(pItem));
    }
    STDMETHODIMP AddItem(CONTEXTMENUITEM *pItem)
    {
        CLogScope ls(1, "IContextMenuCallback::AddItem", Describe(pItem->strName, pItem->lCommandID, pItem->lInsertionPointID,
                                                                   pItem->fFlags, pItem->fSpecialFlags));
        return ls.Done(m_pReal->AddItem(pItem));
    }

private:
    static CAtlStringA Describe(LPCWSTR name, LONG cmd, LONG ip, LONG flags, LONG special)
    {
        return Fmt("name=%s cmd=%ld ip=0x%lX flags=0x%lX special=0x%lX", (const char *)Narrow(name), (long)cmd,
                   (unsigned long)ip, (unsigned long)flags, (unsigned long)special);
    }

    LONG                  m_cRef;
    IContextMenuCallback *m_pReal;
    IContextMenuCallback2 *m_pReal2 = NULL;
};

IContextMenuCallback *CreateLoggingCallback(IContextMenuCallback *pReal)
{
    CLoggingCallback *p = new CLoggingCallback(pReal);
    return p ? static_cast<IContextMenuCallback *>(p) : NULL;
}

/* ------------------------------------------------------------------------------------------------
 * what the host's console objects answer
 * --------------------------------------------------------------------------------------------- */

void LogConsoleInterfaces(IUnknown *pConsole, const char *who)
{
    static const struct { const char *name; const IID *iid; } s_Iids[] =
    {
        { "IConsole", &IID_IConsole }, { "IConsole2", &IID_IConsole2 }, { "IConsole3", &IID_IConsole3 },
        { "IConsoleNameSpace", &IID_IConsoleNameSpace }, { "IConsoleNameSpace2", &IID_IConsoleNameSpace2 },
        { "IHeaderCtrl", &IID_IHeaderCtrl }, { "IHeaderCtrl2", &IID_IHeaderCtrl2 },
        { "IResultData", &IID_IResultData }, { "IResultData2", &IID_IResultData2 },
        { "IConsoleVerb", &IID_IConsoleVerb }, { "IImageList", &IID_IImageList },
        { "IPropertySheetProvider", &IID_IPropertySheetProvider }, { "IToolbar", &IID_IToolbar },
        { "IControlbar", &IID_IControlbar }, { "IContextMenuProvider", &IID_IContextMenuProvider },
    };
    for (UINT i = 0; i < _countof(s_Iids); i++)
    {
        IUnknown *p = NULL;
        CLogScope ls(1, "IUnknown::QueryInterface", Fmt("on=%s iid=%s", who, s_Iids[i].name));
        HRESULT hr = pConsole->QueryInterface(*s_Iids[i].iid, (void **)&p);
        ls.Done(hr);
        if (p)
            p->Release();
    }
}

/* ------------------------------------------------------------------------------------------------
 * ISnapinAbout
 * --------------------------------------------------------------------------------------------- */

HRESULT CreateTestAbout(IUnknown *pOuter, REFIID riid, void **ppv)
{
    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    MMCABOUT_INFO info;
    ZeroMemory(&info, sizeof(info));
    info.pszDescription = L"A snap-in that runs scripts, for testing hosts and snap-in libraries.";
    info.pszProvider = L"NitroOS tests";
    info.pszVersion = L"1.0";
    return CMmcSnapinAbout::Create(&info, riid, ppv);
}

/* ------------------------------------------------------------------------------------------------
 * the data objects
 * --------------------------------------------------------------------------------------------- */

static HRESULT MakeDataObject(CTestSnapState *s, MMC_COOKIE cookie, DATA_OBJECT_TYPES type, IDataObject **ppDataObject)
{
    MMCDATAOBJECT_INFO info;
    ZeroMemory(&info, sizeof(info));
    info.cookie = cookie;
    info.type = type;
    info.snapinClsid = CLSID_MmcTestSnap;

    CAtlStringW name;
    if (cookie == 0 && type == CCT_SCOPE)
    {
        info.nodeType = NODETYPE_MmcTestRoot;
        name = s->m_script.Setting("name", MMCTESTSNAP_NAME);
    }
    else
    {
        COOKIEENTRY *e = s->FindCookie(cookie);
        if (!e)
            return E_UNEXPECTED;
        info.nodeType = e->kind == 2 ? NODETYPE_MmcTestItem : NODETYPE_MmcTestFolder;
        name = e->name;
    }
    info.pszDisplayName = name;

    CMmcDataObject *p;
    HRESULT hr = CMmcDataObject::Create(&info, &p);
    if (SUCCEEDED(hr))
        *ppDataObject = p;
    return hr;
}

/* the event number is carried in HOOKCTX; MMCN_ values do not overlap menu command ids */
static void RunNotifyHook(CTestSnapState *s, COMPPTRS *comp, const char *hook, MMC_NOTIFY_TYPE event, IDataObject *pdo,
                          LPARAM arg, LPARAM param)
{
    HOOKCTX ctx(s, comp);
    ctx.event = event;
    ctx.arg = arg;
    ctx.param = param;
    CMmcDataObject *p = CMmcDataObject::FromDataObject(pdo);
    ctx.cookie = p ? p->Cookie() : -1000;
    s->RunHook(hook, ctx);
}

/* ------------------------------------------------------------------------------------------------
 * IComponent
 * --------------------------------------------------------------------------------------------- */

class CTestComponent : public IComponent2, public IExtendContextMenu
{
public:
    explicit CTestComponent(CTestSnapState *pState) : m_cRef(1), m_pState(pState)
    {
        InterlockedIncrement(&m_pState->m_cRef);
        MmcModuleAddRef();
    }
    virtual ~CTestComponent()
    {
        ReleaseState(m_pState);
        MmcModuleRelease();
    }

    static void ReleaseState(CTestSnapState *s)
    {
        if (!InterlockedDecrement(&s->m_cRef))
            delete s;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IComponent))
            *ppv = static_cast<IComponent *>(static_cast<IComponent2 *>(this));
        else if (IsEqualIID(riid, IID_IExtendContextMenu))
            *ppv = static_cast<IExtendContextMenu *>(this);
        else if (IsEqualIID(riid, IID_IComponent2) && !lstrcmpW(m_pState->m_script.Setting("view.v2", L"0"), L"1"))
            *ppv = static_cast<IComponent2 *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    /* IComponent */
    STDMETHODIMP Initialize(LPCONSOLE lpConsole)
    {
        CLogScope ls(0, "IComponent::Initialize", CAtlStringA(""));
        if (!lpConsole)
            return ls.Done(E_POINTER);
        lpConsole->QueryInterface(IID_IConsole2, (void **)&m_ptrs.pConsole);
        LogConsoleInterfaces(lpConsole, "view-console");
        lpConsole->QueryInterface(IID_IHeaderCtrl2, (void **)&m_ptrs.pHeader);
        lpConsole->QueryInterface(IID_IResultData2, (void **)&m_ptrs.pResult);

        /* as the documented samples do: the header control is handed back to the console */
        if (m_ptrs.pHeader)
        {
            CLogScope ls2(1, "IConsole::SetHeader", CAtlStringA(""));
            ls2.Done(lpConsole->SetHeader(m_ptrs.pHeader));
        }
        {
            CLogScope ls2(1, "IConsole::QueryResultImageList", CAtlStringA(""));
            ls2.Done(lpConsole->QueryResultImageList(&m_ptrs.pImages));
        }
        {
            CLogScope ls2(1, "IConsole::QueryConsoleVerb", CAtlStringA(""));
            ls2.Done(lpConsole->QueryConsoleVerb(&m_ptrs.pVerb));
        }
        if (m_pState->m_bScriptLoaded)
        {
            HOOKCTX ctx(m_pState, &m_ptrs);
            m_pState->RunHook("comp.initialize", ctx);
        }
        return ls.Done(S_OK);
    }

    STDMETHODIMP Notify(LPDATAOBJECT lpDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param)
    {
        CLogScope ls(0, "IComponent::Notify", Fmt("event=%s arg=0x%lX param=0x%lX dobj=%s", EventName(event), (long)arg,
                                                 (long)param, (const char *)DescribeDataObject(lpDataObject)));
        if (event == MMCN_INITOCX)
        {
            /* param is the IUnknown of the control: ask it for the interface the test control answers */
            IUnknown *pUnk = (IUnknown *)param;
            IUnknown *pCtl = NULL;
            HRESULT hrQi = pUnk ? pUnk->QueryInterface(IID_IUnknown, (void **)&pCtl) : E_POINTER;
            g_Log.Note(Fmt("MMCN_INITOCX control unknown %s (0x%08lX)", SUCCEEDED(hrQi) ? "usable" : "NOT usable", (unsigned long)hrQi));
            if (pCtl)
                pCtl->Release();
        }
        RunNotifyHook(m_pState, &m_ptrs, "comp.notify", event, lpDataObject, arg, param);
        return ls.Done(S_OK);
    }

    STDMETHODIMP Destroy(MMC_COOKIE cookie)
    {
        CLogScope ls(0, "IComponent::Destroy", Fmt("cookie=%ld", (long)cookie));
        if (m_pState->m_bScriptLoaded)
        {
            HOOKCTX ctx(m_pState, &m_ptrs);
            m_pState->RunHook("comp.destroy", ctx);
        }
        m_ptrs.pVerb.Release();
        m_ptrs.pImages.Release();
        m_ptrs.pResult.Release();
        m_ptrs.pHeader.Release();
        m_ptrs.pConsole.Release();
        return ls.Done(S_OK);
    }

    STDMETHODIMP QueryDataObject(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, LPDATAOBJECT *ppDataObject)
    {
        CLogScope ls(0, "IComponent::QueryDataObject", Fmt("cookie=%ld type=0x%X", (long)cookie, (unsigned)type));
        if (!ppDataObject)
            return ls.Done(E_POINTER);
        *ppDataObject = NULL;
        return ls.Done(MakeDataObject(m_pState, cookie, type, ppDataObject));
    }

    STDMETHODIMP GetResultViewType(MMC_COOKIE cookie, LPOLESTR *ppViewType, long *pViewOptions)
    {
        CLogScope ls(0, "IComponent::GetResultViewType", Fmt("cookie=%ld", (long)cookie));
        if (!ppViewType || !pViewOptions)
            return ls.Done(E_POINTER);
        *ppViewType = NULL;
        *pViewOptions = (long)wcstol(m_pState->m_script.Setting("view.options", L"0"), NULL, 0);
        CAtlStringW type = m_pState->m_script.Setting("view.type", L"list");

        LPCWSTR pszText = NULL;
        WCHAR szClsid[40];
        if (!lstrcmpiW(type, L"ocx"))
        {
            StringFromGUID2(CLSID_MmcTestControl, szClsid, _countof(szClsid));
            pszText = szClsid;
        }
        else if (!lstrcmpiW(type, L"html"))
        {
            pszText = m_pState->m_script.Setting("view.url", L"about:blank");
        }
        if (!pszText)
            return ls.Done(S_FALSE, CAtlStringA("view=list"));      /* S_FALSE: the standard list view */

        SIZE_T cb = (lstrlenW(pszText) + 1) * sizeof(WCHAR);
        *ppViewType = (LPOLESTR)CoTaskMemAlloc(cb);
        if (!*ppViewType)
            return ls.Done(E_OUTOFMEMORY);
        memcpy(*ppViewType, pszText, cb);
        return ls.Done(S_OK, Fmt("view=%s options=0x%lX", (const char *)Narrow(pszText), *pViewOptions));
    }

    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *pResultDataItem)
    {
        CLogScope ls(0, "IComponent::GetDisplayInfo", Fmt("mask=0x%lX col=%d lParam=%ld scope=%d",
                     (unsigned long)pResultDataItem->mask, pResultDataItem->nCol, (long)pResultDataItem->lParam,
                     pResultDataItem->bScopeItem));
        COOKIEENTRY *e = m_pState->FindCookie(pResultDataItem->lParam);
        if (!e && pResultDataItem->lParam == 0)
        {
            m_pState->m_tmp = m_pState->m_script.Setting("name", MMCTESTSNAP_NAME);
            if (pResultDataItem->mask & RDI_STR)
                pResultDataItem->str = (LPOLESTR)(LPCWSTR)m_pState->m_tmp;
            return ls.Done(S_OK);
        }
        if (!e)
            return ls.Done(E_UNEXPECTED);
        if (pResultDataItem->mask & RDI_STR)
        {
            if (pResultDataItem->nCol == 0)
                pResultDataItem->str = (LPOLESTR)(LPCWSTR)e->name;
            else if (pResultDataItem->nCol <= 4)
                pResultDataItem->str = (LPOLESTR)(LPCWSTR)e->cols[pResultDataItem->nCol - 1];
        }
        if (pResultDataItem->mask & RDI_IMAGE)
            pResultDataItem->nImage = 0;
        return ls.Done(S_OK);
    }

    STDMETHODIMP CompareObjects(LPDATAOBJECT lpDataObjectA, LPDATAOBJECT lpDataObjectB)
    {
        CLogScope ls(0, "IComponent::CompareObjects", CAtlStringA(""));
        CMmcDataObject *a = CMmcDataObject::FromDataObject(lpDataObjectA), *b = CMmcDataObject::FromDataObject(lpDataObjectB);
        if (!a || !b)
            return ls.Done(E_INVALIDARG);
        return ls.Done(a->Cookie() == b->Cookie() && a->Type() == b->Type() ? S_OK : S_FALSE);
    }

    /* IComponent2 (offered when the script sets view.v2=1) */
    STDMETHODIMP QueryDispatch(MMC_COOKIE, DATA_OBJECT_TYPES, IDispatch **ppDispatch)
    {
        CLogScope ls(0, "IComponent2::QueryDispatch", CAtlStringA(""));
        *ppDispatch = NULL;
        return ls.Done(E_NOTIMPL);
    }

    STDMETHODIMP GetResultViewType2(MMC_COOKIE cookie, RESULT_VIEW_TYPE_INFO *pResultViewType)
    {
        CLogScope ls(0, "IComponent2::GetResultViewType2", Fmt("cookie=%ld", (long)cookie));
        CAtlStringW type = m_pState->m_script.Setting("view.type", L"list");
        ZeroMemory(pResultViewType, sizeof(*pResultViewType));
        pResultViewType->dwMiscOptions = (DWORD)wcstol(m_pState->m_script.Setting("view.options", L"0"), NULL, 0);
        if (!lstrcmpiW(type, L"html"))
        {
            CAtlStringW url = m_pState->m_script.Setting("view.url", L"about:blank");
            pResultViewType->eViewType = MMC_VIEW_TYPE_HTML;
            pResultViewType->pstrURL = (LPOLESTR)CoTaskMemAlloc((url.GetLength() + 1) * sizeof(WCHAR));
            if (pResultViewType->pstrURL)
                lstrcpyW(pResultViewType->pstrURL, url);
        }
        else if (!lstrcmpiW(type, L"ocx"))
        {
            pResultViewType->eViewType = MMC_VIEW_TYPE_OCX;
            /* an OCX view by CLSID: the control is created by the host */
            return ls.Done(E_NOTIMPL, CAtlStringA("view=ocx (use GetResultViewType)"));
        }
        else
        {
            pResultViewType->eViewType = MMC_VIEW_TYPE_LIST;
        }
        return ls.Done(S_OK, Fmt("type=%d", pResultViewType->eViewType));
    }

    STDMETHODIMP RestoreResultView(MMC_COOKIE, RESULT_VIEW_TYPE_INFO *)
    {
        CLogScope ls(0, "IComponent2::RestoreResultView", CAtlStringA(""));
        return ls.Done(E_NOTIMPL);
    }

    /* IExtendContextMenu */
    STDMETHODIMP AddMenuItems(LPDATAOBJECT piDataObject, IContextMenuCallback *piCallback, long *pInsertionAllowed)
    {
        CLogScope ls(0, "IExtendContextMenu::AddMenuItems", Fmt("dobj=%s allowed=0x%lX", (const char *)DescribeDataObject(piDataObject),
                                                               pInsertionAllowed ? *pInsertionAllowed : 0));
        if (!piCallback || !pInsertionAllowed)
            return ls.Done(E_POINTER);
        HOOKCTX ctx(m_pState, &m_ptrs);
        CMmcDataObject *p = CMmcDataObject::FromDataObject(piDataObject);
        ctx.cookie = p ? p->Cookie() : -1000;
        ctx.pMenuCallback = piCallback;
        ctx.pInsertionAllowed = pInsertionAllowed;
        m_pState->RunMenuHook("menu.add", ctx);
        return ls.Done(S_OK);
    }

    STDMETHODIMP Command(long lCommandID, LPDATAOBJECT piDataObject)
    {
        CLogScope ls(0, "IExtendContextMenu::Command", Fmt("cmd=%ld dobj=%s", lCommandID, (const char *)DescribeDataObject(piDataObject)));
        HOOKCTX ctx(m_pState, &m_ptrs);
        ctx.cmd = lCommandID;
        CMmcDataObject *p = CMmcDataObject::FromDataObject(piDataObject);
        ctx.cookie = p ? p->Cookie() : -1000;
        m_pState->RunHook("menu.command", ctx);
        return ls.Done(S_OK);
    }

private:
    LONG             m_cRef;
    CTestSnapState  *m_pState;
    COMPPTRS         m_ptrs;
};

/* ------------------------------------------------------------------------------------------------
 * IComponentData
 * --------------------------------------------------------------------------------------------- */

extern "C" LONG WINAPI MmcTestSnapObjectCount(void)
{
    return MmcModuleCount();
}

class CTestComponentData : public IComponentData, public IExtendContextMenu, public IPersistStreamInit
{
public:
    CTestComponentData() : m_cRef(1)
    {
        m_pState = new CTestSnapState();
        MmcModuleAddRef();
    }
    virtual ~CTestComponentData()
    {
        g_Log.Note(CAtlStringA("component data object destroyed"));
        CTestComponent::ReleaseState(m_pState);
        MmcModuleRelease();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IComponentData))
            *ppv = static_cast<IComponentData *>(this);
        else if (IsEqualIID(riid, IID_IExtendContextMenu))
            *ppv = static_cast<IExtendContextMenu *>(this);
        else if (IsEqualIID(riid, IID_IPersistStreamInit) || IsEqualIID(riid, IID_IPersistStream) || IsEqualIID(riid, IID_IPersist))
            *ppv = static_cast<IPersistStreamInit *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    /* IComponentData */
    STDMETHODIMP Initialize(LPUNKNOWN pUnknown)
    {
        CLogScope ls(0, "IComponentData::Initialize", CAtlStringA(""));
        if (!pUnknown)
            return ls.Done(E_POINTER);
        pUnknown->QueryInterface(IID_IConsole2, (void **)&m_pState->m_pConsole);
        pUnknown->QueryInterface(IID_IConsoleNameSpace2, (void **)&m_pState->m_pNs);
        LogConsoleInterfaces(pUnknown, "scope-console");
        if (m_pState->m_pConsole)
        {
            CComPtr<IImageList> pList;
            CLogScope ls2(1, "IConsole::QueryScopeImageList", CAtlStringA(""));
            ls2.Done(m_pState->m_pConsole->QueryScopeImageList(&pList));
        }
        m_pState->m_bInitialized = TRUE;
        m_pState->MaybeRunInitHook();
        return ls.Done(S_OK);
    }

    STDMETHODIMP CreateComponent(LPCOMPONENT *ppComponent)
    {
        CLogScope ls(0, "IComponentData::CreateComponent", CAtlStringA(""));
        if (!ppComponent)
            return ls.Done(E_POINTER);
        *ppComponent = new CTestComponent(m_pState);
        return ls.Done(*ppComponent ? S_OK : E_OUTOFMEMORY);
    }

    STDMETHODIMP Notify(LPDATAOBJECT lpDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param)
    {
        CLogScope ls(0, "IComponentData::Notify", Fmt("event=%s arg=0x%lX param=0x%lX dobj=%s", EventName(event), (long)arg,
                                                     (long)param, (const char *)DescribeDataObject(lpDataObject)));
        /* the static node's handle arrives with the first notification for cookie 0 */
        CMmcDataObject *p = CMmcDataObject::FromDataObject(lpDataObject);
        if (p && p->Cookie() == 0 && (event == MMCN_EXPAND || event == MMCN_PRELOAD) && param)
            m_pState->m_hRoot = (HSCOPEITEM)param;
        RunNotifyHook(m_pState, NULL, "cd.notify", event, lpDataObject, arg, param);
        return ls.Done(S_OK);
    }

    STDMETHODIMP Destroy()
    {
        CLogScope ls(0, "IComponentData::Destroy", CAtlStringA(""));
        if (m_pState->m_bScriptLoaded)
        {
            HOOKCTX ctx(m_pState, NULL);
            m_pState->RunHook("cd.destroy", ctx);
        }
        m_pState->m_pNs.Release();
        m_pState->m_pConsole.Release();
        return ls.Done(S_OK);
    }

    STDMETHODIMP QueryDataObject(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, LPDATAOBJECT *ppDataObject)
    {
        CLogScope ls(0, "IComponentData::QueryDataObject", Fmt("cookie=%ld type=0x%X", (long)cookie, (unsigned)type));
        if (!ppDataObject)
            return ls.Done(E_POINTER);
        *ppDataObject = NULL;
        return ls.Done(MakeDataObject(m_pState, cookie, type, ppDataObject));
    }

    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM *pScopeDataItem)
    {
        CLogScope ls(0, "IComponentData::GetDisplayInfo", Fmt("mask=0x%lX id=0x%lX cookie=%ld", (unsigned long)pScopeDataItem->mask,
                                                              (long)pScopeDataItem->ID, (long)pScopeDataItem->lParam));
        if (pScopeDataItem->lParam == 0 && pScopeDataItem->ID && !m_pState->m_hRoot)
            m_pState->m_hRoot = pScopeDataItem->ID;
        CAtlStringW &s_Name = m_pState->m_tmp;     /* valid until the next call, as the documentation allows */
        if (pScopeDataItem->lParam == 0)
        {
            s_Name = m_pState->m_script.Setting("name", MMCTESTSNAP_NAME);
        }
        else
        {
            COOKIEENTRY *e = m_pState->FindCookie(pScopeDataItem->lParam);
            if (!e)
                return ls.Done(E_UNEXPECTED);
            s_Name = e->name;
        }
        if (pScopeDataItem->mask & SDI_STR)
            pScopeDataItem->displayname = (LPOLESTR)(LPCWSTR)s_Name;
        return ls.Done(S_OK);
    }

    STDMETHODIMP CompareObjects(LPDATAOBJECT lpDataObjectA, LPDATAOBJECT lpDataObjectB)
    {
        CLogScope ls(0, "IComponentData::CompareObjects", CAtlStringA(""));
        CMmcDataObject *a = CMmcDataObject::FromDataObject(lpDataObjectA), *b = CMmcDataObject::FromDataObject(lpDataObjectB);
        if (!a || !b)
            return ls.Done(E_INVALIDARG);
        return ls.Done(a->Cookie() == b->Cookie() && a->Type() == b->Type() ? S_OK : S_FALSE);
    }

    /* IExtendContextMenu */
    STDMETHODIMP AddMenuItems(LPDATAOBJECT piDataObject, IContextMenuCallback *piCallback, long *pInsertionAllowed)
    {
        CLogScope ls(0, "IExtendContextMenu::AddMenuItems", Fmt("dobj=%s allowed=0x%lX", (const char *)DescribeDataObject(piDataObject),
                                                               pInsertionAllowed ? *pInsertionAllowed : 0));
        if (!piCallback || !pInsertionAllowed)
            return ls.Done(E_POINTER);
        HOOKCTX ctx(m_pState, NULL);
        CMmcDataObject *p = CMmcDataObject::FromDataObject(piDataObject);
        ctx.cookie = p ? p->Cookie() : -1000;
        ctx.pMenuCallback = piCallback;
        ctx.pInsertionAllowed = pInsertionAllowed;
        m_pState->RunMenuHook("menu.add", ctx);
        return ls.Done(S_OK);
    }

    STDMETHODIMP Command(long lCommandID, LPDATAOBJECT piDataObject)
    {
        CLogScope ls(0, "IExtendContextMenu::Command", Fmt("cmd=%ld dobj=%s", lCommandID, (const char *)DescribeDataObject(piDataObject)));
        HOOKCTX ctx(m_pState, NULL);
        ctx.cmd = lCommandID;
        CMmcDataObject *p = CMmcDataObject::FromDataObject(piDataObject);
        ctx.cookie = p ? p->Cookie() : -1000;
        m_pState->RunHook("menu.command", ctx);
        return ls.Done(S_OK);
    }

    /* IPersist, IPersistStream, IPersistStreamInit */
    STDMETHODIMP GetClassID(CLSID *pClassID)
    {
        if (!pClassID)
            return E_POINTER;
        *pClassID = CLSID_MmcTestSnap;
        return S_OK;
    }

    STDMETHODIMP IsDirty()
    {
        CLogScope ls(0, "IPersistStreamInit::IsDirty", CAtlStringA(""));
        return ls.Done(m_pState->m_bDirty ? S_OK : S_FALSE);
    }

    STDMETHODIMP Load(LPSTREAM pStm)
    {
        CLogScope ls(0, "IPersistStreamInit::Load", CAtlStringA(""));
        if (!pStm)
            return ls.Done(E_POINTER);
        char buf[4096];
        UINT total = 0;
        for (;;)
        {
            ULONG cb = 0;
            HRESULT hr = pStm->Read(buf + total, sizeof(buf) - 1 - total, &cb);
            if (FAILED(hr))
                return ls.Done(hr);
            if (!cb)
                break;
            total += cb;
            if (total >= sizeof(buf) - 1)
                break;
        }
        buf[total] = '\0';
        m_pState->m_bDirty = FALSE;
        return ls.Done(m_pState->LoadText(buf, total), Fmt("bytes=%u", total));
    }

    STDMETHODIMP Save(LPSTREAM pStm, BOOL fClearDirty)
    {
        CLogScope ls(0, "IPersistStreamInit::Save", Fmt("clearDirty=%d", fClearDirty));
        if (!pStm)
            return ls.Done(E_POINTER);
        if (m_pState->m_bScriptLoaded)
        {
            HOOKCTX ctx(m_pState, NULL);
            m_pState->RunHook("persist.save", ctx);
        }
        CAtlStringA text = m_pState->SaveText();
        ULONG cb = 0;
        HRESULT hr = pStm->Write((const char *)text, text.GetLength(), &cb);
        if (SUCCEEDED(hr) && fClearDirty)
            m_pState->m_bDirty = FALSE;
        return ls.Done(hr, Fmt("bytes=%u", (unsigned)cb));
    }

    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *pcbSize)
    {
        if (!pcbSize)
            return E_POINTER;
        pcbSize->QuadPart = 4096;
        return S_OK;
    }

    STDMETHODIMP InitNew()
    {
        CLogScope ls(0, "IPersistStreamInit::InitNew", CAtlStringA(""));
        return ls.Done(m_pState->InitNewFromEnvironment());
    }

private:
    LONG             m_cRef;
    CTestSnapState  *m_pState;
};

HRESULT CreateTestComponentData(IUnknown *pOuter, REFIID riid, void **ppv)
{
    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    CTestComponentData *p = new CTestComponentData();
    if (!p)
        return E_OUTOFMEMORY;
    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}
