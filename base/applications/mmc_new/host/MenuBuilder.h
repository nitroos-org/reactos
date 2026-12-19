/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Context menus of snap-ins: IContextMenuCallback(2) for the host, HMENU construction, command dispatch
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * One menu of one object (a scope item or a result item), from the snap-in's IExtendContextMenu.
 *
 *   CMenuBuilder *p = CMenuBuilder::Create();
 *   p->Collect(pExtend, pDataObject, CCM_INSERTIONALLOWED_TOP | ...);   // IExtendContextMenu::AddMenuItems
 *   p->Populate(hMenu, Captions, idFirst);                              // items appended to a Win32 menu
 *   ... the program shows the menu; the user picks the command id N ...
 *   p->Execute(N, pExtend, pDataObject);                                // IExtendContextMenu::Command
 *   p->Release();
 *
 * Layout in the menu: the items of the insertion point TOP come first, then the items of NEW, TASK and VIEW each in a
 * submenu of its own (named by MENUCAPTIONS) that is left out when it would be empty. A submenu item (CCM_SPECIAL_SUBMENU)
 * takes the items whose insertion point is its command id.
 *
 * What the host does with input from the snap-in (the documentation leaves it open, so this is the host's choice):
 *   - AddItem outside AddMenuItems, a NULL item, a missing name (except a separator) fail; an item for an insertion
 *     point that the host did not allow, or for a submenu that does not exist, is accepted and dropped (S_OK);
 *   - names and status texts are cut at MENUITEM_MAX_TEXT characters; at most MENUITEM_MAX_COUNT items are kept and
 *     submenus nest at most MENUITEM_MAX_DEPTH deep (the rest is dropped, S_OK);
 *   - only the flags MF_GRAYED, MF_DISABLED, MF_CHECKED are used; a CCM_SPECIAL_TESTONLY item is never shown;
 *   - the host's own command ids are idFirst + position, so a snap-in's command id can be anything.
 */

#define MENUITEM_MAX_TEXT    256
#define MENUITEM_MAX_COUNT   512
#define MENUITEM_MAX_DEPTH   4

typedef struct _MENUCAPTIONS
{
    PCWSTR pszNew;      /* caption of the submenu of the insertion point NEW */
    PCWSTR pszTask;     /* TASK */
    PCWSTR pszView;     /* VIEW */
} MENUCAPTIONS;

class CMenuBuilder :
    public IContextMenuCallback,
    public IContextMenuCallback2
{
public:
    /* The new object has a reference count of 1. NULL when out of memory. */
    static CMenuBuilder *Create();

    /*
     * Asks the snap-in for its items. Items are accepted only during this call. allowed = CCM_INSERTIONALLOWED_* bits that
     * the host is willing to show. Returns what AddMenuItems returned; items that were added before a failure stay.
     */
    HRESULT Collect(IExtendContextMenu *pExtend, IDataObject *pDataObject, long Allowed);

    /* Number of items the snap-in added that are shown (separators and submenus included) */
    UINT ItemCount() const { return m_Shown; }
    /* TRUE when at least one item that can be chosen (not a separator, submenu or disabled item) is shown */
    BOOL HasCommands() const;

    /*
     * Appends the items to hMenu. Items get the command ids idFirst .. idFirst + ItemCount() - 1 (assigned in the order
     * they are added to the menu). A separator is put before the first appended item when the menu has items and
     * bSeparatorFirst is set. Returns the number of top level entries appended.
     */
    UINT Populate(HMENU hMenu, const MENUCAPTIONS *pCaptions, UINT IdFirst, BOOL bSeparatorFirst);

    /* TRUE when Id was handed out by the last Populate */
    BOOL OwnsCommand(UINT Id) const;
    /* The status bar text of a command id (empty when none) */
    BOOL GetStatusText(UINT Id, CAtlStringW &Text) const;
    /* The snap-in's own command id behind a host id */
    BOOL GetSnapinCommand(UINT Id, LONG *plCommandID) const;
    /* IExtendContextMenu::Command. E_INVALIDARG for an id that is not a command of this menu or is disabled. */
    HRESULT Execute(UINT Id, IExtendContextMenu *pExtend, IDataObject *pDataObject);

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IContextMenuCallback, IContextMenuCallback2 */
    STDMETHODIMP AddItem(CONTEXTMENUITEM *pItem);
    STDMETHODIMP AddItem(CONTEXTMENUITEM2 *pItem);

private:
    CMenuBuilder();
    virtual ~CMenuBuilder();

    struct ENTRY
    {
        CAtlStringW Name;
        CAtlStringW Status;
        LONG CommandID;         /* the snap-in's */
        DWORD InsertionPoint;
        LONG Flags;
        LONG Special;
        int Parent;             /* entry of the submenu item, -1 for an insertion point of the host */
        UINT HostId;            /* assigned by Populate, 0 = none */
    };

    HRESULT Add(PCWSTR pszName, PCWSTR pszStatus, LONG CommandID, LONG InsertionPoint, LONG Flags, LONG Special);
    int FindSubmenu(LONG CommandID, int Before) const;
    int DepthOf(int Index) const;
    BOOL IsMainPoint(DWORD Point) const;
    UINT AppendGroup(HMENU hMenu, int Parent, DWORD Point, UINT *pNextId);
    const ENTRY *FindById(UINT Id) const;

    LONG m_Ref;
    BOOL m_bCollecting;
    long m_Allowed;
    CPtrVec<ENTRY> m_Entries;
    UINT m_Shown;
    UINT m_IdFirst;
    UINT m_IdCount;
};
