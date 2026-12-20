/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the menus of snap-ins (CMenuBuilder, the Action menu of the console program). Test group "menu".
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Three parts: CMenuBuilder driven in process by a small fake IExtendContextMenu; the same builder with the test
 * snap-in under the mini-host; and the console program (mmc_new.exe) as a black box: its Action menu is read through
 * the Win32 menu functions and a command is sent to the window.
 */

#include <apitest.h>
#include <stdio.h>
#include <objbase.h>
#include <mmc.h>

#include "hostpch.h"
#include "MenuBuilder.h"
#include "fakeconsole.h"
#include "testsnap/mmctestsnap.h"

/* ---- helpers ---------------------------------------------------------------------------------- */

struct MENUITEMINFO_COPY
{
    WCHAR text[300];
    UINT  id;
    UINT  state;
    UINT  type;
    HMENU sub;
};

static BOOL GetItem(HMENU hMenu, UINT pos, MENUITEMINFO_COPY *pItem)
{
    MENUITEMINFOW mii;
    ZeroMemory(&mii, sizeof(mii));
    ZeroMemory(pItem, sizeof(*pItem));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STRING | MIIM_ID | MIIM_STATE | MIIM_SUBMENU | MIIM_FTYPE;
    mii.dwTypeData = pItem->text;
    mii.cch = _countof(pItem->text) - 1;
    if (!GetMenuItemInfoW(hMenu, pos, TRUE, &mii))
        return FALSE;
    pItem->id = mii.wID;
    pItem->state = mii.fState;
    pItem->type = mii.fType;
    pItem->sub = mii.hSubMenu;
    return TRUE;
}

static BOOL IsSep(const MENUITEMINFO_COPY &i) { return (i.type & MFT_SEPARATOR) != 0; }

/* ---- a fake snap-in side of the menu ----------------------------------------------------------- */

struct FAKEITEM
{
    LPCWSTR name;       /* NULL = no name */
    LONG    cmd;
    LONG    ip;
    LONG    flags;
    LONG    special;
};

#define TOPIP   ((LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP)
#define NEWIP   ((LONG)CCM_INSERTIONPOINTID_PRIMARY_NEW)
#define TASKIP  ((LONG)CCM_INSERTIONPOINTID_PRIMARY_TASK)
#define VIEWIP  ((LONG)CCM_INSERTIONPOINTID_PRIMARY_VIEW)

class CFakeExtend : public IExtendContextMenu
{
public:
    CFakeExtend(const FAKEITEM *pItems, UINT cItems, BOOL bV2 = FALSE)
        : m_cResults(0), m_LastCmd(-1), m_Commands(0), m_pItems(pItems), m_cItems(cItems), m_bV2(bV2), m_cRef(1)
    {
    }

    /* results of the AddItem calls in the last AddMenuItems, in order */
    HRESULT m_Results[700];
    UINT    m_cResults;
    LONG    m_LastCmd;
    UINT    m_Commands;
    long    m_AllowedSeen;

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IExtendContextMenu)
        {
            *ppv = static_cast<IExtendContextMenu *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { return InterlockedDecrement(&m_cRef); }

    STDMETHODIMP AddMenuItems(LPDATAOBJECT, IContextMenuCallback *pCallback, long *pInsertionAllowed)
    {
        m_AllowedSeen = *pInsertionAllowed;
        m_cResults = 0;
        CComPtr<IContextMenuCallback2> p2;
        if (m_bV2)
            pCallback->QueryInterface(IID_IContextMenuCallback2, (void **)&p2);
        for (UINT i = 0; i < m_cItems && m_cResults < _countof(m_Results); i++)
        {
            WCHAR *pszName = m_pItems[i].name ? _wcsdup(m_pItems[i].name) : NULL;
            HRESULT hr;
            if (p2)
            {
                CONTEXTMENUITEM2 item;
                ZeroMemory(&item, sizeof(item));
                item.strName = pszName;
                item.lCommandID = m_pItems[i].cmd;
                item.lInsertionPointID = m_pItems[i].ip;
                item.fFlags = m_pItems[i].flags;
                item.fSpecialFlags = m_pItems[i].special;
                hr = p2->AddItem(&item);
            }
            else
            {
                CONTEXTMENUITEM item;
                ZeroMemory(&item, sizeof(item));
                item.strName = pszName;
                item.strStatusBarText = (LPWSTR)L"status";
                item.lCommandID = m_pItems[i].cmd;
                item.lInsertionPointID = m_pItems[i].ip;
                item.fFlags = m_pItems[i].flags;
                item.fSpecialFlags = m_pItems[i].special;
                hr = pCallback->AddItem(&item);
            }
            free(pszName);
            m_Results[m_cResults++] = hr;
        }
        return S_OK;
    }
    STDMETHODIMP Command(long lCommandID, LPDATAOBJECT)
    {
        m_LastCmd = lCommandID;
        m_Commands++;
        return S_OK;
    }

private:
    const FAKEITEM *m_pItems;
    UINT m_cItems;
    BOOL m_bV2;
    LONG m_cRef;
};

static const long ALL_POINTS = CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_NEW | CCM_INSERTIONALLOWED_TASK |
                               CCM_INSERTIONALLOWED_VIEW;

static const FAKEITEM g_Items[] =
{
    { L"Top1", 1, TOPIP, 0, CCM_SPECIAL_DEFAULT_ITEM },
    { NULL, 0, TOPIP, 0, CCM_SPECIAL_SEPARATOR },
    { L"Sub", 2, TOPIP, 0, CCM_SPECIAL_SUBMENU },
    { L"Inner", 3, 2, 0, 0 },
    { L"Deep", 7, 2, 0, CCM_SPECIAL_SUBMENU },
    { L"DeepItem", 8, 7, 0, 0 },
    { L"New1", 4, NEWIP, 0, 0 },
    { L"Task1", 5, TASKIP, MF_GRAYED, 0 },
    { L"View1", 6, VIEWIP, MF_CHECKED, 0 },
    { NULL, 0, TOPIP, 0, CCM_SPECIAL_SEPARATOR },
};

static void test_layout()
{
    CFakeExtend ext(g_Items, _countof(g_Items));
    CMenuBuilder *pBuilder = CMenuBuilder::Create();
    ok(pBuilder != NULL, "Create\n");
    if (!pBuilder)
        return;
    HRESULT hr = pBuilder->Collect(&ext, NULL, ALL_POINTS);
    ok(hr == S_OK, "Collect: 0x%lx\n", hr);
    ok(ext.m_AllowedSeen == ALL_POINTS, "the snap-in saw the allowed points: %ld\n", ext.m_AllowedSeen);
    ok(pBuilder->ItemCount() == _countof(g_Items), "%u items\n", pBuilder->ItemCount());
    ok(pBuilder->HasCommands(), "has commands\n");

    HMENU hMenu = CreatePopupMenu();
    MENUCAPTIONS captions = { L"NewCap", L"TaskCap", L"ViewCap" };
    UINT added = pBuilder->Populate(hMenu, &captions, 100, FALSE);
    ok(added == 6, "%u entries\n", added);
    ok(GetMenuItemCount(hMenu) == 6, "%d in the menu\n", GetMenuItemCount(hMenu));

    MENUITEMINFO_COPY it;
    ok(GetItem(hMenu, 0, &it) && !lstrcmpW(it.text, L"Top1") && it.id == 100 && (it.state & MFS_DEFAULT), "item 0: %S id %u state 0x%x\n", it.text, it.id, it.state);
    ok(GetItem(hMenu, 1, &it) && IsSep(it), "item 1 is a separator\n");
    ok(GetItem(hMenu, 2, &it) && !lstrcmpW(it.text, L"Sub") && it.sub, "item 2 is the submenu Sub\n");
    if (it.sub)
    {
        MENUITEMINFO_COPY in;
        ok(GetMenuItemCount(it.sub) == 2, "%d in Sub\n", GetMenuItemCount(it.sub));
        ok(GetItem(it.sub, 0, &in) && !lstrcmpW(in.text, L"Inner") && in.id == 101, "Inner\n");
        ok(GetItem(it.sub, 1, &in) && !lstrcmpW(in.text, L"Deep") && in.sub, "Deep\n");
        if (in.sub)
            ok(GetItem(in.sub, 0, &in) && !lstrcmpW(in.text, L"DeepItem") && in.id == 102, "DeepItem\n");
    }
    ok(GetItem(hMenu, 3, &it) && !lstrcmpW(it.text, L"NewCap") && it.sub, "New group caption %S\n", it.text);
    if (it.sub)
    {
        MENUITEMINFO_COPY in;
        ok(GetItem(it.sub, 0, &in) && !lstrcmpW(in.text, L"New1") && in.id == 103, "New1\n");
    }
    ok(GetItem(hMenu, 4, &it) && !lstrcmpW(it.text, L"TaskCap") && it.sub, "Task group\n");
    if (it.sub)
    {
        MENUITEMINFO_COPY in;
        ok(GetItem(it.sub, 0, &in) && in.id == 104 && (in.state & MFS_GRAYED), "Task1 is grayed: state 0x%x\n", in.state);
    }
    ok(GetItem(hMenu, 5, &it) && !lstrcmpW(it.text, L"ViewCap") && it.sub, "View group\n");
    if (it.sub)
    {
        MENUITEMINFO_COPY in;
        ok(GetItem(it.sub, 0, &in) && in.id == 105 && (in.state & MFS_CHECKED), "View1 is checked\n");
    }

    /* commands */
    ok(pBuilder->OwnsCommand(100) && pBuilder->OwnsCommand(105) && !pBuilder->OwnsCommand(106) && !pBuilder->OwnsCommand(99),
       "OwnsCommand\n");
    CAtlStringW status;
    ok(pBuilder->GetStatusText(100, status) && status == L"status", "status text\n");
    LONG snapinCmd = 0;
    ok(pBuilder->GetSnapinCommand(102, &snapinCmd) && snapinCmd == 8, "snap-in command of 102: %ld\n", snapinCmd);
    ok(pBuilder->Execute(101, &ext, NULL) == S_OK && ext.m_LastCmd == 3, "Execute 101: %ld\n", ext.m_LastCmd);
    ok(pBuilder->Execute(100, &ext, NULL) == S_OK && ext.m_LastCmd == 1, "Execute 100\n");
    UINT before = ext.m_Commands;
    ok(pBuilder->Execute(104, &ext, NULL) == E_INVALIDARG, "a grayed command is refused\n");
    ok(pBuilder->Execute(999, &ext, NULL) == E_INVALIDARG, "an unknown id is refused\n");
    ok(pBuilder->Execute(0, &ext, NULL) == E_INVALIDARG, "id 0 is refused\n");
    ok(ext.m_Commands == before, "no command reached the snap-in\n");

    /* a second Populate hands out ids again from the new base */
    HMENU hMenu2 = CreatePopupMenu();
    ok(pBuilder->Populate(hMenu2, &captions, 500, TRUE) == 6, "second Populate\n");
    ok(pBuilder->OwnsCommand(500) && !pBuilder->OwnsCommand(100), "ids of the second Populate\n");
    DestroyMenu(hMenu2);

    /* a separator goes before the items when the menu has some already */
    HMENU hMenu3 = CreatePopupMenu();
    AppendMenuW(hMenu3, MF_STRING, 1, L"Own");
    UINT n3 = pBuilder->Populate(hMenu3, &captions, 700, TRUE);
    ok(n3 == 7, "with a separator: %u\n", n3);
    ok(GetItem(hMenu3, 1, &it) && IsSep(it), "separator after the host's own item\n");
    DestroyMenu(hMenu3);

    DestroyMenu(hMenu);
    pBuilder->Release();
}

static void test_allowed_points()
{
    CFakeExtend ext(g_Items, _countof(g_Items));
    CMenuBuilder *pBuilder = CMenuBuilder::Create();
    HRESULT hr = pBuilder->Collect(&ext, NULL, CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_VIEW);
    ok(hr == S_OK, "Collect\n");
    HMENU hMenu = CreatePopupMenu();
    UINT added = pBuilder->Populate(hMenu, NULL, 100, FALSE);
    ok(added == 4, "NEW and TASK not allowed: %u entries\n", added);
    for (UINT i = 0; i < ext.m_cResults; i++)
        ok(ext.m_Results[i] == S_OK, "AddItem %u: 0x%lx (an item of a point that is not allowed is dropped, not refused)\n", i, ext.m_Results[i]);
    DestroyMenu(hMenu);
    pBuilder->Release();

    pBuilder = CMenuBuilder::Create();
    ok(pBuilder->Collect(&ext, NULL, 0) == S_OK, "nothing allowed\n");
    ok(pBuilder->ItemCount() == 0, "no items\n");
    hMenu = CreatePopupMenu();
    ok(pBuilder->Populate(hMenu, NULL, 100, TRUE) == 0 && GetMenuItemCount(hMenu) == 0, "nothing appended\n");
    DestroyMenu(hMenu);
    pBuilder->Release();
}

static void test_input_checks()
{
    CMenuBuilder *pBuilder = CMenuBuilder::Create();
    CONTEXTMENUITEM item;
    ZeroMemory(&item, sizeof(item));
    item.strName = (LPWSTR)L"x";
    item.lCommandID = 1;
    item.lInsertionPointID = TOPIP;

    ok(pBuilder->AddItem(&item) == E_UNEXPECTED, "AddItem outside AddMenuItems\n");

    /* one fake extender that calls with bad input */
    static const FAKEITEM bad[] =
    {
        { NULL, 1, TOPIP, 0, 0 },                                   /* no name */
        { L"", 2, TOPIP, 0, 0 },                                    /* empty name */
        { L"Orphan", 3, 12345, 0, 0 },                              /* a submenu that does not exist */
        { L"Test", 4, TOPIP, 0, CCM_SPECIAL_TESTONLY },             /* never shown */
        { L"Point", 5, TOPIP, 0, CCM_SPECIAL_INSERTION_POINT },     /* never shown */
        { L"Good", 6, TOPIP, 0, 0 },
    };
    CFakeExtend ext(bad, _countof(bad));
    ok(pBuilder->Collect(&ext, NULL, ALL_POINTS) == S_OK, "Collect\n");
    ok(ext.m_Results[0] == E_INVALIDARG, "no name: 0x%lx\n", ext.m_Results[0]);
    ok(ext.m_Results[1] == E_INVALIDARG, "empty name: 0x%lx\n", ext.m_Results[1]);
    ok(ext.m_Results[2] == S_OK, "unknown submenu is dropped: 0x%lx\n", ext.m_Results[2]);
    ok(ext.m_Results[3] == S_OK && ext.m_Results[4] == S_OK, "test-only and insertion point items accepted\n");
    ok(pBuilder->ItemCount() == 1, "only the good item is shown: %u\n", pBuilder->ItemCount());

    ok(pBuilder->AddItem(&item) == E_UNEXPECTED, "AddItem after AddMenuItems\n");
    ok(pBuilder->AddItem((CONTEXTMENUITEM *)NULL) == E_POINTER, "NULL item\n");
    ok(pBuilder->AddItem((CONTEXTMENUITEM2 *)NULL) == E_POINTER, "NULL item (2)\n");

    CComPtr<IContextMenuCallback2> p2;
    CComPtr<IContextMenuCallback> p1;
    CComPtr<IUnknown> pu;
    ok(pBuilder->QueryInterface(IID_IContextMenuCallback2, (void **)&p2) == S_OK, "QI IContextMenuCallback2\n");
    ok(pBuilder->QueryInterface(IID_IContextMenuCallback, (void **)&p1) == S_OK, "QI IContextMenuCallback\n");
    ok(pBuilder->QueryInterface(IID_IUnknown, (void **)&pu) == S_OK, "QI IUnknown\n");
    IUnknown *pOther = NULL;
    ok(pBuilder->QueryInterface(IID_IDataObject, (void **)&pOther) == E_NOINTERFACE && pOther == NULL, "QI of another interface\n");
    ok(pBuilder->Collect(NULL, NULL, ALL_POINTS) == E_POINTER, "Collect without a snap-in\n");

    HMENU hMenu = CreatePopupMenu();
    ok(pBuilder->HasCommands(), "HasCommands\n");
    pBuilder->Populate(hMenu, NULL, 10, FALSE);
    ok(pBuilder->Execute(10, NULL, NULL) == E_POINTER, "Execute without a snap-in\n");
    DestroyMenu(hMenu);
    p2.Release();
    p1.Release();
    pu.Release();
    pBuilder->Release();
}

static void test_limits()
{
    /* more items than the limit, a long name and nesting beyond the depth */
    static FAKEITEM many[MENUITEM_MAX_COUNT + 20];
    for (UINT i = 0; i < _countof(many); i++)
    {
        many[i].name = L"Item";
        many[i].cmd = 1000 + i;
        many[i].ip = TOPIP;
        many[i].flags = 0;
        many[i].special = 0;
    }
    CFakeExtend ext(many, _countof(many));
    CMenuBuilder *pBuilder = CMenuBuilder::Create();
    ok(pBuilder->Collect(&ext, NULL, ALL_POINTS) == S_OK, "Collect\n");
    ok(pBuilder->ItemCount() == MENUITEM_MAX_COUNT, "%u items kept\n", pBuilder->ItemCount());
    ok(ext.m_cResults == _countof(many), "every AddItem was answered\n");
    HMENU hMenu = CreatePopupMenu();
    ok(pBuilder->Populate(hMenu, NULL, 2000, FALSE) == MENUITEM_MAX_COUNT, "all kept items are in the menu\n");
    DestroyMenu(hMenu);
    pBuilder->Release();

    WCHAR longName[400];
    for (UINT i = 0; i < _countof(longName) - 1; i++)
        longName[i] = L'a';
    longName[_countof(longName) - 1] = 0;
    FAKEITEM longItem[] = { { longName, 1, TOPIP, 0, 0 } };
    CFakeExtend ext2(longItem, 1);
    pBuilder = CMenuBuilder::Create();
    pBuilder->Collect(&ext2, NULL, ALL_POINTS);
    hMenu = CreatePopupMenu();
    pBuilder->Populate(hMenu, NULL, 10, FALSE);
    MENUITEMINFO_COPY it;
    ok(GetItem(hMenu, 0, &it) && lstrlenW(it.text) == MENUITEM_MAX_TEXT, "name cut to %d (got %d)\n", MENUITEM_MAX_TEXT, lstrlenW(it.text));
    DestroyMenu(hMenu);
    pBuilder->Release();

    /* 6 nested submenus: the levels beyond the limit are dropped */
    FAKEITEM nest[] =
    {
        { L"L1", 11, TOPIP, 0, CCM_SPECIAL_SUBMENU },
        { L"L2", 12, 11, 0, CCM_SPECIAL_SUBMENU },
        { L"L3", 13, 12, 0, CCM_SPECIAL_SUBMENU },
        { L"L4", 14, 13, 0, CCM_SPECIAL_SUBMENU },
        { L"L5", 15, 14, 0, CCM_SPECIAL_SUBMENU },
        { L"Leaf", 16, 15, 0, 0 },
        { L"Leaf4", 17, 13, 0, 0 },
    };
    CFakeExtend ext3(nest, _countof(nest));
    pBuilder = CMenuBuilder::Create();
    pBuilder->Collect(&ext3, NULL, ALL_POINTS);
    ok(pBuilder->ItemCount() < _countof(nest), "nesting is limited: %u of %u kept\n", pBuilder->ItemCount(), (UINT)_countof(nest));
    hMenu = CreatePopupMenu();
    pBuilder->Populate(hMenu, NULL, 10, FALSE);
    DestroyMenu(hMenu);     /* frees the submenus; nothing is left behind */
    pBuilder->Release();

    /* submenus without items, and separators only, leave nothing in the menu */
    FAKEITEM empty[] =
    {
        { NULL, 0, TOPIP, 0, CCM_SPECIAL_SEPARATOR },
        { L"Empty", 21, TOPIP, 0, CCM_SPECIAL_SUBMENU },
        { NULL, 0, TOPIP, 0, CCM_SPECIAL_SEPARATOR },
        { NULL, 0, TOPIP, 0, CCM_SPECIAL_SEPARATOR },
    };
    CFakeExtend ext4(empty, _countof(empty));
    pBuilder = CMenuBuilder::Create();
    pBuilder->Collect(&ext4, NULL, ALL_POINTS);
    hMenu = CreatePopupMenu();
    ok(pBuilder->Populate(hMenu, NULL, 10, FALSE) == 0 && GetMenuItemCount(hMenu) == 0, "no empty submenu, no stray separator\n");
    ok(!pBuilder->HasCommands(), "no commands\n");
    DestroyMenu(hMenu);
    pBuilder->Release();

    /* the V2 callback interface gives the same menu */
    CFakeExtend ext5(g_Items, _countof(g_Items), TRUE);
    pBuilder = CMenuBuilder::Create();
    pBuilder->Collect(&ext5, NULL, ALL_POINTS);
    ok(pBuilder->ItemCount() == _countof(g_Items), "through IContextMenuCallback2: %u items\n", pBuilder->ItemCount());
    pBuilder->Release();
}

/* ---- the test snap-in under the mini-host -------------------------------------------------------- */

static CAtlStringW TestDir()
{
    WCHAR sz[MAX_PATH];
    GetModuleFileNameW(NULL, sz, _countof(sz));
    WCHAR *p = wcsrchr(sz, L'\\');
    if (p)
        *p = 0;
    return CAtlStringW(sz);
}

static CAtlStringW TempFile(LPCWSTR pszName)
{
    WCHAR dir[MAX_PATH];
    GetTempPathW(_countof(dir), dir);
    return CAtlStringW(dir) + pszName;
}

static CAtlStringA Narrow(const CAtlStringW &s)
{
    char sz[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, s, -1, sz, sizeof(sz), NULL, NULL);
    return CAtlStringA(sz);
}

static BOOL WriteTextFile(const CAtlStringW &path, const char *pszText)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD cb;
    BOOL done = WriteFile(h, pszText, lstrlenA(pszText), &cb, NULL);
    CloseHandle(h);
    return done;
}

static CAtlStringA ReadTextFile(const CAtlStringW &path)
{
    CAtlStringA s;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return s;
    char buf[1024];
    DWORD cb;
    while (ReadFile(h, buf, sizeof(buf), &cb, NULL) && cb)
        s.Append(buf, cb);
    CloseHandle(h);
    return s;
}

static const char g_szMenuScript[] =
    "on menu.add scope\n"
    "  menu.item name=\"Top item\" status=\"The top item\" cmd=1 ip=top special=default\n"
    "  menu.sep ip=top\n"
    "  menu.item name=\"Submenu\" cmd=2 ip=top special=submenu\n"
    "  menu.item name=\"Inside\" cmd=3 ip=2\n"
    "  menu.item name=\"New item\" cmd=4 ip=new\n"
    "  menu.item name=\"Task item\" cmd=5 ip=task flags=1\n"
    "  menu.item name=\"View item\" cmd=6 ip=view\n"
    "on menu.command 3\n"
    "  log text=ran-three\n";

static void test_snapin_menu_in_host()
{
    CAtlStringW dll = TestDir() + L"\\" + MMCTESTSNAP_DLL;
    CAtlStringW script = TempFile(L"mmcmenu-script.txt"), log = TempFile(L"mmcmenu-log.txt");
    ok(WriteTextFile(script, g_szMenuScript), "write the script\n");
    DeleteFileW(log);

    HMODULE hMod = LoadLibraryW(dll);
    ok(hMod != NULL, "LoadLibrary %S: %lu\n", (LPCWSTR)dll, GetLastError());
    if (!hMod)
        return;
    {
        CFakeHost host;
        HRESULT hr = host.CreateSnapinFromModule(dll, CLSID_MmcTestSnap);
        ok(hr == S_OK, "CreateSnapinFromModule: 0x%lx\n", hr);
        if (SUCCEEDED(hr))
        {
            char state[512];
            CAtlStringA s = Narrow(script), l = Narrow(log);
            UINT cb = MmcTestSnapMakeState(state, sizeof(state), s, l, NULL);
            ok(host.Open((const BYTE *)state, cb) == S_OK, "Open\n");

            CComPtr<IDataObject> pdo;
            ok(host.QueryScopeDataObject(host.RootItem(), &pdo) == S_OK && pdo, "QueryScopeDataObject\n");
            CComPtr<IExtendContextMenu> pExtend;
            ok(host.ComponentData()->QueryInterface(IID_IExtendContextMenu, (void **)&pExtend) == S_OK && pExtend,
               "the test snap-in has IExtendContextMenu\n");
            if (pdo && pExtend)
            {
                CMenuBuilder *pBuilder = CMenuBuilder::Create();
                ok(pBuilder->Collect(pExtend, pdo, ALL_POINTS) == S_OK, "Collect\n");
                ok(pBuilder->ItemCount() == 7, "%u items\n", pBuilder->ItemCount());
                HMENU hMenu = CreatePopupMenu();
                UINT n = pBuilder->Populate(hMenu, NULL, 300, FALSE);
                ok(n == 6, "%u entries\n", n);
                MENUITEMINFO_COPY it;
                ok(GetItem(hMenu, 0, &it) && !lstrcmpW(it.text, L"Top item") && (it.state & MFS_DEFAULT), "top item\n");
                CAtlStringW status;
                ok(pBuilder->GetStatusText(it.id, status) && status == L"The top item", "status text %S\n", (LPCWSTR)status);
                ok(GetItem(hMenu, 2, &it) && !lstrcmpW(it.text, L"Submenu") && it.sub, "submenu\n");
                if (it.sub)
                {
                    MENUITEMINFO_COPY in;
                    ok(GetItem(it.sub, 0, &in) && !lstrcmpW(in.text, L"Inside"), "inside\n");
                    ok(pBuilder->Execute(in.id, pExtend, pdo) == S_OK, "Execute\n");
                }
                DestroyMenu(hMenu);
                pBuilder->Release();
            }
            ok(host.Close() == S_OK, "Close\n");
        }
        ok(host.ViolationCount() == 0, "violations:\n%s", (const char *)host.ViolationText());
    }

    CAtlStringA text = ReadTextFile(log);
    int add = text.Find("IExtendContextMenu::AddMenuItems");
    int cmd = text.Find("IExtendContextMenu::Command");
    ok(add >= 0 && cmd > add, "the log has AddMenuItems, then Command (%d, %d)\n", add, cmd);
    ok(text.Find("ran-three") > cmd, "the script of command 3 ran\n");
    FreeLibrary(hMod);
    DeleteFileW(script);
    DeleteFileW(log);
}

/* ---- the console program, from outside ------------------------------------------------------------- */

struct FINDWND
{
    DWORD pid;
    HWND  hwnd;
};

static BOOL CALLBACK FindMainWindow(HWND hwnd, LPARAM lParam)
{
    FINDWND *p = (FINDWND *)lParam;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == p->pid && GetMenu(hwnd) != NULL && IsWindowVisible(hwnd))
    {
        p->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

struct FINDCLASS
{
    DWORD pid;
    const WCHAR *cls;
    HWND hwnd;
};

static BOOL CALLBACK FindTopByClass(HWND hwnd, LPARAM lParam)
{
    FINDCLASS *p = (FINDCLASS *)lParam;
    WCHAR cls[64];
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == p->pid && GetClassNameW(hwnd, cls, _countof(cls)) && !lstrcmpW(cls, p->cls) && IsWindowVisible(hwnd))
    {
        p->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK FindChildByClass(HWND hwnd, LPARAM lParam)
{
    FINDCLASS *p = (FINDCLASS *)lParam;
    WCHAR cls[64];
    if (GetClassNameW(hwnd, cls, _countof(cls)) && !lstrcmpW(cls, p->cls))
    {
        p->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

/* The tree's context menu of the selected item, opened as from the keyboard. The popup is read through MN_GETHMENU. */
static void check_context_menu(HWND hwndMain, DWORD pid)
{
    FINDCLASS tree = { pid, L"SysTreeView32", NULL };
    EnumChildWindows(hwndMain, FindChildByClass, (LPARAM)&tree);
    ok(tree.hwnd != NULL, "the console has a tree view\n");
    if (!tree.hwnd)
        return;
    HWND hFrame = GetParent(tree.hwnd);
    PostMessageW(hFrame, WM_CONTEXTMENU, (WPARAM)tree.hwnd, MAKELPARAM(0xFFFF, 0xFFFF));

    FINDCLASS popup = { pid, L"#32768", NULL };
    for (int i = 0; i < 50 && !popup.hwnd; i++)
    {
        EnumWindows(FindTopByClass, (LPARAM)&popup);
        if (!popup.hwnd)
            Sleep(100);
    }
    ok(popup.hwnd != NULL, "the context menu opens\n");
    if (!popup.hwnd)
        return;

    HMENU hPopup = (HMENU)SendMessageW(popup.hwnd, 0x01E1 /* MN_GETHMENU */, 0, 0);
    ok(hPopup != NULL && IsMenu(hPopup), "the popup has a menu\n");
    if (hPopup && IsMenu(hPopup))
    {
        int n = GetMenuItemCount(hPopup);
        BOOL bTop = FALSE, bOwn = FALSE;
        MENUITEMINFO_COPY it;
        for (int i = 0; i < n; i++)
        {
            if (!GetItem(hPopup, i, &it))
                continue;
            if (!lstrcmpW(it.text, L"Menu top item"))
                bTop = TRUE;
            if (it.id == 1050 /* IDM_ACTION_NEW */)
                bOwn = TRUE;
        }
        ok(bTop, "the snap-in's item is in the context menu (%d items)\n", n);
        ok(bOwn, "the console's own items are still there\n");
    }

    /* close it again */
    PostMessageW(popup.hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    PostMessageW(popup.hwnd, WM_KEYUP, VK_ESCAPE, 0);
    for (int i = 0; i < 30 && IsWindow(popup.hwnd) && IsWindowVisible(popup.hwnd); i++)
        Sleep(100);
    if (IsWindow(popup.hwnd) && IsWindowVisible(popup.hwnd))
    {
        PostMessageW(hFrame, WM_CANCELMODE, 0, 0);
        Sleep(500);
    }
    ok(!IsWindow(popup.hwnd) || !IsWindowVisible(popup.hwnd), "the context menu closes\n");
}

static const char g_szE2eScript[] =
    "on menu.add scope\n"
    "  menu.item name=\"Menu top item\" status=\"top status\" cmd=1 ip=top\n"
    "  menu.item name=\"Menu submenu\" cmd=2 ip=top special=submenu\n"
    "  menu.item name=\"Menu inside\" cmd=3 ip=2\n"
    "  menu.item name=\"Menu task item\" cmd=4 ip=task\n"
    "on menu.command 3\n"
    "  log text=command-three\n"
    "  con.close\n";

static void test_console_program()
{
    WCHAR szSystem[MAX_PATH], szProgram[MAX_PATH];
    GetSystemDirectoryW(szSystem, _countof(szSystem));
    lstrcpyW(szProgram, szSystem);
    lstrcatW(szProgram, L"\\mmc_new.exe");
    CAtlStringW dll = TestDir() + L"\\" + MMCTESTSNAP_DLL;
    if (GetFileAttributesW(szProgram) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("the console program or the test snap-in is not installed\n");
        return;
    }

    HMODULE hMod = LoadLibraryW(dll);
    typedef HRESULT (WINAPI *PFN)();
    PFN pfnReg = hMod ? (PFN)GetProcAddress(hMod, "DllRegisterServer") : NULL;
    PFN pfnUnreg = hMod ? (PFN)GetProcAddress(hMod, "DllUnregisterServer") : NULL;
    if (!pfnReg || !pfnUnreg)
    {
        ok(0, "the test snap-in has no registration\n");
        return;
    }
    pfnUnreg();
    if (FAILED(pfnReg()))
    {
        skip("cannot register the test snap-in (needs an administrator)\n");
        FreeLibrary(hMod);
        return;
    }

    CAtlStringW script = TempFile(L"mmcmenu-e2e-script.txt"), log = TempFile(L"mmcmenu-e2e.log"), console = TempFile(L"mmcmenu-e2e.msc");
    ok(WriteTextFile(script, g_szE2eScript), "write the script\n");
    DeleteFileW(log);

    char state[600];
    CAtlStringA s = Narrow(script), l = Narrow(log);
    UINT cbState = MmcTestSnapMakeState(state, sizeof(state), s, l, NULL);
    CAtlStringW b64;
    Base64Encode((const BYTE *)state, cbState, b64);
    WCHAR szClsid[64];
    StringFromGUID2(CLSID_MmcTestSnap, szClsid, _countof(szClsid));

    CAtlStringA xml =
        "<?xml version=\"1.0\"?>\r\n"
        "<MMC_ConsoleFile ConsoleVersion=\"2.0\" ProgramMode=\"Author\">\r\n"
        "<ConsoleFileID>{00000000-0000-0000-0000-000000000000}</ConsoleFileID>\r\n"
        "<FrameState ShowStatusBar=\"true\"><WindowPlacement ShowCommand=\"SW_SHOWNORMAL\">"
        "<Point Name=\"MinPosition\" X=\"-1\" Y=\"-1\"/><Point Name=\"MaxPosition\" X=\"-1\" Y=\"-1\"/>"
        "<Rectangle Name=\"NormalPosition\" Top=\"0\" Bottom=\"400\" Left=\"0\" Right=\"600\"/></WindowPlacement></FrameState>\r\n"
        "<Views><View ID=\"1\" ScopePaneWidth=\"150\" ActionsPaneWidth=\"-1\">"
        "<BookMark Name=\"RootNode\" NodeID=\"1\"/><BookMark Name=\"SelectedNode\" NodeID=\"1\"/>"
        "<ViewOptions ViewMode=\"Report\" ScopePaneVisible=\"true\" ActionsPaneVisible=\"false\" DescriptionBarVisible=\"false\""
        " DefaultColumn0Width=\"200\" DefaultColumn1Width=\"0\"/></View></Views>\r\n"
        "<ScopeTree><SnapinCache/><Nodes>";
    xml += "<Node ID=\"1\" ImageIdx=\"0\" CLSID=\"";
    xml += Narrow(CAtlStringW(szClsid));
    xml += "\" Preload=\"true\"><Nodes/><String Name=\"Menu test\"/><Bitmaps/><ComponentDatas><ComponentData><GUID Name=\"Snapin\">";
    xml += Narrow(CAtlStringW(szClsid));
    xml += "</GUID><Stream>";
    xml += Narrow(b64);
    xml += "</Stream></ComponentData></ComponentDatas><Components/></Node></Nodes></ScopeTree></MMC_ConsoleFile>\r\n";
    ok(WriteTextFile(console, xml), "write the console file\n");

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    WCHAR szCommand[3 * MAX_PATH];
    wsprintfW(szCommand, L"\"%ls\" \"%ls\"", szProgram, (LPCWSTR)console);
    if (!CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "cannot start the console program: %lu\n", GetLastError());
    }
    else
    {
        /* wait for the main window with its menu */
        FINDWND f = { pi.dwProcessId, NULL };
        for (int i = 0; i < 200 && !f.hwnd; i++)
        {
            EnumWindows(FindMainWindow, (LPARAM)&f);
            if (!f.hwnd)
                Sleep(100);
        }
        ok(f.hwnd != NULL, "the console program shows its window\n");
        if (f.hwnd)
        {
            HMENU hMain = GetMenu(f.hwnd);
            HMENU hAction = NULL;
            for (int i = 0; hMain && i < GetMenuItemCount(hMain); i++)
            {
                HMENU hSub = GetSubMenu(hMain, i);
                if (hSub && GetMenuState(hSub, 1050 /* IDM_ACTION_NEW */, MF_BYCOMMAND) != (UINT)-1)
                    hAction = hSub;
            }
            ok(hAction != NULL, "the window has an Action menu\n");
            if (hAction)
            {
                int fixed = GetMenuItemCount(hAction);

                /* the menu opens: the console fills in the snap-in's items */
                SendMessageW(f.hwnd, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                int count = GetMenuItemCount(hAction);
                ok(count > fixed, "the snap-in's items were added: %d -> %d\n", fixed, count);

                MENUITEMINFO_COPY it;
                BOOL bSep = GetItem(hAction, fixed, &it) && IsSep(it);
                ok(bSep, "a separator comes before the snap-in's items\n");
                UINT idThree = 0;
                BOOL bTop = FALSE, bTask = FALSE;
                for (int i = fixed; i < count; i++)
                {
                    if (!GetItem(hAction, i, &it))
                        continue;
                    if (!lstrcmpW(it.text, L"Menu top item"))
                        bTop = TRUE;
                    if (it.sub)
                    {
                        MENUITEMINFO_COPY in;
                        if (!lstrcmpW(it.text, L"Menu submenu") && GetItem(it.sub, 0, &in) && !lstrcmpW(in.text, L"Menu inside"))
                            idThree = in.id;
                        for (int j = 0; j < GetMenuItemCount(it.sub); j++)
                            if (GetItem(it.sub, j, &in) && !lstrcmpW(in.text, L"Menu task item"))
                                bTask = TRUE;
                    }
                }
                ok(bTop, "the top item is in the menu\n");
                ok(bTask, "the task item is in a submenu\n");
                ok(idThree != 0, "the submenu has its item\n");

                /* opening the menu again does not add the items twice */
                SendMessageW(f.hwnd, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                ok(GetMenuItemCount(hAction) == count, "second opening: %d items, first %d\n", GetMenuItemCount(hAction), count);

                check_context_menu(f.hwnd, pi.dwProcessId);

                /* choosing an item: the command reaches the snap-in, which closes the console */
                if (idThree)
                    SendMessageW(f.hwnd, WM_COMMAND, MAKEWPARAM(idThree, 0), 0);
            }
        }

        if (WaitForSingleObject(pi.hProcess, 40000) != WAIT_OBJECT_0)
        {
            ok(0, "the console program did not close itself\n");
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
        }
        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        ok(exitCode == 0, "exit code %lu\n", exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        CAtlStringA text = ReadTextFile(log);
        int add = text.Find("IExtendContextMenu::AddMenuItems");
        int cmd = text.Find("IExtendContextMenu::Command");
        ok(add >= 0, "the snap-in was asked for its menu items\n");
        ok(cmd > add, "the command came after the menu items (%d, %d)\n", add, cmd);
        ok(text.Find("command-three") > cmd, "the script of command 3 ran\n");
    }

    pfnUnreg();
    FreeLibrary(hMod);
    DeleteFileW(script);
    DeleteFileW(log);
    DeleteFileW(console);
}

/* ---- two windows on one console ------------------------------------------------------------------- */

#define SNAPIN_ID_FIRST 7000
#define SNAPIN_ID_LAST  8111

struct SNAPINLEAF
{
    UINT  id;
    WCHAR text[64];
};

struct SNAPINLEAVES
{
    UINT count;
    SNAPINLEAF leaf[64];

    BOOL Has(LPCWSTR text) const
    {
        for (UINT i = 0; i < count; i++)
            if (!lstrcmpW(leaf[i].text, text))
                return TRUE;
        return FALSE;
    }
    UINT IdOf(LPCWSTR text) const
    {
        for (UINT i = 0; i < count; i++)
            if (!lstrcmpW(leaf[i].text, text))
                return leaf[i].id;
        return 0;
    }
    UINT Duplicates() const
    {
        UINT d = 0;
        for (UINT i = 0; i < count; i++)
            for (UINT j = i + 1; j < count; j++)
                if (leaf[i].id == leaf[j].id)
                    d++;
        return d;
    }
};

/* the command items with a console-given id (7000 and up), in every submenu */
static void CollectLeaves(HMENU hMenu, SNAPINLEAVES *pOut)
{
    for (int i = 0; i < GetMenuItemCount(hMenu); i++)
    {
        MENUITEMINFO_COPY it;
        if (!GetItem(hMenu, i, &it))
            continue;
        if (it.sub)
            CollectLeaves(it.sub, pOut);
        else if (!IsSep(it) && it.id >= SNAPIN_ID_FIRST && it.id <= SNAPIN_ID_LAST && pOut->count < _countof(pOut->leaf))
        {
            pOut->leaf[pOut->count].id = it.id;
            lstrcpynW(pOut->leaf[pOut->count].text, it.text, _countof(pOut->leaf[0].text));
            pOut->count++;
        }
    }
}

static HMENU FindActionPopup(HWND hMain)
{
    HMENU hMain2 = GetMenu(hMain);
    for (int i = 0; hMain2 && i < GetMenuItemCount(hMain2); i++)
    {
        HMENU hSub = GetSubMenu(hMain2, i);
        if (hSub && GetMenuState(hSub, 1050 /* IDM_ACTION_NEW */, MF_BYCOMMAND) != (UINT)-1)
            return hSub;
    }
    return NULL;
}

static BOOL LaunchConsole(const char *pszScript, const CAtlStringW &script, const CAtlStringW &log, const CAtlStringW &console,
                          PROCESS_INFORMATION *pi, const CLSID *pOtherSnapin = NULL)
{
    WCHAR szProgram[MAX_PATH];
    GetSystemDirectoryW(szProgram, _countof(szProgram));
    lstrcatW(szProgram, L"\\mmc_new.exe");
    char state[600];
    UINT cbState;
    if (pOtherSnapin == NULL)
    {
        ok(WriteTextFile(script, pszScript), "write the script\n");
        DeleteFileW(log);
        CAtlStringA s = Narrow(script), l = Narrow(log);
        cbState = MmcTestSnapMakeState(state, sizeof(state), s, l, NULL);
    }
    else
    {
        lstrcpyA(state, "x");
        cbState = 1;
    }
    CAtlStringW b64;
    Base64Encode((const BYTE *)state, cbState, b64);
    WCHAR szClsid[64];
    StringFromGUID2(pOtherSnapin ? *pOtherSnapin : CLSID_MmcTestSnap, szClsid, _countof(szClsid));
    CAtlStringA clsid = Narrow(CAtlStringW(szClsid));

    CAtlStringA xml =
        "<?xml version=\"1.0\"?>\r\n"
        "<MMC_ConsoleFile ConsoleVersion=\"2.0\" ProgramMode=\"Author\">\r\n"
        "<ConsoleFileID>{00000000-0000-0000-0000-000000000000}</ConsoleFileID>\r\n"
        "<FrameState ShowStatusBar=\"true\"><WindowPlacement ShowCommand=\"SW_SHOWNORMAL\">"
        "<Point Name=\"MinPosition\" X=\"-1\" Y=\"-1\"/><Point Name=\"MaxPosition\" X=\"-1\" Y=\"-1\"/>"
        "<Rectangle Name=\"NormalPosition\" Top=\"0\" Bottom=\"500\" Left=\"0\" Right=\"800\"/></WindowPlacement></FrameState>\r\n"
        "<Views><View ID=\"1\" ScopePaneWidth=\"150\" ActionsPaneWidth=\"-1\">"
        "<BookMark Name=\"RootNode\" NodeID=\"1\"/><BookMark Name=\"SelectedNode\" NodeID=\"1\"/>"
        "<ViewOptions ViewMode=\"Report\" ScopePaneVisible=\"true\" ActionsPaneVisible=\"false\" DescriptionBarVisible=\"false\""
        " DefaultColumn0Width=\"200\" DefaultColumn1Width=\"0\"/></View></Views>\r\n"
        "<ScopeTree><SnapinCache/><Nodes>";
    xml += "<Node ID=\"1\" ImageIdx=\"0\" CLSID=\"" + clsid;
    xml += "\" Preload=\"true\"><Nodes/><String Name=\"Menu test\"/><Bitmaps/><ComponentDatas><ComponentData><GUID Name=\"Snapin\">" + clsid;
    xml += "</GUID><Stream>" + Narrow(b64);
    xml += "</Stream></ComponentData></ComponentDatas><Components/></Node></Nodes></ScopeTree></MMC_ConsoleFile>\r\n";
    if (!WriteTextFile(console, xml))
        return FALSE;

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    WCHAR szCommand[3 * MAX_PATH];
    wsprintfW(szCommand, L"\"%ls\" \"%ls\"", szProgram, (LPCWSTR)console);
    return CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi);
}

static const char g_szTwoScript[] =
    "on cd.notify MMCN_EXPAND\n"
    "  ns.insert name=FolderA cookie=1 children=0 parent=$param\n"
    "  ns.insert name=FolderB cookie=2 children=0 parent=$param\n"
    "on menu.add scope cookie=1\n"
    "  menu.item name=\"A first\" status=\"a1\" cmd=11 ip=top\n"
    "  menu.item name=\"A task\" cmd=12 ip=task\n"
    "on menu.add scope cookie=2\n"
    "  menu.item name=\"B first\" cmd=21 ip=top\n"
    "  menu.item name=\"B task\" cmd=22 ip=task\n"
    "  menu.item name=\"B close\" cmd=23 ip=task\n"
    "  menu.item name=\"B quit\" cmd=24 ip=task\n"
    "on menu.command 11\n"
    "  log text=ran-11\n"
    "on menu.command 21\n"
    "  log text=ran-21\n"
    "on menu.command 23\n"
    "  log text=closing-own-window\n"
    "  con.closeview pump=400\n"
    "  log text=after-close\n"
    "on menu.command 24\n"
    "  log text=quit\n"
    "  con.close\n";

static HWND ChildTree(HWND hView)
{
    FINDCLASS f = { 0, L"SysTreeView32", NULL };
    EnumChildWindows(hView, FindChildByClass, (LPARAM)&f);
    return f.hwnd;
}

/* select the child of the root named by position (0 = first) in a view */
static void SelectFolder(HWND hView, int index)
{
    HWND hTree = ChildTree(hView);
    if (!hTree)
        return;
    LRESULT hRoot = SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    SendMessageW(hTree, TVM_EXPAND, TVE_EXPAND, hRoot);
    LRESULT h = SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_CHILD, hRoot);
    while (index-- > 0 && h)
        h = SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_NEXT, h);
    if (h)
        SendMessageW(hTree, TVM_SELECTITEM, TVGN_CARET, h);
}

static void SelectRoot(HWND hView)
{
    HWND hTree = ChildTree(hView);
    if (!hTree)
        return;
    LRESULT hRoot = SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    SendMessageW(hTree, TVM_SELECTITEM, TVGN_CARET, hRoot);
}

static void test_two_windows()
{
    WCHAR szProgram[MAX_PATH];
    GetSystemDirectoryW(szProgram, _countof(szProgram));
    lstrcatW(szProgram, L"\\mmc_new.exe");
    CAtlStringW dll = TestDir() + L"\\" + MMCTESTSNAP_DLL;
    if (GetFileAttributesW(szProgram) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("the console program or the test snap-in is not installed\n");
        return;
    }
    HMODULE hMod = LoadLibraryW(dll);
    typedef HRESULT (WINAPI *PFN)();
    PFN pfnReg = hMod ? (PFN)GetProcAddress(hMod, "DllRegisterServer") : NULL;
    PFN pfnUnreg = hMod ? (PFN)GetProcAddress(hMod, "DllUnregisterServer") : NULL;
    if (!pfnReg || !pfnUnreg)
    {
        ok(0, "the test snap-in has no registration\n");
        return;
    }
    pfnUnreg();
    if (FAILED(pfnReg()))
    {
        skip("cannot register the test snap-in (needs an administrator)\n");
        FreeLibrary(hMod);
        return;
    }

    CAtlStringW script = TempFile(L"mmcmenu-two-script.txt"), log = TempFile(L"mmcmenu-two.log"), console = TempFile(L"mmcmenu-two.msc");
    PROCESS_INFORMATION pi;
    if (!LaunchConsole(g_szTwoScript, script, log, console, &pi))
    {
        ok(0, "cannot start the console program: %lu\n", GetLastError());
    }
    else
    {
        FINDWND f = { pi.dwProcessId, NULL };
        for (int i = 0; i < 200 && !f.hwnd; i++)
        {
            EnumWindows(FindMainWindow, (LPARAM)&f);
            if (!f.hwnd)
                Sleep(100);
        }
        ok(f.hwnd != NULL, "the console program shows its window\n");
        HWND hMain = f.hwnd;
        HWND hMdi = hMain ? FindWindowExW(hMain, NULL, L"MDIClient", NULL) : NULL;
        HWND hView1 = hMdi ? (HWND)SendMessageW(hMdi, WM_MDIGETACTIVE, 0, 0) : NULL;
        ok(hView1 != NULL, "the first window\n");
        HMENU hAction = hMain ? FindActionPopup(hMain) : NULL;
        ok(hAction != NULL, "the Action menu\n");
        if (hAction && hView1)
        {
            int fixed = GetMenuItemCount(hAction);

            /* the second window, on the root again; then a folder each */
            SelectRoot(hView1);
            SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(1050 /* IDM_ACTION_NEW */, 0), 0);
            HWND hView2 = (HWND)SendMessageW(hMdi, WM_MDIGETACTIVE, 0, 0);
            ok(hView2 != NULL && hView2 != hView1, "the second window\n");
            if (!hView2 || hView2 == hView1)
                goto done;
            SelectFolder(hView1, 0);        /* FolderA */
            SelectFolder(hView2, 1);        /* FolderB */

            SNAPINLEAVES one, two, again;

            /* window 1 active: its items, once */
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView1, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&one, sizeof(one));
            CollectLeaves(hAction, &one);
            ok(one.count == 2 && one.Has(L"A first") && one.Has(L"A task") && !one.Has(L"B first"), "window 1 shows its items: %u\n", one.count);
            ok(one.Duplicates() == 0, "no duplicate ids\n");
            int count1 = GetMenuItemCount(hAction);

            /* switching: only the items of window 2; the menu has not grown */
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView2, 0);
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(again.Has(L"B first") && !again.Has(L"A first"), "after switching, without opening the menu: %u items, B %d A %d\n",
               again.count, again.Has(L"B first"), again.Has(L"A first"));
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&two, sizeof(two));
            CollectLeaves(hAction, &two);
            ok(two.count == 4 && two.Has(L"B first") && two.Has(L"B close") && !two.Has(L"A first"), "window 2 shows its items: %u\n", two.count);
            ok(two.Duplicates() == 0, "no duplicate ids in window 2's set\n");
            ok(GetMenuItemCount(hAction) >= fixed, "the menu keeps its own items\n");

            /* back and forth: the number of items does not drift */
            for (int i = 0; i < 3; i++)
            {
                SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView1, 0);
                SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView2, 0);
                SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            }
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(again.count == two.count && again.Duplicates() == 0, "after switching six times: %u items, %u duplicates\n", again.count, again.Duplicates());
            int count2 = GetMenuItemCount(hAction);

            /* an item that is not the snap-in's, put in among its items, stays; the set is made again whole */
            if (InsertMenuW(hAction, (UINT)fixed, MF_BYPOSITION | MF_STRING, 6990, L"Foreign item"))
            {
                SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                ok(GetMenuState(hAction, 6990, MF_BYCOMMAND) != (UINT)-1, "the item of someone else is still there\n");
                ok(GetMenuItemCount(hAction) == count2 + 1, "and the set did not change: %d items, expected %d\n", GetMenuItemCount(hAction), count2 + 1);
                ZeroMemory(&again, sizeof(again));
                CollectLeaves(hAction, &again);
                ok(again.count == two.count && again.Has(L"B first") && again.Duplicates() == 0, "the set is whole: %u items, %u duplicates\n", again.count, again.Duplicates());
                RemoveMenu(hAction, 6990, MF_BYCOMMAND);
                SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                ok(GetMenuItemCount(hAction) == count2, "without it the menu is as before: %d, expected %d\n", GetMenuItemCount(hAction), count2);
            }
            else
                skip("cannot put an item into the menu of the console program\n");

            /* a command of window 1 reaches window 1's folder */
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView1, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&one, sizeof(one));
            CollectLeaves(hAction, &one);
            UINT idA = one.IdOf(L"A first");
            ok(idA != 0, "A first has an id\n");
            if (idA)
                SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(idA, 0), 0);
            /* ... and an id that the other window's menu had is not run by this one */
            UINT idB = two.IdOf(L"B first");
            ok(idB != 0 && one.IdOf(L"B first") == 0, "B first is not in window 1's menu\n");

            /* No menu is open (the loop has ended): a command message posted to the frame runs nothing. */
            SendMessageW(hMain, WM_EXITMENULOOP, FALSE, 0);
            Sleep(300);
            if (idA)
                PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(idA, 0), 0);
            Sleep(300);

            /* A choice of the open popup runs once: the loop is entered, the popup opens, the choice is posted, the loop
               ends (the order of the real menu loop). */
            SendMessageW(hMain, WM_ENTERMENULOOP, FALSE, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            if (idA)
                PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(idA, 0), 0);
            SendMessageW(hMain, WM_EXITMENULOOP, FALSE, 0);
            Sleep(300);

            /* The popup is open on window 1 and window 2 is activated: the open menu keeps window 1's items, and what is
               chosen runs in window 1. Window 2's set comes when the menu has closed. */
            SendMessageW(hMain, WM_ENTERMENULOOP, FALSE, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView2, 0);
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(again.Has(L"A first") && !again.Has(L"B first"), "the open popup was not rebuilt: A %d B %d\n", again.Has(L"A first"), again.Has(L"B first"));
            if (idA)
                SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(idA, 0), 0);
            SendMessageW(hMain, WM_EXITMENULOOP, FALSE, 0);
            Sleep(300);
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(again.Has(L"B first") && !again.Has(L"A first"), "after the menu closed the set is window 2's: A %d B %d\n", again.Has(L"A first"), again.Has(L"B first"));

            /* The tree's context menu of window 1 (a real menu loop): choosing the snap-in's item runs it once, at once; a
               command message of the same kind posted to the window later runs nothing. */
            {
                HWND hTree1 = ChildTree(hView1);
                PostMessageW(hView1, WM_CONTEXTMENU, (WPARAM)hTree1, MAKELPARAM(0xFFFF, 0xFFFF));
                FINDCLASS popup = { pi.dwProcessId, L"#32768", NULL };
                for (int i = 0; i < 50 && !popup.hwnd; i++)
                {
                    EnumWindows(FindTopByClass, (LPARAM)&popup);
                    if (!popup.hwnd)
                        Sleep(100);
                }
                ok(popup.hwnd != NULL, "the context menu opens\n");
                UINT idCtx = 0;
                int idxCtx = -1;
                if (popup.hwnd)
                {
                    HMENU hPopup = (HMENU)SendMessageW(popup.hwnd, 0x01E1 /* MN_GETHMENU */, 0, 0);
                    for (int i = 0; hPopup && IsMenu(hPopup) && i < GetMenuItemCount(hPopup); i++)
                    {
                        MENUITEMINFO_COPY it;
                        if (GetItem(hPopup, i, &it) && !lstrcmpW(it.text, L"A first"))
                        {
                            idCtx = it.id;
                            idxCtx = i;
                        }
                    }
                    ok(idxCtx >= 0, "the context menu has the item of folder A\n");
                    if (idxCtx >= 0)
                    {
                        /* the keyboard: Down once per entry that is not a separator, up to the item */
                        int downs = 0;
                        for (int i = 0; i <= idxCtx; i++)
                        {
                            MENUITEMINFO_COPY it;
                            if (GetItem(hPopup, i, &it) && !IsSep(it))
                                downs++;
                        }
                        for (int i = 0; i < downs; i++)
                        {
                            PostMessageW(popup.hwnd, WM_KEYDOWN, VK_DOWN, 0);
                            PostMessageW(popup.hwnd, WM_KEYUP, VK_DOWN, 0);
                            Sleep(100);
                        }
                        Sleep(200);
                        PostMessageW(popup.hwnd, WM_KEYDOWN, VK_RETURN, 0);
                        PostMessageW(popup.hwnd, WM_KEYUP, VK_RETURN, 0);
                    }
                    else
                    {
                        PostMessageW(popup.hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    }
                    for (int i = 0; i < 30 && IsWindow(popup.hwnd) && IsWindowVisible(popup.hwnd); i++)
                        Sleep(100);
                    if (IsWindow(popup.hwnd) && IsWindowVisible(popup.hwnd))
                    {
                        PostMessageW(hView1, WM_CANCELMODE, 0, 0);
                        Sleep(300);
                    }
                }
                Sleep(300);
                if (idCtx)
                    PostMessageW(hView1, WM_COMMAND, MAKEWPARAM(idCtx, 0), 0);
                Sleep(300);
            }

            /* window 2: its command */
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView2, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&two, sizeof(two));
            CollectLeaves(hAction, &two);
            UINT idBfirst = two.IdOf(L"B first"), idClose = two.IdOf(L"B close"), idQuit = two.IdOf(L"B quit");
            ok(idBfirst && idClose && idQuit, "window 2's ids\n");
            if (idBfirst)
                SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(idBfirst, 0), 0);

            /* closing window 1: its items do not stay, window 2's set is intact */
            SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView1, 0);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            SendMessageW(hView1, WM_CLOSE, 0, 0);
            for (int i = 0; i < 20 && IsWindow(hView1); i++)
                Sleep(50);
            ok(!IsWindow(hView1), "window 1 is closed\n");
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(!again.Has(L"A first") && !again.Has(L"A task"), "no item of the closed window is left (%u items)\n", again.count);
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&again, sizeof(again));
            CollectLeaves(hAction, &again);
            ok(again.count == 4 && again.Has(L"B first") && again.Duplicates() == 0, "window 2's set after the close: %u items\n", again.count);
            (void)count1;
            (void)count2;

            /* a command that closes its own window from inside: the console must survive and go on */
            SendMessageW(hMain, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
            ZeroMemory(&two, sizeof(two));
            CollectLeaves(hAction, &two);
            idClose = two.IdOf(L"B close");
            idQuit = two.IdOf(L"B quit");
            if (idClose)
                SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(idClose, 0), 0);
            for (int i = 0; i < 40 && IsWindow(hView2); i++)
                Sleep(50);
            ok(!IsWindow(hView2), "the window that ran the command closed\n");
            ok(WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT, "the console is still running\n");
            ok(IsWindow(hMain), "the main window is still there\n");
            (void)idQuit;
        }
done:
        if (IsWindow(f.hwnd))
            PostMessageW(f.hwnd, WM_CLOSE, 0, 0);
        if (WaitForSingleObject(pi.hProcess, 20000) != WAIT_OBJECT_0)
        {
            ok(0, "the console program did not close\n");
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
        }
        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        ok(exitCode == 0, "exit code 0x%lx\n", exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        CAtlStringA text = ReadTextFile(log);
        int c11 = text.Find("ran-11"), c21 = text.Find("ran-21");
        ok(c11 >= 0, "window 1's command reached the snap-in\n");
        ok(c21 > c11, "window 2's command reached the snap-in\n");
        /* the menu objects of the windows hold the snap-in: when the windows are gone it can be destroyed */
        ok(text.Find("component data object destroyed") >= 0, "the snap-in object was destroyed, nothing held it back\n");
        {
            /* window 1's command ran: once from the first choice, once from the posted choice of an open popup, once from
               the choice made while the other window was activated. The bare post with no menu ran nothing. */
            int pos = 0, runs = 0;
            while ((pos = text.Find("ran-11", pos)) >= 0)
            {
                runs++;
                pos += 6;
            }
            ok(runs == 4, "the command of window 1 ran %d times, wanted 4\n", runs);
        }
        /* the data object of each command is the folder of the window that ran it */
        int a = text.Find("IExtendContextMenu::Command");
        ok(a >= 0 && text.Find("cmd=11") >= 0 && text.Find("cmd=21") >= 0, "Command was called with 11 and 21\n");
        ok(text.Find("closing-own-window") >= 0 && text.Find("after-close") > text.Find("closing-own-window"),
           "the command that closed its window ran to its end\n");

        /* MMCN_ACTIVATE: the window that loses the activation is told first (FALSE), then the one that gains it (TRUE) */
        {
            int pos = 0, n = 0, falses = 0, trues = 0, bad = 0, last = -1;
            char seq[66] = "";
            static const char Key[] = "event=MMCN_ACTIVATE arg=0x";
            while ((pos = text.Find(Key, pos)) >= 0)
            {
                pos += (int)strlen(Key);
                int arg = text[pos] == '1' ? 1 : 0;
                if (arg)
                    trues++;
                else
                    falses++;
                if (last == 0 && arg != 1)
                    bad++;          /* a FALSE must be followed by the TRUE of the window that gains */
                last = arg;
                seq[n < 63 ? n : 63] = arg ? 'T' : 'F';
                seq[n < 63 ? n + 1 : 64] = 0;
                n++;
            }
            trace("MMCN_ACTIVATE order: %s\n", seq);
            ok(trues >= 2 && falses >= 1, "MMCN_ACTIVATE arrived: %d times (%d TRUE, %d FALSE)\n", n, trues, falses);
            ok(bad == 0, "every FALSE is followed by a TRUE: %d broken\n", bad);
        }
    }

    pfnUnreg();
    FreeLibrary(hMod);
    DeleteFileW(script);
    DeleteFileW(log);
    DeleteFileW(console);
}

/* Cancels the dialogs that a process shows; the answer is the number of dialogs found. */
static BOOL CALLBACK CancelDialogOfProcess(HWND hwnd, LPARAM lParam)
{
    PDWORD p = (PDWORD)lParam;     /* [0] process id, [1] count */
    DWORD pid = 0;
    WCHAR szClass[32];

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == p[0] && IsWindowVisible(hwnd) && GetClassNameW(hwnd, szClass, _countof(szClass)) && !lstrcmpW(szClass, L"#32770"))
    {
        PostMessageW(hwnd, WM_COMMAND, IDCANCEL, 0);
        p[1]++;
    }
    return TRUE;
}

static DWORD DismissDialogs(DWORD dwProcessId)
{
    DWORD state[2] = { dwProcessId, 0 };

    EnumWindows(CancelDialogOfProcess, (LPARAM)state);
    return state[1];
}

/* The console with the Disk Management snap-in (when it is installed) in two windows; nothing is written. With
 * MMCMENU_HOLD=<seconds> in the environment the program waits before it closes the console, for a look at the screen. */
static const GUID CLSID_DiskMgmtSnapin =
    { 0xAE50D7A3, 0x1691, 0x4A03, { 0xA2, 0xF6, 0x6D, 0x87, 0xDF, 0xE4, 0xBB, 0x83 } };

/* The view of Disk Management offers to initialize a disk that has no partition table as soon as it starts, and it reads the
 * disks of the machine: when there is such a disk the offer is a modal dialog of the console program, and nothing here would
 * answer it. It is cancelled (the disk stays as it is). */
static BOOL CALLBACK CancelOfferProc(HWND hWnd, LPARAM lParam)
{
    DWORD pid = 0;
    WCHAR szClass[16];

    GetWindowThreadProcessId(hWnd, &pid);
    if (pid == (DWORD)lParam && GetClassNameW(hWnd, szClass, _countof(szClass)) && lstrcmpW(szClass, L"#32770") == 0 &&
        IsWindowVisible(hWnd))
        PostMessageW(hWnd, WM_COMMAND, IDCANCEL, 0);
    return TRUE;
}

static void test_two_windows_diskmgmt()
{
    WCHAR szKey[160], szGuid[64];
    StringFromGUID2(CLSID_DiskMgmtSnapin, szGuid, _countof(szGuid));
    lstrcpyW(szKey, L"SOFTWARE\\Microsoft\\MMC\\SnapIns\\");
    lstrcatW(szKey, szGuid);
    lstrcatW(szKey, L"\\StandAlone");
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        skip("the Disk Management snap-in is not registered\n");
        return;
    }
    RegCloseKey(hKey);

    CAtlStringW script = TempFile(L"mmcmenu-dm-script.txt"), log = TempFile(L"mmcmenu-dm.log"), console = TempFile(L"mmcmenu-dm.msc");
    PROCESS_INFORMATION pi;
    if (!LaunchConsole("", script, log, console, &pi, &CLSID_DiskMgmtSnapin))
    {
        ok(0, "cannot start the console program: %lu\n", GetLastError());
        return;
    }
    FINDWND f = { pi.dwProcessId, NULL };
    for (int i = 0; i < 300 && !f.hwnd; i++)
    {
        EnumWindows(FindMainWindow, (LPARAM)&f);
        if (!f.hwnd)
            Sleep(100);
    }
    ok(f.hwnd != NULL, "the console program shows its window\n");
    if (f.hwnd)
    {
        HWND hMdi = FindWindowExW(f.hwnd, NULL, L"MDIClient", NULL);
        HWND hView1 = (HWND)SendMessageW(hMdi, WM_MDIGETACTIVE, 0, 0);
        HMENU hAction = FindActionPopup(f.hwnd);
        ok(hView1 && hAction, "window and Action menu\n");
        if (hView1 && hAction)
        {
            for (int i = 0; i < 15; i++)    /* the snap-in's view collects the disks */
            {
                EnumWindows(CancelOfferProc, (LPARAM)pi.dwProcessId);
                Sleep(100);
            }
            SendMessageW(f.hwnd, WM_COMMAND, MAKEWPARAM(1050 /* IDM_ACTION_NEW */, 0), 0);
            HWND hView2 = (HWND)SendMessageW(hMdi, WM_MDIGETACTIVE, 0, 0);
            ok(hView2 && hView2 != hView1, "the second window\n");
            SNAPINLEAVES a, b;
            for (int round = 0; round < 3; round++)
            {
                SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView1, 0);
                SendMessageW(f.hwnd, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                ZeroMemory(&a, sizeof(a));
                CollectLeaves(hAction, &a);
                SendMessageW(hMdi, WM_MDIACTIVATE, (WPARAM)hView2, 0);
                SendMessageW(f.hwnd, WM_INITMENUPOPUP, (WPARAM)hAction, MAKELPARAM(1, FALSE));
                ZeroMemory(&b, sizeof(b));
                CollectLeaves(hAction, &b);
            }
            ok(a.count == b.count && a.Duplicates() == 0 && b.Duplicates() == 0,
               "the same menu in both windows, no duplicate ids: %u / %u items\n", a.count, b.count);
            trace("Disk Management Action menu: %u snap-in items\n", b.count);
            WCHAR szHold[16];
            if (GetEnvironmentVariableW(L"MMCMENU_HOLD", szHold, _countof(szHold)))
                Sleep(_wtoi(szHold) * 1000);
        }
        PostMessageW(f.hwnd, WM_CLOSE, 0, 0);
        /* the view offers to initialize a disk that has no partition table, and that dialog is modal: a machine with a blank disk
         * shows it, and the console closes after it is answered (cancelled here: nothing is written) */
        if (WaitForSingleObject(pi.hProcess, 3000) != WAIT_OBJECT_0)
        {
            if (DismissDialogs(pi.dwProcessId))
            {
                trace("a dialog of the snap-in was cancelled before the console closed\n");
                PostMessageW(f.hwnd, WM_CLOSE, 0, 0);
            }
        }
    }
    DWORD waitResult = WAIT_TIMEOUT;
    for (int i = 0; i < 200 && waitResult != WAIT_OBJECT_0; i++)
    {
        EnumWindows(CancelOfferProc, (LPARAM)pi.dwProcessId);
        waitResult = WaitForSingleObject(pi.hProcess, 100);
    }
    if (waitResult != WAIT_OBJECT_0)
    {
        ok(0, "the console program did not close\n");
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    ok(exitCode == 0, "exit code 0x%lx\n", exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    DeleteFileW(console);
}

START_TEST(MmcMenuDm)
{
    CoInitialize(NULL);
    test_two_windows_diskmgmt();
    CoUninitialize();
}

START_TEST(MmcMenu)
{
    HRESULT hr = CoInitialize(NULL);
    ok(hr == S_OK, "CoInitialize: 0x%lx\n", hr);

    test_layout();
    test_allowed_points();
    test_input_checks();
    test_limits();
    test_snapin_menu_in_host();
    test_console_program();
    test_two_windows();

    CoUninitialize();
}
