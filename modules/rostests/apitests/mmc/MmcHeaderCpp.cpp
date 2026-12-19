/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Checks the MMC declarations (mmc.h) as seen from C++: classes that implement the interfaces compile,
 *              and arguments (64 bit cookies, handles, structures) reach the implementation unchanged
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stddef.h>
#include <objbase.h>
#include <mmc.h>

static const MMC_COOKIE g_WideCookie = (MMC_COOKIE)(sizeof(MMC_COOKIE) > 4 ? 0x1234567855AA55AALL : 0x55AA55AA);
static const HSCOPEITEM g_WideItem = (HSCOPEITEM)(sizeof(HSCOPEITEM) > 4 ? 0x0102030405060708LL : 0x01020304);

/* A class that overrides every method of an interface fails to compile when a signature differs */
class CMenu : public IExtendContextMenu
{
public:
    LONG m_Command;
    LPDATAOBJECT m_Data;
    LONG m_Allowed;

    CMenu() : m_Command(0), m_Data(NULL), m_Allowed(0) { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IExtendContextMenu)
        {
            *ppv = static_cast<IExtendContextMenu *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP AddMenuItems(LPDATAOBJECT piDataObject, IContextMenuCallback *piCallback, LONG *pInsertionAllowed)
    {
        CONTEXTMENUITEM Item = { };
        WCHAR Name[] = L"Test";

        m_Data = piDataObject;
        m_Allowed = *pInsertionAllowed;
        Item.strName = Name;
        Item.lCommandID = 7;
        Item.lInsertionPointID = CCM_INSERTIONPOINTID_PRIMARY_TOP;
        return piCallback->AddItem(&Item);
    }

    STDMETHODIMP Command(LONG lCommandID, LPDATAOBJECT piDataObject)
    {
        m_Command = lCommandID;
        m_Data = piDataObject;
        return S_OK;
    }
};

class CCallback : public IContextMenuCallback
{
public:
    CONTEXTMENUITEM m_Item;
    int m_Calls;

    CCallback() : m_Calls(0) { m_Item = CONTEXTMENUITEM(); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IContextMenuCallback)
        {
            *ppv = static_cast<IContextMenuCallback *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP AddItem(CONTEXTMENUITEM *pItem)
    {
        m_Item = *pItem;
        m_Calls++;
        return S_OK;
    }
};

class CComponent2 : public IComponent2
{
public:
    MMC_COOKIE m_Cookie;
    DATA_OBJECT_TYPES m_Type;

    CComponent2() : m_Cookie(0), m_Type(CCT_UNINITIALIZED) { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IComponent || riid == IID_IComponent2)
        {
            *ppv = static_cast<IComponent2 *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP Initialize(LPCONSOLE) { return S_OK; }
    STDMETHODIMP Notify(LPDATAOBJECT, MMC_NOTIFY_TYPE, LPARAM, LPARAM) { return S_FALSE; }
    STDMETHODIMP Destroy(MMC_COOKIE cookie) { m_Cookie = cookie; return S_OK; }
    STDMETHODIMP QueryDataObject(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, LPDATAOBJECT *ppDataObject)
    {
        m_Cookie = cookie;
        m_Type = type;
        *ppDataObject = NULL;
        return E_NOTIMPL;
    }
    STDMETHODIMP GetResultViewType(MMC_COOKIE cookie, LPOLESTR *ppViewType, LONG *pViewOptions)
    {
        m_Cookie = cookie;
        *ppViewType = NULL;
        *pViewOptions = MMC_VIEW_OPTIONS_NOLISTVIEWS;
        return S_FALSE;
    }
    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *) { return E_NOTIMPL; }
    STDMETHODIMP CompareObjects(LPDATAOBJECT, LPDATAOBJECT) { return S_FALSE; }
    STDMETHODIMP QueryDispatch(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, IDispatch **ppDispatch)
    {
        m_Cookie = cookie;
        m_Type = type;
        *ppDispatch = NULL;
        return E_NOTIMPL;
    }
    STDMETHODIMP GetResultViewType2(MMC_COOKIE cookie, RESULT_VIEW_TYPE_INFO *pInfo)
    {
        m_Cookie = cookie;
        pInfo->eViewType = MMC_VIEW_TYPE_OCX;
        pInfo->dwOCXOptions = RVTI_OCX_OPTIONS_CACHE_OCX;
        pInfo->pUnkControl = NULL;
        return S_OK;
    }
    STDMETHODIMP RestoreResultView(MMC_COOKIE cookie, RESULT_VIEW_TYPE_INFO *)
    {
        m_Cookie = cookie;
        return S_OK;
    }
};

class COwnerData : public IResultOwnerData
{
public:
    int m_Start, m_End, m_Column;
    DWORD m_Options;
    LPARAM m_User;

    COwnerData() : m_Start(0), m_End(0), m_Column(0), m_Options(0), m_User(0) { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IResultOwnerData)
        {
            *ppv = static_cast<IResultOwnerData *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP FindItem(LPRESULTFINDINFO pFindInfo, int *pnFoundIndex)
    {
        *pnFoundIndex = pFindInfo->nStart + 1;
        return S_OK;
    }
    STDMETHODIMP CacheHint(int nStartIndex, int nEndIndex)
    {
        m_Start = nStartIndex;
        m_End = nEndIndex;
        return S_OK;
    }
    STDMETHODIMP SortItems(int nColumn, DWORD dwSortOptions, LPARAM lUserParam)
    {
        m_Column = nColumn;
        m_Options = dwSortOptions;
        m_User = lUserParam;
        return S_OK;
    }
};

static void test_menu(void)
{
    CMenu Menu;
    CCallback Callback;
    IExtendContextMenu *pMenu = &Menu;
    IContextMenuCallback *pCallback = &Callback;
    LONG Allowed = CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_VIEW;
    HRESULT hr;

    hr = pMenu->AddMenuItems((LPDATAOBJECT)(ULONG_PTR)0x1000, pCallback, &Allowed);
    ok(hr == S_OK, "AddMenuItems returned 0x%lx\n", (unsigned long)hr);
    ok(Callback.m_Calls == 1, "AddItem called %d times\n", Callback.m_Calls);
    ok(Callback.m_Item.lCommandID == 7, "command id %ld\n", (long)Callback.m_Item.lCommandID);
    ok((ULONG)Callback.m_Item.lInsertionPointID == CCM_INSERTIONPOINTID_PRIMARY_TOP, "insertion point 0x%lx\n",
       (unsigned long)Callback.m_Item.lInsertionPointID);
    ok(Menu.m_Allowed == (CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_VIEW), "allowed %ld\n", (long)Menu.m_Allowed);
    ok(Menu.m_Data == (LPDATAOBJECT)(ULONG_PTR)0x1000, "data object %p\n", Menu.m_Data);

    hr = pMenu->Command(-5, (LPDATAOBJECT)(ULONG_PTR)0x2000);
    ok(hr == S_OK, "Command returned 0x%lx\n", (unsigned long)hr);
    ok(Menu.m_Command == -5, "command %ld\n", (long)Menu.m_Command);
}

static void test_component2(void)
{
    CComponent2 Component;
    IComponent2 *pComponent = &Component;
    IComponent *pBase = pComponent;
    RESULT_VIEW_TYPE_INFO Info = { };
    LPDATAOBJECT pData = (LPDATAOBJECT)1;
    LPOLESTR ViewType = (LPOLESTR)1;
    LONG Options = 0;
    IDispatch *pDispatch = (IDispatch *)1;
    HRESULT hr;

    /* The cookie is pointer sized: the upper half must survive the call on 64 bit */
    hr = pBase->QueryDataObject(g_WideCookie, CCT_RESULT, &pData);
    ok(hr == E_NOTIMPL, "QueryDataObject returned 0x%lx\n", (unsigned long)hr);
    ok(Component.m_Cookie == g_WideCookie, "cookie 0x%Ix\n", (ULONG_PTR)Component.m_Cookie);
    ok(Component.m_Type == CCT_RESULT, "type 0x%x\n", (unsigned)Component.m_Type);
    ok(pData == NULL, "data object %p\n", pData);

    Component.m_Cookie = 0;
    hr = pBase->Destroy(g_WideCookie);
    ok(hr == S_OK, "Destroy returned 0x%lx\n", (unsigned long)hr);
    ok(Component.m_Cookie == g_WideCookie, "cookie 0x%Ix\n", (ULONG_PTR)Component.m_Cookie);

    Component.m_Cookie = 0;
    hr = pBase->GetResultViewType(g_WideCookie, &ViewType, &Options);
    ok(hr == S_FALSE, "GetResultViewType returned 0x%lx\n", (unsigned long)hr);
    ok(Component.m_Cookie == g_WideCookie, "cookie 0x%Ix\n", (ULONG_PTR)Component.m_Cookie);
    ok(Options == MMC_VIEW_OPTIONS_NOLISTVIEWS, "options 0x%lx\n", (unsigned long)Options);

    Component.m_Cookie = 0;
    hr = pComponent->QueryDispatch(g_WideCookie, CCT_SCOPE, &pDispatch);
    ok(hr == E_NOTIMPL, "QueryDispatch returned 0x%lx\n", (unsigned long)hr);
    ok(Component.m_Cookie == g_WideCookie, "cookie 0x%Ix\n", (ULONG_PTR)Component.m_Cookie);
    ok(Component.m_Type == CCT_SCOPE, "type 0x%x\n", (unsigned)Component.m_Type);

    Component.m_Cookie = 0;
    hr = pComponent->GetResultViewType2(g_WideCookie, &Info);
    ok(hr == S_OK, "GetResultViewType2 returned 0x%lx\n", (unsigned long)hr);
    ok(Info.eViewType == MMC_VIEW_TYPE_OCX, "view type %d\n", (int)Info.eViewType);
    ok(Info.dwOCXOptions == RVTI_OCX_OPTIONS_CACHE_OCX, "options 0x%lx\n", (unsigned long)Info.dwOCXOptions);
    ok(Component.m_Cookie == g_WideCookie, "cookie 0x%Ix\n", (ULONG_PTR)Component.m_Cookie);

    /* QueryInterface through the C++ base classes */
    IUnknown *pUnk = NULL;
    hr = pComponent->QueryInterface(IID_IComponent2, (void **)&pUnk);
    ok(hr == S_OK, "QueryInterface returned 0x%lx\n", (unsigned long)hr);
}

static void test_owner_data(void)
{
    COwnerData Owner;
    IResultOwnerData *pOwner = &Owner;
    RESULTFINDINFO Find = { };
    int Found = -1;
    HRESULT hr;

    Find.nStart = 41;
    Find.dwOptions = RFI_PARTIAL | RFI_WRAP;
    hr = pOwner->FindItem(&Find, &Found);
    ok(hr == S_OK, "FindItem returned 0x%lx\n", (unsigned long)hr);
    ok(Found == 42, "found %d\n", Found);

    hr = pOwner->CacheHint(3, 9);
    ok(hr == S_OK, "CacheHint returned 0x%lx\n", (unsigned long)hr);
    ok(Owner.m_Start == 3 && Owner.m_End == 9, "hint %d %d\n", Owner.m_Start, Owner.m_End);

    hr = pOwner->SortItems(2, RSI_DESCENDING | RSI_NOSORTICON, (LPARAM)g_WideCookie);
    ok(hr == S_OK, "SortItems returned 0x%lx\n", (unsigned long)hr);
    ok(Owner.m_Column == 2, "column %d\n", Owner.m_Column);
    ok(Owner.m_Options == (RSI_DESCENDING | RSI_NOSORTICON), "options 0x%lx\n", (unsigned long)Owner.m_Options);
    ok(Owner.m_User == (LPARAM)g_WideCookie, "user parameter 0x%Ix\n", (ULONG_PTR)Owner.m_User);
}

static void test_scope_item(void)
{
    SCOPEDATAITEM Item = { };

    /* A scope item handle is pointer sized and the structure keeps its documented member order */
    Item.mask = SDI_STR | SDI_PARENT | SDI_CHILDREN;
    Item.relativeID = g_WideItem;
    Item.ID = g_WideItem + 1;
    ok(Item.relativeID == g_WideItem, "relativeID\n");
    ok(Item.ID == g_WideItem + 1, "ID\n");
    ok(offsetof(SCOPEDATAITEM, ID) == offsetof(SCOPEDATAITEM, relativeID) + sizeof(HSCOPEITEM), "ID follows relativeID\n");
    ok(offsetof(SCOPEDATAITEM, displayname) == sizeof(void *), "displayname after mask\n");
}

START_TEST(MmcHeaderCpp)
{
    test_menu();
    test_component2();
    test_owner_data();
    test_scope_item();
}
