/*
 * Shell Desktop
 *
 * Copyright 2008 Thomas Bluemel
 * Copyright 2020 Katayama Hirofumi MZ
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "shelldesktop.h"

// Support for multiple monitors is disabled till LVM_SETWORKAREAS gets implemented
#ifdef MULTIMONITOR_SUPPORT
#include <atlcoll.h>
#endif

#include <dbt.h>
#include <winioctl.h>

#define TIMER_MEDIA_POLL 1
#define MEDIA_POLL_INTERVAL 2000
#define MEDIA_POLL_MAX_FAILS 5
#define MEDIA_POLL_BACKOFF 30000
#define MEDIA_POLL_MAX_AGE 30000       // a read that is older than this is given up
#define MEDIA_POLL_MAX_ABANDONED 2     // given-up reads that may still be running before no new read is started
#define WM_MEDIA_POLL_DONE (WM_APP + 0x4D)

struct MEDIAPOLL; // what a worker thread reads of the CD drives, shared with the desktop window

WINE_DEFAULT_DEBUG_CHANNEL(desktop);

static const WCHAR szProgmanClassName[]  = L"Progman";
static const WCHAR szProgmanWindowName[] = L"Program Manager";

static BOOL IsDesktopBrowserForwardShellViewCmd(WORD Cmd)
{
    // Note: The normal CShellBrowser forwards the entire FCIDM_SHVIEWFIRST..LAST range, we do not.
    // Note: Windows allows FCIDM_SHVIEW_SHOWINGROUPS but we don't support it nor does it make sense.
    return (FCIDM_SHVIEW_CREATELINK <= Cmd && Cmd <= FCIDM_SHVIEW_DESELECTALL) || 
           (FCIDM_SHVIEW_ARRANGE_AUTO <= Cmd && Cmd <= FCIDM_SHVIEW_ARRANGE_AUTOGRID) ||
           (Cmd == FCIDM_SHVIEW_REFRESH);
}

class CDesktopBrowser :
    public CWindowImpl<CDesktopBrowser, CWindow, CFrameWinTraits>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellBrowser,
    public IShellBrowserService,
    public IServiceProvider
{
private:
    HACCEL m_hAccel;
    HWND m_hWndShellView;
    CComPtr<IShellDesktopTray> m_Tray;
    CComPtr<IShellView>        m_ShellView;

    CComPtr<IOleWindow>        m_ChangeNotifyServer;
    HWND                       m_hwndChangeNotifyServer;
    DWORD m_dwDrives;
    DWORD m_dwCdDrives;      // the CD drives seen by the last poll
    DWORD m_dwCdMedia;       // those of them with a medium in them
    DWORD m_dwCdVirtual;     // those of them that are mounted disc images: no medium comes or goes, they are not polled
    DWORD m_dwCdNew;         // those of them that were not looked at yet: the first look only records what is there
    DWORD m_dwPollDrives;    // the drive letters at the last poll
    DWORD m_dwPollGen;       // counts the changes of the drive letters: a read of an older set is not used
    BOOL m_bPollTimer;       // the poll timer runs: there is a CD drive that is not a disc image
    BYTE m_abCdFail[26];     // the failures in a row of each drive (answers other than "no medium")
    DWORD m_adwCdRetry[26];  // the tick count before which a drive that failed MEDIA_POLL_MAX_FAILS times is not asked again
    DWORD m_adwCdSerial[26]; // the volume serial number of that medium
    MEDIAPOLL *m_pMediaPoll; // the read of the drives that a worker thread is doing; at most one
    DWORD m_dwMediaPollStart; // the tick count at which that read was started

    void _PollMedia();
    void _AbandonMediaPoll(BOOL bTooLong = FALSE);

    LRESULT _NotifyTray(UINT uMsg, WPARAM wParam, LPARAM lParam);
    HRESULT _Resize();

public:
    CDesktopBrowser();
    ~CDesktopBrowser();
    HRESULT Initialize(IShellDesktopTray *ShellDeskx);

    // *** IOleWindow methods ***
    STDMETHOD(GetWindow)(HWND *lphwnd) override;
    STDMETHOD(ContextSensitiveHelp)(BOOL fEnterMode) override;

    // *** IShellBrowser methods ***
    STDMETHOD(InsertMenusSB)(HMENU hmenuShared, LPOLEMENUGROUPWIDTHS lpMenuWidths) override;
    STDMETHOD(SetMenuSB)(HMENU hmenuShared, HOLEMENU holemenuRes, HWND hwndActiveObject) override;
    STDMETHOD(RemoveMenusSB)(HMENU hmenuShared) override;
    STDMETHOD(SetStatusTextSB)(LPCOLESTR pszStatusText) override;
    STDMETHOD(EnableModelessSB)(BOOL fEnable) override;
    STDMETHOD(TranslateAcceleratorSB)(MSG *pmsg, WORD wID) override;
    STDMETHOD(BrowseObject)(LPCITEMIDLIST pidl, UINT wFlags) override;
    STDMETHOD(GetViewStateStream)(DWORD grfMode, IStream **ppStrm) override;
    STDMETHOD(GetControlWindow)(UINT id, HWND *lphwnd) override;
    STDMETHOD(SendControlMsg)(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT *pret) override;
    STDMETHOD(QueryActiveShellView)(struct IShellView **ppshv) override;
    STDMETHOD(OnViewWindowActive)(struct IShellView *ppshv) override;
    STDMETHOD(SetToolbarItems)(LPTBBUTTON lpButtons, UINT nButtons, UINT uFlags) override;

    // *** IShellBrowserService methods ***
    STDMETHOD(GetPropertyBag)(long flags, REFIID riid, void **ppv) override;

    // *** IBrowserService2 methods (fake for now) ***
    inline void SetTopBrowser() const {}

    // *** IServiceProvider methods ***
    STDMETHOD(QueryService)(REFGUID guidService, REFIID riid, void **ppvObject) override;

    // message handlers
    LRESULT OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnOpenNewWindow(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnCommand(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSetFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnGetChangeNotifyServer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDeviceChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnMediaPollDone(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnShowOptionsDlg(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSaveState(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);

DECLARE_WND_CLASS_EX(szProgmanClassName, CS_DBLCLKS, COLOR_DESKTOP)

BEGIN_MSG_MAP(CBaseBar)
    MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
    MESSAGE_HANDLER(WM_SIZE, OnSize)
    MESSAGE_HANDLER(WM_SYSCOLORCHANGE, OnSettingChange)
    MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
    MESSAGE_HANDLER(WM_CLOSE, OnClose)
    MESSAGE_HANDLER(WM_EXPLORER_OPEN_NEW_WINDOW, OnOpenNewWindow)
    MESSAGE_HANDLER(WM_COMMAND, OnCommand)
    MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
    MESSAGE_HANDLER(WM_DESKTOP_GET_CNOTIFY_SERVER, OnGetChangeNotifyServer)
    MESSAGE_HANDLER(WM_DEVICECHANGE, OnDeviceChange)
    MESSAGE_HANDLER(WM_TIMER, OnTimer)
    MESSAGE_HANDLER(WM_MEDIA_POLL_DONE, OnMediaPollDone)
    MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
    MESSAGE_HANDLER(WM_PROGMAN_OPENSHELLSETTINGS, OnShowOptionsDlg)
    MESSAGE_HANDLER(WM_PROGMAN_SAVESTATE, OnSaveState)
END_MSG_MAP()

BEGIN_COM_MAP(CDesktopBrowser)
    COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    COM_INTERFACE_ENTRY_IID(IID_IShellBrowser, IShellBrowser)
    COM_INTERFACE_ENTRY_IID(IID_IShellBrowserService, IShellBrowserService)
    COM_INTERFACE_ENTRY_IID(IID_IServiceProvider, IServiceProvider)
END_COM_MAP()
};

CDesktopBrowser::CDesktopBrowser():
    m_hAccel(NULL),
    m_hWndShellView(NULL),
    m_hwndChangeNotifyServer(NULL),
    m_dwDrives(::GetLogicalDrives()),
    m_dwCdDrives(0),
    m_dwCdMedia(0),
    m_dwCdVirtual(0),
    m_dwCdNew(0),
    m_dwPollDrives(0),
    m_dwPollGen(0),
    m_bPollTimer(FALSE),
    m_pMediaPoll(NULL),
    m_dwMediaPollStart(0)
{
    ZeroMemory(m_abCdFail, sizeof(m_abCdFail));
    ZeroMemory(m_adwCdRetry, sizeof(m_adwCdRetry));
    ZeroMemory(m_adwCdSerial, sizeof(m_adwCdSerial));
    SetTopBrowser();
}

CDesktopBrowser::~CDesktopBrowser()
{
    _AbandonMediaPoll();

    if (m_ShellView.p != NULL && m_hWndShellView != NULL)
    {
        m_ShellView->DestroyViewWindow();
    }

    if (m_hwndChangeNotifyServer)
    {
        ::DestroyWindow(m_hwndChangeNotifyServer);
    }
}

#ifdef MULTIMONITOR_SUPPORT
BOOL CALLBACK MonitorEnumProc(
  _In_ HMONITOR hMonitor,
  _In_ HDC      hdcMonitor,
  _In_ LPRECT   lprcMonitor,
  _In_ LPARAM   dwData
)
{
    CAtlList<RECT> *list = (CAtlList<RECT>*)dwData;
    MONITORINFO MonitorInfo;
    MonitorInfo.cbSize = sizeof(MonitorInfo);
    if (::GetMonitorInfoW(hMonitor, &MonitorInfo))
    {
        list->AddTail(MonitorInfo.rcWork);
    }

    return TRUE;
}
#endif

HRESULT CDesktopBrowser::_Resize()
{
    RECT rcNewSize;

#ifdef MULTIMONITOR_SUPPORT

    UINT cMonitors = GetSystemMetrics(SM_CMONITORS);
    if (cMonitors == 1)
    {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcNewSize, 0);
    }
    else
    {
        SetRect(&rcNewSize,
                GetSystemMetrics(SM_XVIRTUALSCREEN),
                GetSystemMetrics(SM_YVIRTUALSCREEN),
                GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN));
    }

    ::MoveWindow(m_hWnd, rcNewSize.left, rcNewSize.top, rcNewSize.right - rcNewSize.left, rcNewSize.bottom - rcNewSize.top, TRUE);
    ::MoveWindow(m_hWndShellView, 0, 0, rcNewSize.right - rcNewSize.left, rcNewSize.bottom - rcNewSize.top, TRUE);

    if (cMonitors != 1)
    {
        CAtlList<RECT> list;
        EnumDisplayMonitors(NULL, NULL, MonitorEnumProc, (LPARAM)&list);
        RECT* prcWorkAreas = new RECT[list.GetCount()];
        int i = 0;
        for (POSITION it = list.GetHeadPosition(); it; list.GetNext(it))
            prcWorkAreas[i++] = list.GetAt(it);

        HWND hwndListView = FindWindowExW(m_hWndShellView, NULL, WC_LISTVIEW, NULL);

        ::SendMessageW(hwndListView, LVM_SETWORKAREAS , i, (LPARAM)prcWorkAreas);
    }

#else
     SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcNewSize, 0);
    ::MoveWindow(m_hWnd, rcNewSize.left, rcNewSize.top, rcNewSize.right - rcNewSize.left, rcNewSize.bottom - rcNewSize.top, TRUE);
    ::MoveWindow(m_hWndShellView, 0, 0, rcNewSize.right - rcNewSize.left, rcNewSize.bottom - rcNewSize.top, TRUE);

#endif
    return S_OK;
}

HRESULT CDesktopBrowser::Initialize(IShellDesktopTray *ShellDesk)
{
    CComPtr<IShellFolder> psfDesktop;
    HRESULT hRet;
    hRet = SHGetDesktopFolder(&psfDesktop);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    m_Tray = ShellDesk;

    Create(NULL, NULL, szProgmanWindowName, WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW);
    if (!m_hWnd)
        return E_FAIL;

    hRet = psfDesktop->CreateViewObject(m_hWnd, IID_PPV_ARG(IShellView, &m_ShellView));
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    // The shell learns of a medium put into a CD drive by looking: nothing tells it
    _PollMedia();

    m_Tray->RegisterDesktopWindow(m_hWnd);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    BOOL fHideIcons = SHELL_GetSetting(SSF_HIDEICONS, fHideIcons);
    FOLDERSETTINGS fs;
    RECT rcShellView = {0,0,0,0};
    fs.ViewMode = FVM_ICON;
    fs.fFlags = FWF_DESKTOP | FWF_NOCLIENTEDGE | FWF_NOSCROLL | FWF_TRANSPARENT |
                FWF_AUTOARRANGE | (fHideIcons ? FWF_NOICONS : 0);
    hRet = m_ShellView->CreateViewWindow(NULL, &fs, (IShellBrowser *)this, &rcShellView, &m_hWndShellView);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    _Resize();

    HWND hwndListView = FindWindowExW(m_hWndShellView, NULL, WC_LISTVIEW, NULL);

    m_hAccel = LoadAcceleratorsW(shell32_hInstance, MAKEINTRESOURCEW(IDA_DESKBROWSER));

#if 1
    /* A Windows8+ specific hack */
    ::ShowWindow(m_hWndShellView, SW_SHOW);
    ::ShowWindow(hwndListView, SW_SHOW);
#endif
    ShowWindow(SW_SHOW);
    UpdateWindow();

    return hRet;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetWindow(HWND *lphwnd)
{
    if (lphwnd == NULL)
        return E_POINTER;
    *lphwnd = m_hWnd;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::ContextSensitiveHelp(BOOL fEnterMode)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::InsertMenusSB(HMENU hmenuShared, LPOLEMENUGROUPWIDTHS lpMenuWidths)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetMenuSB(HMENU hmenuShared, HOLEMENU holemenuRes, HWND hwndActiveObject)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::RemoveMenusSB(HMENU hmenuShared)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetStatusTextSB(LPCOLESTR lpszStatusText)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::EnableModelessSB(BOOL fEnable)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::TranslateAcceleratorSB(LPMSG lpmsg, WORD wID)
{
    if (!::TranslateAcceleratorW(m_hWnd, m_hAccel, lpmsg))
        return S_FALSE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::BrowseObject(LPCITEMIDLIST pidl, UINT wFlags)
{
    /*
     * We should use IShellWindows interface here in order to attempt to
     * find an open shell window that shows the requested pidl and activate it
     */

    DWORD dwFlags = ((wFlags & SBSP_EXPLOREMODE) != 0) ? SH_EXPLORER_CMDLINE_FLAG_E : 0;
    return SHOpenNewFrame(ILClone(pidl), NULL, 0, dwFlags);
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetViewStateStream(DWORD grfMode, IStream **ppStrm)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetControlWindow(UINT id, HWND *lphwnd)
{
    if (lphwnd == NULL)
        return E_POINTER;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SendControlMsg(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT *pret)
{
    if (pret == NULL)
        return E_POINTER;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::QueryActiveShellView(IShellView **ppshv)
{
    if (ppshv == NULL)
        return E_POINTER;
    *ppshv = m_ShellView;
    if (*ppshv != NULL)
        (*ppshv)->AddRef();

    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::OnViewWindowActive(IShellView *ppshv)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetToolbarItems(LPTBBUTTON lpButtons, UINT nButtons, UINT uFlags)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetPropertyBag(long flags, REFIID riid, void **ppv)
{
    ITEMIDLIST deskpidl = {};
    return SHGetViewStatePropertyBag(&deskpidl, L"Desktop", flags | SHGVSPB_ROAM, riid, ppv);
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::QueryService(REFGUID guidService, REFIID riid, PVOID *ppv)
{
    /* FIXME - handle guidService (SID_STopLevelBrowser for IShellBrowserService etc) */
    return QueryInterface(riid, ppv);
}

LRESULT CDesktopBrowser::_NotifyTray(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    HWND hWndTray;
    HRESULT hRet;

    hRet = m_Tray->GetTrayWindow(&hWndTray);
    if (SUCCEEDED(hRet))
        ::PostMessageW(hWndTray, uMsg, wParam, lParam);

    return 0;
}

LRESULT CDesktopBrowser::OnCommand(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    switch (LOWORD(wParam))
    {
        case FCIDM_DESKBROWSER_CLOSE:
            return _NotifyTray(TWM_DOEXITWINDOWS, 0, 0);
        case FCIDM_DESKBROWSER_FOCUS:
            if (GetKeyState(VK_SHIFT))
                return _NotifyTray(TWM_CYCLEFOCUS, 1, 0xFFFFFFFF);
            else
                return _NotifyTray(TWM_CYCLEFOCUS, 1, 1);
        case FCIDM_DESKBROWSER_SEARCH:
            SHFindFiles(NULL, NULL);
            break;
        case FCIDM_DESKBROWSER_REFRESH:
            if (m_ShellView)
                m_ShellView->Refresh();
            break;
        default:
            if (IsDesktopBrowserForwardShellViewCmd(LOWORD(wParam)) && m_hWndShellView)
                return SendMessageW(m_hWndShellView, uMsg, wParam, lParam);
            break;
    }
    return 0;
}


LRESULT CDesktopBrowser::OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    return (LRESULT)PaintDesktop((HDC)wParam);
}

LRESULT CDesktopBrowser::OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (wParam == SIZE_MINIMIZED)
    {
        /* Hey, we're the desktop!!! */
        ::ShowWindow(m_hWnd, SW_RESTORE);
    }

    ::InvalidateRect(m_hWndShellView, NULL, TRUE);

    return 0;
}

LRESULT CDesktopBrowser::OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (uMsg == WM_SETTINGCHANGE /* == WM_WININICHANGE */ &&
        lstrcmpiW((LPCWSTR)lParam, L"Environment") == 0)
    {
        LPVOID lpEnvironment;
        RegenerateUserEnvironment(&lpEnvironment, TRUE);
    }
    SHSettingsChanged((LPCVOID)wParam, (PCWSTR)lParam); // Invalidate cached restrictions

    if (m_hWndShellView)
    {
        /* Forward the message */
        ::SendMessageW(m_hWndShellView, uMsg, wParam, lParam);
    }

    if (uMsg == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA && m_hWndShellView != NULL)
    {
        _Resize();
    }

    return 0;
}

LRESULT CDesktopBrowser::OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    return _NotifyTray(TWM_DOEXITWINDOWS, 0, 0);
}

LRESULT CDesktopBrowser::OnOpenNewWindow(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    TRACE("Proxy Desktop message 1035 received.\n");
    SHOnCWMCommandLine((HANDLE)lParam);
    return 0;
}

LRESULT CDesktopBrowser::OnSetFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    ::SetFocus(m_hWndShellView);
    return 0;
}

// Message WM_DESKTOP_GET_CNOTIFY_SERVER: Get or create the change notification server.
//   wParam: BOOL bCreate; The flag whether it creates or not.
//   lParam: Ignored.
//   return: The window handle of the server window.
LRESULT CDesktopBrowser::OnGetChangeNotifyServer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    BOOL bCreate = (BOOL)wParam;
    if (bCreate && !::IsWindow(m_hwndChangeNotifyServer))
    {
        HRESULT hres = CChangeNotifyServer_CreateInstance(IID_PPV_ARG(IOleWindow, &m_ChangeNotifyServer));
        if (FAILED_UNEXPECTEDLY(hres))
            return NULL;

        hres = m_ChangeNotifyServer->GetWindow(&m_hwndChangeNotifyServer);
        if (FAILED_UNEXPECTEDLY(hres))
            return NULL;
    }
    return (LRESULT)m_hwndChangeNotifyServer;
}

// The key that the menu of a CD drive reads (CDrivesFolder.cpp): a value per drive letter, the volume serial number of the
// medium that arrived. It lives as long as the logon session.
#define AUTORUN_ARRIVAL_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoRunArrival"

static void SHELL_SetAutoRunArrival(WCHAR chDrive, DWORD dwSerial, BOOL bSet)
{
    WCHAR szValue[2] = { (WCHAR)(chDrive & ~32), UNICODE_NULL };
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, AUTORUN_ARRIVAL_KEY, 0, NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE,
                        NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    if (bSet)
        RegSetValueExW(hKey, szValue, 0, REG_DWORD, (const BYTE *)&dwSerial, sizeof(dwSerial));
    else
        RegDeleteValueW(hKey, szValue);
    RegCloseKey(hKey);
}

enum MEDIA_STATE { MEDIA_NONE, MEDIA_PRESENT, MEDIA_UNKNOWN };

// The medium of a CD drive: there, not there ("no medium" is the only failure that says so), or not to be told (any other
// failure). Fills in the volume serial number of a medium that is there (0 when the volume cannot be read).
static MEDIA_STATE _GetMediaState(PCWSTR pszRoot, PDWORD pdwSerial)
{
    WCHAR szDevice[] = { L'\\', L'\\', L'.', L'\\', pszRoot[0], L':', UNICODE_NULL };
    DWORD cbRet, dwError = ERROR_SUCCESS;

    *pdwSerial = 0;
    HANDLE hDevice = CreateFileW(szDevice, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return MEDIA_UNKNOWN;
    if (!DeviceIoControl(hDevice, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, NULL, 0, &cbRet, NULL))
    {
        dwError = GetLastError();
        if (dwError == ERROR_INVALID_FUNCTION)
        {
            dwError = ERROR_SUCCESS;
            if (!DeviceIoControl(hDevice, IOCTL_STORAGE_CHECK_VERIFY, NULL, 0, NULL, 0, &cbRet, NULL))
                dwError = GetLastError();
        }
    }
    CloseHandle(hDevice);
    if (dwError == ERROR_SUCCESS)
    {
        if (!GetVolumeInformationW(pszRoot, NULL, 0, pdwSerial, NULL, NULL, NULL, 0))
            *pdwSerial = 0;
        return MEDIA_PRESENT;
    }
    if (dwError == ERROR_NOT_READY || dwError == ERROR_NO_MEDIA_IN_DRIVE)
        return MEDIA_NONE;
    return MEDIA_UNKNOWN;
}

// A drive of the virtual CD-ROM driver answers a request for the path of its image; the drive of a disc reader does not.
// *pbKnown is FALSE when the drive could not be asked.
static BOOL _IsImageDrive(PCWSTR pszRoot, PBOOL pbKnown)
{
    WCHAR szDevice[] = { L'\\', L'\\', L'.', L'\\', pszRoot[0], L':', UNICODE_NULL };
    BOOL bImage = FALSE;
    DWORD cbRet;
    BYTE bBuf;

    *pbKnown = FALSE;
    HANDLE hDevice = CreateFileW(szDevice, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;
    *pbKnown = TRUE;
    // IOCTL_VCDROM_GET_IMAGE_PATH; with an output buffer that is too small only this driver says so
    if (!DeviceIoControl(hDevice, CTL_CODE(2, 0xCC4, METHOD_BUFFERED, FILE_ANY_ACCESS), NULL, 0, &bBuf, 1, &cbRet, NULL))
        bImage = (GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    CloseHandle(hDevice);
    return bImage;
}

// What a worker thread reads of the CD drives. The desktop window and the worker each hold a reference; the worker never
// touches the window object, it only posts to hWnd, and the window sets hWnd to NULL (under cs) when it lets go.
struct MEDIAPOLL
{
    LONG cRef;
    CRITICAL_SECTION cs;
    HWND hWnd;
    BOOL bFinished;            // the worker has filled in the results
    BOOL bAbandoned;           // the window let go of a read that had not finished and counted it in s_cAbandonedPolls
    DWORD dwGen;               // the letter set that the read was started for
    DWORD dwDrives;            // the drives to read
    DWORD dwNew;               // those of them that were not looked at yet
    DWORD dwDone;              // out: the drives that were read
    DWORD dwImage;             // out: those that are mounted disc images
    DWORD dwFail;              // out: those that could not be told
    DWORD dwPresent;           // out: those with a medium in them
    DWORD adwSerial[26];       // out: the volume serial numbers
};

// The reads that the window gave up because they took too long and that have not come back yet. While there are
// MEDIA_POLL_MAX_ABANDONED of them no new read is started, so a drive that hangs cannot pile up threads.
static LONG s_cAbandonedPolls = 0;

static void _ReleaseMediaPoll(MEDIAPOLL *pPoll)
{
    if (InterlockedDecrement(&pPoll->cRef) == 0)
    {
        DeleteCriticalSection(&pPoll->cs);
        LocalFree(pPoll);
    }
}

// The device and file system calls of the poll are made here, never on the desktop thread
static DWORD WINAPI _MediaPollWorker(PVOID pParam)
{
    MEDIAPOLL *pPoll = (MEDIAPOLL *)pParam;
    DWORD dwDone = 0, dwImage = 0, dwFail = 0, dwPresent = 0, adwSerial[26] = { 0 };

    for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
    {
        WCHAR szPath[MAX_PATH];
        DWORD dwBit = (1 << iDrive);

        if (!(pPoll->dwDrives & dwBit))
            continue;
        PathBuildRootW(szPath, iDrive);
        dwDone |= dwBit;
        if (pPoll->dwNew & dwBit)
        {
            // A drive that appeared (a mounted disc image is one) is announced as a drive, not as a medium
            BOOL bKnown;
            if (_IsImageDrive(szPath, &bKnown))
            {
                dwImage |= dwBit;
                continue;
            }
            if (!bKnown)
            {
                dwFail |= dwBit;
                continue;
            }
        }
        switch (_GetMediaState(szPath, &adwSerial[iDrive]))
        {
            case MEDIA_PRESENT:
                dwPresent |= dwBit;
                break;
            case MEDIA_UNKNOWN:
                dwFail |= dwBit;
                break;
            default:
                break;
        }
    }

    EnterCriticalSection(&pPoll->cs);
    pPoll->dwDone = dwDone;
    pPoll->dwImage = dwImage;
    pPoll->dwFail = dwFail;
    pPoll->dwPresent = dwPresent;
    CopyMemory(pPoll->adwSerial, adwSerial, sizeof(adwSerial));
    pPoll->bFinished = TRUE;
    if (pPoll->bAbandoned)
        InterlockedDecrement(&s_cAbandonedPolls);
    if (pPoll->hWnd)
        PostMessageW(pPoll->hWnd, WM_MEDIA_POLL_DONE, 0, (LPARAM)pPoll); // a post that fails is covered by the age limit
    LeaveCriticalSection(&pPoll->cs);
    _ReleaseMediaPoll(pPoll);
    return 0;
}

// The window lets go of a read that is under way: the worker finishes it and frees it, nobody is told. bTooLong counts a
// read that had not finished as one that is still running.
void CDesktopBrowser::_AbandonMediaPoll(BOOL bTooLong)
{
    MEDIAPOLL *pPoll = m_pMediaPoll;
    if (!pPoll)
        return;
    m_pMediaPoll = NULL;
    EnterCriticalSection(&pPoll->cs);
    pPoll->hWnd = NULL;
    if (bTooLong && !pPoll->bFinished)
    {
        pPoll->bAbandoned = TRUE;
        InterlockedIncrement(&s_cAbandonedPolls);
    }
    LeaveCriticalSection(&pPoll->cs);
    _ReleaseMediaPoll(pPoll);
}

// Tell the shell that a medium came into a CD drive or went out of it. The drives are read by a worker thread (one read at
// a time); the result comes back as WM_MEDIA_POLL_DONE.
void CDesktopBrowser::_PollMedia()
{
    DWORD dwDrives = ::GetLogicalDrives();
    DWORD dwChanged = dwDrives ^ m_dwPollDrives; // the letters that came or went since the last look
    m_dwPollDrives = dwDrives;

    if (dwChanged)
    {
        ++m_dwPollGen; // a read that is under way was for the old set
        for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
        {
            WCHAR szPath[MAX_PATH];
            DWORD dwBit = (1 << iDrive);

            if (!(dwChanged & dwBit))
                continue;
            // What a letter is, is looked at when the letter comes
            m_dwCdDrives &= ~dwBit;
            m_dwCdMedia &= ~dwBit;
            m_dwCdVirtual &= ~dwBit;
            m_dwCdNew &= ~dwBit;
            m_abCdFail[iDrive] = 0;
            m_adwCdRetry[iDrive] = 0;
            PathBuildRootW(szPath, iDrive);
            if (!(dwDrives & dwBit) || ::GetDriveTypeW(szPath) != DRIVE_CDROM)
                continue;
            m_dwCdDrives |= dwBit;
            m_dwCdNew |= dwBit;
        }
    }

    DWORD dwNow = GetTickCount();
    if (m_pMediaPoll && dwNow - m_dwMediaPollStart >= MEDIA_POLL_MAX_AGE)
    {
        // The read does not come back (a drive that hangs) or its result could not be posted: give it up, and let the
        // drives that it was reading be asked once in a while only
        DWORD dwStuck = m_pMediaPoll->dwDrives;
        _AbandonMediaPoll(TRUE);
        for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
        {
            if (dwStuck & (1 << iDrive))
            {
                m_abCdFail[iDrive] = MEDIA_POLL_MAX_FAILS;
                m_adwCdRetry[iDrive] = dwNow + MEDIA_POLL_BACKOFF;
            }
        }
    }

    if (!m_pMediaPoll && s_cAbandonedPolls < MEDIA_POLL_MAX_ABANDONED)
    {
        DWORD dwWork = 0;
        for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
        {
            DWORD dwBit = (1 << iDrive);
            if (!(m_dwCdDrives & dwBit) || (m_dwCdVirtual & dwBit))
                continue;
            // A drive that keeps failing is asked once in a while
            if (m_abCdFail[iDrive] >= MEDIA_POLL_MAX_FAILS && (LONG)(dwNow - m_adwCdRetry[iDrive]) < 0)
                continue;
            dwWork |= dwBit;
        }

        MEDIAPOLL *pPoll = dwWork ? (MEDIAPOLL *)LocalAlloc(LMEM_ZEROINIT, sizeof(MEDIAPOLL)) : NULL;
        if (pPoll)
        {
            InitializeCriticalSection(&pPoll->cs);
            pPoll->cRef = 2; // the window and the worker
            pPoll->hWnd = m_hWnd;
            pPoll->dwGen = m_dwPollGen;
            pPoll->dwDrives = dwWork;
            pPoll->dwNew = m_dwCdNew & dwWork;
            if (QueueUserWorkItem(_MediaPollWorker, pPoll, WT_EXECUTELONGFUNCTION))
            {
                m_pMediaPoll = pPoll;
                m_dwMediaPollStart = dwNow;
            }
            else
            {
                _ReleaseMediaPoll(pPoll);
                _ReleaseMediaPoll(pPoll);
            }
        }
    }

    // Only a CD drive that is a disc reader needs looking at; with none there is no timer
    BOOL bNeedTimer = ((m_dwCdDrives & ~m_dwCdVirtual) != 0);
    if (bNeedTimer && !m_bPollTimer)
        m_bPollTimer = (SetTimer(TIMER_MEDIA_POLL, MEDIA_POLL_INTERVAL) != 0);
    else if (!bNeedTimer && m_bPollTimer)
    {
        KillTimer(TIMER_MEDIA_POLL);
        m_bPollTimer = FALSE;
    }
}

LRESULT CDesktopBrowser::OnMediaPollDone(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    // Only the message of the worker of the read that is under way, sent after it finished, ends the read
    MEDIAPOLL *pPoll = m_pMediaPoll;
    if (!pPoll || lParam != (LPARAM)pPoll)
        return 0;

    DWORD dwGen, dwDone, dwImage, dwFail, dwPresent, adwSerial[26];
    EnterCriticalSection(&pPoll->cs);
    if (!pPoll->bFinished)
    {
        LeaveCriticalSection(&pPoll->cs);
        return 0;
    }
    m_pMediaPoll = NULL;
    dwGen = pPoll->dwGen;
    dwDone = pPoll->dwDone;
    dwImage = pPoll->dwImage;
    dwFail = pPoll->dwFail;
    dwPresent = pPoll->dwPresent;
    CopyMemory(adwSerial, pPoll->adwSerial, sizeof(adwSerial));
    pPoll->hWnd = NULL;
    LeaveCriticalSection(&pPoll->cs);
    _ReleaseMediaPoll(pPoll);

    if (dwGen != m_dwPollGen)
        return 0; // read for another set of letters: the next tick reads again

    for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
    {
        WCHAR szPath[MAX_PATH];
        DWORD dwBit = (1 << iDrive), dwSerial = adwSerial[iDrive];

        if (!(dwDone & dwBit) || !(m_dwCdDrives & dwBit) || (m_dwCdVirtual & dwBit))
            continue;
        PathBuildRootW(szPath, iDrive);

        if (dwImage & dwBit)
        {
            m_dwCdVirtual |= dwBit;
            m_dwCdNew &= ~dwBit;
            continue;
        }
        if (dwFail & dwBit)
        {
            // Not "no medium": nothing is told, and a drive that keeps failing is asked once in 30 seconds
            if (m_abCdFail[iDrive] < MEDIA_POLL_MAX_FAILS)
                ++m_abCdFail[iDrive];
            if (m_abCdFail[iDrive] >= MEDIA_POLL_MAX_FAILS)
                m_adwCdRetry[iDrive] = GetTickCount() + MEDIA_POLL_BACKOFF;
            continue;
        }
        m_abCdFail[iDrive] = 0;
        MEDIA_STATE State = (dwPresent & dwBit) ? MEDIA_PRESENT : MEDIA_NONE;

        BOOL bWasPresent = !!(m_dwCdMedia & dwBit);
        if (m_dwCdNew & dwBit)
        {
            // The first look only records what is there
            m_dwCdNew &= ~dwBit;
        }
        else if (State == MEDIA_PRESENT &&
                 (!bWasPresent || (dwSerial && m_adwCdSerial[iDrive] && dwSerial != m_adwCdSerial[iDrive])))
        {
            // The commands of its autorun.inf are for a medium that comes in now
            SHELL_SetAutoRunArrival(szPath[0], dwSerial, TRUE);
            SHChangeNotify(SHCNE_MEDIAINSERTED, SHCNF_PATHW, szPath, NULL);
        }
        else if (State == MEDIA_NONE && bWasPresent)
        {
            SHELL_SetAutoRunArrival(szPath[0], 0, FALSE);
            SHChangeNotify(SHCNE_MEDIAREMOVED, SHCNF_PATHW, szPath, NULL);
        }

        if (State == MEDIA_PRESENT)
        {
            m_dwCdMedia |= dwBit;
            if (dwSerial || !bWasPresent)
                m_adwCdSerial[iDrive] = dwSerial;
        }
        else
        {
            m_dwCdMedia &= ~dwBit;
            m_adwCdSerial[iDrive] = 0;
        }
    }
    return 0;
}

LRESULT CDesktopBrowser::OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    _AbandonMediaPoll();
    bHandled = FALSE;
    return 0;
}

LRESULT CDesktopBrowser::OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (wParam == TIMER_MEDIA_POLL)
        _PollMedia();
    else
        bHandled = FALSE;
    return 0;
}

// Detect DBT_DEVICEARRIVAL and DBT_DEVICEREMOVECOMPLETE
LRESULT CDesktopBrowser::OnDeviceChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (wParam != DBT_DEVICEARRIVAL && wParam != DBT_DEVICEREMOVECOMPLETE)
        return 0;

    DWORD dwDrives = ::GetLogicalDrives();
    for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
    {
        WCHAR szPath[MAX_PATH];
        DWORD dwBit = (1 << iDrive);
        if (!(m_dwDrives & dwBit) && (dwDrives & dwBit)) // The drive is added
        {
            PathBuildRootW(szPath, iDrive);
            SHChangeNotify(SHCNE_DRIVEADD, SHCNF_PATHW, szPath, NULL);
        }
        else if ((m_dwDrives & dwBit) && !(dwDrives & dwBit)) // The drive is removed
        {
            PathBuildRootW(szPath, iDrive);
            SHChangeNotify(SHCNE_DRIVEREMOVED, SHCNF_PATHW, szPath, NULL);
        }
    }

    m_dwDrives = dwDrives;
    // A drive that failed gets looked at again
    ZeroMemory(m_abCdFail, sizeof(m_abCdFail));
    ZeroMemory(m_adwCdRetry, sizeof(m_adwCdRetry));
    _PollMedia();     // a CD drive that came needs looking at (and its timer), one that went does not
    return 0;
}

extern VOID WINAPI ShowFolderOptionsDialog(UINT Page, BOOL Async);

LRESULT CDesktopBrowser::OnShowOptionsDlg(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    switch (wParam)
    {
        case 0:
#if (NTDDI_VERSION >= NTDDI_VISTA)
        case 2:
        case 7:
#endif
            ShowFolderOptionsDialog((UINT)(UINT_PTR)wParam, TRUE);
            break;
        case 1:
            _NotifyTray(WM_COMMAND, TRAYCMD_TASKBAR_PROPERTIES, 0);
            break;
    }
    return 0;
}

LRESULT CDesktopBrowser::OnSaveState(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (m_ShellView && !SHRestricted(REST_NOSAVESET))
        m_ShellView->SaveViewState();
    return 0;
}

HRESULT CDesktopBrowser_CreateInstance(IShellDesktopTray *Tray, REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CDesktopBrowser, IShellDesktopTray*>(Tray, riid, ppv);
}

/*************************************************************************
 * SHCreateDesktop            [SHELL32.200]
 *
 */
HANDLE WINAPI SHCreateDesktop(IShellDesktopTray *Tray)
{
    if (Tray == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    CComPtr<IShellBrowser> Browser;
    HRESULT hr = CDesktopBrowser_CreateInstance(Tray, IID_PPV_ARG(IShellBrowser, &Browser));
    if (FAILED_UNEXPECTEDLY(hr))
        return NULL;

    return static_cast<HANDLE>(Browser.Detach());
}

/*************************************************************************
 * SHCreateDesktop            [SHELL32.201]
 *
 */
BOOL WINAPI SHDesktopMessageLoop(HANDLE hDesktop)
{
    if (hDesktop == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    MSG Msg;
    BOOL bRet;

    CComPtr<IShellBrowser> browser;
    CComPtr<IShellView> shellView;

    browser.Attach(static_cast<IShellBrowser*>(hDesktop));
    HRESULT hr = browser->QueryActiveShellView(&shellView);
    if (FAILED_UNEXPECTEDLY(hr))
        return FALSE;

    while ((bRet = ::GetMessageW(&Msg, NULL, 0, 0)) != 0)
    {
        if (bRet != -1)
        {
            if (shellView->TranslateAcceleratorW(&Msg) != S_OK)
            {
                ::TranslateMessage(&Msg);
                ::DispatchMessageW(&Msg);
            }
        }
    }

    return TRUE;
}

/*************************************************************************
 *  SHIsTempDisplayMode [SHELL32.724]
 *
 * Is the current display settings temporary?
 */
EXTERN_C BOOL WINAPI SHIsTempDisplayMode(VOID)
{
    TRACE("\n");

    if (GetSystemMetrics(SM_REMOTESESSION) || GetSystemMetrics(SM_REMOTECONTROL))
        return FALSE;

    DEVMODEW DevMode;
    ZeroMemory(&DevMode, sizeof(DevMode));
    DevMode.dmSize = sizeof(DevMode);

    if (!EnumDisplaySettingsW(NULL, ENUM_REGISTRY_SETTINGS, &DevMode))
        return FALSE;

    if (!DevMode.dmPelsWidth || !DevMode.dmPelsHeight)
        return FALSE;

    HDC hDC = GetDC(NULL);
    DWORD cxWidth = GetDeviceCaps(hDC, HORZRES);
    DWORD cyHeight = GetDeviceCaps(hDC, VERTRES);
    ReleaseDC(NULL, hDC);

    return (cxWidth != DevMode.dmPelsWidth || cyHeight != DevMode.dmPelsHeight);
}
