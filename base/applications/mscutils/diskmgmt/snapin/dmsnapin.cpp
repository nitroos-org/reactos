/*
 * PROJECT:     Disk Management snap-in
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The snap-in objects: class factory, about object, scope pane and result pane, registration
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <ole2.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <mmc.h>

#include "dmsnapin.h"
#include <initguid.h>
#include "dmguids.h"
#include "resource.h"

HINSTANCE g_hModule = NULL;

/* ================================================================== helpers */

static PWSTR
CoLoadString(UINT Id)
{
    WCHAR Buffer[512];
    PWSTR p;
    int Length = LoadStringW(g_hModule, Id, Buffer, ARRAYSIZE(Buffer) - 1);

    if (Length <= 0)
        return NULL;
    p = (PWSTR)CoTaskMemAlloc((Length + 1) * sizeof(WCHAR));
    if (p)
        CopyMemory(p, Buffer, (Length + 1) * sizeof(WCHAR));
    return p;
}

/* The menu of the scope node: what applies with nothing selected, and the choice of panes. */
HRESULT
SnapinAddMenus(HWND hView, IContextMenuCallback *pCallback, LONG *pInsertionAllowed)
{
    DM_PANE Top, Bottom;
    HRESULT hr;

    if (pCallback == NULL || pInsertionAllowed == NULL)
        return E_POINTER;
    if (hView == NULL || !IsWindow(hView))
        return S_OK;

    /*
     * The menu of the scope node, and of the Action menu that is built from it, carries only what applies with nothing
     * selected: Refresh and Rescan Disks. The tasks of a disk or a volume (and its Properties) belong to the menu that is opened
     * on that item inside the view (the view's own pop-up, DmViewBuildMenu(..., TRUE)); the console has no result item to
     * hand to us, so those never come through here.
     */
    {
        MMCMENUENTRY Entries[2];

        ZeroMemory(Entries, sizeof(Entries));
        Entries[0].idName = IDS_SNAP_REFRESH;
        Entries[0].lCommandID = ID_REFRESH;
        Entries[1].idName = IDS_ACT_RESCAN;
        Entries[1].lCommandID = ID_RESCAN;
        for (int i = 0; i < 2; i++)
        {
            Entries[i].idStatus = Entries[i].idName;
            Entries[i].lInsertionPointID = (LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP;
        }
        hr = MmcAddMenuEntries(g_hModule, pCallback, Entries, 2, pInsertionAllowed, NULL);
        if (FAILED(hr))
            return hr;
    }

    /* the panes, the current choice checked */
    {
        static const struct { UINT Id, Text; DM_PANE Pane; BOOL Bottom; } Items[] =
        {
            { ID_TOP_DISKLIST, IDS_SNAP_TOP_DISKLIST, DM_PANE_DISKLIST, FALSE },
            { ID_TOP_VOLLIST,  IDS_SNAP_TOP_VOLLIST,  DM_PANE_VOLLIST,  FALSE },
            { ID_TOP_GRAPH,    IDS_SNAP_TOP_GRAPH,    DM_PANE_GRAPH,    FALSE },
            { ID_BOT_DISKLIST, IDS_SNAP_BOT_DISKLIST, DM_PANE_DISKLIST, TRUE },
            { ID_BOT_VOLLIST,  IDS_SNAP_BOT_VOLLIST,  DM_PANE_VOLLIST,  TRUE },
            { ID_BOT_GRAPH,    IDS_SNAP_BOT_GRAPH,    DM_PANE_GRAPH,    TRUE },
            { ID_BOT_HIDDEN,   IDS_SNAP_BOT_HIDDEN,   DM_PANE_HIDDEN,   TRUE },
        };
        MMCMENUENTRY Entries[ARRAYSIZE(Items)];

        DmViewGetPanes(hView, &Top, &Bottom);
        ZeroMemory(Entries, sizeof(Entries));
        for (UINT i = 0; i < ARRAYSIZE(Items); i++)
        {
            DM_PANE Now = Items[i].Bottom ? Bottom : Top;

            Entries[i].idName = Items[i].Text;
            Entries[i].idStatus = Items[i].Text;
            Entries[i].lCommandID = Items[i].Id;
            Entries[i].lInsertionPointID = (LONG)CCM_INSERTIONPOINTID_PRIMARY_VIEW;
            Entries[i].fFlags = (Now == Items[i].Pane) ? MF_CHECKED : 0;
        }
        hr = MmcAddMenuEntries(g_hModule, pCallback, Entries, ARRAYSIZE(Entries), pInsertionAllowed, NULL);
    }
    return hr;
}

HRESULT
SnapinCommand(HWND hView, LONG Id)
{
    HRESULT hr = S_OK;

    if (hView == NULL || !IsWindow(hView))
        return S_OK;
    /* only what the menu of the scope node offers; the tasks of a disk or volume run from the menu inside the view */
    MmcModuleAddRef();      /* the command may run modal loops, and the console may let go of the snap-in meanwhile */
    if (Id == ID_REFRESH)
        DmViewRefresh(hView);
    else if (Id == ID_RESCAN)
        DmViewRunAction(hView, ID_RESCAN);
    else if (Id >= ID_TOP_DISKLIST && Id <= ID_TOP_GRAPH)
        DmViewChoosePane(hView, FALSE, (DM_PANE)(Id - ID_TOP_DISKLIST));
    else if (Id >= ID_BOT_DISKLIST && Id <= ID_BOT_HIDDEN)
        DmViewChoosePane(hView, TRUE, (DM_PANE)(Id - ID_BOT_DISKLIST));
    else
        hr = E_INVALIDARG;
    MmcModuleRelease();
    return hr;
}

static HRESULT
NewDataObject(PCWSTR Name, MMC_COOKIE Cookie, DATA_OBJECT_TYPES Type, IDataObject **ppData)
{
    MMCDATAOBJECT_INFO Info;
    CMmcDataObject *pObject = NULL;
    HRESULT hr;

    if (ppData == NULL)
        return E_POINTER;
    *ppData = NULL;
    ZeroMemory(&Info, sizeof(Info));
    Info.cookie = Cookie;
    Info.type = Type;
    Info.nodeType = NODETYPE_DiskMgmtRoot;
    Info.snapinClsid = CLSID_DiskMgmtSnapin;
    Info.pszDisplayName = Name;
    hr = CMmcDataObject::Create(&Info, &pObject);
    if (SUCCEEDED(hr))
        *ppData = pObject;
    return hr;
}

static HRESULT
SameNode(IDataObject *pA, IDataObject *pB)
{
    CMmcDataObject *A = CMmcDataObject::FromDataObject(pA), *B = CMmcDataObject::FromDataObject(pB);

    if (A == NULL || B == NULL)
        return S_FALSE;
    return (A->Cookie() == B->Cookie() && A->Type() == B->Type()) ? S_OK : S_FALSE;
}

/* ================================================================== about */

class CSnapinAbout final : public ISnapinAbout
{
    LONG m_Ref;

    /* The folder picture: the program icon on a magenta background, and magenta is given back as the mask color.
 * UNVERIFIED: that the console treats this color as the transparent one is a claim about the console that is not
 * taken from public documentation here; it is a row for the Windows measurements. */
    static HBITMAP RenderFolder(int Size, COLORREF Mask)
    {
        HDC hScreen = GetDC(NULL), hDc = CreateCompatibleDC(hScreen);
        HBITMAP hBitmap = CreateCompatibleBitmap(hScreen, Size, Size), hOld;
        HICON hIcon = (HICON)LoadImageW(g_hModule, MAKEINTRESOURCEW(IDI_DISKMGMT), IMAGE_ICON, Size, Size, 0);
        HBRUSH hBrush = CreateSolidBrush(Mask);
        RECT rc = { 0, 0, Size, Size };

        hOld = (HBITMAP)SelectObject(hDc, hBitmap);
        FillRect(hDc, &rc, hBrush);
        if (hIcon)
        {
            DrawIconEx(hDc, 0, 0, hIcon, Size, Size, 0, NULL, DI_NORMAL);
            DestroyIcon(hIcon);
        }
        SelectObject(hDc, hOld);
        DeleteObject(hBrush);
        DeleteDC(hDc);
        ReleaseDC(NULL, hScreen);
        return hBitmap;
    }

public:
    CSnapinAbout() : m_Ref(1) { MmcModuleAddRef(); }
    ~CSnapinAbout() { MmcModuleRelease(); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_ISnapinAbout)
        {
            *ppv = static_cast<ISnapinAbout *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);
        if (Ref == 0)
            delete this;
        return Ref;
    }

    STDMETHODIMP GetSnapinDescription(LPOLESTR *p)
    {
        if (p == NULL)
            return E_POINTER;
        *p = CoLoadString(IDS_SNAP_DESCRIPTION);
        return *p ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetProvider(LPOLESTR *p)
    {
        if (p == NULL)
            return E_POINTER;
        *p = CoLoadString(IDS_SNAP_PROVIDER);
        return *p ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetSnapinVersion(LPOLESTR *p)
    {
        if (p == NULL)
            return E_POINTER;
        *p = CoLoadString(IDS_SNAP_VERSION);
        return *p ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetSnapinImage(HICON *phIcon)
    {
        if (phIcon == NULL)
            return E_POINTER;
        *phIcon = (HICON)LoadImageW(g_hModule, MAKEINTRESOURCEW(IDI_DISKMGMT), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
        return *phIcon ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    STDMETHODIMP GetStaticFolderImage(HBITMAP *phSmall, HBITMAP *phSmallOpen, HBITMAP *phLarge, COLORREF *pMask)
    {
        if (!phSmall || !phSmallOpen || !phLarge || !pMask)
            return E_POINTER;
        *pMask = RGB(255, 0, 255);
        *phSmall = RenderFolder(16, *pMask);
        *phSmallOpen = RenderFolder(16, *pMask);
        *phLarge = RenderFolder(32, *pMask);
        return (*phSmall && *phSmallOpen && *phLarge) ? S_OK : E_OUTOFMEMORY;
    }
};

/* ================================================================== scope pane and result pane */

class CComponentData;

class CComponent final : public IComponent, public IExtendContextMenu
{
    LONG m_Ref;
    IConsole *m_pConsole;
    IUnknown *m_pControl;
    CComponent *m_pNext;        /* the components of one IComponentData, not counted */
    CComponentData *m_pOwner;
    friend class CComponentData;

public:
    CComponent(CComponentData *pOwner);
    ~CComponent();

    HWND GetView() { return m_pControl ? ControlGetViewWindow(m_pControl) : NULL; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IComponent)
            *ppv = static_cast<IComponent *>(this);
        else if (riid == IID_IExtendContextMenu)
            *ppv = static_cast<IExtendContextMenu *>(this);
        else
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);
        if (Ref == 0)
            delete this;
        return Ref;
    }

    STDMETHODIMP Initialize(LPCONSOLE pConsole);
    STDMETHODIMP Notify(LPDATAOBJECT pData, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param);
    STDMETHODIMP Destroy(MMC_COOKIE Cookie);
    STDMETHODIMP QueryDataObject(MMC_COOKIE Cookie, DATA_OBJECT_TYPES Type, LPDATAOBJECT *ppData);
    STDMETHODIMP GetResultViewType(MMC_COOKIE Cookie, LPOLESTR *ppViewType, long *pViewOptions);
    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *pItem);
    STDMETHODIMP CompareObjects(LPDATAOBJECT pA, LPDATAOBJECT pB);

    STDMETHODIMP AddMenuItems(LPDATAOBJECT pData, IContextMenuCallback *pCallback, long *pAllowed)
    {
        return SnapinAddMenus(GetView(), pCallback, (LONG *)pAllowed);
    }
    STDMETHODIMP Command(long Id, LPDATAOBJECT pData)
    {
        return SnapinCommand(GetView(), Id);
    }
};

class CComponentData final : public IComponentData, public IExtendContextMenu
{
    LONG m_Ref;
    IConsole *m_pConsole;
    CComponent *m_pFirst;       /* every live result pane of this snap-in, not counted */
    CComponent *m_pActivated;   /* the one the console said is active (MMCN_ACTIVATE), if it says so; not counted */
    WCHAR m_Name[64];

public:
    CComponentData() : m_Ref(1), m_pConsole(NULL), m_pFirst(NULL), m_pActivated(NULL)
    {
        m_Name[0] = 0;
        LoadStringW(g_hModule, IDS_APPTITLE, m_Name, ARRAYSIZE(m_Name));
        MmcModuleAddRef();
    }
    ~CComponentData()
    {
        if (m_pConsole)
            m_pConsole->Release();
        MmcModuleRelease();
    }

    PCWSTR Name() { return m_Name; }
    void Add(CComponent *p);
    void Remove(CComponent *p);
    void SetActivated(CComponent *p) { m_pActivated = p; }
    void ClearActivated(CComponent *p) { if (m_pActivated == p) m_pActivated = NULL; }
    HWND TargetView();

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IComponentData)
            *ppv = static_cast<IComponentData *>(this);
        else if (riid == IID_IExtendContextMenu)
            *ppv = static_cast<IExtendContextMenu *>(this);
        else
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);
        if (Ref == 0)
            delete this;
        return Ref;
    }

    STDMETHODIMP Initialize(LPUNKNOWN pUnknown)
    {
        IConsole *pConsole = NULL;

        if (pUnknown == NULL)
            return E_POINTER;
        if (FAILED(pUnknown->QueryInterface(IID_IConsole, (void **)&pConsole)))
            return E_NOINTERFACE;
        if (m_pConsole)
            m_pConsole->Release();
        m_pConsole = pConsole;
        return S_OK;
    }
    STDMETHODIMP CreateComponent(LPCOMPONENT *ppComponent)
    {
        if (ppComponent == NULL)
            return E_POINTER;
        *ppComponent = new CComponent(this);
        return *ppComponent ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP Notify(LPDATAOBJECT, MMC_NOTIFY_TYPE, LPARAM, LPARAM)
    {
        /* the one scope node has no children and nothing to answer */
        return S_OK;
    }
    STDMETHODIMP Destroy()
    {
        if (m_pConsole)
        {
            m_pConsole->Release();
            m_pConsole = NULL;
        }
        return S_OK;
    }
    STDMETHODIMP QueryDataObject(MMC_COOKIE Cookie, DATA_OBJECT_TYPES Type, LPDATAOBJECT *ppData)
    {
        return NewDataObject(m_Name, Cookie, Type, ppData);
    }
    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM *pItem)
    {
        if (pItem == NULL)
            return E_POINTER;
        if (pItem->mask & SDI_STR)
            pItem->displayname = m_Name;
        return S_OK;
    }
    STDMETHODIMP CompareObjects(LPDATAOBJECT pA, LPDATAOBJECT pB)
    {
        return SameNode(pA, pB);
    }

    STDMETHODIMP AddMenuItems(LPDATAOBJECT pData, IContextMenuCallback *pCallback, long *pAllowed)
    {
        return SnapinAddMenus(TargetView(), pCallback, (LONG *)pAllowed);
    }
    STDMETHODIMP Command(long Id, LPDATAOBJECT pData)
    {
        return SnapinCommand(TargetView(), Id);
    }
};

CComponent::CComponent(CComponentData *pOwner)
    : m_Ref(1), m_pConsole(NULL), m_pControl(NULL), m_pNext(NULL), m_pOwner(pOwner)
{
    m_pOwner->AddRef();
    m_pOwner->Add(this);
    MmcModuleAddRef();
}

CComponent::~CComponent()
{
    m_pOwner->Remove(this);
    if (m_pControl)
        m_pControl->Release();
    if (m_pConsole)
        m_pConsole->Release();
    m_pOwner->Release();
    MmcModuleRelease();
}

void
CComponentData::Add(CComponent *p)
{
    p->m_pNext = m_pFirst;
    m_pFirst = p;
}

void
CComponentData::Remove(CComponent *p)
{
    for (CComponent **pp = &m_pFirst; *pp; pp = &(*pp)->m_pNext)
    {
        if (*pp == p)
        {
            *pp = p->m_pNext;
            break;
        }
    }
    ClearActivated(p);
}

/* Is the window of hView the one the user is working in? 1: yes, 0: no, -1: cannot tell. A console with an MDI client:
 * the active child contains the view. Any other: the top-level window of the view is the foreground window. */
static int
IsWindowOfUser(HWND hView)
{
    HWND hParent;

    for (hParent = GetParent(hView); hParent; hParent = GetParent(hParent))
    {
        WCHAR Class[32];

        if (GetClassNameW(hParent, Class, ARRAYSIZE(Class)) && lstrcmpiW(Class, L"MDICLIENT") == 0)
        {
            HWND hActive = (HWND)SendMessageW(hParent, WM_MDIGETACTIVE, 0, 0);

            return hActive && (hActive == hView || IsChild(hActive, hView)) ? 1 : 0;
        }
    }
    {
        HWND hTop = GetAncestor(hView, GA_ROOT), hFore = GetForegroundWindow();

        if (hFore == NULL)
            return -1;
        return hTop == hFore ? 1 : -1;
    }
}

/*
 * The view a command of the scope node's menu is for. Never "the one that last got a notification": the window the user
 * is in decides (an MDI child that is active, or the foreground window); if that cannot be told, the one the console said
 * is active (MMCN_ACTIVATE); if that is not said either, the only view there is. With several views and no way to tell,
 * nothing is chosen and the command does nothing.
 */
HWND
CComponentData::TargetView()
{
    HWND hOnly = NULL, hMatch = NULL;
    int Views = 0, Matches = 0;

    for (CComponent *p = m_pFirst; p; p = p->m_pNext)
    {
        HWND hView = p->GetView();

        if (hView == NULL || !IsWindow(hView))
            continue;
        Views++;
        hOnly = hView;
        if (IsWindowOfUser(hView) == 1)
        {
            Matches++;
            hMatch = hView;
        }
    }
    if (Matches == 1)
        return hMatch;
    if (Matches == 0 && m_pActivated)
    {
        HWND hView = m_pActivated->GetView();

        if (hView && IsWindow(hView))
            return hView;
    }
    if (Views == 1)
        return hOnly;
    return NULL;
}

STDMETHODIMP
CComponent::Initialize(LPCONSOLE pConsole)
{
    if (pConsole == NULL)
        return E_POINTER;
    pConsole->AddRef();
    if (m_pConsole)
        m_pConsole->Release();
    m_pConsole = pConsole;
    return S_OK;
}

STDMETHODIMP
CComponent::Notify(LPDATAOBJECT pData, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
{
    HWND hView;

    switch (Event)
    {
        case MMCN_INITOCX:
        {
            /* the control comes in param (arg is not used) */
            IUnknown *pUnknown = (IUnknown *)Param;

            if (pUnknown == NULL)
                return E_INVALIDARG;
            pUnknown->AddRef();
            if (m_pControl)
                m_pControl->Release();
            m_pControl = pUnknown;
            hView = GetView();
            if (hView)
            {
                DmViewRefresh(hView);
                DmViewStart(hView);
            }
            return S_OK;
        }
        case MMCN_SHOW:
        case MMCN_SELECT:
            /* what the user looks at is not decided here: see CComponentData::TargetView */
            return S_OK;
        case MMCN_ACTIVATE:
            /* arg: TRUE when the window of this result pane becomes the active one, FALSE when it stops being it */
            if (Arg)
                m_pOwner->SetActivated(this);
            else
                m_pOwner->ClearActivated(this);
            return S_OK;
        case MMCN_REFRESH:
            hView = GetView();
            if (hView)
                DmViewRefresh(hView);
            return S_OK;
        default:
            return S_FALSE;
    }
}

STDMETHODIMP
CComponent::Destroy(MMC_COOKIE)
{
    m_pOwner->ClearActivated(this);
    if (m_pControl)
    {
        m_pControl->Release();
        m_pControl = NULL;
    }
    if (m_pConsole)
    {
        m_pConsole->Release();
        m_pConsole = NULL;
    }
    return S_OK;
}

STDMETHODIMP
CComponent::QueryDataObject(MMC_COOKIE Cookie, DATA_OBJECT_TYPES Type, LPDATAOBJECT *ppData)
{
    return NewDataObject(m_pOwner->Name(), Cookie, Type, ppData);
}

STDMETHODIMP
CComponent::GetResultViewType(MMC_COOKIE, LPOLESTR *ppViewType, long *pViewOptions)
{
    PWSTR Text;

    if (ppViewType == NULL || pViewOptions == NULL)
        return E_POINTER;
    Text = (PWSTR)CoTaskMemAlloc(64 * sizeof(WCHAR));
    if (Text == NULL)
        return E_OUTOFMEMORY;
    StringFromGUID2(CLSID_DiskMgmtControl, Text, 64);
    *ppViewType = Text;
    *pViewOptions = MMC_VIEW_OPTIONS_NOLISTVIEWS;
    return S_OK;
}

STDMETHODIMP
CComponent::GetDisplayInfo(RESULTDATAITEM *pItem)
{
    if (pItem == NULL)
        return E_POINTER;
    if (pItem->mask & RDI_STR)
        pItem->str = (LPOLESTR)m_pOwner->Name();
    return S_OK;
}

STDMETHODIMP
CComponent::CompareObjects(LPDATAOBJECT pA, LPDATAOBJECT pB)
{
    return SameNode(pA, pB);
}

/* ================================================================== class factory */

template <class T>
static HRESULT
CreateObject(IUnknown *pOuter, REFIID riid, void **ppv)
{
    T *p;
    HRESULT hr;

    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    p = new T;
    if (p == NULL)
        return E_OUTOFMEMORY;
    hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}

static const MMCCLASSENTRY g_Classes[] =
{
    { &CLSID_DiskMgmtSnapin, CreateObject<CComponentData> },
    { &CLSID_DiskMgmtAbout, CreateObject<CSnapinAbout> },
    { &CLSID_DiskMgmtControl, CreateDiskMgmtControl },
};

/* ================================================================== exports */

extern "C" BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_hModule = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}

STDAPI
DllCanUnloadNow(void)
{
    HRESULT hr = MmcCanUnloadNow();

    /* Nothing of ours is alive, so no view is left: the window classes and fonts go now, here in the call of the host
     * and not in DllMain (which runs under the loader lock). If the host keeps the module, the next control makes
     * them again (DmUiInit). */
    if (hr == S_OK)
        DmUiShutdown();
    return hr;
}

STDAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    return MmcGetClassObject(g_Classes, ARRAYSIZE(g_Classes), rclsid, riid, ppv);
}

static void
FillRegInfo(MMCSNAPIN_REGINFO *pInfo, MMCSNAPIN_NODETYPE *pNode, PCWSTR Name, PCWSTR Provider, PCWSTR Version)
{
    ZeroMemory(pInfo, sizeof(*pInfo));
    pNode->pGuid = &NODETYPE_DiskMgmtRoot;
    pNode->pszName = Name;
    pInfo->cbSize = sizeof(*pInfo);
    pInfo->pClsid = &CLSID_DiskMgmtSnapin;
    pInfo->pszNameString = Name;
    pInfo->pAboutClsid = &CLSID_DiskMgmtAbout;
    pInfo->pszProvider = Provider;
    pInfo->pszVersion = Version;
    pInfo->bStandAlone = TRUE;
    pInfo->cNodeTypes = 1;
    pInfo->pNodeTypes = pNode;
}

STDAPI
DllRegisterServer(void)
{
    WCHAR Path[MAX_PATH], Name[64], Provider[64], Version[32];
    MMCSNAPIN_REGINFO Info;
    MMCSNAPIN_NODETYPE Node;
    HRESULT hr;

    if (GetModuleFileNameW(g_hModule, Path, ARRAYSIZE(Path)) == 0)
        return HRESULT_FROM_WIN32(GetLastError());
    LoadStringW(g_hModule, IDS_APPTITLE, Name, ARRAYSIZE(Name));
    LoadStringW(g_hModule, IDS_SNAP_PROVIDER, Provider, ARRAYSIZE(Provider));
    LoadStringW(g_hModule, IDS_SNAP_VERSION, Version, ARRAYSIZE(Version));
    FillRegInfo(&Info, &Node, Name, Provider, Version);

    hr = MmcRegisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtSnapin, Name, Path, NULL);
    if (SUCCEEDED(hr))
        hr = MmcRegisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtAbout, Name, Path, NULL);
    if (SUCCEEDED(hr))
        hr = MmcRegisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtControl, Name, Path, NULL);
    if (SUCCEEDED(hr))
        hr = MmcRegisterSnapin(HKEY_LOCAL_MACHINE, &Info);
    return hr;
}

STDAPI
DllUnregisterServer(void)
{
    WCHAR Name[64], Provider[64], Version[32];
    MMCSNAPIN_REGINFO Info;
    MMCSNAPIN_NODETYPE Node;
    HRESULT hr, hr2;

    LoadStringW(g_hModule, IDS_APPTITLE, Name, ARRAYSIZE(Name));
    LoadStringW(g_hModule, IDS_SNAP_PROVIDER, Provider, ARRAYSIZE(Provider));
    LoadStringW(g_hModule, IDS_SNAP_VERSION, Version, ARRAYSIZE(Version));
    FillRegInfo(&Info, &Node, Name, Provider, Version);

    /* only the keys we wrote: a node type that others extend, or a foreign key under ours, stays */
    hr = MmcUnregisterSnapin(HKEY_LOCAL_MACHINE, &Info);
    hr2 = MmcUnregisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtSnapin);
    if (SUCCEEDED(hr))
        hr = hr2;
    hr2 = MmcUnregisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtAbout);
    if (SUCCEEDED(hr))
        hr = hr2;
    hr2 = MmcUnregisterComClass(HKEY_LOCAL_MACHINE, CLSID_DiskMgmtControl);
    if (SUCCEEDED(hr))
        hr = hr2;
    return hr;
}
