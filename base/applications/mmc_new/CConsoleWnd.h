/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Single 'console' window
 * COPYRIGHT:   Copyright 2006-2007 Thomas Weidenmueller
 *              Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#pragma once

class CMainWnd;

typedef enum
{
    SPLITTER_NONE = 0,
    SPLITTER_LEFT,
    SPLITTER_RIGHT
} SPLITTER_SIDE;

class CConsoleWnd :
    public CWindowImpl<CConsoleWnd>,
    public IResultHost
{
private:
    CMainWnd* m_MainWnd;
    CTreeView m_TreeView;
    CListView m_ListView;
    CStatusBar m_StatusBar;
    CWindow m_DescriptionBar;
    CActionWnd m_ActionsPane;
    int m_iTreeViewWidth;
    int m_iActionsPaneWidth;
    int m_iSplitterWidth;
    int m_iSplitOffset;
    SPLITTER_SIDE m_iSplitSide;
    int m_iStatusBarHeight;
    BOOL m_bTreeViewVisible;
    BOOL m_bActionsPaneVisible;
    BOOL m_bStatusBarVisible;
    BOOL m_bDescriptionBarVisible;

    HMENU m_hMenuTreeView;

    /* The last menu a snap-in made for this window (context menu or Action menu), kept until the next one is made, because
       the command comes back as WM_COMMAND after the menu is gone */
    CMenuBuilder *m_pSnapinMenu;
    IExtendContextMenu *m_pSnapinMenuExt;
    IDataObject *m_pSnapinMenuData;
    HMENU m_hActionMenu;
    int m_ActionMenuStart;
    UINT m_ActionMenuCount;

    LISTVIEW_MODE m_ListViewMode;

    CResultPane *m_pResult;
    CSnapin *m_ViewRootNode;
    CSnapin *m_ViewSelectedNode;

public:
    UINT m_ViewId;

    BEGIN_MSG_MAP(CConsoleWnd)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        MESSAGE_HANDLER(WM_DRAWITEM, OnDrawItem)
        MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)

        COMMAND_RANGE_HANDLER(IDM_SNAPIN_FIRST, IDM_SNAPIN_LAST, OnSnapinCommand)
        COMMAND_ID_HANDLER(IDM_ACTION_NEW, OnActionNewWindow)
        COMMAND_ID_HANDLER(IDM_ACTION_RENAME, OnActionRename)
        COMMAND_ID_HANDLER(IDM_VIEW_LARGE_ICONS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_SMALL_ICONS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_LIST, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_DETAILS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_CUSTOMIZE, OnViewCustomize)
    END_MSG_MAP()


    static CWndClassInfo& GetWndClassInfo()
    {
        static CWndClassInfo wc =
        {
            {
                /* cbSize= */sizeof(WNDCLASSEX),
                /* style= */CS_HREDRAW | CS_VREDRAW,
                /* lpfnWndProc= */StartWindowProc,
                /* cbClsExtra= */0,
                /* cbWndExtra= */sizeof(CConsoleWnd*),
                /* hInstance= */NULL,
                /* hIcon= */LoadIcon(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDI_MAINAPP)),
                /* hCursor= */NULL,
                /* hbrBackground= */(HBRUSH)(COLOR_3DFACE + 1),
                /* lpszMenuName= */NULL,
                /* lpszClassName= */L"MMCChildFrm",
                /* hIconSm= */LoadIcon(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDI_MAINAPP))
            },
            NULL, NULL, IDC_SIZEWE, TRUE, 0, L""
        };
        return wc;
    }

    static LPCWSTR GetWndClassName()
    {
        return GetWndClassInfo().m_wc.lpszClassName;
    }

private:
    VOID UpdateLayout();
    VOID ReleaseSnapinMenu();
    UINT AddSnapinMenu(HMENU hMenu, LONG_PTR Handle, BOOL bViewItems = TRUE);
    VOID RemoveSnapinMenu(HMENU hMenu, int Start, UINT Count);
    LONG_PTR SelectedHandle();
    HTREEITEM FindTreeItem(HTREEITEM hFirst, LONG_PTR Handle);
    HTREEITEM FindTreeItem(LONG_PTR Handle);
    HTREEITEM InsertTreeItem(HTREEITEM hParent, HTREEITEM hInsertAfter, CScopeNode *pNode);
    VOID AddTreeViewItemRecursive(HTREEITEM hParentTreeItem, LONG_PTR Handle);
    VOID SetTreeItemFromNode(HTREEITEM hItem, CScopeNode *pNode);
    CSnapin *SnapinFromHandle(LONG_PTR Handle);
    VOID UpdateTreeView();
    static HRESULT ParseViewAttributes(MscFile *mscFile, IXMLDOMElement *pViewElement, UINT *puViewID,
                                       INT *piScopePanelWidth, INT *piActionsPanelWidth);

public:
    CConsoleWnd(CMainWnd *MainWnd, CSnapin *RootNode, CSnapin *SelectedNode = NULL);
    ~CConsoleWnd();

    LRESULT OnCreate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDestroy(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSize(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnLButtonDown(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnLButtonUp(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnMouseMove(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnContextMenu(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDrawItem(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnNotify(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnActivate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);

    LRESULT OnSnapinCommand(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnActionNewWindow(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnActionRename(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnViewMode(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnViewCustomize(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);

    BOOL IsTreeViewVisible();
    VOID SetTreeViewVisible(BOOL bVisible);
    BOOL IsStatusBarVisible();
    VOID SetStatusBarVisible(BOOL bVisible);
    BOOL IsDescriptionBarVisible();
    VOID SetDescriptionBarVisible(BOOL bVisible);
    BOOL IsActionsPaneVisible();
    VOID SetActionsPaneVisible(BOOL bVisible);

    /* Menus of snap-ins. Both add the items of the selected (or given) scope item to the end of hMenu, after a separator,
       and forget the ones they added before. Returns the number of entries added. */
    UINT UpdateActionMenu(HMENU hMenu);
    BOOL GetSnapinMenuStatusText(UINT Id, CAtlStringW &Text);

    VOID UpdateView();
    VOID SetStatusBarText(LPWSTR pszStatusText);
    VOID SelectParent();

    LISTVIEW_MODE GetListViewMode();
    VOID SetListViewMode(LISTVIEW_MODE ListViewMode);

    VOID SaveView(MscFile *mscFile, IXMLDOMElement *pParentElement);
    static HRESULT ParseView(CMainWnd *pMainWnd, MscFile *mscFile, IXMLDOMElement *pViewElement);

    /* Changes of the scope tree, from the host. Items are named by handle, never by pointer. */
    VOID OnScopeNodeInserted(LONG_PTR Handle);
    VOID OnScopeNodeChanged(LONG_PTR Handle);
    VOID OnScopeNodeDeleting(LONG_PTR Handle);
    VOID ExpandScopeNode(LONG_PTR Handle, BOOL bExpand);
    VOID SelectScopeNode(LONG_PTR Handle);    /* also IResultHost */
    HRESULT ViewChange(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint);
    CResultPane *ResultPane() { return m_pResult; }
};

