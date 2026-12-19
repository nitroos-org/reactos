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

    /*
     * The last menu a snap-in made for this window, one for the context menu of the tree and one for the Action menu, kept
     * until the next one is made, because the command comes back as WM_COMMAND after the menu is gone. The Action menu is
     * one Win32 menu shared by all windows: CMainWnd owns the items in it and asks the active window for its set.
     */
    struct SNAPINMENU
    {
        CMenuBuilder *pBuilder;
        IExtendContextMenu *pExtend;
        IDataObject *pData;
        LONG_PTR Handle;        /* the scope item the menu was made for */
    };
    enum { MENU_CONTEXT = 0, MENU_ACTION = 1 };
    SNAPINMENU m_Menus[2];

    /* Commands of snap-ins that are running (they may run a modal loop); what must outlive them is released after the last one */
    UINT m_Busy;
    BOOL m_bResultDeferred;

    LISTVIEW_MODE m_ListViewMode;

    CResultPane *m_pResult;
    CSnapin *m_ViewRootNode;
    CSnapin *m_ViewSelectedNode;

public:
    UINT m_ViewId;

    BEGIN_MSG_MAP(CConsoleWnd)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_CLOSE, OnClose)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        MESSAGE_HANDLER(WM_DRAWITEM, OnDrawItem)
        MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)
        MESSAGE_HANDLER(WM_MDIACTIVATE, OnMdiActivate)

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
    VOID ReleaseSnapinMenu(int Which);
    UINT AddSnapinMenu(int Which, HMENU hMenu, LONG_PTR Handle, BOOL bViewItems);
    VOID RunSnapinCommand(int Which, UINT Id);
    VOID ReleaseDeferred();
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
    LRESULT OnClose(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSize(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnLButtonDown(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnLButtonUp(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnMouseMove(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnContextMenu(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDrawItem(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnNotify(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnActivate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnMdiActivate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);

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

    /* The snap-in's items for the selected scope item, appended to the shared Action menu (after a separator). Returns the
       number of entries added. CMainWnd calls this for the active window only and removes the items again. */
    UINT AddActionMenu(HMENU hMenu);
    /* A command of the Action menu, from CMainWnd, for the items this window added last */
    VOID OnActionMenuCommand(UINT Id);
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

