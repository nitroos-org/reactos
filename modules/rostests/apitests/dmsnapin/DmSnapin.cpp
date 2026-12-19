/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests the Disk Management snap-in as a console would use it: registration, the class objects, the
 *              scope and result pane objects, the menus, and the control inside the ATL container window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test plays the console with small stand-in objects. It reads the disks of the machine (the view only
 * reads); what it checks does not depend on which disks there are. It never pumps messages, so the view's
 * offer to initialize a blank disk is not shown.
 */

#include <apitest.h>
#include <objbase.h>
#include <ole2.h>
#include <olectl.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <mmc.h>
#include <initguid.h>

#include "dmguids.h"
#include "resource.h"

typedef HRESULT (STDAPICALLTYPE *PGETCLASSOBJECT)(REFCLSID, REFIID, LPVOID *);
typedef HRESULT (STDAPICALLTYPE *PVOIDFN)(void);
typedef BOOL (WINAPI *PATLINIT)(void);
typedef HRESULT (WINAPI *PATLGETCONTROL)(HWND, IUnknown **);

static HMODULE g_hSnapin;
static PGETCLASSOBJECT g_pGetClassObject;
static PVOIDFN g_pCanUnload, g_pRegister;

/* ---------------------------------------------------------------- the console's side */

class CFakeConsole : public IConsole2
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IConsole || riid == IID_IConsole2)
        {
            *ppv = static_cast<IConsole2 *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }
    STDMETHODIMP SetHeader(LPHEADERCTRL) { return E_NOTIMPL; }
    STDMETHODIMP SetToolbar(LPTOOLBAR) { return E_NOTIMPL; }
    STDMETHODIMP QueryResultView(LPUNKNOWN *) { return E_NOTIMPL; }
    STDMETHODIMP QueryScopeImageList(LPIMAGELIST *) { return E_NOTIMPL; }
    STDMETHODIMP QueryResultImageList(LPIMAGELIST *) { return E_NOTIMPL; }
    STDMETHODIMP UpdateAllViews(LPDATAOBJECT, LPARAM, LONG_PTR) { return E_NOTIMPL; }
    STDMETHODIMP MessageBox(LPCWSTR, LPCWSTR, UINT, int *) { return E_NOTIMPL; }
    STDMETHODIMP QueryConsoleVerb(LPCONSOLEVERB *) { return E_NOTIMPL; }
    STDMETHODIMP SelectScopeItem(HSCOPEITEM) { return E_NOTIMPL; }
    STDMETHODIMP GetMainWindow(HWND *) { return E_NOTIMPL; }
    STDMETHODIMP NewWindow(HSCOPEITEM, unsigned long) { return E_NOTIMPL; }
    STDMETHODIMP Expand(HSCOPEITEM, BOOL) { return E_NOTIMPL; }
    STDMETHODIMP IsTaskpadViewPreferred() { return E_NOTIMPL; }
    STDMETHODIMP SetStatusText(LPOLESTR) { return E_NOTIMPL; }
};

struct MENUROW
{
    LONG Id, Insertion, Flags, Special;
};

class CFakeCallback : public IContextMenuCallback
{
public:
    MENUROW Rows[64];
    int Count;

    CFakeCallback() : Count(0) { }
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
        if (Count < 64)
        {
            Rows[Count].Id = pItem->lCommandID;
            Rows[Count].Insertion = pItem->lInsertionPointID;
            Rows[Count].Flags = pItem->fFlags;
            Rows[Count].Special = pItem->fSpecialFlags;
            Count++;
        }
        return S_OK;
    }
    const MENUROW *Find(LONG Id)
    {
        for (int i = 0; i < Count; i++)
            if (Rows[i].Id == Id && !(Rows[i].Special & CCM_SPECIAL_SEPARATOR))
                return &Rows[i];
        return NULL;
    }
    int CountAt(LONG Insertion, LONG Flag)
    {
        int n = 0;

        for (int i = 0; i < Count; i++)
            if (Rows[i].Insertion == Insertion && (Flag == 0 || (Rows[i].Flags & Flag)))
                n++;
        return n;
    }
};

#define TOP_POINT   ((LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP)
#define TASK_POINT  ((LONG)CCM_INSERTIONPOINTID_PRIMARY_TASK)
#define VIEW_POINT  ((LONG)CCM_INSERTIONPOINTID_PRIMARY_VIEW)

/* ---------------------------------------------------------------- helpers */

static BOOL
KeyHasValue(HKEY hRoot, PCWSTR Path, PCWSTR Name, PCWSTR Expected)
{
    WCHAR Value[MAX_PATH];
    DWORD Size = sizeof(Value), Type;
    HKEY hKey;
    BOOL Ok = FALSE;

    if (RegOpenKeyExW(hRoot, Path, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(hKey, Name, NULL, &Type, (BYTE *)Value, &Size) == ERROR_SUCCESS && Type == REG_SZ)
        Ok = (Expected == NULL) || (lstrcmpiW(Value, Expected) == 0);
    RegCloseKey(hKey);
    return Ok;
}

static BOOL
KeyExists(HKEY hRoot, PCWSTR Path)
{
    HKEY hKey;

    if (RegOpenKeyExW(hRoot, Path, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static void
CheckRegistration(void)
{
    static const CLSID *Classes[] = { &CLSID_DiskMgmtSnapin, &CLSID_DiskMgmtAbout, &CLSID_DiskMgmtControl };
    WCHAR Id[64], Node[64], Path[256], Module[MAX_PATH];
    BOOL All = TRUE;

    StringFromGUID2(CLSID_DiskMgmtSnapin, Id, ARRAYSIZE(Id));
    StringFromGUID2(NODETYPE_DiskMgmtRoot, Node, ARRAYSIZE(Node));

    for (int Pass = 0; Pass < 2; Pass++)
    {
        All = TRUE;
        for (int i = 0; i < 3; i++)
        {
            WCHAR Class[64];

            StringFromGUID2(*Classes[i], Class, ARRAYSIZE(Class));
            wsprintfW(Path, L"CLSID\\%s\\InprocServer32", Class);
            if (!KeyHasValue(HKEY_CLASSES_ROOT, Path, NULL, NULL) ||
                !KeyHasValue(HKEY_CLASSES_ROOT, Path, L"ThreadingModel", L"Apartment"))
                All = FALSE;
        }
        wsprintfW(Path, L"Software\\Microsoft\\MMC\\SnapIns\\%s", Id);
        if (!KeyHasValue(HKEY_LOCAL_MACHINE, Path, L"NameString", NULL) ||
            !KeyHasValue(HKEY_LOCAL_MACHINE, Path, L"Provider", NULL) ||
            !KeyHasValue(HKEY_LOCAL_MACHINE, Path, L"Version", NULL))
            All = FALSE;
        wsprintfW(Path, L"Software\\Microsoft\\MMC\\SnapIns\\%s\\StandAlone", Id);
        if (!KeyExists(HKEY_LOCAL_MACHINE, Path))
            All = FALSE;
        wsprintfW(Path, L"Software\\Microsoft\\MMC\\SnapIns\\%s\\NodeTypes\\%s", Id, Node);
        if (!KeyExists(HKEY_LOCAL_MACHINE, Path))
            All = FALSE;
        wsprintfW(Path, L"Software\\Microsoft\\MMC\\NodeTypes\\%s", Node);
        if (!KeyExists(HKEY_LOCAL_MACHINE, Path))
            All = FALSE;

        if (Pass == 0)
        {
            /* the setup registers the snap-in; a miss here is a failure, and then we register it ourselves */
            ok(All, "the snap-in is registered after setup\n");
            if (All)
                break;
            HRESULT hr = g_pRegister();
            ok(hr == S_OK, "DllRegisterServer returned 0x%lx\n", (long)hr);
        }
        else
            ok(All, "DllRegisterServer writes every registration key\n");
    }

    GetModuleFileNameW(g_hSnapin, Module, ARRAYSIZE(Module));
    wsprintfW(Path, L"CLSID\\%s\\InprocServer32", Id);
    ok(KeyHasValue(HKEY_CLASSES_ROOT, Path, NULL, Module), "InprocServer32 names the loaded module\n");
}

/* Unregistration removes our keys and no others: a key that another package put under our node type stays. */
static void
CheckUnregistration(void)
{
    static const CLSID *Classes[] = { &CLSID_DiskMgmtSnapin, &CLSID_DiskMgmtAbout, &CLSID_DiskMgmtControl };
    WCHAR Id[64], Node[64], Path[256], Foreign[300];
    PVOIDFN pUnregister = (PVOIDFN)GetProcAddress(g_hSnapin, "DllUnregisterServer");
    HKEY hKey;
    BOOL Gone = TRUE;

    ok(pUnregister != NULL, "DllUnregisterServer is exported\n");
    if (pUnregister == NULL)
        return;
    StringFromGUID2(CLSID_DiskMgmtSnapin, Id, ARRAYSIZE(Id));
    StringFromGUID2(NODETYPE_DiskMgmtRoot, Node, ARRAYSIZE(Node));
    wsprintfW(Foreign, L"Software\\Microsoft\\MMC\\NodeTypes\\%s\\Extensions\\DmSnapinTestForeign", Node);

    /* somebody else extends our node type */
    ok(RegCreateKeyExW(HKEY_LOCAL_MACHINE, Foreign, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS,
       "the test can write the foreign key\n");
    RegCloseKey(hKey);

    HRESULT hr = pUnregister();
    ok(hr == S_OK, "DllUnregisterServer: 0x%lx\n", (long)hr);

    for (int i = 0; i < 3; i++)
    {
        WCHAR Class[64];

        StringFromGUID2(*Classes[i], Class, ARRAYSIZE(Class));
        wsprintfW(Path, L"CLSID\\%s", Class);
        if (KeyExists(HKEY_CLASSES_ROOT, Path))
            Gone = FALSE;
    }
    ok(Gone, "the three COM classes are gone\n");
    wsprintfW(Path, L"Software\\Microsoft\\MMC\\SnapIns\\%s", Id);
    ok(!KeyExists(HKEY_LOCAL_MACHINE, Path), "the SnapIns key is gone\n");
    ok(KeyExists(HKEY_LOCAL_MACHINE, Foreign), "the foreign key under our node type is still there\n");

    /* and the other way round: after registering again our keys are back and the foreign one is untouched */
    hr = g_pRegister();
    ok(hr == S_OK, "DllRegisterServer again: 0x%lx\n", (long)hr);
    ok(KeyExists(HKEY_LOCAL_MACHINE, Path), "the SnapIns key is back\n");
    ok(KeyExists(HKEY_LOCAL_MACHINE, Foreign), "the foreign key is untouched by registering\n");

    /* remove the test's own key, and only it */
    wsprintfW(Path, L"Software\\Microsoft\\MMC\\NodeTypes\\%s\\Extensions\\DmSnapinTestForeign", Node);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, Path);
    wsprintfW(Path, L"Software\\Microsoft\\MMC\\NodeTypes\\%s\\Extensions", Node);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, Path);
    CheckRegistration();
}

static UINT
Fmt(PCWSTR Name)
{
    return RegisterClipboardFormatW(Name);
}

static HRESULT
GetFormat(IDataObject *pData, PCWSTR Name, STGMEDIUM *pMedium)
{
    FORMATETC Fe;

    Fe.cfFormat = (CLIPFORMAT)Fmt(Name);
    Fe.ptd = NULL;
    Fe.dwAspect = DVASPECT_CONTENT;
    Fe.lindex = -1;
    Fe.tymed = TYMED_HGLOBAL;
    return pData->GetData(&Fe, pMedium);
}

static void
CheckDataObject(IDataObject *pData)
{
    STGMEDIUM Medium;
    HRESULT hr;
    FORMATETC Fe;
    PVOID p;

    hr = GetFormat(pData, CCF_NODETYPE, &Medium);
    ok(hr == S_OK, "CCF_NODETYPE: 0x%lx\n", (long)hr);
    if (hr == S_OK)
    {
        p = GlobalLock(Medium.hGlobal);
        ok(p && IsEqualGUID(*(GUID *)p, NODETYPE_DiskMgmtRoot), "node type\n");
        GlobalUnlock(Medium.hGlobal);
        ReleaseStgMedium(&Medium);
    }
    hr = GetFormat(pData, CCF_SZNODETYPE, &Medium);
    ok(hr == S_OK, "CCF_SZNODETYPE: 0x%lx\n", (long)hr);
    if (hr == S_OK)
    {
        WCHAR Expected[64];

        StringFromGUID2(NODETYPE_DiskMgmtRoot, Expected, ARRAYSIZE(Expected));
        p = GlobalLock(Medium.hGlobal);
        ok(p && lstrcmpiW((PCWSTR)p, Expected) == 0, "node type string\n");
        GlobalUnlock(Medium.hGlobal);
        ReleaseStgMedium(&Medium);
    }
    hr = GetFormat(pData, CCF_DISPLAY_NAME, &Medium);
    ok(hr == S_OK, "CCF_DISPLAY_NAME: 0x%lx\n", (long)hr);
    if (hr == S_OK)
    {
        p = GlobalLock(Medium.hGlobal);
        ok(p && lstrlenW((PCWSTR)p) > 0, "display name is empty\n");
        GlobalUnlock(Medium.hGlobal);
        ReleaseStgMedium(&Medium);
    }
    hr = GetFormat(pData, CCF_SNAPIN_CLASSID, &Medium);
    ok(hr == S_OK, "CCF_SNAPIN_CLASSID: 0x%lx\n", (long)hr);
    if (hr == S_OK)
    {
        p = GlobalLock(Medium.hGlobal);
        ok(p && IsEqualGUID(*(GUID *)p, CLSID_DiskMgmtSnapin), "snap-in class id\n");
        GlobalUnlock(Medium.hGlobal);
        ReleaseStgMedium(&Medium);
    }

    /* a format the object does not know */
    Fe.cfFormat = CF_TEXT;
    Fe.ptd = NULL;
    Fe.dwAspect = DVASPECT_CONTENT;
    Fe.lindex = -1;
    Fe.tymed = TYMED_HGLOBAL;
    ok(pData->QueryGetData(&Fe) == DV_E_FORMATETC, "unknown format\n");
    Fe.cfFormat = (CLIPFORMAT)Fmt(CCF_NODETYPE);
    Fe.tymed = TYMED_ISTREAM;
    ok(pData->QueryGetData(&Fe) == DV_E_TYMED, "wrong medium\n");
}

static void
CheckMenus(IExtendContextMenu *pMenu, IDataObject *pData, BOOL ExpectCheckedBottom, LONG HiddenChecked)
{
    CFakeCallback Callback;
    LONG Allowed = CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_TASK | CCM_INSERTIONALLOWED_VIEW;
    HRESULT hr = pMenu->AddMenuItems(pData, &Callback, &Allowed);

    ok(hr == S_OK, "AddMenuItems: 0x%lx\n", (long)hr);
    ok(Callback.Find(ID_REFRESH) != NULL, "Refresh is offered\n");
    ok(Callback.Find(ID_RESCAN) != NULL, "Rescan is offered\n");
    /* the menu of the scope node carries what applies with nothing selected, never the tasks of a disk or volume */
    ok(Callback.Find(ID_PROPERTIES) == NULL, "Properties of an item is not in the scope menu\n");
    ok(Callback.CountAt(TASK_POINT, 0) == 0, "no task items in the scope menu, got %d\n", Callback.CountAt(TASK_POINT, 0));
    for (int i = 0; i < Callback.Count; i++)
    {
        LONG Id = Callback.Rows[i].Id;

        if (Callback.Rows[i].Special & CCM_SPECIAL_SEPARATOR)
            continue;
        ok(!(Id >= ID_ACT_FIRST && Id <= ID_ACT_LAST) || Id == ID_RESCAN, "scope menu offers the item command %ld\n", (long)Id);
    }
    ok(Callback.CountAt(VIEW_POINT, 0) == 7, "seven view items, got %d\n", Callback.CountAt(VIEW_POINT, 0));
    ok(Callback.CountAt(VIEW_POINT, MF_CHECKED) == 2, "one top and one bottom pane are checked, got %d\n",
       Callback.CountAt(VIEW_POINT, MF_CHECKED));
    if (ExpectCheckedBottom)
    {
        const MENUROW *Row = Callback.Find(ID_BOT_HIDDEN);

        ok(Row && ((Row->Flags & MF_CHECKED) != 0) == (HiddenChecked != 0), "Bottom: Hidden check state\n");
    }

    /* only the groups the console allows */
    Callback.Count = 0;
    Allowed = CCM_INSERTIONALLOWED_TOP;
    pMenu->AddMenuItems(pData, &Callback, &Allowed);
    ok(Callback.CountAt(VIEW_POINT, 0) == 0 && Callback.CountAt(TASK_POINT, 0) == 0, "only the top group\n");
    ok(Callback.CountAt(TOP_POINT, 0) == 2, "two top items, got %d\n", Callback.CountAt(TOP_POINT, 0));
}

/* ---------------------------------------------------------------- the menu opened on an item in the view */

static LONG g_PopupIds[64];
static int g_PopupCount;
static BOOL g_PopupSeen;

static void
CollectMenu(HMENU hMenu, int Depth)
{
    int Count = GetMenuItemCount(hMenu), i;

    for (i = 0; i < Count && g_PopupCount < 64; i++)
    {
        HMENU hSub = GetSubMenu(hMenu, i);
        UINT Id = GetMenuItemID(hMenu, i);

        if (hSub && Depth < 3)
            CollectMenu(hSub, Depth + 1);
        else if (Id != 0 && Id != (UINT)-1)
            g_PopupIds[g_PopupCount++] = (LONG)Id;
    }
}

static DWORD WINAPI
PopupWatcher(LPVOID Param)
{
    HWND hOwner = (HWND)Param;
    int i;

    for (i = 0; i < 100; i++)
    {
        HWND hMenuWnd = FindWindowW(L"#32768", NULL);

        if (hMenuWnd)
        {
            HMENU hPopup = (HMENU)SendMessageW(hMenuWnd, 0x01E1 /* MN_GETHMENU */, 0, 0);

            if (hPopup)
            {
                CollectMenu(hPopup, 0);
                g_PopupSeen = TRUE;
            }
            PostMessageW(hOwner, WM_CANCELMODE, 0, 0);
            keybd_event(VK_ESCAPE, 0, 0, 0);
            keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
            return 0;
        }
        Sleep(100);
    }
    return 1;
}

static BOOL
PopupHas(LONG Id)
{
    for (int i = 0; i < g_PopupCount; i++)
        if (g_PopupIds[i] == Id)
            return TRUE;
    return FALSE;
}

/* The view posts a message to itself when it starts; a disk without a partition table makes it open the
   offer to initialize. Let that happen now, outside of the pop-up, where the watcher cancels the offer. */
static void
DispatchPending(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(20);
    }
}

/* A volume is selected in the view and its pop-up is opened: this is where the tasks of the item are. */
static void
CheckItemMenu(PCWSTR What, HWND hView)
{
    HWND hVolumes = GetDlgItem(hView, IDC_VOLLIST);
    LVITEMW Item;
    HANDLE hThread;

    DispatchPending(1500);
    if (hVolumes == NULL || SendMessageW(hVolumes, LVM_GETITEMCOUNT, 0, 0) < 1)
    {
        skip("%ls: no volume to select\n", What);
        return;
    }
    ZeroMemory(&Item, sizeof(Item));
    Item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    Item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(hVolumes, LVM_SETITEMSTATE, 0, (LPARAM)&Item);

    g_PopupCount = 0;
    g_PopupSeen = FALSE;
    hThread = CreateThread(NULL, 0, PopupWatcher, hView, 0, NULL);
    SendMessageW(hView, WM_CONTEXTMENU, (WPARAM)hVolumes, MAKELPARAM(-1, -1));
    if (hThread)
    {
        WaitForSingleObject(hThread, 15000);
        CloseHandle(hThread);
    }
    ok(g_PopupSeen, "%ls: the pop-up of the selected volume opened\n", What);
    if (g_PopupSeen)
    {
        ok(PopupHas(ID_PROPERTIES), "%ls: the item menu has Properties\n", What);
        ok(PopupHas(ID_FORMAT), "%ls: the item menu has Format\n", What);
        ok(PopupHas(ID_DELETE_VOLUME), "%ls: the item menu has Delete Volume\n", What);
        ok(!PopupHas(ID_REFRESH), "%ls: Refresh is not an item task\n", What);
    }
}

/* ---------------------------------------------------------------- the control in the container */

static HWND
MakeHost(void)
{
    return CreateWindowExW(0, L"STATIC", L"DmSnapinHost", WS_POPUP, 0, 0, 640, 480, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

/*
 * One round: host window, AtlAxWin child that creates the control, a component that receives INITOCX, menus and
 * commands. Everything is released at the end.
 */
static void
RunSession(PCWSTR What, IComponentData *pData, BOOL CheckSize)
{
    HMODULE hAtl = GetModuleHandleW(L"atl.dll");
    PATLGETCONTROL pGetControl = hAtl ? (PATLGETCONTROL)GetProcAddress(hAtl, "AtlAxGetControl") : NULL;
    WCHAR Clsid[64];
    HWND hHost, hAx;
    IUnknown *pControl = NULL;
    IComponent *pComponent = NULL;
    IDataObject *pObject = NULL;
    IExtendContextMenu *pMenu = NULL;
    HRESULT hr;

    hHost = MakeHost();
    ok(hHost != NULL, "%ls: host window\n", What);
    if (hHost == NULL || pGetControl == NULL)
    {
        skip("%ls: no host or no AtlAxGetControl\n", What);
        if (hHost)
            DestroyWindow(hHost);
        return;
    }
    StringFromGUID2(CLSID_DiskMgmtControl, Clsid, ARRAYSIZE(Clsid));
    hAx = CreateWindowExW(0, L"AtlAxWin", Clsid, WS_CHILD | WS_VISIBLE, 10, 10, 400, 300, hHost, NULL,
                          GetModuleHandleW(NULL), NULL);
    ok(hAx != NULL, "%ls: AtlAxWin window: %lu\n", What, GetLastError());
    if (hAx == NULL)
    {
        DestroyWindow(hHost);
        return;
    }
    hr = pGetControl(hAx, &pControl);
    ok(hr == S_OK && pControl, "%ls: AtlAxGetControl: 0x%lx\n", What, (long)hr);
    if (pControl)
    {
        HWND hView = NULL;
        IOleWindow *pWindow = NULL;
        WCHAR Class[64];
        RECT rcAx, rcView;

        hr = pControl->QueryInterface(IID_IOleWindow, (void **)&pWindow);
        ok(hr == S_OK, "%ls: IOleWindow\n", What);
        if (pWindow)
        {
            hr = pWindow->GetWindow(&hView);
            ok(hr == S_OK && hView, "%ls: the control has a window: 0x%lx\n", What, (long)hr);
            pWindow->Release();
        }
        if (hView)
        {
            GetClassNameW(hView, Class, ARRAYSIZE(Class));
            ok(lstrcmpW(Class, L"DiskMgmtView") == 0, "%ls: the window is a DiskMgmtView, not %ls\n", What, Class);
            ok(GetAncestor(hView, GA_ROOT) == hHost, "%ls: the view lives inside the host\n", What);
            ok(IsWindowVisible(hView) || !IsWindowVisible(hHost), "%ls: the view is visible\n", What);
            if (CheckSize)
            {
                MoveWindow(hAx, 10, 10, 500, 260, TRUE);
                GetClientRect(hAx, &rcAx);
                GetClientRect(hView, &rcView);
                ok(rcView.right - rcView.left == rcAx.right - rcAx.left &&
                   rcView.bottom - rcView.top == rcAx.bottom - rcAx.top,
                   "%ls: the view follows the container: view %ldx%ld, container %ldx%ld\n", What,
                   rcView.right - rcView.left, rcView.bottom - rcView.top,
                   rcAx.right - rcAx.left, rcAx.bottom - rcAx.top);
            }
        }

        if (hView)
        {
            HWND hVolumes = GetDlgItem(hView, IDC_VOLLIST), hDisks = GetDlgItem(hView, IDC_DISKLIST);
            LRESULT Volumes = hVolumes ? SendMessageW(hVolumes, LVM_GETITEMCOUNT, 0, 0) : -1;
            LRESULT Disks = hDisks ? SendMessageW(hDisks, LVM_GETITEMCOUNT, 0, 0) : -1;

            trace("%ls: the view lists %ld disks and %ld volumes\n", What, (long)Disks, (long)Volumes);
            ok(hVolumes != NULL && hDisks != NULL, "%ls: the view has its two lists\n", What);
            if (CheckSize)
                ok(Volumes >= 1 && Disks >= 1, "%ls: the system disk and volume are listed\n", What);
        }

        /* the console now tells the result pane about its control */
        hr = pData->CreateComponent(&pComponent);
        ok(hr == S_OK && pComponent, "%ls: CreateComponent: 0x%lx\n", What, (long)hr);
        if (pComponent)
        {
            CFakeConsole Console;
            LPOLESTR ViewType = NULL;
            long Options = 0;
            WCHAR Expected[64];

            hr = pComponent->Initialize(&Console);
            ok(hr == S_OK, "%ls: IComponent::Initialize: 0x%lx\n", What, (long)hr);
            hr = pComponent->GetResultViewType(0, &ViewType, &Options);
            ok(hr == S_OK && ViewType, "%ls: GetResultViewType: 0x%lx\n", What, (long)hr);
            StringFromGUID2(CLSID_DiskMgmtControl, Expected, ARRAYSIZE(Expected));
            ok(ViewType && lstrcmpiW(ViewType, Expected) == 0, "%ls: the result view is our control\n", What);
            ok(Options & MMC_VIEW_OPTIONS_NOLISTVIEWS, "%ls: no list view options\n", What);
            if (ViewType)
                CoTaskMemFree(ViewType);

            hr = pComponent->QueryDataObject(0, CCT_RESULT, &pObject);
            ok(hr == S_OK && pObject, "%ls: QueryDataObject: 0x%lx\n", What, (long)hr);
            hr = pComponent->Notify(pObject, MMCN_INITOCX, (LPARAM)pControl, 0);
            ok(hr == E_INVALIDARG, "%ls: the control is in param, not in arg: 0x%lx\n", What, (long)hr);
            hr = pComponent->Notify(pObject, MMCN_INITOCX, 0, (LPARAM)pControl);
            ok(hr == S_OK, "%ls: MMCN_INITOCX: 0x%lx\n", What, (long)hr);
            hr = pComponent->Notify(pObject, MMCN_SHOW, TRUE, 0);
            ok(hr == S_OK, "%ls: MMCN_SHOW: 0x%lx\n", What, (long)hr);
            ok(pComponent->Notify(pObject, MMCN_ADD_IMAGES, 0, 0) == S_FALSE, "%ls: unknown notification\n", What);

            hr = pComponent->QueryInterface(IID_IExtendContextMenu, (void **)&pMenu);
            ok(hr == S_OK && pMenu, "%ls: IExtendContextMenu on the component\n", What);
            if (pMenu)
            {
                CheckMenus(pMenu, pObject, FALSE, 0);
                if (hView)
                {
                    /* with an item selected the scope menu stays the same, the item has its own menu */
                    CheckItemMenu(What, hView);
                    CheckMenus(pMenu, pObject, FALSE, 0);
                }
                hr = pMenu->Command(ID_REFRESH, pObject);
                ok(hr == S_OK, "%ls: Refresh: 0x%lx\n", What, (long)hr);
                hr = pMenu->Command(ID_BOT_HIDDEN, pObject);
                ok(hr == S_OK, "%ls: Bottom hidden: 0x%lx\n", What, (long)hr);
                CheckMenus(pMenu, pObject, TRUE, 1);
                hr = pMenu->Command(ID_BOT_GRAPH, pObject);
                ok(hr == S_OK, "%ls: Bottom graph: 0x%lx\n", What, (long)hr);
                CheckMenus(pMenu, pObject, TRUE, 0);
                hr = pMenu->Command(9999, pObject);
                ok(hr == E_INVALIDARG, "%ls: unknown command: 0x%lx\n", What, (long)hr);

                /* the scope pane's menu goes to the result pane that is showing */
                IExtendContextMenu *pScopeMenu = NULL;

                if (SUCCEEDED(pData->QueryInterface(IID_IExtendContextMenu, (void **)&pScopeMenu)))
                {
                    CheckMenus(pScopeMenu, pObject, FALSE, 0);
                    pScopeMenu->Release();
                }
                pMenu->Release();
            }
            pComponent->Notify(pObject, MMCN_REFRESH, 0, 0);
            if (pObject)
                pObject->Release();
            pComponent->Destroy(0);
            pComponent->Release();
        }
        pControl->Release();
    }
    DestroyWindow(hHost);
}

/* ---------------------------------------------------------------- two result panes of one snap-in */

struct SIDE
{
    HWND hAx, hView;
    IUnknown *pControl;
    IComponent *pComp;
    IDataObject *pObj;
    IExtendContextMenu *pMenu;
};

static BOOL
MakeSide(IComponentData *pData, CFakeConsole *pConsole, HWND hParent, SIDE *pSide)
{
    HMODULE hAtl = GetModuleHandleW(L"atl.dll");
    PATLGETCONTROL pGetControl = hAtl ? (PATLGETCONTROL)GetProcAddress(hAtl, "AtlAxGetControl") : NULL;
    WCHAR Clsid[64];
    IOleWindow *pWindow = NULL;
    RECT rc;

    ZeroMemory(pSide, sizeof(*pSide));
    if (pGetControl == NULL)
        return FALSE;
    GetClientRect(hParent, &rc);
    StringFromGUID2(CLSID_DiskMgmtControl, Clsid, ARRAYSIZE(Clsid));
    pSide->hAx = CreateWindowExW(0, L"AtlAxWin", Clsid, WS_CHILD | WS_VISIBLE, 0, 0, 300, 200, hParent, NULL,
                                 GetModuleHandleW(NULL), NULL);
    if (pSide->hAx == NULL || FAILED(pGetControl(pSide->hAx, &pSide->pControl)) || pSide->pControl == NULL)
        return FALSE;
    if (SUCCEEDED(pSide->pControl->QueryInterface(IID_IOleWindow, (void **)&pWindow)))
    {
        pWindow->GetWindow(&pSide->hView);
        pWindow->Release();
    }
    if (FAILED(pData->CreateComponent(&pSide->pComp)) || pSide->pComp == NULL)
        return FALSE;
    pSide->pComp->Initialize(pConsole);
    pSide->pComp->QueryDataObject(0, CCT_RESULT, &pSide->pObj);
    pSide->pComp->Notify(pSide->pObj, MMCN_INITOCX, 0, (LPARAM)pSide->pControl);
    pSide->pComp->QueryInterface(IID_IExtendContextMenu, (void **)&pSide->pMenu);
    return pSide->hView != NULL && pSide->pMenu != NULL;
}

static void
FreeSide(SIDE *pSide)
{
    if (pSide->pMenu)
        pSide->pMenu->Release();
    if (pSide->pObj)
        pSide->pObj->Release();
    if (pSide->pComp)
    {
        pSide->pComp->Destroy(0);
        pSide->pComp->Release();
    }
    if (pSide->pControl)
        pSide->pControl->Release();
}

/* is this pane choice checked in the menu of this side's own component */
static BOOL
Checked(SIDE *pSide, LONG Id)
{
    CFakeCallback Callback;
    LONG Allowed = CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_VIEW;
    const MENUROW *Row;

    pSide->pMenu->AddMenuItems(pSide->pObj, &Callback, &Allowed);
    Row = Callback.Find(Id);
    return Row && (Row->Flags & MF_CHECKED);
}

static LRESULT CALLBACK
MdiChildProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    return DefMDIChildProcW(hWnd, Message, wParam, lParam);
}

/*
 * Two console windows on one snap-in. A command of the scope node's menu acts on the window the user is in: with an MDI
 * console the active child, otherwise the one the console said is active; with no way to tell, on neither.
 */
static void
RunTwoViews(IComponentData *pData)
{
    CFakeConsole Console;
    IExtendContextMenu *pScopeMenu = NULL;
    WNDCLASSW Class;
    CLIENTCREATESTRUCT Ccs;
    MDICREATESTRUCTW Mcs;
    HWND hFrame, hClient, hChild1, hChild2, hPlain1, hPlain2;
    SIDE S1, S2;
    HRESULT hr;

    ZeroMemory(&Class, sizeof(Class));
    Class.lpfnWndProc = MdiChildProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"DmSnapinTestChild";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&Class);

    hr = pData->QueryInterface(IID_IExtendContextMenu, (void **)&pScopeMenu);
    ok(hr == S_OK && pScopeMenu, "the scope data has a menu\n");
    if (pScopeMenu == NULL)
        return;

    /* 1. an MDI console: the active child is the window of the user */
    hFrame = CreateWindowExW(0, L"STATIC", L"DmSnapinFrame", WS_POPUP, 0, 0, 800, 600, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ZeroMemory(&Ccs, sizeof(Ccs));
    Ccs.idFirstChild = 5000;
    hClient = CreateWindowExW(0, L"MDICLIENT", NULL, WS_CHILD | WS_CLIPCHILDREN, 0, 0, 800, 600, hFrame, NULL,
                              GetModuleHandleW(NULL), &Ccs);
    ZeroMemory(&Mcs, sizeof(Mcs));
    Mcs.szClass = L"DmSnapinTestChild";
    Mcs.szTitle = L"one";
    Mcs.hOwner = GetModuleHandleW(NULL);
    Mcs.x = Mcs.y = 0;
    Mcs.cx = 400;
    Mcs.cy = 300;
    hChild1 = (HWND)SendMessageW(hClient, WM_MDICREATE, 0, (LPARAM)&Mcs);
    Mcs.szTitle = L"two";
    hChild2 = (HWND)SendMessageW(hClient, WM_MDICREATE, 0, (LPARAM)&Mcs);
    ok(hClient && hChild1 && hChild2, "the MDI client and two children\n");
    if (hClient && hChild1 && hChild2 && MakeSide(pData, &Console, hChild1, &S1) && MakeSide(pData, &Console, hChild2, &S2))
    {
        SendMessageW(hClient, WM_MDIACTIVATE, (WPARAM)hChild1, 0);
        ok(SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) == (LRESULT)hChild1, "child 1 is active\n");
        ok(pScopeMenu->Command(ID_TOP_DISKLIST, NULL) == S_OK, "a pane choice with window 1 active\n");
        ok(Checked(&S1, ID_TOP_DISKLIST) && !Checked(&S2, ID_TOP_DISKLIST), "the choice reached window 1 and not window 2\n");
        SendMessageW(hClient, WM_MDIACTIVATE, (WPARAM)hChild2, 0);
        ok(SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) == (LRESULT)hChild2, "child 2 is active\n");
        ok(pScopeMenu->Command(ID_BOT_VOLLIST, NULL) == S_OK, "a pane choice with window 2 active\n");
        ok(Checked(&S2, ID_BOT_VOLLIST) && !Checked(&S1, ID_BOT_VOLLIST), "the choice reached window 2 and not window 1\n");
        ok(Checked(&S1, ID_TOP_DISKLIST) && !Checked(&S2, ID_TOP_DISKLIST), "window 1 kept its own choice\n");
        /* the notifications of the console do not move the target: window 1 is told it is shown and selected, window 2 is active */
        S1.pComp->Notify(S1.pObj, MMCN_SHOW, TRUE, 0);
        S1.pComp->Notify(S1.pObj, MMCN_SELECT, MAKELONG(1, 1), 0);
        ok(pScopeMenu->Command(ID_BOT_HIDDEN, NULL) == S_OK && Checked(&S2, ID_BOT_HIDDEN) && !Checked(&S1, ID_BOT_HIDDEN),
           "SHOW and SELECT of window 1 do not take the command from window 2\n");
        ok(pScopeMenu->Command(ID_FORMAT, NULL) == E_INVALIDARG, "the scope menu does not run item tasks\n");
        ok(pScopeMenu->Command(ID_DELETE_VOLUME, NULL) == E_INVALIDARG, "nor Delete Volume\n");
        FreeSide(&S2);
        FreeSide(&S1);
    }
    else
        ok(0, "two sides in the MDI console\n");
    DestroyWindow(hFrame);

    /* 2. no MDI, nothing foreground: the console says which window is active (MMCN_ACTIVATE), or nothing is chosen */
    hPlain1 = CreateWindowExW(0, L"STATIC", L"DmSnapinPlain1", WS_POPUP, 0, 0, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    hPlain2 = CreateWindowExW(0, L"STATIC", L"DmSnapinPlain2", WS_POPUP, 0, 0, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (MakeSide(pData, &Console, hPlain1, &S1) && MakeSide(pData, &Console, hPlain2, &S2))
    {
        ok(pScopeMenu->Command(ID_TOP_GRAPH, NULL) == S_OK, "a command with two windows and no information\n");
        ok(!Checked(&S1, ID_TOP_GRAPH) && !Checked(&S2, ID_TOP_GRAPH), "with no way to tell neither window changed\n");
        S2.pComp->Notify(S2.pObj, MMCN_ACTIVATE, TRUE, 0);
        ok(pScopeMenu->Command(ID_TOP_DISKLIST, NULL) == S_OK && Checked(&S2, ID_TOP_DISKLIST) && !Checked(&S1, ID_TOP_DISKLIST),
           "the window the console says is active gets the command\n");
        S2.pComp->Notify(S2.pObj, MMCN_ACTIVATE, FALSE, 0);
        S1.pComp->Notify(S1.pObj, MMCN_ACTIVATE, TRUE, 0);
        ok(pScopeMenu->Command(ID_TOP_GRAPH, NULL) == S_OK && Checked(&S1, ID_TOP_GRAPH) && !Checked(&S2, ID_TOP_GRAPH),
           "and when it says the other one is\n");
        FreeSide(&S2);
        FreeSide(&S1);
    }
    else
        ok(0, "two sides in plain windows\n");
    DestroyWindow(hPlain1);
    DestroyWindow(hPlain2);
    pScopeMenu->Release();
}

/* ---------------------------------------------------------------- the tests */

/*
 * The view offers to initialize a disk that has no partition table as soon as it is started, and the model reads the disks
 * of the machine: when the machine has such a disk, the offer is a modal dialog, and the menu loops of the rows below
 * dispatch the message that opens it. Nothing here answers a dialog, so a thread of the row does: it cancels the offer (the
 * disk stays as it is). The same thread ends the process with a message when the row does not end in time, so that a
 * row that waits for something reports it instead of hanging.
 */
#define ROW_LIMIT_MS 40000

static DWORD g_RowThread;
static volatile LONG g_RowDone;
static volatile LONG g_OfferSeen;

static BOOL CALLBACK
CancelDialogProc(HWND hWnd, LPARAM lParam)
{
    WCHAR Class[16];

    if (GetClassNameW(hWnd, Class, ARRAYSIZE(Class)) && lstrcmpW(Class, L"#32770") == 0 && IsWindowVisible(hWnd))
    {
        InterlockedExchange(&g_OfferSeen, 1);
        PostMessageW(hWnd, WM_COMMAND, IDCANCEL, 0);
    }
    return TRUE;
}

static DWORD WINAPI
RowWatcher(LPVOID Param)
{
    DWORD Start = GetTickCount();

    while (!g_RowDone)
    {
        EnumThreadWindows(g_RowThread, CancelDialogProc, 0);
        if (GetTickCount() - Start > ROW_LIMIT_MS)
        {
            printf("DmSnapin.cpp: the row did not end in %u seconds%s\n", ROW_LIMIT_MS / 1000,
                   g_OfferSeen ? " (a dialog of the view was cancelled on the way)" : "");
            fflush(stdout);
            ExitProcess(3);
        }
        Sleep(100);
    }
    return 0;
}

START_TEST(DmSnapin)
{
    CFakeConsole Console;
    HANDLE hWatcher;
    IClassFactory *pFactory = NULL;
    IComponentData *pData = NULL;
    ISnapinAbout *pAbout = NULL;
    HRESULT hr;
    IUnknown *pUnk = NULL;
    HMODULE hAtl;
    PATLINIT pAtlInit;

    hr = CoInitialize(NULL);
    ok(SUCCEEDED(hr), "CoInitialize: 0x%lx\n", (long)hr);

    g_RowThread = GetCurrentThreadId();
    hWatcher = CreateThread(NULL, 0, RowWatcher, NULL, 0, NULL);
    ok(hWatcher != NULL, "the watcher of the row: %lu\n", GetLastError());

    g_hSnapin = LoadLibraryW(L"dmsnapin.dll");
    ok(g_hSnapin != NULL, "dmsnapin.dll loads: %lu\n", GetLastError());
    if (g_hSnapin == NULL)
        return;
    g_pGetClassObject = (PGETCLASSOBJECT)GetProcAddress(g_hSnapin, "DllGetClassObject");
    g_pCanUnload = (PVOIDFN)GetProcAddress(g_hSnapin, "DllCanUnloadNow");
    g_pRegister = (PVOIDFN)GetProcAddress(g_hSnapin, "DllRegisterServer");
    ok(g_pGetClassObject && g_pCanUnload && g_pRegister, "the four exports are there\n");
    ok(GetProcAddress(g_hSnapin, "DllUnregisterServer") != NULL, "DllUnregisterServer is exported\n");
    if (!g_pGetClassObject || !g_pCanUnload || !g_pRegister)
        return;

    ok(g_pCanUnload() == S_OK, "nothing is alive after loading\n");
    CheckRegistration();
    CheckUnregistration();

    /* class objects */
    hr = g_pGetClassObject(IID_NULL, IID_IClassFactory, (void **)&pFactory);
    ok(hr == CLASS_E_CLASSNOTAVAILABLE, "unknown class: 0x%lx\n", (long)hr);
    hr = g_pGetClassObject(CLSID_DiskMgmtSnapin, IID_IClassFactory, (void **)&pFactory);
    ok(hr == S_OK && pFactory, "factory of the snap-in: 0x%lx\n", (long)hr);
    if (pFactory)
    {
        hr = pFactory->CreateInstance((IUnknown *)&Console, IID_IComponentData, (void **)&pUnk);
        ok(hr == CLASS_E_NOAGGREGATION, "aggregation is refused: 0x%lx\n", (long)hr);
        hr = pFactory->CreateInstance(NULL, IID_IPersist, (void **)&pUnk);
        ok(hr == E_NOINTERFACE, "an interface it does not have: 0x%lx\n", (long)hr);
        ok(g_pCanUnload() == S_FALSE, "the factory is alive\n");
        pFactory->LockServer(TRUE);
        pFactory->LockServer(FALSE);
        hr = pFactory->CreateInstance(NULL, IID_IComponentData, (void **)&pData);
        ok(hr == S_OK && pData, "IComponentData: 0x%lx\n", (long)hr);
        pFactory->Release();
        pFactory = NULL;
    }

    /* the about object */
    hr = g_pGetClassObject(CLSID_DiskMgmtAbout, IID_IClassFactory, (void **)&pFactory);
    if (hr == S_OK && pFactory)
    {
        hr = pFactory->CreateInstance(NULL, IID_ISnapinAbout, (void **)&pAbout);
        pFactory->Release();
    }
    ok(hr == S_OK && pAbout, "ISnapinAbout: 0x%lx\n", (long)hr);
    if (pAbout)
    {
        LPOLESTR Text = NULL;
        HICON hIcon = NULL;
        HBITMAP hSmall = NULL, hOpen = NULL, hLarge = NULL;
        COLORREF Mask = 0;

        hr = pAbout->GetSnapinDescription(&Text);
        ok(hr == S_OK && Text && lstrlenW(Text) > 0, "description\n");
        CoTaskMemFree(Text);
        Text = NULL;
        hr = pAbout->GetProvider(&Text);
        ok(hr == S_OK && Text && lstrlenW(Text) > 0, "provider\n");
        CoTaskMemFree(Text);
        Text = NULL;
        hr = pAbout->GetSnapinVersion(&Text);
        ok(hr == S_OK && Text && lstrlenW(Text) > 0, "version\n");
        CoTaskMemFree(Text);
        hr = pAbout->GetSnapinImage(&hIcon);
        ok(hr == S_OK && hIcon, "icon: 0x%lx\n", (long)hr);
        if (hIcon)
            DestroyIcon(hIcon);
        hr = pAbout->GetStaticFolderImage(&hSmall, &hOpen, &hLarge, &Mask);
        ok(hr == S_OK && hSmall && hOpen && hLarge, "folder images: 0x%lx\n", (long)hr);
        ok(Mask == RGB(255, 0, 255), "mask color\n");
        if (hSmall) DeleteObject(hSmall);
        if (hOpen) DeleteObject(hOpen);
        if (hLarge) DeleteObject(hLarge);
        ok(pAbout->GetProvider(NULL) == E_POINTER, "null pointer\n");
        pAbout->Release();
    }

    if (pData == NULL)
    {
        skip("no component data\n");
        return;
    }

    /* scope pane */
    ok(pData->Initialize(NULL) == E_POINTER, "Initialize(NULL)\n");
    hr = pData->Initialize(&Console);
    ok(hr == S_OK, "IComponentData::Initialize: 0x%lx\n", (long)hr);
    {
        IDataObject *pA = NULL, *pB = NULL, *pC = NULL;
        SCOPEDATAITEM Item;

        ZeroMemory(&Item, sizeof(Item));
        Item.mask = SDI_STR;
        hr = pData->GetDisplayInfo(&Item);
        ok(hr == S_OK && Item.displayname && Item.displayname[0], "scope display name\n");

        hr = pData->QueryDataObject(0, CCT_SCOPE, &pA);
        ok(hr == S_OK && pA, "QueryDataObject: 0x%lx\n", (long)hr);
        pData->QueryDataObject(0, CCT_SCOPE, &pB);
        pData->QueryDataObject(7, CCT_SCOPE, &pC);
        if (pA && pB && pC)
        {
            CheckDataObject(pA);
            ok(pData->CompareObjects(pA, pB) == S_OK, "the same node\n");
            ok(pData->CompareObjects(pA, pC) == S_FALSE, "another node\n");
            ok(pData->CompareObjects(pA, NULL) == S_FALSE, "no object\n");
        }
        if (pA) pA->Release();
        if (pB) pB->Release();
        if (pC) pC->Release();
    }

    /* without a result pane there is nothing to put into a menu, and nothing goes wrong */
    {
        IExtendContextMenu *pMenu = NULL;
        CFakeCallback Callback;
        LONG Allowed = CCM_INSERTIONALLOWED_TOP;

        hr = pData->QueryInterface(IID_IExtendContextMenu, (void **)&pMenu);
        ok(hr == S_OK && pMenu, "IExtendContextMenu on the scope object\n");
        if (pMenu)
        {
            hr = pMenu->AddMenuItems(NULL, &Callback, &Allowed);
            ok(hr == S_OK && Callback.Count == 0, "no menu without a view\n");
            ok(pMenu->Command(ID_REFRESH, NULL) == S_OK, "command without a view\n");
            pMenu->Release();
        }
    }

    /* the control in the container */
    hAtl = LoadLibraryW(L"atl.dll");
    pAtlInit = hAtl ? (PATLINIT)GetProcAddress(hAtl, "AtlAxWinInit") : NULL;
    ok(pAtlInit != NULL, "atl.dll is there\n");
    if (pAtlInit && pAtlInit())
    {
        RunSession(L"user", pData, TRUE);
        RunTwoViews(pData);

        /* a standard user: the same, with a token that has the administrators group switched off */
        HANDLE hToken = NULL, hRestricted = NULL, hImpersonation = NULL;
        BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
        DWORD SidSize = sizeof(SidBuffer);
        SID_AND_ATTRIBUTES Disable;

        Disable.Sid = SidBuffer;
        Disable.Attributes = 0;
        if (CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, SidBuffer, &SidSize) &&
            OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &hToken) &&
            CreateRestrictedToken(hToken, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &hRestricted) &&
            DuplicateTokenEx(hRestricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation,
                             &hImpersonation) &&
            SetThreadToken(NULL, hImpersonation))
        {
            BOOL IsAdmin = TRUE;

            ok(CheckTokenMembership(NULL, SidBuffer, &IsAdmin) && !IsAdmin,
               "the thread no longer runs as an administrator\n");
            RunSession(L"standard user", pData, FALSE);
            RevertToSelf();
        }
        else
            skip("no restricted token: %lu\n", GetLastError());
        if (hImpersonation) CloseHandle(hImpersonation);
        if (hRestricted) CloseHandle(hRestricted);
        if (hToken) CloseHandle(hToken);
    }
    else
        skip("AtlAxWinInit\n");

    pData->Destroy();
    pData->Release();
    /* the window classes live until the host asks whether the module can go, and is told yes */
    if (pAtlInit)
    {
        WNDCLASSEXW wc;

        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        ok(GetClassInfoExW(g_hSnapin, L"DiskMgmtView", &wc), "the view class is registered while views were made\n");
    }
    ok(g_pCanUnload() == S_OK, "everything is released: 0x%lx\n", (long)g_pCanUnload());

    /* the module goes away and comes back: the window classes must not be left behind */
    if (pAtlInit)
    {
        HMODULE hOld = g_hSnapin;
        WNDCLASSEXW wc;

        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        ok(!GetClassInfoExW(hOld, L"DiskMgmtView", &wc), "the view class went when the module said it can go\n");
        ok(!GetClassInfoExW(hOld, L"DiskMgmtGraphView", &wc), "the graph class went too\n");
        g_hSnapin = NULL;
        FreeLibrary(hOld);
        CoFreeUnusedLibraries();
        if (GetModuleHandleW(L"dmsnapin.dll") == NULL)
        {
            g_hSnapin = LoadLibraryW(L"dmsnapin.dll");
            ok(g_hSnapin != NULL, "the module loads again\n");
            if (g_hSnapin)
            {
                g_pGetClassObject = (PGETCLASSOBJECT)GetProcAddress(g_hSnapin, "DllGetClassObject");
                pFactory = NULL;
                pData = NULL;
                hr = g_pGetClassObject(CLSID_DiskMgmtSnapin, IID_IClassFactory, (void **)&pFactory);
                if (hr == S_OK && pFactory)
                {
                    hr = pFactory->CreateInstance(NULL, IID_IComponentData, (void **)&pData);
                    pFactory->Release();
                }
                ok(hr == S_OK && pData, "the snap-in object after a reload: 0x%lx\n", (long)hr);
                if (pData)
                {
                    pData->Initialize(&Console);
                    RunSession(L"after reload", pData, TRUE);
                    pData->Destroy();
                    pData->Release();
                }
            }
        }
        else
        {
            skip("the library of COM still holds the module\n");
        }
    }

    g_RowDone = 1;
    if (hWatcher)
    {
        WaitForSingleObject(hWatcher, 2000);
        CloseHandle(hWatcher);
    }
    if (g_OfferSeen)
        trace("the view offered to initialize a disk without a partition table and the row cancelled the offer\n");
}
