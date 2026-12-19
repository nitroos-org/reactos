/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Main window class
 * COPYRIGHT:   Copyright 2006-2007 Thomas Weidenmueller
 *              Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#include "precomp.h"

static TBBUTTON TbButtons[] =
{
    { BTN_UNDO, IDM_TB_UNDO, 0, BTNS_BUTTON, {0}, 0, 0 },
    { BTN_REDO, IDM_TB_REDO, 0, BTNS_BUTTON, {0}, 0, 0 },
    { 4, IDC_STATIC, TBSTATE_ENABLED, BTNS_SEP, {0}, 0, 0 },
    { BTN_UP, IDM_TB_UP, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0 },
    { BTN_SCOPE_PANE, IDM_TB_SCOPE_PANE, TBSTATE_ENABLED | TBSTATE_CHECKED, BTNS_CHECK, {0}, 0, 0 },
    { 4, IDC_STATIC, TBSTATE_ENABLED, BTNS_SEP, {0}, 0, 0 },
    { BTN_EXPORT_LIST, IDM_TB_EXPORT_LIST, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0 },
    { 4, IDC_STATIC, TBSTATE_ENABLED, BTNS_SEP, {0}, 0, 0 },
    { BTN_HELP, IDM_TB_HELP, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0 },
    { BTN_ACTIONS_PANE, IDM_TB_ACTIONS_PANE, TBSTATE_ENABLED, BTNS_CHECK, {0}, 0, 0 }
};

CMainWnd::CMainWnd()
    : m_ConsoleNumber(0)
    , m_DocumentMode(DocumentMode_Author)
    , m_LogicalReadOnly(FALSE)
    , m_PreventViewCustomization(FALSE)
    , m_bToolBarVisible(true)
    , m_NextViewId(1)
    , m_RootNode(NULL)
    , m_NextNodeId(1)
    , m_pScopeTree(NULL)
    , m_ParsedNodes(0)
    , m_TempNodeMap(NULL)
{
    m_pScopeTree = new CScopeTree(this);
    m_FrameThunk.Init(XDefFrameProc, this);
    m_pfnSuperWindowProc = m_FrameThunk.GetWNDPROC();
    ::CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    m_hMenuConsoleSmall = LoadMenu(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDM_CONSOLE_SMALL));
    m_hMenuConsoleLarge = LoadMenu(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDM_CONSOLE_LARGE));
    m_hSnapinImageList = ImageList_Create(GetSystemMetrics(SM_CXSMICON),
                                          GetSystemMetrics(SM_CYSMICON),
                                          ILC_MASK | ILC_COLOR32,
                                          0,
                                          4);

    m_hToolBarImageList = ImageList_Create(GetSystemMetrics(SM_CXSMICON),
                                           GetSystemMetrics(SM_CYSMICON),
                                           ILC_MASK | ILC_COLOR32,
                                           0,
                                           4);

    HBITMAP hToolBarBitmap = LoadBitmapW(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDB_TOOLBAR));
    ImageList_AddMasked(m_hToolBarImageList,
                        hToolBarBitmap,
                        RGB(0,0,0));
    DeleteObject(hToolBarBitmap);

    LoadSnapinCache();
    LoadRecentFiles();
}

CMainWnd::~CMainWnd()
{
    ResetScope();
    delete m_pScopeTree;
    m_pScopeTree = NULL;

    DestroyMenu(m_hMenuConsoleSmall);
    DestroyMenu(m_hMenuConsoleLarge);
    ImageList_Destroy(m_hSnapinImageList);
    ImageList_Destroy(m_hToolBarImageList);
    ::CoUninitialize();
}

LRESULT
CMainWnd::OnCreate(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    CLIENTCREATESTRUCT ccs;
    PMMC_START_PARAMS pStart = (PMMC_START_PARAMS)(((LPCREATESTRUCT)lParam)->lpCreateParams);
    PCWSTR lpFileName = pStart ? pStart->pszFileName : NULL;
    RECT rect;

    m_bStandardMenusVisible = TRUE;

    /* Create and initialize the Toolbar */
    m_bToolBarVisible = TRUE;
    m_ToolBar.Create(m_hWnd,
                     WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS,
                     0);

    m_ToolBar.SendMessageW(TB_SETBITMAPSIZE, 0, MAKELONG(16, 16));
    m_ToolBar.SendMessageW(TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);

    m_ToolBar.SetImageList(m_hToolBarImageList);
    m_ToolBar.SendMessageW(TB_ADDBUTTONSW, _countof(TbButtons), (LPARAM)TbButtons);

    m_ToolBar.GetClientRect(&rect);
    m_iToolBarHeight = rect.bottom - rect.top;

    GetClientRect(&rect);
    rect.top += m_iToolBarHeight;

    /* Create the MDI client window */
    ccs.hWindowMenu = GetSubMenu(m_hMenuConsoleLarge, 4);
    ccs.idFirstChild = IDM_MDI_FIRSTCHILD;

    m_MDIClient.Create(L"MDICLIENT", m_hWnd, rect, (LPCTSTR)NULL, WS_CHILD | WS_CLIPCHILDREN | WS_VSCROLL | WS_HSCROLL, WS_EX_CLIENTEDGE, 0U, &ccs);
    m_MDIClient.ShowWindow(SW_SHOW);
    m_MDIClient.UpdateWindow();

    if (lpFileName == NULL)
    {
        PostMessage(WM_COMMAND, IDM_FILE_NEW, NULL);
    }
    else
    {
        /* mmc [file] [/a]: the file is loaded once the window exists */
        m_Filename = lpFileName;
        PostMessage(WM_USER_LOAD_FILE, pStart->bAuthorMode ? 1 : 0, 0);
    }
    return 0;
}

LRESULT
CMainWnd::OnLoadFile(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    /* InitMain frees the snap-ins: not under a call into one */
    if (CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, nMessage, wParam, lParam);
        return 0;
    }

    InitMain();
    LoadMscFile(m_Filename);

    /* /a opens the console in author mode, whatever mode it was saved in */
    if (wParam)
    {
        m_DocumentMode = DocumentMode_Author;
        UpdateMenu();
    }

    AddToRecentFiles(m_Filename);
    m_ConsoleNumber++;
    return 0;
}

LRESULT
CMainWnd::OnSize(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    UpdateLayout();
    return 0;
}

LRESULT
CMainWnd::OnCloseChild(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    UpdateLayout();
    UpdateTitle();
    UpdateMenu();
    return 0;
}

LRESULT
CMainWnd::OnDestroy(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    PostQuitMessage(0);
    SetMenu(NULL);
    return 0;
}

LRESULT
CMainWnd::OnClose(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    /* not while a snap-in call is on the stack: it may run a modal loop and the windows it uses go with the frame */
    if (CHostBusy::IsBusy())
    {
        /* only one close is kept */
        CHostBusy::PostWhenIdleOnce(m_hWnd, WM_CLOSE, wParam, lParam);
        return 0;
    }

    DestroyWindow();
    return 0;
}

LRESULT
CMainWnd::OnNotify(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    NMHDR *phdr = (NMHDR *)lParam;
    switch (phdr->code)
    {
        case TBN_GETINFOTIP:
            {
                LPNMTBGETINFOTIP lptbgit = (LPNMTBGETINFOTIP) lParam;

                CAtlString toolTipText(MAKEINTRESOURCE(lptbgit->iItem));
                wcscpy(lptbgit->pszText, toolTipText.GetString());
            }
            break;
    }

    return 0;
}

LRESULT
CMainWnd::OnMenuSelect(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    UINT menuItem = LOWORD(wParam);
//    UINT flags = HIWORD(wParam);
//    HMENU hMenu = (HMENU)lParam;

    /* an item of a snap-in's menu: the status text is the snap-in's */
    if (menuItem >= IDM_SNAPIN_FIRST && menuItem <= IDM_SNAPIN_LAST)
    {
        CAtlStringW Text;
        child->GetSnapinMenuStatusText(menuItem, Text);
        child->SetStatusBarText((LPWSTR)Text.GetString());
        return 0;
    }

    CAtlString menuText(MAKEINTRESOURCE(menuItem));
    child->SetStatusBarText(menuText.GetString());
    return 0;
}

/* The Action popup of the frame's menu: the one that has "New Window from Here" */
static HMENU
FindActionMenu(HMENU hFrameMenu)
{
    if (hFrameMenu == NULL)
        return NULL;
    for (int i = 0; i < GetMenuItemCount(hFrameMenu); i++)
    {
        HMENU hSub = GetSubMenu(hFrameMenu, i);
        if (hSub && GetMenuState(hSub, IDM_ACTION_NEW, MF_BYCOMMAND) != (UINT)-1)
            return hSub;
    }
    return NULL;
}

VOID
CMainWnd::RefreshActionMenu(CConsoleWnd *pWnd, BOOL bPopupOpening)
{
    /* Not while a menu is open (the labels on screen and the window that runs the choice must stay the ones the menu was
       made for), and not from inside the snap-in's own AddMenuItems: the set is then made again afterwards. The popup that
       is just opening is the one case that rebuilds in the loop. */
    if (m_bActionBuilding || (m_MenuOpen && !bPopupOpening))
    {
        m_bActionDirty = TRUE;
        return;
    }
    m_bActionDirty = FALSE;
    m_bActionArmed = FALSE;

    /* the items of the last set are removed, whoever made them, and nothing else */
    if (m_hActionMenu && IsMenu(m_hActionMenu) && m_ActionMenuTag != 0)
    {
        for (int i = GetMenuItemCount(m_hActionMenu) - 1; i >= 0; i--)
        {
            MENUITEMINFOW Info = { sizeof(Info), MIIM_DATA };
            if (GetMenuItemInfoW(m_hActionMenu, (UINT)i, TRUE, &Info) && Info.dwItemData == m_ActionMenuTag)
                DeleteMenu(m_hActionMenu, (UINT)i, MF_BYPOSITION);
        }
    }
    m_hActionMenu = NULL;
    m_ActionMenuTag = 0;
    m_pActionMenuOwner = NULL;

    if (pWnd == NULL)
        return;

    HMENU hAction = FindActionMenu(GetMenu());
    if (hAction == NULL)
        return;

    int Start = GetMenuItemCount(hAction);
    m_bActionBuilding = TRUE;
    UINT Added = pWnd->AddActionMenu(hAction);
    m_bActionBuilding = FALSE;
    if (Added)
    {
        /* the items are marked, so that they are found again by what they are and not by where they were */
        static ULONG_PTR s_NextTag = 0x4D4D0000;
        m_ActionMenuTag = ++s_NextTag;
        for (UINT i = 0; i < Added; i++)
        {
            MENUITEMINFOW Info = { sizeof(Info), MIIM_DATA };
            Info.dwItemData = m_ActionMenuTag;
            SetMenuItemInfoW(hAction, (UINT)Start + i, TRUE, &Info);
        }
        m_hActionMenu = hAction;
        m_pActionMenuOwner = pWnd;
        /* the popup that opens is the only place a choice of this set can come from */
        m_bActionArmed = bPopupOpening;
    }

    /* Something asked for another set while the snap-in was building this one: one more try. A snap-in that asks again
       every time it is asked (its own menu code changes the selection) does not make this go on: the request stays, and
       the next event takes it. */
    if (m_bActionDirty && !m_MenuOpen && !m_bActionRetrying)
    {
        m_bActionRetrying = TRUE;
        RefreshActionMenu(GetActiveChildInfo());
        m_bActionRetrying = FALSE;
    }
}

VOID
CMainWnd::ForgetActionMenuOwner(CConsoleWnd *pWnd)
{
    if (m_pActionMenuOwner != pWnd)
        return;

    if (m_MenuOpen)
    {
        /* the items stay on screen until the menu closes, but nothing runs from them */
        m_pActionMenuOwner = NULL;
        m_bActionArmed = FALSE;
        m_bActionDirty = TRUE;
        return;
    }
    RefreshActionMenu(NULL);
}

VOID
CMainWnd::BeginMenu()
{
    m_MenuOpen++;
}

VOID
CMainWnd::EndMenu()
{
    if (m_MenuOpen)
        m_MenuOpen--;
    if (m_MenuOpen == 0 && m_bActionDirty)
        RefreshActionMenu(GetActiveChildInfo());
}

LRESULT
CMainWnd::OnEnterMenuLoop(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    BeginMenu();
    bHandled = FALSE;
    return 0;
}

LRESULT
CMainWnd::OnExitMenuLoop(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    if (m_MenuOpen)
        m_MenuOpen--;

    /* The choice of the menu is posted before the loop reports its end, so a message posted now comes after it: the
       set is disarmed and rebuilt behind the choice. */
    PostMessage(WM_USER_MENU_CLOSED, 0, 0);
    bHandled = FALSE;
    return 0;
}

LRESULT
CMainWnd::OnMenuClosed(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    if (m_MenuOpen == 0)
    {
        m_bActionArmed = FALSE;
        if (m_bActionDirty)
            RefreshActionMenu(GetActiveChildInfo());
    }
    return 0;
}

LRESULT
CMainWnd::OnInitMenuPopup(UINT nMessage, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    HMENU hMenu = (HMENU)wParam;

    /* The Action menu (not a window's system menu) is made again for the active window each time it opens */
    if (HIWORD(lParam) == 0 && hMenu != NULL && GetMenuState(hMenu, IDM_ACTION_NEW, MF_BYCOMMAND) != (UINT)-1)
        RefreshActionMenu(GetActiveChildInfo(), TRUE);

    bHandled = FALSE;
    return 0;
}

/* A command of a snap-in's item in the Action menu: it runs in the window that made the item, and only when that window is
   the active one. Anything else (a leftover item) does nothing. */
LRESULT
CMainWnd::OnSnapinMenuCommand(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    /* Only a choice of the open Action popup runs: a command posted to the frame with no menu shown does nothing. The
       window is the one the shown set was made for. */
    if (m_bActionArmed && m_pActionMenuOwner != NULL)
        m_pActionMenuOwner->OnActionMenuCommand(wID);
    return 0;
}

LRESULT
CMainWnd::OnFileNew(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    /* the views and the snap-ins go: not under a call into one */
    if (CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, WM_COMMAND, MAKEWPARAM(wID, wNotifyCode), (LPARAM)hWndCtl);
        return 0;
    }

    CAtlString rootName(MAKEINTRESOURCE(IDS_CONSOLEROOT));
//    CAtlString nodeGuid(L"{C96401CC-0E17-11D3-885B-00C04F72C717}");

    /* Close all views */
    POSITION pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        CConsoleWnd *console = (CConsoleWnd*)m_ViewList.GetNext(pos);
        console->SendMessage(WM_CLOSE, 0, 0);
    }

    InitMain();

    /* Create a new snapin root node */
    CSnapinCacheEntry *CacheEntry = GetSnapinCacheEntryByGuid((PWSTR)L"{C96401CC-0E17-11D3-885B-00C04F72C717}");
    if (!CacheEntry)
    {
        DPRINT1("No folder cache entry!\n");
        return 0;
    }

    m_RootNode = new CSnapin(CacheEntry, m_NextNodeId++, rootName.GetString());
    if (!CacheEntry)
    {
        DPRINT1("No root folder!\n");
        return 0;
    }

    if (CreateView(m_RootNode))
        m_ConsoleNumber++;

    return 1;
}

LRESULT
CMainWnd::OnFileOpen(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    if (CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, WM_COMMAND, MAKEWPARAM(wID, wNotifyCode), (LPARAM)hWndCtl);
        return 0;
    }

    OPENFILENAME openas;
    WCHAR szPath[MAX_PATH];

    ZeroMemory(&openas, sizeof(openas));
    wcscpy(szPath, L"");

    openas.lStructSize = sizeof(OPENFILENAME);
    openas.hwndOwner = m_hWnd;
    openas.hInstance = _AtlBaseModule.GetModuleInstance();
    openas.lpstrFilter = L"MSC Files (*.msc)\0*.msc\0All Files (*.*)\0*.*\0";
    openas.lpstrFile = szPath;
    openas.nMaxFile = MAX_PATH;
    openas.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    openas.lpstrDefExt = L"msc";

    if (GetOpenFileNameW(&openas))
    {
        /* Close all views */
        POSITION pos = m_ViewList.GetHeadPosition();
        while (pos)
        {
            CConsoleWnd *console = (CConsoleWnd*)m_ViewList.GetNext(pos);
            console->SendMessage(WM_CLOSE, 0, 0);
        }

        InitMain();

        m_Filename = szPath;
        LRESULT ret = LoadMscFile(m_Filename);
        if (ret == ERROR_SUCCESS)
        {
            AddToRecentFiles(m_Filename);
            m_ConsoleNumber++;
        }
    }

    return 0;
}

LRESULT
CMainWnd::OnFileSave(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    if (m_Filename.IsEmpty())
        return OnFileSaveAs(wNotifyCode, wID, hWndCtl, bHandled);

    return SaveMscFile(m_Filename);
}

LRESULT
CMainWnd::OnFileSaveAs(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    OPENFILENAME saveas;
    WCHAR szPath[MAX_PATH];

    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    ZeroMemory(&saveas, sizeof(saveas));
    if (!m_Filename.IsEmpty())
    {
        wcscpy(szPath, m_Filename);
    }
    else
    {
        child->GetWindowText(szPath, MAX_PATH);
        CreateNewFilename(szPath, MAX_PATH, (DWORD)m_ConsoleNumber);
        wcscat(szPath, L".msc");
    }

    saveas.lStructSize = sizeof(OPENFILENAME);
    saveas.hwndOwner = m_hWnd;
    saveas.hInstance = _AtlBaseModule.GetModuleInstance();
    saveas.lpstrFilter = L"MSC Files (*.msc)\0*.msc\0All Files (*.*)\0*.*\0";
    saveas.lpstrFile = szPath;
    saveas.nMaxFile = MAX_PATH;
    saveas.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    saveas.lpstrDefExt = L"msc";

    if (GetSaveFileNameW(&saveas))
    {
        m_Filename = szPath;
        LRESULT ret = SaveMscFile(m_Filename);
        if (ret == ERROR_SUCCESS)
            AddToRecentFiles(m_Filename);
        return ret;
    }

    return 0;
}

LRESULT
CMainWnd::OnFileAdd(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    /* the dialog can remove snap-ins: not under a call into one */
    if (CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, WM_COMMAND, MAKEWPARAM(wID, wNotifyCode), (LPARAM)hWndCtl);
        return 0;
    }

    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;
    CAddDialog dlg(this, child);
    if (dlg.DoModal(m_hWnd, (LPARAM)child) == IDOK)
    {
        UpdateViews();
    }

    return 0;
}

LRESULT
CMainWnd::OnFileOptions(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;
    COptionsDialog dlg(this, child);
    dlg.DoModal(m_hWnd, (LPARAM)child);
    return 0;
}

LRESULT
CMainWnd::OnFileRecent(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    MENUITEMINFOW mi;

    if (CHostBusy::IsBusy())
    {
        CHostBusy::PostWhenIdle(m_hWnd, WM_COMMAND, MAKEWPARAM(wID, wNotifyCode), (LPARAM)hWndCtl);
        return 0;
    }

    mi.cbSize = sizeof(MENUITEMINFOW);
    mi.fMask = MIIM_DATA;
    if (GetMenuItemInfoW(GetMenu(), wID, FALSE, &mi))
    {
        CRecentFileEntry *FileEntry = (CRecentFileEntry *)mi.dwItemData;

        /* Close all views */
        POSITION pos = m_ViewList.GetHeadPosition();
        while (pos)
        {
            CConsoleWnd *console = (CConsoleWnd*)m_ViewList.GetNext(pos);
            console->SendMessage(WM_CLOSE, 0, 0);
        }

        InitMain();

        LRESULT ret = LoadMscFile(FileEntry->FileName());
        if (ret == ERROR_SUCCESS)
        {
            AddToRecentFiles(FileEntry->FileName());
            m_ConsoleNumber++;
        }
    }

    return 0;
}

LRESULT
CMainWnd::OnFileExit(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    PostMessage(WM_CLOSE, 0, 0);
    return 0;
}

LRESULT
CMainWnd::OnActionNewWindow(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->OnActionNewWindow(wNotifyCode, wID, hWndCtl, bHandled);

    return 0;
}

LRESULT
CMainWnd::OnActionRename(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->OnActionRename(wNotifyCode, wID, hWndCtl, bHandled);

    return 0;
}

LRESULT
CMainWnd::OnViewMode(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->SetListViewMode(CmdIdToViewMode(wID));
    CheckMenuRadioItem(GetMenu(),
                       IDM_VIEW_LARGE_ICONS,
                       IDM_VIEW_DETAILS,
                       wID,
                       MF_BYCOMMAND);

    return 0;
}

LRESULT
CMainWnd::OnViewCustomize(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    CCustomizeDialog dlg2(this, child);
    dlg2.DoModal(m_hWnd, (LPARAM)child);
    return 0;
}

LRESULT
CMainWnd::OnWindowsNew(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CreateView(m_RootNode);
    return 0;
}

LRESULT
CMainWnd::OnWindowsCascade(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    m_MDIClient.SendMessage(WM_MDICASCADE, 0, 0);
    return 0;
}

LRESULT
CMainWnd::OnWindowsTile(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    m_MDIClient.SendMessage(WM_MDITILE, MDITILE_HORIZONTAL, 0);
    return 0;
}

LRESULT
CMainWnd::OnWindowsArrange(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    m_MDIClient.SendMessage(WM_MDIICONARRANGE, 0, 0);
    return 0;
}

LRESULT
CMainWnd::OnHelpAboutMMC(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    HICON hIcon = LoadIcon(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCE(IDI_MAINAPP));
    CAtlString AboutTitle(MAKEINTRESOURCE(IDS_ABOUTTITLE));
    CAtlString AppTitle(MAKEINTRESOURCE(IDS_APPTITLE));
    CAtlString TitleString;

    TitleString = AboutTitle;
    TitleString += L"#";
    TitleString += AppTitle;

    ::ShellAboutW(this->m_hWnd, (LPWSTR)TitleString.GetString(), NULL, hIcon);

    return 0;
}

LRESULT
CMainWnd::OnHelpAboutSnapin(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    MENUITEMINFOW mi;

    mi.cbSize = sizeof(MENUITEMINFOW);
    mi.fMask = MIIM_DATA;
    if (GetMenuItemInfoW(GetMenu(), wID, FALSE, &mi))
    {
        CSnapin *Snapin = (CSnapin *)mi.dwItemData;

        CAboutSnapinDialog dlg(this, Snapin);
        dlg.DoModal(m_hWnd, (LPARAM)0);
    }

    return 0;
}

LRESULT
CMainWnd::OnToolbarSelectParent(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->SelectParent();
    return 0;
}

LRESULT
CMainWnd::OnToolbarScopePane(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->SetTreeViewVisible(!child->IsTreeViewVisible());
    return 0;
}

LRESULT
CMainWnd::OnToolbarActionsPane(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    CConsoleWnd* child = GetActiveChildInfo();
    if (child == NULL)
        return 0;

    child->SetActionsPaneVisible(!child->IsActionsPaneVisible());
    return 0;
}

LRESULT
CMainWnd::OnMDIForward(WORD wNotifyCode, WORD wID, HWND hWndCtl, BOOL& bHandled)
{
    HWND hChild = (HWND)m_MDIClient.SendMessage(WM_MDIGETACTIVE, 0, 0);
    if (hChild)
    {
        WPARAM wParam = MAKEWPARAM(wID, wNotifyCode);
        LPARAM lParam = (LPARAM)hWndCtl;
        ::SendMessage(hChild, WM_COMMAND, wParam, lParam);
    }
    return 0;
}

BOOL
CMainWnd::CreateView(CSnapin *RootNode, CSnapin *SelectedNode)
{
    MDICREATESTRUCT mcs;
    HWND hChild;

    /* The snap-ins of the console are loaded when the first view is created */
    ActivateScope();

    mcs.szTitle = RootNode->DisplayName().GetString();
    mcs.szClass = CConsoleWnd::GetWndClassName();
    mcs.hOwner = _AtlBaseModule.GetModuleInstance();
    mcs.x = mcs.cx = CW_USEDEFAULT;
    mcs.y = mcs.cy = CW_USEDEFAULT;
    mcs.style = MDIS_ALLCHILDSTYLES;
    BOOL bMaximized = FALSE;
    HWND hWndOld = (HWND)m_MDIClient.SendMessage(WM_MDIGETACTIVE, 0, (LPARAM)&bMaximized);
    mcs.lParam = bMaximized || !hWndOld;
    /* This object registers itself in the _AtlWinModule to be assigned to the next window created */
    CConsoleWnd* child = new CConsoleWnd(this, RootNode, SelectedNode);
    /* Ask for a new MDI Child window */
    hChild = (HWND)m_MDIClient.SendMessage(WM_MDICREATE, 0, (LONG_PTR)&mcs);
    if (!hChild)
    {
        delete child;
        return FALSE;
    }

    UpdateLayout();
    UpdateTitle();
    UpdateMenu();
    UpdateViewMenu(child->GetListViewMode());

    return TRUE;
}

CAtlString *CMainWnd::GetConsoleTitle()
{
    return &m_ConsoleTitle;
}

void CMainWnd::SetConsoleTitle(CAtlString consoleTitle)
{
    m_ConsoleTitle = consoleTitle;
    SetWindowTextW(consoleTitle.GetString());
}

BOOL
CMainWnd::IsToolBarVisible()
{
    return m_bToolBarVisible;
}

VOID
CMainWnd::SetToolBarVisible(BOOL bVisible)
{
    m_bToolBarVisible = bVisible;
    UpdateLayout();
}

BOOL
CMainWnd::AreStandardMenusVisible()
{
    return m_bStandardMenusVisible;
}

VOID
CMainWnd::SetStandardMenusVisible(BOOL bVisible)
{
    m_bStandardMenusVisible = bVisible;
//        m_MainWnd->UpdateMenu(m_bStandardMenusVisible);
//    UpdateLayout();
}

LRESULT
CMainWnd::LoadSnapinCache()
{
    CRegKey SnapinsKey;
    if (ERROR_SUCCESS == SnapinsKey.Open(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\MMC\\SnapIns", KEY_READ))
    {
        WCHAR namebuf[MAX_PATH];
        DWORD index = 0, namelen = _countof(namebuf);
        while (ERROR_SUCCESS == SnapinsKey.EnumKey(index++, namebuf, &namelen))
        {
            DPRINT1("%S\n", namebuf);
            CSnapinCacheEntry* snapin = CSnapinCacheEntry::Create(SnapinsKey, namebuf, m_hSnapinImageList);
            DPRINT1("CacheEntry %p\n", snapin);
            if (snapin)
            {
                m_SnapinCache.Add(snapin);
            }
            namelen = _countof(namebuf);
        }
        SnapinsKey.Close();
    }
    return S_OK;
}

int
CMainWnd::GetSnapinCacheCount()
{
    return m_SnapinCache.GetSize();
}

CSnapinCacheEntry *
CMainWnd::GetSnapinCacheEntry(int nIndex)
{
    return m_SnapinCache[nIndex];
}

CSnapinCacheEntry *
CMainWnd::GetSnapinCacheEntryByGuid(PWSTR pszGuid)
{
    for (int i = 0; i < m_SnapinCache.GetSize(); i++)
    {
        CSnapinCacheEntry *entry = m_SnapinCache[i];
        if (entry->GuidString().CompareNoCase(pszGuid) == 0)
            return entry;
    }
    return NULL;
}

HIMAGELIST
CMainWnd::SnapinImageList()
{
    return m_hSnapinImageList;
}

CSnapin *
CMainWnd::GetRootSnapin()
{
    return m_RootNode;
}

VOID
CMainWnd::RegisterView(CConsoleWnd *pView)
{
    m_ViewList.AddTail(pView);
    if (pView->m_ViewId == 0)
        pView->m_ViewId = m_NextViewId++;
    else if (m_NextViewId <= pView->m_ViewId)
        m_NextViewId = pView->m_ViewId + 1;
}

VOID
CMainWnd::UnregisterView(CConsoleWnd *pView)
{
    POSITION pos = m_ViewList.Find(pView);
    if (pos)
    {
        m_ViewList.RemoveAt(pos);
        pView->m_ViewId = 0;
    }
}

UINT
CMainWnd::GetNextNodeId()
{
    return m_NextNodeId++;
}

VOID
CMainWnd::UpdateNextNodeId(UINT NodeId)
{
    if (NodeId >= m_NextNodeId)
        m_NextNodeId = NodeId + 1;
}

VOID
CMainWnd::ResetScope()
{
    /* Snap-ins first, while the tree they delete their items from is alive; then the console nodes; then the tree */
    if (m_RootNode)
        m_RootNode->Deactivate();

    delete m_RootNode;
    m_RootNode = NULL;

    if (m_pScopeTree)
    {
        delete m_pScopeTree;
        m_pScopeTree = new CScopeTree(this);
    }
}

VOID
CMainWnd::ActivateScope()
{
    if (m_RootNode && m_pScopeTree)
        m_RootNode->Activate(m_pScopeTree, NULL);
}

VOID
CMainWnd::ExpandScopeNode(LONG_PTR Handle)
{
    CScopeNode *pNode = m_pScopeTree->Find(Handle);
    if (pNode == NULL || pNode->Owner == NULL)
        return;

    /* The owner finds the node again by handle after each call into the snap-in */
    pNode->Owner->Expand(Handle);
}

void
CMainWnd::NodeInserted(CScopeNode *pNode)
{
    LONG_PTR Handle = pNode->Handle;
    POSITION pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        CConsoleWnd *pView = m_ViewList.GetNext(pos);
        pView->OnScopeNodeInserted(Handle);
    }
}

void
CMainWnd::NodeChanged(CScopeNode *pNode)
{
    LONG_PTR Handle = pNode->Handle;
    POSITION pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        CConsoleWnd *pView = m_ViewList.GetNext(pos);
        pView->OnScopeNodeChanged(Handle);
    }
}

void
CMainWnd::NodeDeleting(CScopeNode *pNode)
{
    LONG_PTR Handle = pNode->Handle;
    POSITION pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        CConsoleWnd *pView = m_ViewList.GetNext(pos);
        pView->OnScopeNodeDeleting(Handle);
    }
}

void
CMainWnd::NodeExpandRequest(CScopeNode *pNode, BOOL bExpand)
{
    LONG_PTR Handle = pNode->Handle;
    CConsoleWnd *pView = GetActiveChildInfo();
    if (pView)
        pView->ExpandScopeNode(Handle, bExpand);
}

void
CMainWnd::NodeSelectRequest(CScopeNode *pNode)
{
    LONG_PTR Handle = pNode->Handle;
    CConsoleWnd *pView = GetActiveChildInfo();
    if (pView)
        pView->SelectScopeNode(Handle);
}

int
CMainWnd::AddScopeIcon(HICON hIcon)
{
    /* the image list copies the icon */
    return ImageList_AddIcon(m_hSnapinImageList, hIcon);
}

HWND
CMainWnd::GetMainWindow()
{
    return m_hWnd;
}

int
CMainWnd::ShowMessage(PCWSTR pszText, PCWSTR pszTitle, UINT uStyle)
{
    return ::MessageBoxW(m_hWnd, pszText, pszTitle, uStyle);
}

void
CMainWnd::SetStatusText(PCWSTR pszText)
{
    CConsoleWnd *pView = GetActiveChildInfo();
    if (pView)
        pView->SetStatusBarText((LPWSTR)pszText);
}

HRESULT
CMainWnd::UpdateAllViews(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint)
{
    /* a view can be closed by what the snap-in does: take them one at a time from a copy of the list */
    CPtrVec<CConsoleWnd> Views;
    POSITION pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        CConsoleWnd *console = (CConsoleWnd *)m_ViewList.GetNext(pos);
        if (console)
            Views.Add(console);
    }

    for (SIZE_T i = 0; i < Views.Count(); i++)
    {
        CConsoleWnd *console = Views.At(i);
        BOOL bStillThere = FALSE;
        pos = m_ViewList.GetHeadPosition();
        while (pos)
        {
            if ((CConsoleWnd *)m_ViewList.GetNext(pos) == console)
                bStillThere = TRUE;
        }
        if (bStillThere)
            console->ViewChange(pDataObject, Data, Hint);
    }
    return S_OK;
}

VOID
CMainWnd::UpdateViews()
{
    CConsoleWnd *console;
    POSITION pos;

    ActivateScope();

    pos = m_ViewList.GetHeadPosition();
    while (pos)
    {
        console = (CConsoleWnd*)m_ViewList.GetNext(pos);
        if (console)
            console->UpdateView();
    }
}

VOID
CMainWnd::UpdateLayout()
{
    RECT rcClient, rcToolBar = {0, 0, 0, 0};
    GetClientRect(&rcClient);

    int nToolBarFlags = SWP_NOZORDER;
    if (m_bToolBarVisible && !m_ViewList.IsEmpty())
    {
        rcClient.top += m_iToolBarHeight;
        rcClient.bottom -= m_iToolBarHeight;

        rcToolBar.right = rcClient.right;
        rcToolBar.bottom = m_iToolBarHeight;
        nToolBarFlags |= SWP_SHOWWINDOW;
    }
    else
    {
        nToolBarFlags |= SWP_HIDEWINDOW;
    }

    m_ToolBar.SetWindowPos(NULL, rcToolBar.left, rcToolBar.top, rcToolBar.right, rcToolBar.bottom, nToolBarFlags);

    m_MDIClient.SetWindowPos(NULL, rcClient.left, rcClient.top, rcClient.right, rcClient.bottom, SWP_NOZORDER);
}

VOID
CMainWnd::UpdateMenu()
{
    if (m_ViewList.IsEmpty())
    {
        SetMenu(m_hMenuConsoleSmall);
    }
    else
    {
        SetMenu(m_hMenuConsoleLarge);
        UpdateRecentFilesMenu();
    }
}

VOID
CMainWnd::UpdateTitle()
{
    if (m_ViewList.IsEmpty())
        m_ConsoleTitle.LoadString(IDS_APPTITLE);
    else
        CreateNewConsoleTitle(m_ConsoleTitle);
    SetWindowTextW(m_ConsoleTitle.GetString());
}

DOCUMENT_MODE
CMainWnd::GetDocumentMode()
{
    return m_DocumentMode;
}

void
CMainWnd::SetDocumentMode(DOCUMENT_MODE DocumentMode)
{
    m_DocumentMode = DocumentMode;
}

BOOL
CMainWnd::GetLogicalReadOnly()
{
    return m_LogicalReadOnly;
}

void
CMainWnd::SetLogicalReadOnly(BOOL LogicalReadOnly)
{
    m_LogicalReadOnly = LogicalReadOnly;
}

BOOL
CMainWnd::GetPreventViewCustomization()
{
    return m_PreventViewCustomization;
}

void
CMainWnd::SetPreventViewCustomization(BOOL PreventCustomization)
{
    m_PreventViewCustomization = PreventCustomization;
}

VOID
CMainWnd::UpdateAboutSnapinMenu(CSnapin *Snapin)
{
    HMENU hMenu = GetMenu();

    RemoveMenu(hMenu, IDM_HELP_ABOUT_SNAPIN, MF_BYCOMMAND);

    if (Snapin)
    {
        MENUITEMINFOW mi;
        CAtlString ValueName;
        CAtlString AboutString(MAKEINTRESOURCE(IDS_ABOUT_SNAPIN));

        ValueName.Format(AboutString.GetString(), Snapin->Name().GetString());

        mi.cbSize = sizeof(MENUITEMINFOW);
        mi.fMask = MIIM_ID | MIIM_STRING | MIIM_FTYPE | MIIM_DATA;
        mi.fType = MFT_STRING;
        mi.wID = IDM_HELP_ABOUT_SNAPIN;

        mi.dwTypeData = ValueName.GetString();
        mi.dwItemData = (ULONG_PTR)Snapin;

        /* FIXME: Append this menu item */
        InsertMenuItemW(hMenu, IDM_HELP_ABOUT_MMC, FALSE, &mi);
    }
}

VOID
CMainWnd::UpdateViewMenu(LISTVIEW_MODE ListViewMode)
{
    CheckMenuRadioItem(GetMenu(),
                       IDM_VIEW_LARGE_ICONS,
                       IDM_VIEW_DETAILS,
                       ViewModeToCmdId(ListViewMode),
                       MF_BYCOMMAND);
}

VOID
CMainWnd::UpdateUpToolButton(BOOL bShow)
{
    m_ToolBar.HideButton(IDM_TB_UP, !bShow);
}

VOID
CMainWnd::UpdateToolbuttons(BOOL bTreeViewVisible, BOOL bActionsPaneVisible)
{
    m_ToolBar.CheckButton(IDM_TB_SCOPE_PANE, bTreeViewVisible);
    m_ToolBar.CheckButton(IDM_TB_ACTIONS_PANE, bActionsPaneVisible);
}

VOID
CMainWnd::UpdateRecentFilesMenu()
{
    MENUITEMINFOW mi;
    HMENU hMenu = GetMenu();

    mi.cbSize = sizeof(MENUITEMINFOW);
    mi.fMask = MIIM_ID | MIIM_STRING | MIIM_FTYPE | MIIM_DATA;
    mi.fType = MFT_STRING;
    mi.wID = IDM_FILE_RECENT1;

    RemoveMenu(hMenu, IDM_FILE_RECENT_SEP, MF_BYCOMMAND);

    INT i = 0;
    CAtlString ValueName;
    POSITION pos = m_RecentFilesList.GetHeadPosition();
    while (pos != NULL)
    {
        RemoveMenu(hMenu, IDM_FILE_RECENT1 + i, MF_BYCOMMAND);

        CRecentFileEntry *FileEntry = m_RecentFilesList.GetNext(pos);
        ValueName.Format(L"%d %s", i + 1, FileEntry->DisplayName().GetString());
        mi.dwTypeData = ValueName.GetString();
        mi.dwItemData = (ULONG_PTR)FileEntry;

        InsertMenuItemW(hMenu, IDM_FILE_EXIT, FALSE, &mi);
        mi.wID++;

        i++;
        if (i >= MAX_RECENT_FILES)
            break;
    }

    mi.fType = MFT_SEPARATOR;
    mi.fMask = MIIM_FTYPE | MIIM_ID;
    InsertMenuItemW(hMenu, IDM_FILE_EXIT, FALSE, &mi);
}

VOID
CMainWnd::LoadRecentFiles()
{
    CRegKey RecentFilesKey;
    if (ERROR_SUCCESS == RecentFilesKey.Open(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\MMC_NEW\\Recent Files List", KEY_READ))
    {
        WCHAR pathBuf[MAX_PATH];
        ULONG pathLength, i;
        DWORD err;

        CAtlString valueName;
        CAtlString fileName;

        for (i = 0; i < MAX_RECENT_FILES; i++)
        {
            valueName.Format(L"File%u", i + 1);
            pathLength = _countof(pathBuf);
            err = RecentFilesKey.QueryStringValue(valueName.GetString(),
                                                  pathBuf,
                                                  &pathLength);
            if (err == ERROR_SUCCESS)
            {
                CAtlString fileName(pathBuf);
                m_RecentFilesList.AddTail(new CRecentFileEntry(fileName));
            }
        }

        RecentFilesKey.Close();
    }

    UpdateRecentFilesMenu();
}

VOID
CMainWnd::AddToRecentFiles(const CAtlString &FileName)
{
    POSITION pos = m_RecentFilesList.GetHeadPosition();
    while (pos != NULL)
    {
        CRecentFileEntry *ValueData = m_RecentFilesList.GetAt(pos);
        if (ValueData->FileName() == FileName)
            break;

        m_RecentFilesList.GetNext(pos);
    }

    if (pos == NULL)
    {
        /* Insert at top */
        m_RecentFilesList.AddHead(new CRecentFileEntry(FileName));
        if (m_RecentFilesList.GetCount() > 4)
            m_RecentFilesList.RemoveTail();
    }
    else
    {
        /* Move to top */
        /* m_RecentFilesList.MoveToHead(pos); */
        CRecentFileEntry *ValueData = m_RecentFilesList.GetAt(pos);
        m_RecentFilesList.RemoveAt(pos);
        m_RecentFilesList.AddHead(ValueData);
    }

    /* Update the registry key */
    CRegKey RecentFilesKey;
    if (ERROR_SUCCESS == RecentFilesKey.Create(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\MMC_NEW\\Recent Files List"))
    {
        INT count = 0;
        CAtlString ValueName;
        pos = m_RecentFilesList.GetHeadPosition();
        while (pos != NULL)
        {
            CRecentFileEntry *ValueData = m_RecentFilesList.GetNext(pos);
            ValueName.Format(L"File%u", count + 1);
            RecentFilesKey.SetStringValue(ValueName, ValueData->FileName().GetString());
            count++;
            if (count >= MAX_RECENT_FILES)
                break;
        }

        RecentFilesKey.Close();
    }

    UpdateRecentFilesMenu();
}

DWORD
CMainWnd::CreateNewFilename(PWSTR pBuffer, DWORD dwSize, DWORD Number)
{
    DWORD_PTR args[1] = { (DWORD_PTR)Number };
    CAtlString str;

    str.LoadString(IDS_CONSOLETITLE);

    return FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY,
                            str.GetString(), 0, 0, pBuffer, dwSize, (va_list*)args);
}

LRESULT
CMainWnd::SaveMscFile(const CAtlString &FileName)
{
    IXMLDOMElement *pRootNode = NULL;
    IXMLDOMElement *pNode = NULL;
    IXMLDOMElement *pFrameStateNode = NULL;
    IXMLDOMElement *pViewsNode = NULL;
    IXMLDOMElement *pScopeTreeNode = NULL;
    IXMLDOMElement *pSnapinCacheNode = NULL;
    IXMLDOMElement *pSnapinNode = NULL;
    IXMLDOMElement *pNodesNode = NULL;
    POSITION pos;
    CConsoleWnd* console;
    HRESULT hr = S_OK;

    MscFile *mscFile = new MscFile(FileName.GetString());

    CHK_HR(mscFile->CreateAndInitDOM());

    /* <?xml version="1.0"?> */
    CHK_HR(mscFile->CreateAndAddPINode(L"xml", L"version='1.0'"));

    /* <MMC_ConsoleFile ConsoleVersion="2.0" ProgramMode="Author"> */
    CHK_HR(mscFile->CreateElement(L"MMC_ConsoleFile", &pRootNode));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ConsoleVersion", L"2.0", pRootNode));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ProgramMode", ::DocumentModeToString(m_DocumentMode), pRootNode));

    /* <ConsoleFileID> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"ConsoleFileID", pRootNode, &pNode));
    CHK_HR(mscFile->CreateAndAddTextNode(L"{Random GUID}", pNode));
    SAFE_RELEASE(pNode); /* </ConsoleFileID> */

    /* <FrameState> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"FrameState", pRootNode, &pFrameStateNode));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ShowStatusBar", L"true", pFrameStateNode));
    if ((m_DocumentMode != DocumentMode_Author) && (m_LogicalReadOnly))
        CHK_HR(mscFile->CreateAndAddAttributeNode(L"LogicalReadOnly", L"true", pFrameStateNode));
    if ((m_DocumentMode != DocumentMode_Author) && (m_PreventViewCustomization))
        CHK_HR(mscFile->CreateAndAddAttributeNode(L"PreventViewCustomization", L"true", pFrameStateNode));

    mscFile->SaveWindowPlacement(this, pFrameStateNode);

    SAFE_RELEASE(pFrameStateNode); /* </FrameState> */

    /* <Views> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Views", pRootNode, &pViewsNode));
    pos = m_ViewList.GetHeadPosition();
    while (pos != NULL)
    {
        console = (CConsoleWnd*)m_ViewList.GetNext(pos);
        if (console)
            console->SaveView(mscFile, pViewsNode);
    }
    SAFE_RELEASE(pViewsNode); /* </Views> */

    /* <ScopeTree> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"ScopeTree", pRootNode, &pScopeTreeNode));

    /* <SnapinCache> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"SnapinCache", pScopeTreeNode, &pSnapinCacheNode));

    for (int i = 0; i < GetSnapinCacheCount(); i++)
    {
        CSnapinCacheEntry *entry = GetSnapinCacheEntry(i);
        if (entry)
        {
            /* <Snapin> */
            CHK_HR(mscFile->CreateAndAddElementNode(L"Snapin", pSnapinCacheNode, &pSnapinNode));
            CHK_HR(mscFile->CreateAndAddAttributeNode(L"CLSID", entry->GuidString().GetString(), pSnapinNode));
            CHK_HR(mscFile->CreateAndAddAttributeNode(L"AllExtensionsEnabled", L"true", pSnapinNode)); /* FIXME */
            CHK_HR(mscFile->CreateAndAddAttributeNode(L"Name", entry->Name().GetString(), pSnapinNode));
            CHK_HR(mscFile->CreateAndAddAttributeNode(L"Provider", entry->Provider().GetString(), pSnapinNode));
            SAFE_RELEASE(pSnapinNode); /* </Snapin> */
        }
    }
    SAFE_RELEASE(pSnapinCacheNode); /* </SnapinCache> */

    /* <Nodes> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Nodes", pScopeTreeNode, &pNodesNode));
    if (m_RootNode)
        m_RootNode->SaveNode(mscFile, pNodesNode);
    SAFE_RELEASE(pNodesNode); /* </Nodes> */

    SAFE_RELEASE(pScopeTreeNode); /* </ScopeTree> */

    CHK_HR(mscFile->AppendChildToParent(pRootNode));

    CHK_HR(mscFile->SaveDOM());

CleanUp:
    SAFE_RELEASE(pRootNode); /* </MMC_ConsoleFile> */

    delete mscFile;

    return 0;
}

LRESULT
CMainWnd::LoadMscFile(const CAtlString &FileName)
{
    IXMLDOMElement *pRootElement = NULL;
    IXMLDOMElement *pFrameStateElement = NULL;
    VARIANT ProgramMode;
    HRESULT hr = S_OK;

    m_TempNodeMap = new CSimpleMap<UINT, CSnapin*>();
    m_ParsedNodes = 0;

    VariantInit(&ProgramMode);

    m_DocumentMode = DocumentMode_Author;
    m_LogicalReadOnly = FALSE;
    m_PreventViewCustomization = FALSE;

    MscFile *mscFile = new MscFile(FileName.GetString());

    hr = mscFile->CreateAndInitDOM();
    if (FAILED(hr))
        goto done;

    hr = mscFile->LoadDOM();
    if (FAILED(hr))
        goto done;

    hr = mscFile->CheckMscFile(&pRootElement);
    if (hr != S_OK)
        goto done;

    hr = mscFile->GetAttribute(pRootElement, (LPWSTR)L"ProgramMode", &ProgramMode);
    if (hr != S_OK)
        goto done;

    hr = ::StringToDocumentMode(V_BSTR(&ProgramMode), &m_DocumentMode);
    if (hr != S_OK)
        goto done;

    hr = mscFile->GetElement(pRootElement, (LPWSTR)L"FrameState", &pFrameStateElement);
    if (hr != S_OK)
        goto done;

    if (m_DocumentMode != DocumentMode_Author)
    {
        VARIANT LogicalReadOnly, PreventViewCustomization;

        VariantInit(&LogicalReadOnly);
        VariantInit(&PreventViewCustomization);

        hr = mscFile->GetAttribute(pFrameStateElement, (LPWSTR)L"LogicalReadOnly", &LogicalReadOnly);
        if ((hr == S_OK) && (_wcsicmp(V_BSTR(&LogicalReadOnly), L"true") == 0))
            m_LogicalReadOnly = TRUE;

        hr = mscFile->GetAttribute(pFrameStateElement, (LPWSTR)L"PreventViewCustomization", &PreventViewCustomization);
        if ((hr == S_OK) && (_wcsicmp(V_BSTR(&PreventViewCustomization), L"true") == 0))
            m_PreventViewCustomization = TRUE;

        VariantClear(&LogicalReadOnly);
        VariantClear(&PreventViewCustomization);
        hr = S_OK;
    }

    hr = mscFile->ParseWindowPlacement(this, pFrameStateElement);
    if (hr != S_OK)
        goto done;

    /* FIXME Parse other frame settings */

    /* Parse the ScopeTree element */
    hr = ParseScopeTree(mscFile, pRootElement);
    if (hr != S_OK)
        goto done;

    /* Parse the Views element */
    hr = ParseViewsElement(mscFile, pRootElement);
    if (hr != S_OK)
        goto done;

done:
    VariantClear(&ProgramMode);

    if (pFrameStateElement)
        pFrameStateElement->Release();

    if (pRootElement)
        pRootElement->Release();

    delete m_TempNodeMap;
    m_TempNodeMap = NULL;

    delete mscFile;

    if (hr != S_OK)
        DPRINT1("The console file %S was not loaded: 0x%lx\n", FileName.GetString(), hr);

    return ERROR_SUCCESS;
}

HRESULT
CMainWnd::ParseScopeTree(MscFile *mscFile, IXMLDOMElement *pRootElement)
{
    IXMLDOMElement *pScopeTreeElement = NULL;
    IXMLDOMElement *pNodesElement = NULL;
    IXMLDOMElement *pNodeElement = NULL;
    HRESULT hr = S_OK;

    hr = mscFile->GetElement(pRootElement, (LPWSTR)L"ScopeTree", &pScopeTreeElement);
    if (hr != S_OK)
        goto done;

    /* Fixme: SnapinCache Element */

    /* Nodes Element */
    hr = mscFile->GetElement(pScopeTreeElement, (LPWSTR)L"Nodes", &pNodesElement);
    if (hr != S_OK)
        goto done;

    hr = mscFile->GetElement(pNodesElement, (LPWSTR)L"Node", &pNodeElement);
    if (hr != S_OK)
        goto done;

    hr = CSnapin::ParseSnapin(this, mscFile, pNodeElement, &m_RootNode);

done:
    if (pNodeElement)
        pNodeElement->Release();

    if (pNodesElement)
        pNodesElement->Release();

    if (pScopeTreeElement)
        pScopeTreeElement->Release();

    return hr;
}

HRESULT
CMainWnd::ParseViewsElement(MscFile *mscFile, IXMLDOMElement *pRootElement)
{
    IXMLDOMElement *pViewsElement = NULL;
    IXMLDOMNodeList *pChildList = NULL;
    IXMLDOMNode *nextItem;
    DOMNodeType NodeType;
    BSTR NodeName = NULL;
    HRESULT hr = S_OK;

    hr = mscFile->GetElement(pRootElement, (LPWSTR)L"Views", &pViewsElement);
    if (hr != S_OK)
        goto done;

    hr = pViewsElement->get_childNodes(&pChildList);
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
            if (NodeType == NODE_ELEMENT)
            {
                NodeName = NULL;
                hr = nextItem->get_baseName(&NodeName);
                if (hr == S_OK)
                {
                    if (_wcsicmp(NodeName, L"View") == 0)
                    {
                        CConsoleWnd::ParseView(this, mscFile, (IXMLDOMElement *)nextItem);
                    }
                    SysFreeString(NodeName);
                    NodeName = NULL;
                }
            }
        }

        nextItem->Release();
    }

done:
    if (pChildList)
        pChildList->Release();

    if (NodeName)
        SysFreeString(NodeName);

    if (pViewsElement)
        pViewsElement->Release();

    return hr;
}
