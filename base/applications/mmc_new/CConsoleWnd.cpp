/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Single 'console' window
 * COPYRIGHT:   Copyright 2006-2007 Thomas Weidenmueller
 *              Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#include "precomp.h"

#define DEFAULT_COLUMN0_WIDTH 200

CConsoleWnd::CConsoleWnd(CMainWnd *MainWnd, CSnapin *RootNode, CSnapin *SelectedNode)
{
    m_MainWnd = MainWnd;
    m_pResult = NULL;
    m_ViewRootNode = RootNode;
    m_ViewSelectedNode = SelectedNode ? SelectedNode : RootNode;
    m_ListViewMode = ListView_Detail;
    m_ViewId = 0;

    m_iTreeViewWidth = 0;
    m_iActionsPaneWidth = 0;
    m_bStatusBarVisible = TRUE;
    m_bDescriptionBarVisible = FALSE;
    m_bTreeViewVisible = TRUE;
    m_bActionsPaneVisible = FALSE;

    ZeroMemory(m_Menus, sizeof(m_Menus));
    m_Busy = 0;
    m_bResultDeferred = FALSE;

    m_pfnSuperWindowProc = DefMDIChildProc;

    m_hMenuTreeView = LoadMenu(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDM_TREEVIEW_CONTEXT));

    if (!m_thunk.Init(NULL, NULL))
        return;
    _AtlWinModule.AddCreateWndData(&m_thunk.cd, this);
}

CConsoleWnd::~CConsoleWnd()
{
    ReleaseSnapinMenu(MENU_CONTEXT);
    ReleaseSnapinMenu(MENU_ACTION);
    DestroyMenu(m_hMenuTreeView);
}

LRESULT
CConsoleWnd::OnCreate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    SetWindowLongPtr(0, (LONG_PTR)this);

    m_iSplitterWidth = 4;
    m_iSplitSide = SPLITTER_NONE;

    RECT Rect;
    GetClientRect(&Rect);
    if (m_iTreeViewWidth == 0)
        m_iTreeViewWidth = (Rect.right - Rect.left) / 4;
    if (m_iActionsPaneWidth == 0)
        m_iActionsPaneWidth = (Rect.right - Rect.left) / 4;

    m_StatusBar.Create(this->m_hWnd, NULL);
    m_StatusBar.GetClientRect(&Rect);
    m_iStatusBarHeight = Rect.bottom - Rect.top;

    Rect.right = 0;
    Rect.left = 0;
    Rect.top = 0;
    Rect.bottom = 0;
    m_DescriptionBar.Create(L"Static", this->m_hWnd, &Rect, L"Description",
                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_OWNERDRAW,
                            WS_EX_STATICEDGE);
    m_DescriptionBar.SetWindowText(L"Test");

    m_TreeView.Create(this->m_hWnd,
                        WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_SHOWSELALWAYS | TVS_EDITLABELS);

    m_TreeView.SetImageList(m_MainWnd->SnapinImageList(), TVSIL_NORMAL);

    m_ListView.Create(this->m_hWnd, &Rect, NULL, WS_CHILD | WS_VISIBLE | ViewModeToStyle(m_ListViewMode), WS_EX_CLIENTEDGE);

    CAtlString Column0Name(MAKEINTRESOURCE(IDS_COLUMN0)); /* FIXME */
    m_ListView.InsertColumn(0, Column0Name.GetString(), LVCFMT_LEFT, DEFAULT_COLUMN0_WIDTH);

    /* what a snap-in shows for the selected node comes into this list (or a control over it) */
    m_pResult = new CResultPane(m_MainWnd->ScopeTree(), this);
    m_pResult->Attach(m_ListView.m_hWnd, this->m_hWnd, Column0Name.GetString());

    Rect.right = 0;
    Rect.left = 0;
    Rect.top = 0;
    Rect.bottom = 0;
    m_ActionsPane.Create(this->m_hWnd, &Rect, L"Actions", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, WS_EX_CLIENTEDGE);

    m_MainWnd->RegisterView(this);

    UpdateTreeView();

    LPMDICREATESTRUCT mdicreate = reinterpret_cast<LPMDICREATESTRUCT>(reinterpret_cast<LPCREATESTRUCT>(lParam)->lpCreateParams);
    if (mdicreate->lParam)
        PostMessage(WM_SYSCOMMAND, SC_MAXIMIZE, 0);

    m_MainWnd->UpdateViewMenu(m_ListViewMode);

    return 0;
}

LRESULT
CConsoleWnd::OnDestroy(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    /* The snap-ins of this view are told before the windows go. Not while one of their commands is running (it may have
       closed this window itself): that waits until the command returns. */
    /* the menu objects of this window hold the snap-in: they go before the pane. A command that is running holds its own
       references. */
    ReleaseSnapinMenu(MENU_CONTEXT);
    ReleaseSnapinMenu(MENU_ACTION);

    CResultPane *pResult = m_pResult;
    m_pResult = NULL;
    if (pResult)
        CResultPane::DeleteSafely(pResult);

    /* the shared Action menu must not keep items of this window */
    m_MainWnd->ForgetActionMenuOwner(this);
    m_MainWnd->UnregisterView(this);
    m_MainWnd->PostMessage(WM_USER_CLOSE_CHILD, 0, 0);
    return 0;
}

LRESULT
CConsoleWnd::OnSize(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    UpdateLayout();
    return DefMDIChildProc(this->m_hWnd, WM_SIZE, wParam, lParam);
}

LRESULT
CConsoleWnd::OnLButtonDown(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    RECT rect;
    int xPos = (INT)(WORD)LOWORD(lParam);

    GetClientRect(&rect);
    int iClientWidth = rect.right - rect.left;

    if ((m_bTreeViewVisible) && (xPos >= m_iTreeViewWidth) && (xPos <= m_iTreeViewWidth + m_iSplitterWidth))
    {
        m_iSplitOffset = xPos - m_iTreeViewWidth;
        m_iSplitSide = SPLITTER_LEFT;
    }
    else if ((m_bActionsPaneVisible) && (xPos >= (iClientWidth - m_iActionsPaneWidth - m_iSplitterWidth)) && (xPos <= (iClientWidth - m_iActionsPaneWidth)))
    {
        m_iSplitOffset = xPos - (iClientWidth - m_iActionsPaneWidth - m_iSplitterWidth);
        m_iSplitSide = SPLITTER_RIGHT;
    }
    else
    {
        m_iSplitSide = SPLITTER_NONE;
    }
    SetCapture();
    return 0;
}

LRESULT
CConsoleWnd::OnLButtonUp(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    m_iSplitSide = SPLITTER_NONE;
    ReleaseCapture();
    UpdateLayout();     /* the control of a result pane follows the new split */
    return 0;
}

LRESULT
CConsoleWnd::OnMouseMove(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    if ((GetCapture() == m_hWnd) && (m_iSplitSide != SPLITTER_NONE))
    {
        RECT rect;

        GetClientRect(&rect);
        int iClientWidth = rect.right - rect.left;

        if (m_iSplitSide == SPLITTER_LEFT)
        {
            m_iTreeViewWidth = (INT)(WORD)LOWORD(lParam) - m_iSplitOffset;

            m_TreeView.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            m_TreeView.MoveWindow(rect.left, rect.top, rect.left + m_iTreeViewWidth, rect.bottom - rect.top);

            m_ListView.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            int xWidth = iClientWidth - (m_iTreeViewWidth + m_iSplitterWidth);
            if (m_bActionsPaneVisible)
                xWidth -= (m_iActionsPaneWidth + m_iSplitterWidth);

            m_ListView.MoveWindow(m_iTreeViewWidth + m_iSplitterWidth, rect.top, xWidth, rect.bottom - rect.top);

            m_DescriptionBar.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            m_DescriptionBar.MoveWindow(m_iTreeViewWidth + m_iSplitterWidth, rect.top, xWidth, rect.bottom - rect.top);
        }
        else if (m_iSplitSide == SPLITTER_RIGHT)
        {
            int xPos = (INT)(WORD)LOWORD(lParam) - m_iSplitOffset;
            m_iActionsPaneWidth = iClientWidth - (xPos + m_iSplitterWidth);

            m_ListView.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            int xWidth = iClientWidth - (m_iActionsPaneWidth + m_iSplitterWidth);
            if (m_bTreeViewVisible)
                xWidth -= rect.left;

            m_ListView.MoveWindow(rect.left, rect.top, xWidth, rect.bottom - rect.top);

            m_DescriptionBar.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            m_DescriptionBar.MoveWindow(rect.left, rect.top, xWidth, rect.bottom - rect.top);

            m_ActionsPane.GetWindowRect(&rect);
            ::MapWindowPoints(HWND_DESKTOP, m_hWnd, (LPPOINT)&rect, sizeof(RECT) / sizeof(POINT));

            rect.left = iClientWidth - m_iActionsPaneWidth;
            m_ActionsPane.MoveWindow(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        }
    }

    return 0;
}

LRESULT
CConsoleWnd::OnContextMenu(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    POINT pt;

    if ((HWND)wParam == m_TreeView.m_hWnd)
    {
        TVHITTESTINFO hti;
        int nPos = 0;

        pt.x = (short) LOWORD(lParam);
        pt.y = (short) HIWORD(lParam);

        if (pt.x == -1 && pt.y == -1)
        {
            RECT rc;
            hti.hItem = m_TreeView.GetSelection();
            if (hti.hItem != NULL)
            {
                TreeView_GetItemRect(m_TreeView.m_hWnd, hti.hItem, &rc, TRUE);
                pt.x = rc.left + 8;
                pt.y = rc.top + 8;
                m_TreeView.ClientToScreen(&pt);
                hti.flags = TVHT_ONITEM;
            }
            else
            {
                hti.flags = 0;
            }
        }
        else
        {
            hti.pt.x = pt.x;
            hti.pt.y = pt.y;
            m_TreeView.ScreenToClient(&hti.pt);
            m_TreeView.HitTest(&hti);

            if (hti.hItem)
            {
                if (hti.hItem == m_TreeView.GetSelection())
                {
                    nPos = 1;
                }
            }
        }

        if (hti.flags & TVHT_ONITEM)
        {
            HMENU hContextMenu = GetSubMenu(m_hMenuTreeView, nPos);
            if (nPos == 1)
            {
                CheckMenuRadioItem(hContextMenu,
                                   IDM_VIEW_LARGE_ICONS,
                                   IDM_VIEW_DETAILS,
                                   ViewModeToCmdId(m_ListViewMode),
                                   MF_BYCOMMAND);
            }

            /* the snap-in's items come at the end, after a separator, and go again when the menu is closed */
            TVITEM tvi;
            tvi.mask = TVIF_PARAM;
            tvi.hItem = hti.hItem;
            tvi.lParam = 0;
            int Start = GetMenuItemCount(hContextMenu);
            UINT Added = 0;
            if (hti.hItem && TreeView_GetItem(m_TreeView.m_hWnd, &tvi))
                Added = AddSnapinMenu(MENU_CONTEXT, hContextMenu, tvi.lParam, FALSE);  /* the menu already has the console's own View */

            /* The choice comes back here and runs at once: a command message posted later to this window has no menu
               behind it and runs nothing. The Action set stays as it is while the menu is open. */
            m_MainWnd->BeginMenu();
            UINT Cmd = (UINT)TrackPopupMenu(hContextMenu, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, this->m_hWnd, NULL);
            m_MainWnd->EndMenu();

            RemoveSnapinMenu(hContextMenu, Start, Added);

            if (Cmd >= IDM_SNAPIN_FIRST && Cmd <= IDM_SNAPIN_LAST)
                RunSnapinCommand(MENU_CONTEXT, Cmd);
            else if (Cmd != 0)
                SendMessage(WM_COMMAND, MAKEWPARAM(Cmd, 0), 0);
            ReleaseSnapinMenu(MENU_CONTEXT);
        }
    }
    return 0;
}

LRESULT
CConsoleWnd::OnDrawItem(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    LPDRAWITEMSTRUCT lpDrawItem = (LPDRAWITEMSTRUCT)lParam;
    WCHAR WindowText[256];

    HBRUSH hBrush = GetSysColorBrush(COLOR_3DDKSHADOW);
    FillRect(lpDrawItem->hDC, &lpDrawItem->rcItem, hBrush);

    ::SetTextColor(lpDrawItem->hDC, GetSysColor(COLOR_3DHILIGHT));

    ::GetWindowTextW(lpDrawItem->hwndItem, WindowText, ARRAYSIZE(WindowText));
    ::SetBkMode(lpDrawItem->hDC, TRANSPARENT);

    lpDrawItem->rcItem.left += 4;
    DrawTextW(lpDrawItem->hDC, (LPCWSTR)WindowText, -1, &lpDrawItem->rcItem,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_MODIFYSTRING | DT_END_ELLIPSIS | DT_NOPREFIX);

    return TRUE;
}

CSnapin *
CConsoleWnd::SnapinFromHandle(LONG_PTR Handle)
{
    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(Handle);
    if (pNode == NULL || !pNode->IsStatic)
        return NULL;

    return (CSnapin *)pNode->Tag;
}

LRESULT
CConsoleWnd::OnNotify(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    NMHDR *phdr = (NMHDR *)lParam;

    if (m_pResult && phdr->hwndFrom == m_ListView.m_hWnd)
    {
        LRESULT Result = 0;
        m_pResult->HandleNotify(phdr, &Result);
        return Result;
    }

    if (phdr->hwndFrom != m_TreeView.m_hWnd)
        return 0;

    switch (phdr->code)
    {
        case TVN_GETDISPINFOW:
            {
                /* Names and images that a snap-in supplies on request are asked for here, not when the item is added */
                NMTVDISPINFOW *pDispInfo = (NMTVDISPINFOW *)lParam;
                CScopeTree *pTree = m_MainWnd->ScopeTree();
                CScopeNode *pNode = pTree->Find(pDispInfo->item.lParam);

                if (pNode)
                {
                    if ((pDispInfo->item.mask & TVIF_TEXT) && pDispInfo->item.pszText && pDispInfo->item.cchTextMax > 0)
                    {
                        CAtlStringW Name;
                        pTree->GetDisplayName(pNode, Name);
                        wcsncpy(pDispInfo->item.pszText, Name.GetString(), pDispInfo->item.cchTextMax - 1);
                        pDispInfo->item.pszText[pDispInfo->item.cchTextMax - 1] = 0;
                        pNode = pTree->Find(pDispInfo->item.lParam);
                    }
                    if (pNode && (pDispInfo->item.mask & TVIF_IMAGE))
                        pDispInfo->item.iImage = pTree->GetImageIndex(pNode, FALSE);
                    pNode = pTree->Find(pDispInfo->item.lParam);
                    if (pNode && (pDispInfo->item.mask & TVIF_SELECTEDIMAGE))
                        pDispInfo->item.iSelectedImage = pTree->GetImageIndex(pNode, TRUE);
                }
            }
            return 0;

        case TVN_ITEMEXPANDINGW:
            {
                LPNMTREEVIEW pNmTreeview = (LPNMTREEVIEW)lParam;
                if (pNmTreeview->action == TVE_EXPAND)
                {
                    /* The snap-in inserts its items while this runs; they arrive through OnScopeNodeInserted */
                    m_MainWnd->ExpandScopeNode(pNmTreeview->itemNew.lParam);

                    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(pNmTreeview->itemNew.lParam);
                    if (pNode && pNode->FirstChild == NULL)
                    {
                        /* Nothing was inserted: no expansion button any more */
                        TVITEMW Item;
                        memset(&Item, 0, sizeof(Item));
                        Item.mask = TVIF_CHILDREN;
                        Item.hItem = pNmTreeview->itemNew.hItem;
                        Item.cChildren = 0;
                        TreeView_SetItem(m_TreeView.m_hWnd, &Item);
                    }
                }
            }
            return FALSE;

        case TVN_BEGINLABELEDITW:
            {
                /* Only the nodes of the console file can be renamed here */
                NMTVDISPINFOW *pNM = (NMTVDISPINFOW *)lParam;
                return (SnapinFromHandle(pNM->item.lParam) == NULL) ? TRUE : FALSE;
            }

        case TVN_ENDLABELEDITW:
            {
                NMTVDISPINFOW *pNM = (NMTVDISPINFOW *)lParam;
                CSnapin *Snapin = SnapinFromHandle(pNM->item.lParam);
                if (Snapin && pNM->item.pszText && pNM->item.pszText[0] != 0)
                {
                    Snapin->SetDisplayName(pNM->item.pszText);

                    /* all views of the console show the new name */
                    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(pNM->item.lParam);
                    if (pNode)
                        m_MainWnd->ScopeTree()->RenameStaticNode(pNode, pNM->item.pszText);

                    m_DescriptionBar.SetWindowText(Snapin->DisplayName());
                }
            }
            return FALSE;

        case TVN_SELCHANGEDW:
            {
                LPNMTREEVIEW pNmTreeview = (LPNMTREEVIEW)lParam;
                CScopeTree *pTree = m_MainWnd->ScopeTree();
                CScopeNode *pOldNode = pTree->Find(pNmTreeview->itemOld.lParam);
                CScopeNode *pNewNode = pTree->Find(pNmTreeview->itemNew.lParam);
                CSnapin *NewSnapin = SnapinFromHandle(pNmTreeview->itemNew.lParam);

                if (pNewNode)
                {
                    CAtlStringW Name;
                    pTree->GetDisplayName(pNewNode, Name);
                    m_DescriptionBar.SetWindowText(Name.GetString());
                }

                /* the old node may have been deleted by now: it is only compared, never used */
                BOOL bOldIsRoot = (pOldNode != NULL) && (pOldNode->Parent == NULL);
                pNewNode = pTree->Find(pNmTreeview->itemNew.lParam);
                BOOL bNewIsRoot = (pNewNode == NULL) || (pNewNode->Parent == NULL);

                if (m_pResult)
                    m_pResult->ShowNode(pNmTreeview->itemNew.lParam);

                /* the Action menu follows the selection of the window the user is in */
                if (m_MainWnd->IsActiveChild(this))
                    m_MainWnd->RefreshActionMenu(this);

                m_MainWnd->UpdateAboutSnapinMenu(bNewIsRoot ? NULL : NewSnapin);
                if (bOldIsRoot != bNewIsRoot)
                    m_MainWnd->UpdateUpToolButton(bNewIsRoot ? FALSE : TRUE);
            }
            return FALSE;
    }

    return 0;
}

LRESULT
CConsoleWnd::OnActivate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    m_MainWnd->UpdateToolbuttons(m_bTreeViewVisible, m_bActionsPaneVisible);
    m_MainWnd->UpdateViewMenu(m_ListViewMode);
    if (LOWORD(wParam) != WA_INACTIVE)
        m_MainWnd->RefreshActionMenu(this);
    return 0;
}

/* This window becomes the active MDI window: the shared Action menu shows its items */
LRESULT
CConsoleWnd::OnMdiActivate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    /* wParam is the window that loses the activation, lParam the one that gains it */
    if ((HWND)wParam == m_hWnd && m_pResult)
        m_pResult->Activate(FALSE);

    if ((HWND)lParam == m_hWnd)
    {
        if (m_pResult)
            m_pResult->Activate(TRUE);
        m_MainWnd->RefreshActionMenu(this);
    }

    bHandled = FALSE;   /* the default procedure of MDI children still has to see it */
    return 0;
}

LRESULT
CConsoleWnd::OnActionNewWindow(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    HTREEITEM hTreeItem = m_TreeView.GetSelection();
    if (!hTreeItem)
        return 0;

    /* A new window can be opened on the nodes of the console file */
    CSnapin *Snapin = SnapinFromHandle(m_TreeView.GetItemData(hTreeItem));
    if (!Snapin)
        return 0;

    MDICREATESTRUCT mcs;
    HWND hChild;

    mcs.szTitle = Snapin->DisplayName();
    mcs.szClass = CConsoleWnd::GetWndClassName();
    mcs.hOwner = _AtlBaseModule.GetModuleInstance();
    mcs.x = mcs.cx = CW_USEDEFAULT;
    mcs.y = mcs.cy = CW_USEDEFAULT;
    mcs.style = MDIS_ALLCHILDSTYLES;

    CConsoleWnd* child = new CConsoleWnd(m_MainWnd, Snapin);
    BOOL bMaximized = FALSE;
    HWND hWndOld = (HWND)m_MainWnd->m_MDIClient.SendMessage(WM_MDIGETACTIVE, 0, (LPARAM)&bMaximized);
    mcs.lParam = bMaximized || !hWndOld;
    hChild = (HWND)m_MainWnd->m_MDIClient.SendMessage(WM_MDICREATE, 0, (LONG_PTR)&mcs);
    if (!hChild)
    {
        delete child;
		return 0;
    }

    m_MainWnd->UpdateLayout();
    m_MainWnd->UpdateTitle();
    m_MainWnd->UpdateMenu();
    m_MainWnd->UpdateViewMenu(child->GetListViewMode());

    return 0;
}

LRESULT
CConsoleWnd::OnActionRename(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    m_TreeView.EditLabel(m_TreeView.GetSelection());
    return 0;
}

LRESULT
CConsoleWnd::OnViewMode(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    return m_MainWnd->OnViewMode(wNotifyCode, wID, hWndCtl, bHandled);
}

LRESULT
CConsoleWnd::OnViewCustomize(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    return m_MainWnd->OnViewCustomize(wNotifyCode, wID, hWndCtl, bHandled);
}

HTREEITEM
CConsoleWnd::FindTreeItem(HTREEITEM hFirst, LONG_PTR Handle)
{
    for (HTREEITEM hItem = hFirst; hItem; hItem = TreeView_GetNextSibling(m_TreeView.m_hWnd, hItem))
    {
        TVITEMW Item;
        memset(&Item, 0, sizeof(Item));
        Item.mask = TVIF_PARAM | TVIF_HANDLE;
        Item.hItem = hItem;
        if (TreeView_GetItem(m_TreeView.m_hWnd, &Item) && Item.lParam == Handle)
            return hItem;

        HTREEITEM hChild = TreeView_GetChild(m_TreeView.m_hWnd, hItem);
        if (hChild)
        {
            HTREEITEM hFound = FindTreeItem(hChild, Handle);
            if (hFound)
                return hFound;
        }
    }

    return NULL;
}

HTREEITEM
CConsoleWnd::FindTreeItem(LONG_PTR Handle)
{
    if (m_TreeView.m_hWnd == NULL)
        return NULL;

    return FindTreeItem(TreeView_GetRoot(m_TreeView.m_hWnd), Handle);
}

/* The tree view shows what the scope node says. Callback names and images are asked for when they are drawn. */
VOID
CConsoleWnd::SetTreeItemFromNode(HTREEITEM hItem, CScopeNode *pNode)
{
    CScopeTree *pTree = m_MainWnd->ScopeTree();
    TVITEMW Item;

    memset(&Item, 0, sizeof(Item));
    Item.hItem = hItem;
    Item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_CHILDREN;
    Item.pszText = pNode->NameIsCallback ? LPSTR_TEXTCALLBACKW : (LPWSTR)pNode->Name.GetString();

    if (!pNode->ImagesAreHostIndexes && (pNode->Image == MMC_IMAGECALLBACK))
        Item.iImage = I_IMAGECALLBACK;
    else
        Item.iImage = pTree->GetImageIndex(pNode, FALSE);

    if (!pNode->ImagesAreHostIndexes && (pNode->OpenImage == MMC_IMAGECALLBACK))
        Item.iSelectedImage = I_IMAGECALLBACK;
    else
        Item.iSelectedImage = pTree->GetImageIndex(pNode, TRUE);

    Item.cChildren = (pNode->FirstChild != NULL || pNode->cChildren) ? 1 : 0;

    TreeView_SetItem(m_TreeView.m_hWnd, &Item);
}

HTREEITEM
CConsoleWnd::InsertTreeItem(HTREEITEM hParent, HTREEITEM hInsertAfter, CScopeNode *pNode)
{
    TVINSERTSTRUCTW Insert;

    memset(&Insert, 0, sizeof(Insert));
    Insert.hParent = hParent;
    Insert.hInsertAfter = hInsertAfter;
    Insert.item.mask = TVIF_PARAM | TVIF_TEXT;
    Insert.item.lParam = pNode->Handle;
    Insert.item.pszText = LPSTR_TEXTCALLBACKW;

    HTREEITEM hItem = (HTREEITEM)::SendMessageW(m_TreeView.m_hWnd, TVM_INSERTITEMW, 0, (LPARAM)&Insert);
    if (hItem)
        SetTreeItemFromNode(hItem, pNode);

    return hItem;
}

VOID
CConsoleWnd::AddTreeViewItemRecursive(HTREEITEM hParentTreeItem, LONG_PTR Handle)
{
    CScopeTree *pTree = m_MainWnd->ScopeTree();
    CScopeNode *pNode = pTree->Find(Handle);
    if (pNode == NULL)
        return;

    HTREEITEM hTreeItem = InsertTreeItem(hParentTreeItem, TVI_LAST, pNode);
    if (hTreeItem == NULL)
        return;

    if (m_ViewSelectedNode && Handle == m_ViewSelectedNode->StaticHandle())
        m_TreeView.SelectItem(hTreeItem);

    /* The children, by handle: nothing of the tree is kept across a call that can reach a snap-in */
    pNode = pTree->Find(Handle);
    LONG_PTR ChildHandle = (pNode && pNode->FirstChild) ? pNode->FirstChild->Handle : 0;
    while (ChildHandle != 0)
    {
        AddTreeViewItemRecursive(hTreeItem, ChildHandle);

        CScopeNode *pChild = pTree->Find(ChildHandle);
        ChildHandle = (pChild && pChild->Next) ? pChild->Next->Handle : 0;
    }
}

VOID
CConsoleWnd::UpdateTreeView()
{
    CScopeTree *pTree = m_MainWnd->ScopeTree();
    CAtlList<LONG_PTR> StaticHandles;

    m_TreeView.DeleteItem(TVI_ROOT);

    if (m_ViewRootNode == NULL || m_ViewRootNode->StaticHandle() == 0)
        return;

    AddTreeViewItemRecursive(TVI_ROOT, m_ViewRootNode->StaticHandle());

    /* Expand the nodes of the console file. A snap-in gets MMCN_EXPAND for its node and inserts its items. */
    CScopeNode *pRoot = pTree->Find(m_ViewRootNode->StaticHandle());
    CScopeNode *pNode = pRoot;
    while (pNode)
    {
        if (pNode->IsStatic)
            StaticHandles.AddTail(pNode->Handle);

        if (pNode->FirstChild)
            pNode = pNode->FirstChild;
        else
        {
            while (pNode && pNode != pRoot && pNode->Next == NULL)
                pNode = pNode->Parent;
            pNode = (pNode && pNode != pRoot) ? pNode->Next : NULL;
        }
    }

    POSITION pos = StaticHandles.GetHeadPosition();
    while (pos)
    {
        HTREEITEM hItem = FindTreeItem(StaticHandles.GetNext(pos));
        if (hItem)
            m_TreeView.Expand(hItem, TVE_EXPAND);
    }
}

VOID
CConsoleWnd::OnScopeNodeInserted(LONG_PTR Handle)
{
    CScopeTree *pTree = m_MainWnd->ScopeTree();
    CScopeNode *pNode = pTree->Find(Handle);

    if (pNode == NULL || pNode->Parent == NULL || m_TreeView.m_hWnd == NULL)
        return;

    if (FindTreeItem(Handle) != NULL)
        return;

    HTREEITEM hParent = FindTreeItem(pNode->Parent->Handle);
    if (hParent == NULL)
        return;     /* this view does not show the parent */

    HTREEITEM hAfter = TVI_FIRST;
    if (pNode->Prev)
    {
        hAfter = FindTreeItem(pNode->Prev->Handle);
        if (hAfter == NULL)
            hAfter = TVI_LAST;
    }

    InsertTreeItem(hParent, hAfter, pNode);

    /* the parent has a child now */
    SetTreeItemFromNode(hParent, pNode->Parent);
}

VOID
CConsoleWnd::OnScopeNodeChanged(LONG_PTR Handle)
{
    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(Handle);
    HTREEITEM hItem = FindTreeItem(Handle);

    if (pNode && hItem)
        SetTreeItemFromNode(hItem, pNode);
}

VOID
CConsoleWnd::OnScopeNodeDeleting(LONG_PTR Handle)
{
    if (m_pResult)
        m_pResult->NodeDeleting(Handle);

    HTREEITEM hItem = FindTreeItem(Handle);
    if (hItem)
        TreeView_DeleteItem(m_TreeView.m_hWnd, hItem);
}

VOID
CConsoleWnd::ExpandScopeNode(LONG_PTR Handle, BOOL bExpand)
{
    HTREEITEM hItem = FindTreeItem(Handle);
    if (hItem)
        m_TreeView.Expand(hItem, bExpand ? TVE_EXPAND : TVE_COLLAPSE);
}

VOID
CConsoleWnd::SelectScopeNode(LONG_PTR Handle)
{
    HTREEITEM hItem = FindTreeItem(Handle);
    if (hItem)
        m_TreeView.SelectItem(hItem);
}

HRESULT
CConsoleWnd::ViewChange(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint)
{
    return m_pResult ? m_pResult->ViewChange(pDataObject, Data, Hint) : S_FALSE;
}

BOOL
CConsoleWnd::IsTreeViewVisible()
{
    return m_bTreeViewVisible;
}

VOID
CConsoleWnd::SetTreeViewVisible(BOOL bVisible)
{
    m_bTreeViewVisible = bVisible;
    UpdateLayout();
}

BOOL
CConsoleWnd::IsStatusBarVisible()
{
    return m_bStatusBarVisible;
}

VOID
CConsoleWnd::SetStatusBarVisible(BOOL bVisible)
{
    m_bStatusBarVisible = bVisible;
    UpdateLayout();
}

BOOL
CConsoleWnd::IsDescriptionBarVisible()
{
    return m_bDescriptionBarVisible;
}

VOID
CConsoleWnd::SetDescriptionBarVisible(BOOL bVisible)
{
    m_bDescriptionBarVisible = bVisible;
    UpdateLayout();
}

BOOL
CConsoleWnd::IsActionsPaneVisible()
{
    return m_bActionsPaneVisible;
}

VOID
CConsoleWnd::SetActionsPaneVisible(BOOL bVisible)
{
    m_bActionsPaneVisible = bVisible;
    UpdateLayout();
}

VOID
CConsoleWnd::UpdateLayout()
{
    RECT Rect;
    int iTreeViewWidth, iTreeViewHeight;
    int iListViewPosX, iListViewPosY = 0;
    int iListViewWidth, iListViewHeight;

    GetClientRect(&Rect);
    int iClientHeight = Rect.bottom - Rect.top;
    int iClientWidth = Rect.right - Rect.left;

    int iStatusHeight = 0;

    int iDescriptionBarHeight = 0;

    if (m_bTreeViewVisible)
    {
        iTreeViewWidth = m_iTreeViewWidth;
        iListViewPosX = m_iTreeViewWidth + m_iSplitterWidth;
        iListViewWidth = iClientWidth - m_iTreeViewWidth - m_iSplitterWidth;
    }
    else
    {
        iTreeViewWidth = 0;
        iListViewPosX = 0;
        iListViewWidth = iClientWidth;
    }

    iTreeViewHeight = iClientHeight;
    iListViewHeight = iClientHeight;

    if (m_bStatusBarVisible)
    {
        iStatusHeight = m_iStatusBarHeight;
        iTreeViewHeight -= iStatusHeight;
        iListViewHeight -= iStatusHeight;
    }

    if (m_bDescriptionBarVisible)
    {
        iDescriptionBarHeight = 24;
        iListViewPosY += iDescriptionBarHeight;
        iListViewHeight -= iDescriptionBarHeight;
    }

    if (m_bActionsPaneVisible)
    {
        iListViewWidth -= (m_iActionsPaneWidth + m_iSplitterWidth);
    }

    /* Move the status bar */
    m_StatusBar.MoveWindow(0, iClientHeight - iStatusHeight, iClientWidth, iStatusHeight);

    /* Move the tree view */
    m_TreeView.MoveWindow(0, 0, iTreeViewWidth, iTreeViewHeight);

    /* Move the list view (and the control that can cover it) */
    m_ListView.MoveWindow(iListViewPosX, iListViewPosY, iListViewWidth, iListViewHeight);
    if (m_pResult)
    {
        RECT rcResult = { iListViewPosX, iListViewPosY, iListViewPosX + iListViewWidth, iListViewPosY + iListViewHeight };
        m_pResult->SetRect(&rcResult);
    }

    m_DescriptionBar.MoveWindow(iListViewPosX, 0, iListViewWidth, iDescriptionBarHeight);

    m_ActionsPane.MoveWindow(iClientWidth - m_iActionsPaneWidth, 0, m_iActionsPaneWidth, iClientHeight);
}

VOID
CConsoleWnd::UpdateView()
{
    UpdateTreeView();
}

VOID
CConsoleWnd::SetStatusBarText(LPWSTR pszStatusText)
{
     m_StatusBar.SetText(pszStatusText);
}

VOID
CConsoleWnd::SelectParent()
{
    HTREEITEM hItem = m_TreeView.GetSelection();
    if (hItem == NULL)
        return;

    if (hItem == m_TreeView.GetNextItem(hItem, TVGN_ROOT))
        return;

    HTREEITEM hParent = m_TreeView.GetNextItem(hItem, TVGN_PARENT);
    if (hParent)
        m_TreeView.SelectItem(hParent);
}

LISTVIEW_MODE
CConsoleWnd::GetListViewMode()
{
    return m_ListViewMode;
}

VOID
CConsoleWnd::SetListViewMode(LISTVIEW_MODE ListViewMode)
{
    m_ListViewMode = ListViewMode;
    ::SetWindowLong(m_ListView.m_hWnd, GWL_STYLE, (::GetWindowLong(m_ListView.m_hWnd, GWL_STYLE) & ~LVS_TYPEMASK) | ViewModeToStyle(m_ListViewMode));
}

VOID
CConsoleWnd::SaveView(MscFile *mscFile, IXMLDOMElement *pParentElement)
{
    IXMLDOMElement *pViewElement = NULL;
    IXMLDOMElement *pViewOptionsElement = NULL;
    IXMLDOMElement *pBookMarkElement = NULL;
    WCHAR szBuffer[32];
    HRESULT hr = S_OK;

    /* <View ID="1" ScopePaneWidth="292" ActionsPaneWidth="-1"> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"View", pParentElement, &pViewElement));
    _swprintf(szBuffer, L"%u", m_ViewId);
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ID", szBuffer, pViewElement));
    _swprintf(szBuffer, L"%d", m_iTreeViewWidth);
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ScopePaneWidth", szBuffer, pViewElement));
    _swprintf(szBuffer, L"%d", m_iActionsPaneWidth);
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ActionsPaneWidth", szBuffer, pViewElement));

    /* Root Snap-in  <BookMark Name="RootNode" NodeID="1"/> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"BookMark", pViewElement, &pBookMarkElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"Name", L"RootNode", pBookMarkElement));
    _swprintf(szBuffer, L"%u", m_ViewRootNode->GetNodeId());
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"NodeID", szBuffer, pBookMarkElement));
    SAFE_RELEASE(pBookMarkElement);

    /* Selected Snap-in <BookMark Name="SelectedNode" NodeID="1"/> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"BookMark", pViewElement, &pBookMarkElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"Name", L"SelectedNode", pBookMarkElement));
    _swprintf(szBuffer, L"%u", m_ViewSelectedNode->GetNodeId());
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"NodeID", szBuffer, pBookMarkElement));
    SAFE_RELEASE(pBookMarkElement);

    mscFile->SaveWindowPlacement(this, pViewElement);

    /* <ViewOptions ViewMode="Report" ScopePaneVisible="true" ActionsPaneVisible="true" DescriptionBarVisible="false" DefaultColumn0Width="200" DefaultColumn1Width="0"/> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"ViewOptions", pViewElement, &pViewOptionsElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ViewMode", ViewModeToString(m_ListViewMode), pViewOptionsElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ScopePaneVisible", IsTreeViewVisible() ? L"true" : L"false", pViewOptionsElement));
    if (!IsStatusBarVisible())
        CHK_HR(mscFile->CreateAndAddAttributeNode(L"NoStatusBar", L"true", pViewOptionsElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ActionsPaneVisible", IsActionsPaneVisible() ? L"true" : L"false", pViewOptionsElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"DescriptionBarVisible", IsDescriptionBarVisible() ? L"true" : L"false", pViewOptionsElement));
    _swprintf(szBuffer, L"%d", m_ListView.GetColumnWidth(0));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"DefaultColumn0Width", szBuffer, pViewOptionsElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"DefaultColumn1Width", L"0", pViewOptionsElement)); /* FIXME */
    SAFE_RELEASE(pViewOptionsElement); /* </ViewOptions> */

CleanUp:
    SAFE_RELEASE(pViewElement); /* </View> */
}

HRESULT
CConsoleWnd::ParseViewAttributes(
    MscFile *mscFile,
    IXMLDOMElement *pViewElement,
    UINT *puViewID,
    INT *piScopePanelWidth,
    INT *piActionsPanelWidth)
{
    VARIANT ViewID, ScopePanel, ActionsPanel;
    PWSTR ptr = NULL;
    HRESULT hr = S_OK;

    VariantInit(&ViewID);
    VariantInit(&ScopePanel);
    VariantInit(&ActionsPanel);

    /* Attribut ID */
    hr = mscFile->GetAttribute(pViewElement, (LPWSTR)L"ID", &ViewID);
    if (hr == S_OK)
    {
        *puViewID = wcstoul(V_BSTR(&ViewID), &ptr, 10);
    }

    /* Attribute ScopePaneWidth */
    hr = mscFile->GetAttribute(pViewElement, (LPWSTR)L"ScopePaneWidth", &ScopePanel);
    if (hr == S_OK)
    {
        *piScopePanelWidth = wcstol(V_BSTR(&ScopePanel), &ptr, 10);
    }

    /* Attribute ActionsPaneWidth */
    hr = mscFile->GetAttribute(pViewElement, (LPWSTR)L"ActionsPaneWidth", &ActionsPanel);
    if (hr == S_OK)
    {
        *piActionsPanelWidth = wcstol(V_BSTR(&ActionsPanel), &ptr, 10);
    }

    VariantClear(&ViewID);
    VariantClear(&ScopePanel);
    VariantClear(&ActionsPanel);

    return hr;
}

HRESULT
CConsoleWnd::ParseView(
    CMainWnd *pMainWnd,
    MscFile *mscFile,
    IXMLDOMElement *pViewElement)
{
    IXMLDOMNodeList *pChildList = NULL;
    IXMLDOMNode *nextItem;
    DOMNodeType NodeType;
    BSTR NodeName = NULL;
    CSnapin *pRootSnapin = NULL, *pSelectedSnapin = NULL;

    MDICREATESTRUCT mcs;
    HWND hChild;
    HWND hWndOld;
    BOOL bMaximized;
    CConsoleWnd *pConsoleWnd = NULL;

    UINT uViewId = 0;
    INT iScopePanelWidth = 0;
    INT iActionsPanelWidth = 0;
    LISTVIEW_MODE ListViewMode = ListView_Detail;
    BOOL bScopePaneVisible = FALSE;
    BOOL bActionsPaneVisible = FALSE;
    BOOL bDescriptionBarVisible = FALSE;
    INT iColumn0Width = DEFAULT_COLUMN0_WIDTH;
    HRESULT hr = S_OK;

    ParseViewAttributes(mscFile, pViewElement, &uViewId, &iScopePanelWidth, &iActionsPanelWidth);

    hr = pViewElement->get_childNodes(&pChildList);
    if (FAILED(hr))
        goto done;

    for (;;)
    {
        hr = pChildList->nextNode(&nextItem);
        if (hr == S_FALSE)
        {
            hr = S_OK;
            break;
        }

        hr = nextItem->get_nodeType(&NodeType);
        if (hr == S_OK)
        {
            NodeName = NULL;
            hr = nextItem->get_baseName(&NodeName);
            if (hr == S_OK)
            {
                if (NodeType == NODE_ELEMENT)
                {
                    if (_wcsicmp(NodeName, L"BookMark") == 0)
                    {
                        VARIANT Name, NodeID;

                        VariantInit(&Name);
                        VariantInit(&NodeID);

                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"Name", &Name);
                        if (hr == S_OK)
                        {
                            hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"NodeID", &NodeID);
                            if (hr == S_OK)
                            {
                                PWSTR ptr = NULL;
                                UINT uNodeId = wcstoul(V_BSTR(&NodeID), &ptr, 10);
                                if (uNodeId != 0)
                                {
                                    CSnapin *pSnapin = pMainWnd->m_TempNodeMap->Lookup(uNodeId);
                                    if (pSnapin)
                                    {
                                        if (_wcsicmp(V_BSTR(&Name), L"RootNode") == 0)
                                            pRootSnapin = pSnapin;
                                        else if (_wcsicmp(V_BSTR(&Name), L"SelectedNode") == 0)
                                            pSelectedSnapin = pSnapin;
                                    }
                                }
                            }
                        }

                        VariantClear(&Name);
                        VariantClear(&NodeID);
                    }
                    else if (_wcsicmp(NodeName, L"ViewOptions") == 0)
                    {
                        VARIANT ViewMode, ScopePane, ActionsPane;
                        VARIANT DescriptionBar, Column0Width;

                        VariantInit(&ViewMode);
                        VariantInit(&ScopePane);
                        VariantInit(&ActionsPane);
                        VariantInit(&DescriptionBar);
                        VariantInit(&Column0Width);

                        /* Attribut ViewMode="Report" */
                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"ViewMode", &ViewMode);
                        if (hr == S_OK)
                        {
                            ListViewMode = StringToViewMode(V_BSTR(&ViewMode));
                        }

                        /* Attribut ScopePaneVisible="true" */
                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"ScopePaneVisible", &ScopePane);
                        if (hr == S_OK)
                        {
                            bScopePaneVisible = StringToBool(V_BSTR(&ScopePane));
                        }

                        /* Attribut ActionsPaneVisible="true" */
                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"ActionsPaneVisible", &ActionsPane);
                        if (hr == S_OK)
                        {
                            bActionsPaneVisible = StringToBool(V_BSTR(&ActionsPane));
                        }

                        /* Attribut DescriptionBarVisible="false" */
                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"DescriptionBarVisible", &DescriptionBar);
                        if (hr == S_OK)
                        {
                            bDescriptionBarVisible = StringToBool(V_BSTR(&DescriptionBar));
                        }

                        /* Attribut DefaultColumn0Width="200" */
                        hr = mscFile->GetAttribute((IXMLDOMElement *)nextItem, (LPWSTR)L"DefaultColumn0Width", &Column0Width);
                        if (hr == S_OK)
                        {
                            iColumn0Width = _wtoi(V_BSTR(&Column0Width));
                        }

                        /* FIXME: Attribut DefaultColumn1Width="0" */

                        VariantClear(&ViewMode);
                        VariantClear(&ScopePane);
                        VariantClear(&ActionsPane);
                        VariantClear(&DescriptionBar);
                        VariantClear(&Column0Width);
                    }
                }

                SysFreeString(NodeName);
                NodeName = NULL;
            }
        }

        nextItem->Release();
    }

    if (FAILED(hr))
        goto done;

    /* A view without a root node (a file can leave it out) is not shown */
    if (pRootSnapin == NULL)
    {
        hr = E_INVALIDARG;
        goto done;
    }

    /* Create the view. The snap-ins are loaded before the first view shows them. */
    pMainWnd->ActivateScope();

    mcs.szTitle = pRootSnapin->DisplayName();
    mcs.szClass = CConsoleWnd::GetWndClassName();
    mcs.hOwner = _AtlBaseModule.GetModuleInstance();
    mcs.x = mcs.cx = CW_USEDEFAULT;
    mcs.y = mcs.cy = CW_USEDEFAULT;
    mcs.style = MDIS_ALLCHILDSTYLES;

    pConsoleWnd = new CConsoleWnd(pMainWnd, pRootSnapin, pSelectedSnapin);

    pConsoleWnd->m_ViewId = uViewId;
    pConsoleWnd->m_iTreeViewWidth = iScopePanelWidth;
    pConsoleWnd->m_iActionsPaneWidth = iActionsPanelWidth;

    bMaximized = FALSE;
    hWndOld = (HWND)pMainWnd->m_MDIClient.SendMessage(WM_MDIGETACTIVE, 0, (LPARAM)&bMaximized);
    mcs.lParam = bMaximized || !hWndOld;
    hChild = (HWND)pMainWnd->m_MDIClient.SendMessage(WM_MDICREATE, 0, (LONG_PTR)&mcs);
    if (!hChild)
    {
        delete pConsoleWnd;
        hr = E_FAIL;
        goto done;
    }

    pConsoleWnd->SetListViewMode(ListViewMode);
    pConsoleWnd->SetTreeViewVisible(bScopePaneVisible);
    pConsoleWnd->SetActionsPaneVisible(bActionsPaneVisible);
    pConsoleWnd->SetDescriptionBarVisible(bDescriptionBarVisible);

    pConsoleWnd->m_ListView.SetColumnWidth(0, iColumn0Width);

    pMainWnd->UpdateLayout();
    pMainWnd->UpdateTitle();
    pMainWnd->UpdateMenu();
    pMainWnd->UpdateViewMenu(ListViewMode);

done:
    if (pChildList)
        pChildList->Release();

    if (NodeName)
        SysFreeString(NodeName);

    return hr;
}

VOID
CConsoleWnd::ReleaseSnapinMenu(int Which)
{
    CBusyScope Busy;
    SNAPINMENU Old = m_Menus[Which];
    ZeroMemory(&m_Menus[Which], sizeof(SNAPINMENU));

    /* the members are cleared first: a snap-in's Release may build a menu again */
    if (Old.pBuilder)
        Old.pBuilder->Release();
    if (Old.pExtend)
        Old.pExtend->Release();
    if (Old.pData)
        Old.pData->Release();
}

LONG_PTR
CConsoleWnd::SelectedHandle()
{
    HTREEITEM hItem = m_TreeView.GetSelection();
    if (hItem == NULL)
        return 0;

    TVITEM tvi;
    tvi.mask = TVIF_PARAM;
    tvi.hItem = hItem;
    tvi.lParam = 0;
    if (!TreeView_GetItem(m_TreeView.m_hWnd, &tvi))
        return 0;
    return tvi.lParam;
}

/*
 * The snap-in's menu for the scope item Handle, appended to hMenu. The menu object is kept in m_Menus[Which] so that the
 * command can be run when it comes back; a new menu replaces the old one of the same kind.
 */
UINT
CConsoleWnd::AddSnapinMenu(int Which, HMENU hMenu, LONG_PTR Handle, BOOL bViewItems)
{
    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(Handle);
    if (pNode == NULL || pNode->Owner == NULL)
    {
        ReleaseSnapinMenu(Which);
        return 0;
    }
    CSnapinInstance *pInstance = pNode->Owner;

    IExtendContextMenu *pExtend = NULL;
    IDataObject *pDataObject = NULL;
    if (FAILED(pInstance->QueryExtendContextMenu(&pExtend)))
    {
        ReleaseSnapinMenu(Which);
        return 0;
    }
    if (FAILED(pInstance->QueryDataObject(Handle, &pDataObject)))
    {
        pExtend->Release();
        ReleaseSnapinMenu(Which);
        return 0;
    }

    CMenuBuilder *pBuilder = CMenuBuilder::Create();
    if (pBuilder == NULL)
    {
        pExtend->Release();
        pDataObject->Release();
        ReleaseSnapinMenu(Which);
        return 0;
    }

    /* the node may be gone after the call into the snap-in; only the objects held here are used from now on */
    HRESULT hr = pBuilder->Collect(pExtend, pDataObject,
                                   CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_NEW | CCM_INSERTIONALLOWED_TASK |
                                   (bViewItems ? CCM_INSERTIONALLOWED_VIEW : 0));
    UINT Added = 0;
    if (SUCCEEDED(hr) && pBuilder->ItemCount() != 0)
    {
        CAtlStringW New(MAKEINTRESOURCE(IDS_MENU_NEW)), Task(MAKEINTRESOURCE(IDS_MENU_TASK)), View(MAKEINTRESOURCE(IDS_MENU_VIEW));
        MENUCAPTIONS Captions = { New.GetString(), Task.GetString(), View.GetString() };
        Added = pBuilder->Populate(hMenu, &Captions, IDM_SNAPIN_FIRST, TRUE);
    }

    /* Replace the old menu only now: a snap-in that ran messages inside AddMenuItems may have made one meanwhile, and that
       one is released here instead of being overwritten */
    ReleaseSnapinMenu(Which);
    if (Added == 0)
    {
        pBuilder->Release();
        pExtend->Release();
        pDataObject->Release();
        return 0;
    }

    m_Menus[Which].pBuilder = pBuilder;
    m_Menus[Which].pExtend = pExtend;
    m_Menus[Which].pData = pDataObject;
    m_Menus[Which].Handle = Handle;
    return Added;
}

/* Deletes the entries that AddSnapinMenu appended: Count entries from position Start (DeleteMenu frees the submenus) */
VOID
CConsoleWnd::RemoveSnapinMenu(HMENU hMenu, int Start, UINT Count)
{
    while (Count--)
        DeleteMenu(hMenu, (UINT)Start, MF_BYPOSITION);
}

UINT
CConsoleWnd::AddActionMenu(HMENU hMenu)
{
    return AddSnapinMenu(MENU_ACTION, hMenu, SelectedHandle(), TRUE);
}

BOOL
CConsoleWnd::GetSnapinMenuStatusText(UINT Id, CAtlStringW &Text)
{
    if (m_Menus[MENU_ACTION].pBuilder == NULL)
        return FALSE;
    return m_Menus[MENU_ACTION].pBuilder->GetStatusText(Id, Text);
}

VOID
CConsoleWnd::ReleaseDeferred()
{
    /* the pane is freed by OnDestroy, or later by the host when no call into a snap-in is on the stack */
}

LRESULT
CConsoleWnd::OnClose(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    /* Closing frees the pane and the components of this window. Not under a snap-in call that is still running
       (it may be in a modal loop): the close is done again when the last call has returned. */
    if (m_Busy || CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, WM_CLOSE, wParam, lParam);
        return 0;
    }

    bHandled = FALSE;
    return 0;
}

/*
 * Runs a command of the menu made last. The command may run a modal loop and may close this window from inside, so the
 * window counts it as busy (what OnDestroy would free waits for the end) and the menu objects are held by reference.
 * The snap-in must still be there: a snap-in that has been shut down gets nothing.
 */
VOID
CConsoleWnd::RunSnapinCommand(int Which, UINT Id)
{
    SNAPINMENU Menu = m_Menus[Which];
    if (Menu.pBuilder == NULL || Menu.pExtend == NULL)
        return;

    CScopeNode *pNode = m_MainWnd->ScopeTree()->Find(Menu.Handle);
    if (pNode == NULL || pNode->Owner == NULL || pNode->Owner->IsShutdown())
        return;

    Menu.pBuilder->AddRef();
    Menu.pExtend->AddRef();
    if (Menu.pData)
        Menu.pData->AddRef();
    m_Busy++;

    Menu.pBuilder->Execute(Id, Menu.pExtend, Menu.pData);

    m_Busy--;
    if (Menu.pData)
        Menu.pData->Release();
    Menu.pExtend->Release();
    Menu.pBuilder->Release();
    ReleaseDeferred();
}

LRESULT
CConsoleWnd::OnSnapinCommand(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    /* The choice of the context menu is taken from TrackPopupMenu and run there; a message that only looks like one,
       with no menu shown, runs nothing. */
    return 0;
}

VOID
CConsoleWnd::OnActionMenuCommand(UINT Id)
{
    RunSnapinCommand(MENU_ACTION, Id);
}
