/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Main window class
 * COPYRIGHT:   Copyright 2006-2007 Thomas Weidenmueller
 *              Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#pragma once

/* Toolbar Button Indices */
#define BTN_UNDO            0
#define BTN_REDO            1
#define BTN_UP              2
#define BTN_SCOPE_PANE      3
#define BTN_EXPORT_LIST     4
#define BTN_HELP            5
#define BTN_ACTIONS_PANE    6

#define MAX_RECENT_FILES    4

/* What mmc.exe was started with: [file] [/a] */
typedef struct _MMC_START_PARAMS
{
    PCWSTR pszFileName;     /* NULL: a new console */
    BOOL bAuthorMode;       /* /a */
} MMC_START_PARAMS, *PMMC_START_PARAMS;

class CMainWnd :
    public CWindowImpl<CMainWnd>,
    public IScopeHost
{
private:
    CWndProcThunk m_FrameThunk;

    int m_ConsoleNumber;
    CAtlString m_ConsoleTitle;
    HMENU m_hMenuConsoleSmall;
    HMENU m_hMenuConsoleLarge;
    DOCUMENT_MODE m_DocumentMode;
    BOOL m_LogicalReadOnly;
    BOOL m_PreventViewCustomization;

    CToolbar<DWORD_PTR> m_ToolBar;
    int m_iToolBarHeight;
    BOOL m_bToolBarVisible;
    HIMAGELIST m_hToolBarImageList;
    BOOL m_bStandardMenusVisible;

    CSimpleArray<CSnapinCacheEntry*> m_SnapinCache;
    HIMAGELIST m_hSnapinImageList;

    CAtlList<CConsoleWnd*> m_ViewList;
    UINT m_NextViewId;

    CSnapin *m_RootNode;
    UINT m_NextNodeId;

    CScopeTree *m_pScopeTree;
    UINT m_ParsedNodes;

    CAtlList<CRecentFileEntry *> m_RecentFilesList;

    /* The Action menu is one Win32 menu shared by all windows. The snap-in items in it belong to this object: it records
       where they are and which window made them, removes them before it adds a set, and lets only that window run them. */
    HMENU m_hActionMenu = NULL;
    ULONG_PTR m_ActionMenuTag = 0;      /* the mark on the items of the set (their item data) */
    CConsoleWnd *m_pActionMenuOwner = NULL;
    /* While a menu is open the set is not rebuilt: the labels on screen and the window that runs the choice must stay
       the ones the menu was built for. A rebuild that was asked for meanwhile is done when the menu has closed. */
    UINT m_MenuOpen = 0;
    BOOL m_bActionDirty = FALSE;
    BOOL m_bActionBuilding = FALSE;
    BOOL m_bActionRetrying = FALSE;
    /* the Action set may run a command only from when its popup opened until its choice has been handled */
    BOOL m_bActionArmed = FALSE;

public:
    CWindow m_MDIClient;
    CAtlString m_Filename;

    /* Only used for loading msc files */
    CSimpleMap<UINT, CSnapin*> *m_TempNodeMap;

public:

    BEGIN_MSG_MAP(CMainWnd)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_CLOSE, OnClose)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_USER_CLOSE_CHILD, OnCloseChild)
        MESSAGE_HANDLER(WM_USER_LOAD_FILE, OnLoadFile)
        MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
        MESSAGE_HANDLER(WM_MENUSELECT, OnMenuSelect)
        MESSAGE_HANDLER(WM_INITMENUPOPUP, OnInitMenuPopup)
        MESSAGE_HANDLER(WM_ENTERMENULOOP, OnEnterMenuLoop)
        MESSAGE_HANDLER(WM_EXITMENULOOP, OnExitMenuLoop)
        MESSAGE_HANDLER(WM_USER_MENU_CLOSED, OnMenuClosed)
        COMMAND_RANGE_HANDLER(IDM_SNAPIN_FIRST, IDM_SNAPIN_LAST, OnSnapinMenuCommand)

        COMMAND_ID_HANDLER(IDM_FILE_NEW, OnFileNew)
        COMMAND_ID_HANDLER(IDM_FILE_OPEN, OnFileOpen)
        COMMAND_ID_HANDLER(IDM_FILE_SAVE, OnFileSave)
        COMMAND_ID_HANDLER(IDM_FILE_SAVEAS, OnFileSaveAs)
        COMMAND_ID_HANDLER(IDM_FILE_ADD, OnFileAdd)
        COMMAND_ID_HANDLER(IDM_FILE_OPTIONS, OnFileOptions)
        COMMAND_ID_HANDLER(IDM_FILE_RECENT1, OnFileRecent)
        COMMAND_ID_HANDLER(IDM_FILE_RECENT2, OnFileRecent)
        COMMAND_ID_HANDLER(IDM_FILE_RECENT3, OnFileRecent)
        COMMAND_ID_HANDLER(IDM_FILE_RECENT4, OnFileRecent)
        COMMAND_ID_HANDLER(IDM_FILE_EXIT, OnFileExit)

        COMMAND_ID_HANDLER(IDM_ACTION_NEW, OnActionNewWindow)
        COMMAND_ID_HANDLER(IDM_ACTION_RENAME, OnActionRename)

        COMMAND_ID_HANDLER(IDM_VIEW_LARGE_ICONS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_SMALL_ICONS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_LIST, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_DETAILS, OnViewMode)
        COMMAND_ID_HANDLER(IDM_VIEW_CUSTOMIZE, OnViewCustomize)

        COMMAND_ID_HANDLER(IDM_WINDOWS_NEW, OnWindowsNew)
        COMMAND_ID_HANDLER(IDM_WINDOWS_CASCADE, OnWindowsCascade)
        COMMAND_ID_HANDLER(IDM_WINDOWS_TILE, OnWindowsTile)
        COMMAND_ID_HANDLER(IDM_WINDOWS_ARRANGE, OnWindowsArrange)

        COMMAND_ID_HANDLER(IDM_HELP_ABOUT_MMC, OnHelpAboutMMC)
        COMMAND_ID_HANDLER(IDM_HELP_ABOUT_SNAPIN, OnHelpAboutSnapin)

        COMMAND_ID_HANDLER(IDM_TB_UP, OnToolbarSelectParent)
        COMMAND_ID_HANDLER(IDM_TB_SCOPE_PANE, OnToolbarScopePane)
        COMMAND_ID_HANDLER(IDM_TB_ACTIONS_PANE, OnToolbarActionsPane)

        COMMAND_RANGE_HANDLER(0, IDM_MDI_FIRSTCHILD - 1, OnMDIForward)
    END_MSG_MAP()

    static CWndClassInfo& GetWndClassInfo()
    {
        static CWndClassInfo wc =
        {
            {
                /* cbSize= */sizeof(WNDCLASSEX),
                /* style= */0,
                /* lpfnWndProc= */StartWindowProc,
                /* cbClsExtra= */0,
                /* cbWndExtra= */0,
                /* hInstance= */NULL,
                /* hIcon= */LoadIcon(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDI_MAINAPP)),
                /* hCursor= */NULL,
                /* hbrBackground= */(HBRUSH)(COLOR_BTNFACE + 1),
                /* lpszMenuName= */NULL,
                /* lpszClassName= */TEXT("MMCMainFrame"),
                /* hIconSm= */LoadIcon(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDI_MAINAPP))
            },
            NULL, NULL, IDC_ARROW, TRUE, 0, L""
        };
        return wc;
    }

    static LPCTSTR GetWndClassName()
    {
        return GetWndClassInfo().m_wc.lpszClassName;
    }

    static LRESULT CALLBACK XDefFrameProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        CMainWnd* pThis = reinterpret_cast<CMainWnd*>(hWnd);
        return ::DefFrameProc(pThis->m_hWnd, pThis->m_MDIClient.m_hWnd, uMsg, wParam, lParam);
    }

private:

    void InitMain()
    {
        ResetScope();

        m_DocumentMode = DocumentMode_Author;
        m_LogicalReadOnly = FALSE;
        m_PreventViewCustomization = FALSE;
        m_bToolBarVisible = TRUE;
        m_NextViewId = 1;
        m_NextNodeId = 1;
    }

    CConsoleWnd* GetActiveChildInfo()
    {
        HWND hWndMDIChild;

        hWndMDIChild = (HWND)m_MDIClient.SendMessage(WM_MDIGETACTIVE, 0, 0);
        if (hWndMDIChild == NULL)
            return NULL;

        return (CConsoleWnd*)::GetWindowLongPtr(hWndMDIChild, 0);
    }

    void CreateNewConsoleTitle(CAtlString& str)
    {
        DWORD_PTR args[1] = { (DWORD_PTR)(m_ConsoleNumber) };
        str.LoadString(IDS_CONSOLETITLE);

        LPTSTR lpTarget = NULL;
        DWORD Ret = FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY,
            str.GetString(), 0, 0, (LPTSTR)&lpTarget, 0, (va_list*)args);

        if (Ret)
        {
            str = lpTarget;
            LocalFree(lpTarget);
        }
    }


public:
    CMainWnd();
    ~CMainWnd();

    LRESULT OnCreate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSize(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnCloseChild(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnLoadFile(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDestroy(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnClose(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnNotify(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnMenuSelect(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnInitMenuPopup(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnEnterMenuLoop(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnExitMenuLoop(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnMenuClosed(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSnapinMenuCommand(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);

    LRESULT OnFileNew(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileOpen(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileSave(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileSaveAs(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileAdd(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileOptions(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileRecent(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnFileExit(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnActionNewWindow(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnActionRename(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnViewMode(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnViewCustomize(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnWindowsNew(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnWindowsCascade(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnWindowsTile(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnWindowsArrange(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnHelpAboutMMC(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnHelpAboutSnapin(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);

    LRESULT OnToolbarSelectParent(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnToolbarScopePane(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnToolbarActionsPane(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);
    LRESULT OnMDIForward(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled);

private:
    BOOL CreateView(CSnapin *RootNode, CSnapin *SelectedNode = NULL);
    LRESULT LoadSnapinCache();

    VOID UpdateRecentFilesMenu();
    VOID LoadRecentFiles();
    VOID AddToRecentFiles(const CAtlString &FileName);
    DWORD CreateNewFilename(PWSTR pBuffer, DWORD dwSize, DWORD Number);
    LRESULT SaveMscFile(const CAtlString &FileName);
    LRESULT LoadMscFile(const CAtlString &FileName);
    HRESULT ParseScopeTree(MscFile *mscFile, IXMLDOMElement *pRootElement);
    HRESULT ParseViewsElement(MscFile *mscFile, IXMLDOMElement *pRootElement);

public:
    CAtlString *GetConsoleTitle();
    void SetConsoleTitle(CAtlString consoleTitle);
    BOOL IsToolBarVisible();
    VOID SetToolBarVisible(BOOL bVisible);
    BOOL AreStandardMenusVisible();
    VOID SetStandardMenusVisible(BOOL bVisible);

    VOID UpdateAboutSnapinMenu(CSnapin *Snapin);
    VOID UpdateViewMenu(LISTVIEW_MODE ListViewMode);
    VOID UpdateUpToolButton(BOOL bShow);
    VOID UpdateToolbuttons(BOOL bTreeViewVisible, BOOL bActionsPaneVisible);
    VOID UpdateLayout();
    VOID UpdateViews();
    VOID UpdateMenu();
    VOID UpdateTitle();

    int GetSnapinCacheCount();
    CSnapinCacheEntry *GetSnapinCacheEntry(int nIndex);
    CSnapinCacheEntry *GetSnapinCacheEntryByGuid(PWSTR pszGuid);
    HIMAGELIST SnapinImageList();

    CSnapin *GetRootSnapin();

    /* The scope tree and the snap-ins behind it */
    CScopeTree *ScopeTree() { return m_pScopeTree; }
    VOID ResetScope();
    VOID ActivateScope();
    VOID ExpandScopeNode(LONG_PTR Handle);
    BOOL CountParsedNode() { return ++m_ParsedNodes <= MMC_MAX_FILE_NODES; }

    // IScopeHost
    virtual void NodeInserted(CScopeNode *pNode);
    virtual void NodeChanged(CScopeNode *pNode);
    virtual void NodeDeleting(CScopeNode *pNode);
    virtual void NodeExpandRequest(CScopeNode *pNode, BOOL bExpand);
    virtual void NodeSelectRequest(CScopeNode *pNode);
    virtual int AddScopeIcon(HICON hIcon);
    virtual HRESULT UpdateAllViews(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint);
    virtual HWND GetMainWindow();
    virtual int ShowMessage(PCWSTR pszText, PCWSTR pszTitle, UINT uStyle);
    virtual void SetStatusText(PCWSTR pszText);

    VOID RegisterView(CConsoleWnd *pView);
    VOID UnregisterView(CConsoleWnd *pView);

    /* The snap-in items of the Action menu: take the old set out, put the set of pWnd (NULL: none) in. */
    VOID RefreshActionMenu(CConsoleWnd *pWnd, BOOL bPopupOpening = FALSE);
    BOOL IsActiveChild(CConsoleWnd *pWnd) { return pWnd != NULL && GetActiveChildInfo() == pWnd; }
    /* The window is going away: its items leave the menu */
    VOID ForgetActionMenuOwner(CConsoleWnd *pWnd);
    /* A menu of a window (its context menu) is open or has closed: the Action set is left alone meanwhile */
    VOID BeginMenu();
    VOID EndMenu();
    UINT GetNextNodeId();
    VOID UpdateNextNodeId(UINT NodeId);
    DOCUMENT_MODE GetDocumentMode();
    void SetDocumentMode(DOCUMENT_MODE DocumentMode);
    BOOL GetLogicalReadOnly();
    void SetLogicalReadOnly(BOOL LogicalReadOnly);
    BOOL GetPreventViewCustomization();
    void SetPreventViewCustomization(BOOL PreventCustomization);
};

