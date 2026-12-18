/*
 * PROJECT:     Disk Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window of the program: menu, toolbar, status bar and a Disk Management view
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "uicommon.h"
#include "dmview.h"
#include <objbase.h>

#define MAIN_CLASS      L"DiskMgmtMainWindow"

static HWND g_hMain, g_hToolbar, g_hStatus, g_hView;

/* ----------------------------------------------------------------- frame */

static VOID
UpdateToolbarState(VOID)
{
    if (g_hToolbar)
        SendMessageW(g_hToolbar, TB_ENABLEBUTTON, ID_PROPERTIES, MAKELONG(DmViewCanProperties(g_hView), 0));
}

static VOID
UpdateStatusBar(VOID)
{
    WCHAR Format[64], Text[128];
    ULONG Disks, Volumes;

    DmViewGetCounts(g_hView, &Disks, &Volumes);
    LoadStringBuffer(IDS_STATUS_COUNTS, Format, ARRAYSIZE(Format));
    StringCchPrintfW(Text, ARRAYSIZE(Text), Format, Disks, Volumes);
    SendMessageW(g_hStatus, SB_SETTEXTW, 0, (LPARAM)Text);
}

static VOID
LayoutMain(VOID)
{
    RECT Client, rc;
    int Top, Bottom, Avail;

    if (g_hStatus == NULL || g_hView == NULL)
        return;
    GetClientRect(g_hMain, &Client);
    SendMessageW(g_hStatus, WM_SIZE, 0, 0);
    SendMessageW(g_hToolbar, TB_AUTOSIZE, 0, 0);

    GetWindowRect(g_hToolbar, &rc);
    Top = rc.bottom - rc.top;
    GetWindowRect(g_hStatus, &rc);
    Bottom = Client.bottom - (rc.bottom - rc.top);
    Avail = Bottom - Top;
    if (Avail < 0)
        Avail = 0;
    SetWindowPos(g_hView, HWND_TOP, 0, Top, Client.right, Avail, SWP_SHOWWINDOW);
}

static VOID
UpdateMenus(HMENU hMenu)
{
    HMENU hAction = GetSubMenu(hMenu, 1), hTasks = hAction ? GetSubMenu(hAction, 3) : NULL;
    DM_PANE Top, Bottom;

    DmViewGetPanes(g_hView, &Top, &Bottom);
    CheckMenuRadioItem(hMenu, ID_TOP_DISKLIST, ID_TOP_GRAPH, ID_TOP_DISKLIST + (int)Top, MF_BYCOMMAND);
    CheckMenuRadioItem(hMenu, ID_BOT_DISKLIST, ID_BOT_HIDDEN, ID_BOT_DISKLIST + (int)Bottom, MF_BYCOMMAND);
    EnableMenuItem(hMenu, ID_PROPERTIES, MF_BYCOMMAND | (DmViewCanProperties(g_hView) ? MF_ENABLED : MF_GRAYED));
    if (hTasks)
    {
        BOOL HasDisk = DmViewBuildMenu(g_hView, hTasks, FALSE);

        EnableMenuItem(hAction, 3, MF_BYPOSITION | (GetMenuItemCount(hTasks) > 0 && HasDisk ? MF_ENABLED : MF_GRAYED));
    }
}

static VOID
ShowAbout(VOID)
{
    WCHAR Title[64], Text[160];
    MSGBOXPARAMSW Params;

    LoadStringBuffer(IDS_APPTITLE, Title, ARRAYSIZE(Title));
    LoadStringBuffer(IDS_ABOUT_TEXT, Text, ARRAYSIZE(Text));
    ZeroMemory(&Params, sizeof(Params));
    Params.cbSize = sizeof(Params);
    Params.hwndOwner = g_hMain;
    Params.hInstance = g_hInst;
    Params.lpszText = Text;
    Params.lpszCaption = Title;
    Params.dwStyle = MB_OK | MB_USERICON;
    Params.lpszIcon = MAKEINTRESOURCEW(IDI_DISKMGMT);
    MessageBoxIndirectW(&Params);
}

static HIMAGELIST
CreateToolbarImages(VOID)
{
    static const UINT Bitmaps[] = { IDB_PROP, IDB_REFRESH };
    HIMAGELIST hList = ImageList_Create(16, 16, ILC_MASK | ILC_COLOR32, 2, 0);
    int i;

    if (hList == NULL)
        return NULL;
    for (i = 0; i < 2; i++)
    {
        HANDLE hBitmap = LoadImageW(g_hInst, MAKEINTRESOURCEW(Bitmaps[i]), IMAGE_BITMAP, 16, 16, LR_LOADTRANSPARENT);

        if (hBitmap == NULL)
            break;
        ImageList_AddMasked(hList, hBitmap, RGB(255, 0, 128));
        DeleteObject(hBitmap);
    }
    return hList;
}

static BOOL
CreateChildren(VOID)
{
    static const TBBUTTON Buttons[] =
    {
        { 0, ID_PROPERTIES, TBSTATE_ENABLED, BTNS_BUTTON, { 0 }, 0, 0 },
        { 1, ID_REFRESH, TBSTATE_ENABLED, BTNS_BUTTON, { 0 }, 0, 0 },
    };
    HIMAGELIST hToolImages;

    g_hToolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
                                 WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS | CCS_TOP,
                                 0, 0, 0, 0, g_hMain, (HMENU)IDC_TOOLBAR, g_hInst, NULL);
    g_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                0, 0, 0, 0, g_hMain, (HMENU)IDC_STATUSBAR, g_hInst, NULL);
    if (g_hToolbar == NULL || g_hStatus == NULL)
        return FALSE;

    SendMessageW(g_hToolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    hToolImages = CreateToolbarImages();
    if (hToolImages)
        SendMessageW(g_hToolbar, TB_SETIMAGELIST, 0, (LPARAM)hToolImages);
    SendMessageW(g_hToolbar, TB_ADDBUTTONS, ARRAYSIZE(Buttons), (LPARAM)Buttons);

    g_hView = DmViewCreate(g_hMain, IDC_VIEW);
    return g_hView != NULL;
}

static LRESULT CALLBACK
MainWndProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message)
    {
        case WM_CREATE:
            g_hMain = hWnd;
            if (!CreateChildren())
                return -1;
            return 0;

        case WM_SIZE:
            LayoutMain();
            return 0;

        case WM_SETFOCUS:
            if (g_hView)
                SetFocus(g_hView);
            return 0;

        case WM_INITMENUPOPUP:
            UpdateMenus(GetMenu(hWnd));
            return 0;

        case WM_MENUSELECT:
            DmViewMenuSelect(g_hView, wParam, lParam);
            return 0;

        case WM_DM_STARTED:
            DmViewPromptInitialize(g_hView);
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case ID_EXIT:           DestroyWindow(hWnd); break;
                case ID_REFRESH:        DmViewRefresh(g_hView); break;
                case ID_RESCAN:         DmViewRunAction(g_hView, ID_RESCAN); break;
                case ID_PROPERTIES:     DmViewShowProperties(g_hView); break;
                case ID_TOP_DISKLIST:   DmViewChoosePane(g_hView, FALSE, DM_PANE_DISKLIST); break;
                case ID_TOP_VOLLIST:    DmViewChoosePane(g_hView, FALSE, DM_PANE_VOLLIST); break;
                case ID_TOP_GRAPH:      DmViewChoosePane(g_hView, FALSE, DM_PANE_GRAPH); break;
                case ID_BOT_DISKLIST:   DmViewChoosePane(g_hView, TRUE, DM_PANE_DISKLIST); break;
                case ID_BOT_VOLLIST:    DmViewChoosePane(g_hView, TRUE, DM_PANE_VOLLIST); break;
                case ID_BOT_GRAPH:      DmViewChoosePane(g_hView, TRUE, DM_PANE_GRAPH); break;
                case ID_BOT_HIDDEN:     DmViewChoosePane(g_hView, TRUE, DM_PANE_HIDDEN); break;
                case ID_ABOUT:          ShowAbout(); break;
                default:
                    if (LOWORD(wParam) >= ID_ACT_FIRST && LOWORD(wParam) <= ID_ACT_LAST)
                        DmViewRunAction(g_hView, LOWORD(wParam));
                    break;
            }
            return 0;

        case WM_NOTIFY:
        {
            NMHDR *Header = (NMHDR *)lParam;

            if (Header->hwndFrom == g_hView)
            {
                switch (Header->code)
                {
                    case DMN_SELCHANGED:
                        UpdateToolbarState();
                        break;
                    case DMN_COUNTS:
                        UpdateStatusBar();
                        break;
                    case DMN_STATUSTEXT:
                    {
                        PCWSTR Text = ((NMDMSTATUS *)lParam)->Text;

                        if (Text)
                            SendMessageW(g_hStatus, SB_SETTEXTW, 0, (LPARAM)Text);
                        else
                            UpdateStatusBar();
                        break;
                    }
                }
                return 0;
            }
            if (Header->code == TTN_GETDISPINFOW)
            {
                NMTTDISPINFOW *Tip = (NMTTDISPINFOW *)lParam;

                Tip->hinst = g_hInst;
                Tip->lpszText = MAKEINTRESOURCEW(Tip->hdr.idFrom == ID_REFRESH ? IDS_TIP_REFRESH : IDS_TIP_PROPERTIES);
                return 0;
            }
            break;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

/* ------------------------------------------------------------------- dump */

static int
DumpTo(PCWSTR Path)
{
    PDM_MODEL Model = DmCollect();
    HANDLE File;

    if (Model == NULL)
        return 2;
    File = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        DmFreeModel(Model);
        return 3;
    }
    DmDumpModel(Model, File);
    CloseHandle(File);
    DmFreeModel(Model);
    return 0;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    WNDCLASSEXW wc;
    HACCEL hAccel;
    WCHAR Title[64];
    MSG Msg;
    int Argc = 0, i;
    PWSTR *Argv = CommandLineToArgvW(GetCommandLineW(), &Argc);

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    for (i = 1; Argv && i + 1 < Argc; i++)
    {
        if (_wcsicmp(Argv[i], L"/dump") == 0 || _wcsicmp(Argv[i], L"-dump") == 0)
        {
            int Result = DumpTo(Argv[i + 1]);

            LocalFree(Argv);
            return Result;
        }
    }
    if (Argv)
        LocalFree(Argv);

    CoInitialize(NULL);
    if (!DmUiInit(hInstance))
        return 1;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_DISKMGMT));
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_DISKMGMT), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = MAKEINTRESOURCEW(IDR_MAINMENU);
    wc.lpszClassName = MAIN_CLASS;
    if (!RegisterClassExW(&wc))
        return 1;

    LoadStringBuffer(IDS_APPTITLE, Title, ARRAYSIZE(Title));
    {
        RECT Work;
        int Width = 900, Height = 620;

        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0))
            SetRect(&Work, 0, 0, 1024, 768);
        Width = min(Width, Work.right - Work.left - 24);
        Height = min(Height, Work.bottom - Work.top - 24);
        g_hMain = CreateWindowExW(0, MAIN_CLASS, Title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  Work.left + (Work.right - Work.left - Width) / 2,
                                  Work.top + (Work.bottom - Work.top - Height) / 2,
                                  Width, Height, NULL, NULL, hInstance, NULL);
    }
    if (g_hMain == NULL)
        return 1;

    LayoutMain();
    DmViewRefresh(g_hView);
    ShowWindow(g_hMain, nCmdShow);
    UpdateWindow(g_hMain);
    SetFocus(g_hView);
    PostMessageW(g_hMain, WM_DM_STARTED, 0, 0);

    hAccel = LoadAcceleratorsW(hInstance, MAKEINTRESOURCEW(IDR_ACCEL));
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_KEYDOWN && Msg.wParam == VK_TAB && GetAncestor(Msg.hwnd, GA_ROOT) == g_hMain &&
            GetKeyState(VK_CONTROL) >= 0)
        {
            DmViewCycleFocus(g_hView, GetKeyState(VK_SHIFT) < 0);
            continue;
        }
        if (!TranslateAcceleratorW(g_hMain, hAccel, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    return (int)Msg.wParam;
}
