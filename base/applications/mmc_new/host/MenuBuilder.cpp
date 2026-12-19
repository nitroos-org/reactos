/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Context menus of snap-ins: IContextMenuCallback(2) for the host, HMENU construction, command dispatch
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"
#include "MenuBuilder.h"

#define MENU_DISABLED_FLAGS (MF_GRAYED | MF_DISABLED)

CMenuBuilder::CMenuBuilder()
    : m_Ref(1), m_bCollecting(FALSE), m_Allowed(0), m_Shown(0), m_IdFirst(0), m_IdCount(0)
{
}

CMenuBuilder::~CMenuBuilder()
{
    for (SIZE_T i = 0; i < m_Entries.Count(); i++)
        delete m_Entries.At(i);
}

CMenuBuilder *
CMenuBuilder::Create()
{
    return new CMenuBuilder();
}

STDMETHODIMP
CMenuBuilder::QueryInterface(REFIID riid, void **ppv)
{
    if (ppv == NULL)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IContextMenuCallback))
        *ppv = static_cast<IContextMenuCallback *>(this);
    else if (IsEqualIID(riid, IID_IContextMenuCallback2))
        *ppv = static_cast<IContextMenuCallback2 *>(this);
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CMenuBuilder::AddRef()
{
    return InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CMenuBuilder::Release()
{
    LONG Count = InterlockedDecrement(&m_Ref);
    if (Count == 0)
        delete this;
    return Count;
}

BOOL
CMenuBuilder::IsMainPoint(DWORD Point) const
{
    return Point == CCM_INSERTIONPOINTID_PRIMARY_TOP || Point == CCM_INSERTIONPOINTID_PRIMARY_NEW ||
           Point == CCM_INSERTIONPOINTID_PRIMARY_TASK || Point == CCM_INSERTIONPOINTID_PRIMARY_VIEW;
}

/* The submenu item with this command id among the entries before Before; -1 when there is none */
int
CMenuBuilder::FindSubmenu(LONG CommandID, int Before) const
{
    for (int i = Before - 1; i >= 0; i--)
    {
        const ENTRY *pEntry = m_Entries.At(i);
        if ((pEntry->Special & CCM_SPECIAL_SUBMENU) && pEntry->CommandID == CommandID)
            return i;
    }
    return -1;
}

/* Number of submenus above an entry plus one for the entry's own level */
int
CMenuBuilder::DepthOf(int Index) const
{
    int Depth = 1;
    while (Index >= 0)
    {
        Index = m_Entries.At(Index)->Parent;
        if (Index >= 0)
            Depth++;
    }
    return Depth;
}

HRESULT
CMenuBuilder::Collect(IExtendContextMenu *pExtend, IDataObject *pDataObject, long Allowed)
{
    if (pExtend == NULL)
        return E_POINTER;

    CBusyScope Busy;
    m_Allowed = Allowed;
    m_bCollecting = TRUE;
    AddRef();   /* the snap-in may drop its last reference to the callback inside the call */
    long AllowedOut = Allowed;
    HRESULT hr = pExtend->AddMenuItems(pDataObject, static_cast<IContextMenuCallback *>(this), &AllowedOut);
    m_bCollecting = FALSE;
    Release();
    return hr;
}

HRESULT
CMenuBuilder::Add(PCWSTR pszName, PCWSTR pszStatus, LONG CommandID, LONG InsertionPoint, LONG Flags, LONG Special)
{
    if (!m_bCollecting)
        return E_UNEXPECTED;

    BOOL bSeparator = (Special & CCM_SPECIAL_SEPARATOR) != 0;
    if (!bSeparator && (pszName == NULL || pszName[0] == 0))
        return E_INVALIDARG;

    /* Items that are never shown: tests of whether a menu exists, and the definition of an insertion point */
    if (Special & (CCM_SPECIAL_TESTONLY | CCM_SPECIAL_INSERTION_POINT))
        return S_OK;

    DWORD Point = (DWORD)InsertionPoint;
    int Parent = -1;
    if (IsMainPoint(Point))
    {
        long Bit = (Point == CCM_INSERTIONPOINTID_PRIMARY_TOP) ? CCM_INSERTIONALLOWED_TOP
                 : (Point == CCM_INSERTIONPOINTID_PRIMARY_NEW) ? CCM_INSERTIONALLOWED_NEW
                 : (Point == CCM_INSERTIONPOINTID_PRIMARY_TASK) ? CCM_INSERTIONALLOWED_TASK
                 : CCM_INSERTIONALLOWED_VIEW;
        if (!(m_Allowed & Bit))
            return S_OK;
    }
    else
    {
        Parent = FindSubmenu(InsertionPoint, (int)m_Entries.Count());
        if (Parent < 0)
            return S_OK;
        if (DepthOf(Parent) + 1 > MENUITEM_MAX_DEPTH)
            return S_OK;
    }

    if (m_Entries.Count() >= MENUITEM_MAX_COUNT)
        return S_OK;

    ENTRY *pEntry = new ENTRY();
    if (pEntry == NULL)
        return E_OUTOFMEMORY;

    if (!bSeparator)
    {
        pEntry->Name.SetString(pszName, (int)wcsnlen(pszName, MENUITEM_MAX_TEXT));
        if (pszStatus)
            pEntry->Status.SetString(pszStatus, (int)wcsnlen(pszStatus, MENUITEM_MAX_TEXT));
    }
    pEntry->CommandID = CommandID;
    pEntry->InsertionPoint = Point;
    pEntry->Flags = Flags & (MF_GRAYED | MF_DISABLED | MF_CHECKED);
    pEntry->Special = Special & (CCM_SPECIAL_SEPARATOR | CCM_SPECIAL_SUBMENU | CCM_SPECIAL_DEFAULT_ITEM);
    pEntry->Parent = Parent;
    pEntry->HostId = 0;

    if (!m_Entries.Add(pEntry))
    {
        delete pEntry;
        return E_OUTOFMEMORY;
    }

    m_Shown++;
    return S_OK;
}

STDMETHODIMP
CMenuBuilder::AddItem(CONTEXTMENUITEM *pItem)
{
    if (pItem == NULL)
        return E_POINTER;
    return Add(pItem->strName, pItem->strStatusBarText, pItem->lCommandID, pItem->lInsertionPointID, pItem->fFlags,
               pItem->fSpecialFlags);
}

STDMETHODIMP
CMenuBuilder::AddItem(CONTEXTMENUITEM2 *pItem)
{
    if (pItem == NULL)
        return E_POINTER;
    return Add(pItem->strName, pItem->strStatusBarText, pItem->lCommandID, pItem->lInsertionPointID, pItem->fFlags,
               pItem->fSpecialFlags);
}

BOOL
CMenuBuilder::HasCommands() const
{
    for (SIZE_T i = 0; i < m_Entries.Count(); i++)
    {
        const ENTRY *pEntry = m_Entries.At(i);
        if (!(pEntry->Special & (CCM_SPECIAL_SEPARATOR | CCM_SPECIAL_SUBMENU)) && !(pEntry->Flags & MENU_DISABLED_FLAGS))
            return TRUE;
    }
    return FALSE;
}

/*
 * Appends the entries of one group (the children of a submenu entry, or the entries of one insertion point of the host)
 * to hMenu. Separators at the start, at the end and doubled are left out. Returns the number of items appended.
 */
UINT
CMenuBuilder::AppendGroup(HMENU hMenu, int Parent, DWORD Point, UINT *pNextId)
{
    UINT Count = 0;
    BOOL bLastSeparator = TRUE;     /* nothing yet counts as a separator: no leading one */

    for (SIZE_T i = 0; i < m_Entries.Count(); i++)
    {
        ENTRY *pEntry = m_Entries.At(i);
        if (pEntry->Parent != Parent)
            continue;
        if (Parent < 0 && pEntry->InsertionPoint != Point)
            continue;

        if (pEntry->Special & CCM_SPECIAL_SEPARATOR)
        {
            if (!bLastSeparator && AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL))
            {
                bLastSeparator = TRUE;
                Count++;
            }
            continue;
        }

        if (pEntry->Special & CCM_SPECIAL_SUBMENU)
        {
            HMENU hSub = CreatePopupMenu();
            if (hSub == NULL)
                continue;
            UINT SubCount = AppendGroup(hSub, (int)i, 0, pNextId);
            if (SubCount == 0)
            {
                DestroyMenu(hSub);      /* a submenu without items is not shown */
                continue;
            }
            UINT Flags = MF_STRING | MF_POPUP | (pEntry->Flags & (MF_GRAYED | MF_DISABLED));
            if (!AppendMenuW(hMenu, Flags, (UINT_PTR)hSub, pEntry->Name))
            {
                DestroyMenu(hSub);
                continue;
            }
            bLastSeparator = FALSE;
            Count++;
            continue;
        }

        UINT Id = (*pNextId)++;
        UINT Flags = MF_STRING | (pEntry->Flags & (MF_GRAYED | MF_DISABLED | MF_CHECKED));
        if (!AppendMenuW(hMenu, Flags, Id, pEntry->Name))
        {
            (*pNextId)--;
            continue;
        }
        pEntry->HostId = Id;
        if (pEntry->Special & CCM_SPECIAL_DEFAULT_ITEM)
            SetMenuDefaultItem(hMenu, (UINT)GetMenuItemCount(hMenu) - 1, TRUE);
        bLastSeparator = FALSE;
        Count++;
    }

    /* no trailing separator */
    if (Count && bLastSeparator)
    {
        DeleteMenu(hMenu, (UINT)GetMenuItemCount(hMenu) - 1, MF_BYPOSITION);
        Count--;
    }
    return Count;
}

UINT
CMenuBuilder::Populate(HMENU hMenu, const MENUCAPTIONS *pCaptions, UINT IdFirst, BOOL bSeparatorFirst)
{
    static const DWORD Points[3] = { CCM_INSERTIONPOINTID_PRIMARY_NEW, CCM_INSERTIONPOINTID_PRIMARY_TASK,
                                     CCM_INSERTIONPOINTID_PRIMARY_VIEW };
    PCWSTR Captions[3] = { pCaptions ? pCaptions->pszNew : L"New", pCaptions ? pCaptions->pszTask : L"All Tasks",
                           pCaptions ? pCaptions->pszView : L"View" };

    /* a second Populate hands out the ids again */
    for (SIZE_T i = 0; i < m_Entries.Count(); i++)
        m_Entries.At(i)->HostId = 0;

    m_IdFirst = IdFirst;
    UINT NextId = IdFirst;
    int Start = GetMenuItemCount(hMenu);
    if (Start < 0)
        Start = 0;

    UINT Appended = AppendGroup(hMenu, -1, CCM_INSERTIONPOINTID_PRIMARY_TOP, &NextId);

    for (int g = 0; g < 3; g++)
    {
        HMENU hSub = CreatePopupMenu();
        if (hSub == NULL)
            continue;
        if (AppendGroup(hSub, -1, Points[g], &NextId) == 0)
        {
            DestroyMenu(hSub);
            continue;
        }
        if (AppendMenuW(hMenu, MF_STRING | MF_POPUP, (UINT_PTR)hSub, Captions[g]))
            Appended++;
        else
            DestroyMenu(hSub);
    }

    if (Appended && bSeparatorFirst && Start > 0)
    {
        InsertMenuW(hMenu, (UINT)Start, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
        Appended++;
    }

    m_IdCount = NextId - IdFirst;
    return Appended;
}

const CMenuBuilder::ENTRY *
CMenuBuilder::FindById(UINT Id) const
{
    if (Id == 0 || m_IdCount == 0 || Id < m_IdFirst || Id >= m_IdFirst + m_IdCount)
        return NULL;
    for (SIZE_T i = 0; i < m_Entries.Count(); i++)
    {
        const ENTRY *pEntry = m_Entries.At(i);
        if (pEntry->HostId == Id)
            return pEntry;
    }
    return NULL;
}

BOOL
CMenuBuilder::OwnsCommand(UINT Id) const
{
    return FindById(Id) != NULL;
}

BOOL
CMenuBuilder::GetStatusText(UINT Id, CAtlStringW &Text) const
{
    const ENTRY *pEntry = FindById(Id);
    Text.Empty();
    if (pEntry == NULL)
        return FALSE;
    Text = pEntry->Status;
    return TRUE;
}

BOOL
CMenuBuilder::GetSnapinCommand(UINT Id, LONG *plCommandID) const
{
    const ENTRY *pEntry = FindById(Id);
    if (pEntry == NULL || plCommandID == NULL)
        return FALSE;
    *plCommandID = pEntry->CommandID;
    return TRUE;
}

HRESULT
CMenuBuilder::Execute(UINT Id, IExtendContextMenu *pExtend, IDataObject *pDataObject)
{
    if (pExtend == NULL)
        return E_POINTER;

    const ENTRY *pEntry = FindById(Id);
    if (pEntry == NULL || (pEntry->Flags & MENU_DISABLED_FLAGS))
        return E_INVALIDARG;

    LONG CommandID = pEntry->CommandID;     /* copied: nothing of this object is used after the call */
    CBusyScope Busy;
    AddRef();
    HRESULT hr = pExtend->Command(CommandID, pDataObject);
    Release();
    return hr;
}
