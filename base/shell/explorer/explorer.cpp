/*
 * ReactOS Explorer
 *
 * Copyright 2006 - 2007 Thomas Weidenmueller <w3seek@reactos.org>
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "precomp.h"
#include <sddl.h>
#include <browseui_undoc.h>

HINSTANCE hExplorerInstance;
HANDLE hProcessHeap;
HKEY hkExplorer = NULL;
BOOL bExplorerIsShell = FALSE;

class CExplorerModule : public CComModule
{
public:
};

BEGIN_OBJECT_MAP(ObjectMap)
END_OBJECT_MAP()

CExplorerModule gModule;
CAtlWinModule   gWinModule;

static VOID InitializeAtlModule(HINSTANCE hInstance, BOOL bInitialize)
{
    if (bInitialize)
    {
        gModule.Init(ObjectMap, hInstance, NULL);
    }
    else
    {
        gModule.Term();
    }
}

static void
InitializeServerAdminUI()
{
    HKEY hKey = SHGetShellKey(SHKEY_Root_HKCU | SHKEY_Key_Explorer, L"Advanced", TRUE);
    if (!hKey)
        return;

    DWORD value, size = sizeof(value), type;
    DWORD error = SHGetValueW(hKey, NULL, L"ServerAdminUI", &type, &value, &size);
    if (error || type != REG_DWORD || size != sizeof(value))
    {
        // The value doesn't exist or is invalid, calculate and apply a default value
        value = IsOS(OS_ANYSERVER) && IsUserAnAdmin();
        SHSetValueW(hKey, NULL, L"ServerAdminUI", REG_DWORD, &value, sizeof(value));
        if (value)
        {
            // TODO: Apply registry tweaks with RegInstallW; RegServerAdmin in the REGINST resource in shell32.
            #if !ROSPOLICY_SHELL_NODEFKEYBOARDCUES
            SystemParametersInfo(SPI_SETKEYBOARDCUES, 0, IntToPtr(TRUE), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
            #endif
        }
    }
    RegCloseKey(hKey);
}

#if !WIN7_DEBUG_MODE
static BOOL
SetShellReadyEvent(IN LPCWSTR lpEventName)
{
    HANDLE hEvent;

    hEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, lpEventName);
    if (hEvent != NULL)
    {
        SetEvent(hEvent);

        CloseHandle(hEvent);
        return TRUE;
    }

    return FALSE;
}

static VOID
HideMinimizedWindows(IN BOOL bHide)
{
    MINIMIZEDMETRICS mm;

    mm.cbSize = sizeof(mm);
    if (!SystemParametersInfoW(SPI_GETMINIMIZEDMETRICS, sizeof(mm), &mm, 0))
    {
        ERR("SystemParametersInfoW failed with %lu\n", GetLastError());
        return;
    }
    if (bHide)
        mm.iArrange |= ARW_HIDE;
    else
        mm.iArrange &= ~ARW_HIDE;
    if (!SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof(mm), &mm, 0))
        ERR("SystemParametersInfoW failed with %lu\n", GetLastError());
}
#endif

static BOOL
IsExplorerSystemShell()
{
    BOOL bIsSystemShell = TRUE; // Assume we are the system shell by default.
    WCHAR szPath[MAX_PATH];

    if (!GetModuleFileNameW(NULL, szPath, _countof(szPath)))
        return FALSE;

    LPWSTR szExplorer = PathFindFileNameW(szPath);

    HKEY hKeyWinlogon;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                      0, KEY_READ, &hKeyWinlogon) == ERROR_SUCCESS)
    {
        LSTATUS Status;
        DWORD dwType;
        WCHAR szShell[MAX_PATH];
        DWORD cbShell = sizeof(szShell);

        // TODO: Add support for paths longer than MAX_PATH
        Status = RegQueryValueExW(hKeyWinlogon, L"Shell", 0, &dwType, (LPBYTE)szShell, &cbShell);
        if (Status == ERROR_SUCCESS)
        {
            if ((dwType != REG_SZ && dwType != REG_EXPAND_SZ) || !StrStrIW(szShell, szExplorer))
                bIsSystemShell = FALSE;
        }

        RegCloseKey(hKeyWinlogon);
    }

    return bIsSystemShell;
}

#if !WIN7_COMPAT_MODE
/* "explorer.exe <file>" runs the file (a shortcut starts its target) instead of browsing to it */
static BOOL
TryExecuteNonFolder(IN EXPLORER_CMDLINE_PARSE_RESULTS *pResults, OUT PBOOL pbResult)
{
    if (!pResults->pidlPath ||
        (pResults->dwFlags & (SH_EXPLORER_CMDLINE_FLAG_SELECT | SH_EXPLORER_CMDLINE_FLAG_EMBED |
                              SH_EXPLORER_CMDLINE_FLAG_INPROC)))
    {
        return FALSE;
    }

    SFGAOF attrs = SFGAO_FOLDER | SFGAO_FILESYSTEM;
    {
        CComPtr<IShellFolder> psfParent;
        PCUITEMID_CHILD pidlChild;
        if (FAILED(SHBindToParent(pResults->pidlPath, IID_PPV_ARG(IShellFolder, &psfParent), &pidlChild)) ||
            FAILED(psfParent->GetAttributesOf(1, &pidlChild, &attrs)) || (attrs & SFGAO_FOLDER))
        {
            return FALSE;
        }
    }

    /* As on Windows, hand the item to the running shell, which starts it (with SW_SHOWDEFAULT); this process exits */
    if (GetShellWindow() && !(pResults->dwFlags & SH_EXPLORER_CMDLINE_FLAG_SEPARATE))
    {
        pResults->dwFlags |= SH_EXPLORER_CMDLINE_FLAG_EXECUTE;
        if (SHCreateFromDesktop(pResults))
        {
            *pbResult = TRUE;
            return TRUE;
        }
        pResults->dwFlags &= ~SH_EXPLORER_CMDLINE_FLAG_EXECUTE;
    }

    WCHAR szPath[MAX_PATH];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOASYNC;
    sei.nShow = SW_SHOWNORMAL;
    if ((attrs & SFGAO_FILESYSTEM) && SHGetPathFromIDListW(pResults->pidlPath, szPath))
    {
        sei.lpFile = szPath;
    }
    else
    {
        sei.fMask |= SEE_MASK_INVOKEIDLIST;
        sei.lpIDList = const_cast<LPITEMIDLIST>(pResults->pidlPath);
    }
    OleInitialize(NULL);
    *pbResult = ShellExecuteExW(&sei);
    OleUninitialize();
    return TRUE;
}

/* "explorer.exe shell:AppsFolder\<PackageFamilyName>!<ApplicationId>" starts that application and ends with exit code 1, started or not
 * (measured on Windows 10 22H2). A name that starts nothing opens the Documents folder, as the real explorer does for a name it cannot
 * browse to; the application of a name that is installed opens no folder window. The same name given to ShellExecute (and to the
 * shell's request pipe) is refused without a window: only this command line falls back to a folder. */
static BOOL
TryStartPackagedApp(OUT PBOOL pbResult)
{
    int argc = 0;
    BOOL fHandled = FALSE;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (!argv)
        return FALSE;
    for (int i = 1; i < argc; i++)
    {
        if (StrCmpNIW(argv[i], L"shell:AppsFolder\\", 17) != 0)
            continue;
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpFile = argv[i];
        sei.nShow = SW_SHOWNORMAL;
        OleInitialize(NULL);
        if (!ShellExecuteExW(&sei))
        {
            WCHAR szDocuments[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, szDocuments) == S_OK)
            {
                SHELLEXECUTEINFOW folder = { sizeof(folder) };
                folder.fMask = SEE_MASK_NOASYNC;
                folder.lpFile = szDocuments;
                folder.nShow = SW_SHOWNORMAL;
                ShellExecuteExW(&folder);
            }
        }
        OleUninitialize();
        *pbResult = TRUE;
        fHandled = TRUE;
        break;
    }
    LocalFree(argv);
    return fHandled;
}

static INT
StartWithCommandLine(IN HINSTANCE hInstance)
{
    BOOL b = FALSE;
    EXPLORER_CMDLINE_PARSE_RESULTS parseResults = { 0 };

    if (TryStartPackagedApp(&b))
        return b;

    if (SHExplorerParseCmdLine(&parseResults))
    {
        if (!TryExecuteNonFolder(&parseResults, &b))
            b = SHCreateFromDesktop(&parseResults);
    }

    if (parseResults.strPath)
        SHFree(parseResults.strPath);

    if (parseResults.pidlPath)
        ILFree(parseResults.pidlPath);

    if (parseResults.pidlRoot)
        ILFree(parseResults.pidlRoot);

    return b;
}
#endif

/* The requests of other processes to start an application of an installed package (shell32, SHELL_ActivatePackagedApp): a process whose
 * token is above this shell's, or is not of this user, hands the name to the shell, and the application starts with the shell's own
 * token. The pipe is the session's: only an authenticated client of this session at Medium integrity or above is answered, and the
 * request cannot make this shell do more than its own user could ask it to. */
#define SHELL_ACTIVATION_REQUEST_MAX 4096

static BOOL
IsActivationClientAcceptable(HANDLE hPipe)
{
    BOOL fOk = FALSE;
    HANDLE hToken = NULL;
    DWORD cb, dwClientSession = 0, dwSession = 0;
    BYTE UserBuf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)], OwnBuf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    BYTE Label[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_MANDATORY_LABEL)];
    TOKEN_ELEVATION Elevation;
    DWORD dwIntegrity = 0;      /* a label that cannot be read is no label: refused */
    DWORD dwAppContainer = 1;   /* so is an answer that cannot be read */
    HANDLE hOwn = NULL;

    if (!ImpersonateNamedPipeClient(hPipe))
        return FALSE;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
        hToken = NULL;
    RevertToSelf();
    if (!hToken)
        return FALSE;
    /* a client that runs with less than its user's rights (a restricted token, an AppContainer) must not get the shell to start a program
     * that has more: refused, whoever the user is */
    if (IsTokenRestricted(hToken) ||
        !GetTokenInformation(hToken, TokenIsAppContainer, &dwAppContainer, sizeof(dwAppContainer), &cb) || dwAppContainer)
    {
        CloseHandle(hToken);
        return FALSE;
    }
    if (GetTokenInformation(hToken, TokenUser, UserBuf, sizeof(UserBuf), &cb) &&
        GetTokenInformation(hToken, TokenSessionId, &dwClientSession, sizeof(dwClientSession), &cb) &&
        ProcessIdToSessionId(GetCurrentProcessId(), &dwSession) && dwSession == dwClientSession &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hOwn) &&
        GetTokenInformation(hOwn, TokenUser, OwnBuf, sizeof(OwnBuf), &cb))
    {
        if (GetTokenInformation(hToken, TokenIntegrityLevel, Label, sizeof(Label), &cb))
        {
            PSID pSid = ((TOKEN_MANDATORY_LABEL *)Label)->Label.Sid;
            dwIntegrity = *GetSidSubAuthority(pSid, *GetSidSubAuthorityCount(pSid) - 1);
        }
        /* this shell's user, or a caller that is elevated (an administrator who runs a program as the other user) */
        fOk = dwIntegrity >= SECURITY_MANDATORY_MEDIUM_RID &&
              (EqualSid(((TOKEN_USER *)UserBuf)->User.Sid, ((TOKEN_USER *)OwnBuf)->User.Sid) ||
               (GetTokenInformation(hToken, TokenElevation, &Elevation, sizeof(Elevation), &cb) && Elevation.TokenIsElevated));
    }
    if (hOwn)
        CloseHandle(hOwn);
    CloseHandle(hToken);
    return fOk;
}

/* one part of an AppUserModelID: becomes a key name and a path part in the shell, so no separators, no drive, no "!", no dot parts */
static BOOL
IsPlainAumidPart(LPCWSTR psz, DWORD cchMax)
{
    DWORD cch = lstrlenW(psz), i;

    if (!cch || cch > cchMax || psz[0] == L'.' || psz[cch - 1] == L'.' || psz[cch - 1] == L' ')
        return FALSE;
    for (i = 0; i < cch; i++)
    {
        if (psz[i] < 0x20 || wcschr(L"\\/:*?\"<>|!", psz[i]))
            return FALSE;
    }
    return TRUE;
}

static HRESULT
StartRequestedApplication(LPCWSTR pszRequest, DWORD cch)
{
    LPCWSTR pszAumid = pszRequest, pszArgs, pszBang;
    DWORD cchAumid = lstrlenW(pszAumid), dwPid = 0;
    WCHAR szFamily[256];
    IApplicationActivationManager *pManager = NULL;
    HRESULT hr;

    if (cchAumid + 1 >= cch)
        return E_INVALIDARG;
    pszArgs = pszAumid + cchAumid + 1;
    if (cchAumid + 1 + lstrlenW(pszArgs) + 1 > cch)
        return E_INVALIDARG;
    /* exactly "<PackageFamilyName>!<ApplicationId>", each a plain name: nothing else goes on (no ShellExecute, no class or handler lookup of a
     * string the client chose) */
    pszBang = wcschr(pszAumid, L'!');
    if (!pszBang || wcschr(pszBang + 1, L'!') || (SIZE_T)(pszBang - pszAumid) >= _countof(szFamily))
        return E_INVALIDARG;
    StringCchCopyNW(szFamily, _countof(szFamily), pszAumid, pszBang - pszAumid);
    if (!IsPlainAumidPart(szFamily, 255) || !IsPlainAumidPart(pszBang + 1, 128))
        return E_INVALIDARG;
    /* the activation manager starts a package that is registered for this shell's user, with the shell's own token (the route it takes is
     * direct: the caller is the shell). The control panel's name is not a package. */
    if (!lstrcmpiW(pszAumid, L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel"))
        return E_INVALIDARG;
    hr = CoCreateInstance(CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER,
                          IID_IApplicationActivationManager, (void **)&pManager);
    if (FAILED(hr))
        return hr;
    hr = pManager->ActivateApplication(pszAumid, *pszArgs ? pszArgs : NULL, AO_NONE, &dwPid);
    pManager->Release();
    return hr;
}

static DWORD WINAPI
ShellActivationServerThread(LPVOID Parameter)
{
    WCHAR szPipe[64];
    DWORD dwSession;
    BOOL fFirst = TRUE;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };

    UNREFERENCED_PARAMETER(Parameter);
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &dwSession))
        return 1;
    StringCchPrintfW(szPipe, _countof(szPipe), L"\\\\.\\pipe\\NitroShellActivation.%lu", dwSession);
    /* the clients read and write the pipe: they cannot make an instance of it (FILE_CREATE_PIPE_INSTANCE is not granted) */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;0x1201bb;;;AU)(A;;GA;;;SY)(A;;GA;;;BA)",
                                                              SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return 1;
    OleInitialize(NULL);
    for (;;)
    {
        WCHAR szRequest[SHELL_ACTIVATION_REQUEST_MAX / sizeof(WCHAR)];
        DWORD cbRead = 0;
        HRESULT hr = E_ACCESSDENIED;
        OVERLAPPED ov = { 0 };
        HANDLE hPipe = CreateNamedPipeW(szPipe,
                                        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (fFirst ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | 8 /* PIPE_REJECT_REMOTE_CLIENTS */,
                                        2, 64, SHELL_ACTIVATION_REQUEST_MAX, 0, &sa);
        if (hPipe == INVALID_HANDLE_VALUE)
        {
            /* the name is taken by another process (the first instance), or the system cannot: no server */
            if (fFirst)
                break;
            Sleep(1000);
            continue;
        }
        fFirst = FALSE;
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (ov.hEvent)
        {
            BOOL fConnected = ConnectNamedPipe(hPipe, &ov);
            if (!fConnected && GetLastError() == ERROR_IO_PENDING)
            {
                WaitForSingleObject(ov.hEvent, INFINITE);
                fConnected = TRUE;
            }
            else if (!fConnected && GetLastError() == ERROR_PIPE_CONNECTED)
                fConnected = TRUE;
            if (fConnected)
            {
                ResetEvent(ov.hEvent);
                BOOL fRead = ReadFile(hPipe, szRequest, sizeof(szRequest) - sizeof(WCHAR), &cbRead, &ov);
                if (!fRead && GetLastError() == ERROR_IO_PENDING)
                {
                    /* a client that sends nothing does not hold the server */
                    if (WaitForSingleObject(ov.hEvent, 10000) == WAIT_OBJECT_0)
                        fRead = GetOverlappedResult(hPipe, &ov, &cbRead, FALSE);
                    else
                        CancelIo(hPipe);
                }
                if (fRead && cbRead >= 2 * sizeof(WCHAR) && !(cbRead & 1))
                {
                    szRequest[cbRead / sizeof(WCHAR)] = 0;
                    if (IsActivationClientAcceptable(hPipe))
                        hr = StartRequestedApplication(szRequest, cbRead / sizeof(WCHAR));
                }
                DWORD cbWritten = 0;
                ResetEvent(ov.hEvent);
                if (!WriteFile(hPipe, &hr, sizeof(hr), &cbWritten, &ov) && GetLastError() == ERROR_IO_PENDING)
                    WaitForSingleObject(ov.hEvent, 10000);
                FlushFileBuffers(hPipe);
                DisconnectNamedPipe(hPipe);
            }
            CloseHandle(ov.hEvent);
        }
        CloseHandle(hPipe);
    }
    OleUninitialize();
    LocalFree(sa.lpSecurityDescriptor);
    return 0;
}

/* The user's remembered network drives (HKCU\Network), once per logon, in the background: a server
 * that is away must not hold up the desktop */
static DWORD WINAPI
RestoreNetworkDrivesThread(LPVOID Parameter)
{
    typedef DWORD (WINAPI *PFN_WNET_RESTORE)(HWND, LPCWSTR);
    HMODULE hMpr = LoadLibraryW(L"mpr.dll");

    UNREFERENCED_PARAMETER(Parameter);
    if (hMpr != NULL)
    {
        PFN_WNET_RESTORE pRestore = (PFN_WNET_RESTORE)GetProcAddress(hMpr, "WNetRestoreConnectionW");
        if (pRestore != NULL)
            pRestore(NULL, NULL);
        FreeLibrary(hMpr);
    }
    return 0;
}

static VOID
RestoreNetworkDrives(VOID)
{
    HKEY hNetwork;
    HANDLE hThread;

    /* Nothing remembered: nothing to load */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Network", 0, KEY_READ, &hNetwork) != ERROR_SUCCESS)
        return;
    RegCloseKey(hNetwork);
    hThread = CreateThread(NULL, 0, RestoreNetworkDrivesThread, NULL, 0, NULL);
    if (hThread != NULL)
        CloseHandle(hThread);
}

static INT
StartWithDesktop(IN HINSTANCE hInstance)
{
    InitializeAtlModule(hInstance, TRUE);

    /* The key is made when the user's hive has none (a new or an empty hive): the settings it holds have defaults */
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer",
        0, NULL, REG_OPTION_NON_VOLATILE, MAXIMUM_ALLOWED, NULL,
        &hkExplorer, NULL) != ERROR_SUCCESS)
    {
        WCHAR Message[256];
        LoadStringW(hInstance, IDS_STARTUP_ERROR, Message, _countof(Message));
        MessageBox(NULL, Message, NULL, MB_ICONERROR);
        return 1;
    }

    hExplorerInstance = hInstance;
    hProcessHeap = GetProcessHeap();

    g_TaskbarSettings.Load();

    InitCommonControls();
    OleInitialize(NULL);

#if !WIN7_COMPAT_MODE
    /* Initialize shell dde support */
    _ShellDDEInit(TRUE);
#endif

    /* Initialize shell icons */
    FileIconInit(TRUE);

    /* Initialize CLSID_ShellWindows class */
    _WinList_Init();

    InitializeServerAdminUI();

    CComPtr<ITrayWindow> Tray;
    CreateTrayWindow(&Tray);

#if !WIN7_DEBUG_MODE
    /* This not only hides the minimized window captions in the bottom
    left screen corner, but is also needed in order to receive
    HSHELL_* notification messages (which are required for taskbar
    buttons to work right) */
    HideMinimizedWindows(TRUE);

    ProcessRunOnceItems(); // Must be executed before the desktop is created

    HANDLE hShellDesktop = NULL;
    if (Tray != NULL)
        hShellDesktop = DesktopCreateWindow(Tray);

    RestoreNetworkDrives();

    {
        HANDLE hServer = CreateThread(NULL, 0, ShellActivationServerThread, NULL, 0, NULL);
        if (hServer)
            CloseHandle(hServer);
    }

    /* WinXP: Notify msgina to hide the welcome screen */
    if (!SetShellReadyEvent(L"msgina: ShellReadyEvent"))
        SetShellReadyEvent(L"Global\\msgina: ShellReadyEvent");

    if (DoStartStartupItems(Tray))
    {
        ProcessStartupItems();
        DoFinishStartupItems();
    }
    ReleaseStartupMutex(); // For ProcessRunOnceItems
#endif

    if (Tray != NULL)
    {
        TrayMessageLoop(Tray);
#if !WIN7_DEBUG_MODE
        HideMinimizedWindows(FALSE);
#endif
    }

#if !WIN7_DEBUG_MODE
    if (hShellDesktop != NULL)
        DesktopDestroyShellWindow(hShellDesktop);
#endif

    OleUninitialize();

    RegCloseKey(hkExplorer);
    hkExplorer = NULL;

    InitializeAtlModule(hInstance, FALSE);

    return 0;
}

INT WINAPI
_tWinMain(IN HINSTANCE hInstance,
          IN HINSTANCE hPrevInstance,
          IN LPTSTR lpCmdLine,
          IN INT nCmdShow)
{
    /*
    * Set our shutdown parameters: we want to shutdown the very last,
    * but before any TaskMgr instance (which has a shutdown level of 1).
    */
    SetProcessShutdownParameters(2, 0);

    InitRSHELL();

    TRACE("Explorer starting... Command line: %S\n", lpCmdLine);

#if !WIN7_COMPAT_MODE
    bExplorerIsShell = (GetShellWindow() == NULL) && IsExplorerSystemShell();

    if (!bExplorerIsShell)
    {
        return StartWithCommandLine(hInstance);
    }
#else
    bExplorerIsShell = IsExplorerSystemShell();
#endif

    return StartWithDesktop(hInstance);
}
