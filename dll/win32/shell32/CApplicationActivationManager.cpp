/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IApplicationActivationManager implementation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * There are no packaged (UWP) apps here. The one app that callers activate is the Windows
 * Settings app: a browser's "Make default" button asks it for its "Default apps" page
 * (Chrome: windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel,
 * arguments "page=SettingsPageAppsDefaults..."). That page is the browser chooser, which is
 * what an ms-settings:defaultapps link opens as well.
 *
 * An app of an installed package (the deployment service's records) is started here too, for the
 * user it is registered for. The machine record says what the package is and which of its
 * applications can be started; that the package is registered for the user is the deployment
 * service's own record of the calling user (nothing the user can write decides it). The application
 * never gets a token above the one of the logon session's shell: a caller whose token is the shell's
 * (same user and session, not more elevated, not a higher integrity level) starts it itself; any other
 * caller hands the name to the running shell, which starts it with its own token; when no shell runs,
 * only a caller that is not elevated starts it. An application that has no record (a UWP application is
 * never launchable) is answered like an unknown one.
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

// Windows 10 22H2's answer for the AppUserModelID of a packaged app that is not installed
// (measured: "Contoso.NoSuchApp_8wekyb3d8bbwe!App" -> 0x80073cf1)
#define ACTIVATION_ERR_NOT_REGISTERED   ((HRESULT)0x80073CF1L)

static const WCHAR s_szSettingsAumid[] =
    L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";

#define APPX_STORE_PACKAGES L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages"
#define APPX_PKG_STAGED     1

// A name that becomes a key name or a path part: no separators, no drive, no dot parts
static BOOL IsPlainName(LPCWSTR psz, size_t cchMax)
{
    size_t cch = wcslen(psz);
    if (!cch || cch > cchMax || psz[0] == L'.')
        return FALSE;
    for (size_t i = 0; i < cch; i++)
    {
        if (psz[i] < 0x20 || wcschr(L"\\/:*?\"<>|", psz[i]))
            return FALSE;
    }
    return psz[cch - 1] != L'.' && psz[cch - 1] != L' ';
}

// A relative path below the package directory: plain parts only
static BOOL IsPlainRelativePath(LPCWSTR psz)
{
    WCHAR sz[MAX_PATH];
    if (FAILED(StringCchCopyW(sz, _countof(sz), psz)))
        return FALSE;
    for (LPWSTR p = sz; ; )
    {
        LPWSTR pSep = wcspbrk(p, L"\\/");
        if (pSep)
            *pSep = 0;
        if (!IsPlainName(p, 255))
            return FALSE;
        if (!pSep)
            return TRUE;
        p = pSep + 1;
    }
}

static BOOL GetRegString(HKEY hKey, LPCWSTR pszName, LPWSTR psz, DWORD cch)
{
    DWORD dwType, cb = (cch - 1) * sizeof(WCHAR);
    if (RegQueryValueExW(hKey, pszName, NULL, &dwType, (LPBYTE)psz, &cb) != ERROR_SUCCESS || dwType != REG_SZ)
        return FALSE;
    psz[cb / sizeof(WCHAR)] = 0;
    return TRUE;
}

// What the deployment service says about the calling user: ERROR_SUCCESS when FULL_NAME is registered for this user
static DWORD IsRegisteredForUser(LPCWSTR pszFullName)
{
    typedef DWORD (WINAPI *PFN_REGISTERED)(LPCWSTR);
    WCHAR szDll[MAX_PATH];
    DWORD dwError = ERROR_NOT_FOUND;

    // by full path: the system's own client, whatever the caller's directory holds
    if (!GetSystemDirectoryW(szDll, _countof(szDll)) || FAILED(StringCchCatW(szDll, _countof(szDll), L"\\appxdeploymentclient.dll")))
        return ERROR_NOT_FOUND;
    HMODULE hClient = LoadLibraryW(szDll);
    if (!hClient)
        return GetLastError();
    PFN_REGISTERED pfn = (PFN_REGISTERED)GetProcAddress(hClient, "AppxIsPackageRegisteredForUser");
    if (pfn)
        dwError = pfn(pszFullName);
    FreeLibrary(hClient);
    return dwError;
}

struct TOKEN_FACTS
{
    BYTE UserBuffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    DWORD dwSession;
    BOOL fElevated;
    DWORD dwIntegrity;
};

static BOOL ReadTokenFacts(HANDLE hToken, TOKEN_FACTS *pFacts)
{
    DWORD cb;
    TOKEN_ELEVATION Elevation;
    BYTE Label[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_MANDATORY_LABEL)];

    ZeroMemory(pFacts, sizeof(*pFacts));
    if (!GetTokenInformation(hToken, TokenUser, pFacts->UserBuffer, sizeof(pFacts->UserBuffer), &cb) ||
        !GetTokenInformation(hToken, TokenSessionId, &pFacts->dwSession, sizeof(pFacts->dwSession), &cb))
        return FALSE;
    pFacts->fElevated = GetTokenInformation(hToken, TokenElevation, &Elevation, sizeof(Elevation), &cb) && Elevation.TokenIsElevated;
    // a token without a label is a medium one
    pFacts->dwIntegrity = SECURITY_MANDATORY_MEDIUM_RID;
    if (GetTokenInformation(hToken, TokenIntegrityLevel, Label, sizeof(Label), &cb))
    {
        PSID pSid = ((TOKEN_MANDATORY_LABEL *)Label)->Label.Sid;
        pFacts->dwIntegrity = *GetSidSubAuthority(pSid, *GetSidSubAuthorityCount(pSid) - 1);
    }
    return TRUE;
}

enum ACTIVATION_ROUTE { ROUTE_DIRECT, ROUTE_SHELL, ROUTE_REFUSE };

// Who starts the application. The token of this process is never above the one of the session's shell
// for a direct start; with no shell only a caller that is not elevated starts it.
static ACTIVATION_ROUTE GetActivationRoute(DWORD *pdwShellPid)
{
    HANDLE hOwn = NULL, hShell = NULL, hShellToken = NULL;
    TOKEN_FACTS Own, Shell;
    DWORD dwPid = 0;
    HWND hwndShell;
    ACTIVATION_ROUTE Route = ROUTE_REFUSE;

    *pdwShellPid = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hOwn) || !ReadTokenFacts(hOwn, &Own))
        goto Done;
    hwndShell = GetShellWindow();
    if (hwndShell)
        GetWindowThreadProcessId(hwndShell, &dwPid);
    if (!dwPid)
    {
        Route = Own.fElevated ? ROUTE_REFUSE : ROUTE_DIRECT;
        goto Done;
    }
    *pdwShellPid = dwPid;
    // a shell whose token cannot be read is a shell this caller is not equal to
    Route = ROUTE_SHELL;
    hShell = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, dwPid);
    if (!hShell || !OpenProcessToken(hShell, TOKEN_QUERY, &hShellToken) || !ReadTokenFacts(hShellToken, &Shell))
        goto Done;
    if (EqualSid(((TOKEN_USER *)Own.UserBuffer)->User.Sid, ((TOKEN_USER *)Shell.UserBuffer)->User.Sid) &&
        Own.dwSession == Shell.dwSession &&
        (!Own.fElevated || Shell.fElevated) &&
        Own.dwIntegrity <= Shell.dwIntegrity)
        Route = ROUTE_DIRECT;
Done:
    if (hShellToken)
        CloseHandle(hShellToken);
    if (hShell)
        CloseHandle(hShell);
    if (hOwn)
        CloseHandle(hOwn);
    return Route;
}

// The request to the running shell (explorer.exe: a pipe it makes for its session), answered with an HRESULT
static HRESULT ForwardToShell(DWORD dwShellPid, LPCWSTR pszAumid, LPCWSTR pszArguments)
{
    WCHAR szPipe[64], szRequest[2048];
    DWORD dwSession, dwServer = 0, cbRead = 0, cch;
    HRESULT hrReply = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);

    if (!ProcessIdToSessionId(GetCurrentProcessId(), &dwSession))
        return HRESULT_FROM_WIN32(GetLastError());
    StringCchPrintfW(szPipe, _countof(szPipe), L"\\\\.\\pipe\\NitroShellActivation.%lu", dwSession);
    if (!pszArguments)
        pszArguments = L"";
    cch = lstrlenW(pszAumid) + 1;
    if (cch + lstrlenW(pszArguments) + 1 > _countof(szRequest))
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    CopyMemory(szRequest, pszAumid, cch * sizeof(WCHAR));
    lstrcpyW(szRequest + cch, pszArguments);
    cch += lstrlenW(pszArguments) + 1;

    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 5; i++)
    {
        // the shell may identify us (it reads the token of the request) but may not act as us
        hPipe = CreateFileW(szPipe, FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                            0, NULL, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | FILE_FLAG_OVERLAPPED, NULL);
        if (hPipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(szPipe, 2000))
            break;
    }
    if (hPipe == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    // the server end must belong to the shell of this session: a pipe name belongs to whoever made it first
    typedef BOOL (WINAPI *PFN_SERVERPID)(HANDLE, PULONG);
    PFN_SERVERPID pfnServerPid = (PFN_SERVERPID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetNamedPipeServerProcessId");
    if (pfnServerPid && pfnServerPid(hPipe, (PULONG)&dwServer) && dwServer == dwShellPid)
    {
        DWORD dwMode = PIPE_READMODE_MESSAGE;
        OVERLAPPED ov = { 0 };
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        SetNamedPipeHandleState(hPipe, &dwMode, NULL, NULL);
        if (ov.hEvent)
        {
            BOOL fOk = TransactNamedPipe(hPipe, szRequest, cch * sizeof(WCHAR), &hrReply, sizeof(hrReply), &cbRead, &ov);
            if (!fOk && GetLastError() == ERROR_IO_PENDING)
            {
                if (WaitForSingleObject(ov.hEvent, 30000) == WAIT_OBJECT_0)
                    fOk = GetOverlappedResult(hPipe, &ov, &cbRead, FALSE);
                else
                    CancelIo(hPipe);
            }
            if (!fOk || cbRead != sizeof(hrReply))
                hrReply = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
            CloseHandle(ov.hEvent);
        }
    }
    CloseHandle(hPipe);
    return hrReply;
}

// The package root is below the machine's own 64-bit Program Files, from the machine's registry: not the
// caller's environment, and not "Program Files (x86)" for a 32-bit caller. szRoot is MAX_PATH wide.
static void GetPackageRoot(LPWSTR szRoot)
{
    HKEY hCv;
    WCHAR szDirValue[MAX_PATH];
    DWORD cb = sizeof(szDirValue) - sizeof(WCHAR), dwType;

    lstrcpyW(szRoot, L"C:\\Program Files");
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &hCv) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hCv, L"ProgramFilesDir", NULL, &dwType, (LPBYTE)szDirValue, &cb) == ERROR_SUCCESS &&
            dwType == REG_SZ && cb >= sizeof(WCHAR))
        {
            szDirValue[cb / sizeof(WCHAR)] = 0;
            StringCchCopyW(szRoot, MAX_PATH - 32, szDirValue);
        }
        RegCloseKey(hCv);
    }
}

// The package that starts PackageFamilyName!AppId: of the staged packages of the family that have the application
// and are registered for the calling user, the one with the highest version (the first one enumerated on a tie).
static BOOL FindBestPackagedApp(HKEY hPackages, LPCWSTR szFamily, LPCWSTR pszApp,
                                LPWSTR szBestExe, LPWSTR szBestDir, LPWSTR szBestPkg)
{
    WCHAR szName[256];
    ULONGLONG qwBest = 0;
    BOOL fFound = FALSE;

    for (DWORD i = 0; RegEnumKeyW(hPackages, i, szName, _countof(szName)) == ERROR_SUCCESS; i++)
    {
        HKEY hPkg, hApp;
        WCHAR szValue[MAX_PATH], szExe[MAX_PATH], szDir[MAX_PATH];
        DWORD dwState = 0, cb = sizeof(dwState), dwType;
        ULONGLONG qwVersion = 0;

        if (!IsPlainName(szName, 200) || RegOpenKeyExW(hPackages, szName, 0, KEY_READ, &hPkg) != ERROR_SUCCESS)
            continue;
        cb = sizeof(dwState);
        if (RegQueryValueExW(hPkg, L"State", NULL, &dwType, (LPBYTE)&dwState, &cb) == ERROR_SUCCESS &&
            dwType == REG_DWORD && dwState == APPX_PKG_STAGED &&
            GetRegString(hPkg, L"Family", szValue, _countof(szValue)) && !lstrcmpiW(szValue, szFamily) &&
            // a UWP application has no key below Applications
            RegOpenKeyExW(hPkg, L"Applications", 0, KEY_READ, &hApp) == ERROR_SUCCESS)
        {
            HKEY hOne;
            if (RegOpenKeyExW(hApp, pszApp, 0, KEY_QUERY_VALUE, &hOne) == ERROR_SUCCESS)
            {
                cb = sizeof(qwVersion);
                if (RegQueryValueExW(hPkg, L"Version", NULL, &dwType, (LPBYTE)&qwVersion, &cb) != ERROR_SUCCESS ||
                    dwType != REG_QWORD)
                    qwVersion = 0;
                if (GetRegString(hOne, L"Executable", szExe, _countof(szExe)) && IsPlainRelativePath(szExe) &&
                    GetRegString(hPkg, L"Directory", szDir, _countof(szDir)) && IsPlainName(szDir, 200) &&
                    (!fFound || qwVersion > qwBest) &&
                    // registered for this user: the service's own record of the calling user
                    IsRegisteredForUser(szName) == ERROR_SUCCESS)
                {
                    fFound = TRUE;
                    qwBest = qwVersion;
                    StringCchCopyW(szBestExe, MAX_PATH, szExe);
                    StringCchCopyW(szBestDir, MAX_PATH, szDir);
                    StringCchCopyW(szBestPkg, 256, szName);
                }
                RegCloseKey(hOne);
            }
            RegCloseKey(hApp);
        }
        RegCloseKey(hPkg);
    }
    return fFound;
}

// The applications folder and the start of an id Family!App: the machine record decides what an id is, not the shape of
// the name and not a shortcut that carries it.

// Is there a record of this package family in ANY state, for ANY user (staged, registered for someone else, being removed)?
// "No" is the answer only when the records could be read and none is of this family, or when there is no Packages key at all
// (nothing was ever staged). A record that cannot be read for the caller (access denied, a hive that does not answer) is not an
// absent record: the answer is then "yes", so the id goes to the packaged activation and gets its answer there.
BOOL SHELL_PackageFamilyKnown(LPCWSTR pszFamily)
{
    HKEY hPackages;
    WCHAR szName[256], szValue[MAX_PATH];
    BOOL fKnown = FALSE;
    LONG lRet = RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPX_STORE_PACKAGES, 0, KEY_READ | KEY_WOW64_64KEY, &hPackages);

    if (lRet == ERROR_FILE_NOT_FOUND)
        return FALSE;
    if (lRet != ERROR_SUCCESS)
        return TRUE;
    for (DWORD i = 0; !fKnown; i++)
    {
        HKEY hPkg;
        DWORD dwType, cb = sizeof(szValue) - sizeof(WCHAR);

        lRet = RegEnumKeyW(hPackages, i, szName, _countof(szName));
        if (lRet == ERROR_NO_MORE_ITEMS)
            break;
        if (lRet == ERROR_MORE_DATA)
            continue; // longer than any record name
        if (lRet != ERROR_SUCCESS)
        {
            fKnown = TRUE;
            break;
        }
        if (!IsPlainName(szName, 200))
            continue;
        lRet = RegOpenKeyExW(hPackages, szName, 0, KEY_QUERY_VALUE, &hPkg);
        if (lRet == ERROR_FILE_NOT_FOUND)
            continue; // removed while we look
        if (lRet != ERROR_SUCCESS)
        {
            fKnown = TRUE;
            break;
        }
        lRet = RegQueryValueExW(hPkg, L"Family", NULL, &dwType, (LPBYTE)szValue, &cb);
        if (lRet == ERROR_SUCCESS && dwType == REG_SZ)
        {
            szValue[cb / sizeof(WCHAR)] = 0;
            fKnown = !lstrcmpiW(szValue, pszFamily);
        }
        else if (lRet != ERROR_FILE_NOT_FOUND && lRet != ERROR_MORE_DATA)
        {
            fKnown = TRUE; // the record cannot be read: not an absent record
        }
        RegCloseKey(hPkg);
    }
    RegCloseKey(hPackages);
    return fKnown;
}

// An id of the form Family!App whose family has a package record is a packaged id: only the packaged activation starts it.
BOOL SHELL_IsPackagedId(LPCWSTR pszId)
{
    WCHAR szFamily[256];
    LPCWSTR pszBang = pszId ? wcschr(pszId, L'!') : NULL;

    if (!pszBang || pszBang == pszId || !pszBang[1] || pszBang - pszId >= (int)_countof(szFamily))
        return FALSE;
    StringCchCopyNW(szFamily, _countof(szFamily), pszId, pszBang - pszId);
    return SHELL_PackageFamilyKnown(szFamily);
}

// Would the packaged activation start this id for the calling user (staged package of the family with the application,
// registered for the user)? Nothing is started.
BOOL SHELL_PackagedIdStartable(LPCWSTR pszId)
{
    WCHAR szFamily[256], szExe[MAX_PATH], szDir[MAX_PATH], szPkg[256];
    LPCWSTR pszBang = pszId ? wcschr(pszId, L'!') : NULL;
    HKEY hPackages;
    BOOL fFound;

    if (!pszBang || pszBang == pszId || pszBang - pszId >= (int)_countof(szFamily) || !IsPlainName(pszBang + 1, 128))
        return FALSE;
    StringCchCopyNW(szFamily, _countof(szFamily), pszId, pszBang - pszId);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPX_STORE_PACKAGES, 0, KEY_READ | KEY_WOW64_64KEY, &hPackages) != ERROR_SUCCESS)
        return FALSE;
    fFound = FindBestPackagedApp(hPackages, szFamily, pszBang + 1, szExe, szDir, szPkg);
    RegCloseKey(hPackages);
    return fFound;
}

// \\?\C:\x -> C:\x, \\?\UNC\s\x -> \\s\x, \??\C:\x -> C:\x, \\localhost\C$\x (and the machine's own name, 127.0.0.1) -> C:\x.
// Other \\?\ forms (GLOBALROOT, Volume{guid}) are kept as they are.
static void CanonicalPrefix(LPWSTR psz)
{
    if (!_wcsnicmp(psz, L"\\\\?\\UNC\\", 8))
    {
        MoveMemory(psz + 2, psz + 8, (wcslen(psz + 8) + 1) * sizeof(WCHAR));
        psz[0] = psz[1] = L'\\';
    }
    else if ((!_wcsnicmp(psz, L"\\\\?\\", 4) || !_wcsnicmp(psz, L"\\??\\", 4)) && iswalpha(psz[4]) && psz[5] == L':' &&
             (!psz[6] || psz[6] == L'\\'))
    {
        MoveMemory(psz, psz + 4, (wcslen(psz + 4) + 1) * sizeof(WCHAR));
    }
    if (psz[0] == L'\\' && psz[1] == L'\\')
    {
        WCHAR szServer[MAX_COMPUTERNAME_LENGTH + 2], szMe[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD cchMe = _countof(szMe);
        LPWSTR pEnd = wcschr(psz + 2, L'\\');

        if (pEnd && (size_t)(pEnd - (psz + 2)) < _countof(szServer) && iswalpha(pEnd[1]) && pEnd[2] == L'$' && (!pEnd[3] || pEnd[3] == L'\\'))
        {
            StringCchCopyNW(szServer, _countof(szServer), psz + 2, pEnd - (psz + 2));
            if (!_wcsicmp(szServer, L"localhost") || !wcscmp(szServer, L"127.0.0.1") ||
                (GetComputerNameW(szMe, &cchMe) && !_wcsicmp(szServer, szMe)))
            {
                WCHAR chDrive = pEnd[1];
                LPWSTR pRest = pEnd + 3;

                psz[0] = chDrive;
                psz[1] = L':';
                MoveMemory(psz + 2, pRest, (wcslen(pRest) + 1) * sizeof(WCHAR));
            }
        }
    }
}

extern "C" BOOL WINAPI SetThreadErrorMode(DWORD dwNewMode, LPDWORD lpOldMode);

static BOOL IsDriveLetterPath(LPCWSTR psz)
{
    return iswalpha(psz[0]) && psz[1] == L':' && (!psz[2] || psz[2] == L'\\');
}

// The \\?\ and \\.\ forms that name an object or a volume other than by a drive letter or a share: \\?\GLOBALROOT\..., \\?\Volume{guid}\...,
// \\.\... and \??\ with anything else. Such a path is not opened (it may be a pipe or a device): see SHELL_IsUnderPackageStore.
static BOOL IsDeviceNamespacePath(LPCWSTR psz)
{
    return (psz[0] == L'\\' && (psz[1] == L'\\' || psz[1] == L'?') && (psz[2] == L'?' || psz[2] == L'.') && psz[3] == L'\\') &&
           _wcsnicmp(psz, L"\\\\?\\UNC\\", 8) != 0;
}

// The final path of an existing file or directory (junctions, symbolic links, subst drives and shares followed), canonical form.
// 0: not there, 1: Out has the final path, 2: it is there and its final path is not known. The path is a drive-letter path (a pipe, a share of
// another machine or an empty removable drive is not touched: a failed critical-error is an error code, not a message box).
static int FinalPathOf(LPCWSTR pszPath, LPWSTR pszOut, DWORD cchOut)
{
    DWORD dwOldMode;
    HANDLE hFile;
    DWORD cch;

    if (!IsDriveLetterPath(pszPath))
        return 0;
    {
        WCHAR szRootDir[4] = { pszPath[0], L':', L'\\', 0 };
        UINT uType = GetDriveTypeW(szRootDir);
        if (uType == DRIVE_REMOTE || uType == DRIVE_NO_ROOT_DIR || uType == DRIVE_UNKNOWN)
            return 0;
    }
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &dwOldMode);
    hFile = CreateFileW(pszPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        DWORD err = GetLastError();
        SetThreadErrorMode(dwOldMode, NULL);
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME || err == ERROR_BAD_NETPATH ||
                err == ERROR_NOT_READY || err == ERROR_INVALID_DRIVE) ? 0 : 2;
    }
    cch = GetFinalPathNameByHandleW(hFile, pszOut, cchOut, VOLUME_NAME_DOS);
    CloseHandle(hFile);
    SetThreadErrorMode(dwOldMode, NULL);
    if (!cch || cch >= cchOut)
        return 2;
    CanonicalPrefix(pszOut);
    return 1;
}

static BOOL IsBelow(LPCWSTR pszPath, LPCWSTR pszStore, size_t cchStore)
{
    return !_wcsnicmp(pszPath, pszStore, cchStore);
}

// Does this path lie below the package store (the machine's Program Files\WindowsApps)? The path is the raw string of a
// shortcut: environment strings, an extended-length or UNC prefix, "..", forward slashes, a short name, and for a target that
// exists a junction, a subst drive or a share of the local volume are all looked through. A path that cannot be made
// canonical is not trusted: the answer is yes.
BOOL SHELL_IsUnderPackageStore(LPCWSTR pszPath)
{
    WCHAR szRoot[MAX_PATH], szStore[MAX_PATH], szExp[MAX_PATH * 2], szFull[MAX_PATH * 2], szLong[MAX_PATH * 2], szFinal[MAX_PATH * 2];
    WCHAR szStoreFinal[MAX_PATH * 2];
    size_t cch;
    DWORD dw;
    int iFinal;

    if (!pszPath || !*pszPath)
        return FALSE;
    GetPackageRoot(szRoot);
    if (FAILED(StringCchPrintfW(szStore, _countof(szStore), L"%s\\WindowsApps\\", szRoot)))
        return TRUE;
    cch = wcslen(szStore);
    dw = ExpandEnvironmentStringsW(pszPath, szExp, _countof(szExp));
    if (!dw || dw > _countof(szExp))
        return TRUE;
    CanonicalPrefix(szExp);
    dw = GetFullPathNameW(szExp, _countof(szFull), szFull, NULL);
    if (!dw || dw >= _countof(szFull))
        return TRUE;
    CanonicalPrefix(szFull);
    // \\?\GLOBALROOT, \\?\Volume{guid}, \\.\: the object namespace is not opened here and not trusted
    if (IsDeviceNamespacePath(szFull) || IsDeviceNamespacePath(szExp))
        return TRUE;
    if (IsBelow(szFull, szStore, cch))
        return TRUE;
    // the long form of a short name
    dw = GetLongPathNameW(szFull, szLong, _countof(szLong));
    if (dw && dw < _countof(szLong) && IsBelow(szLong, szStore, cch))
        return TRUE;
    // an existing target: where the file really is
    iFinal = FinalPathOf(szFull, szFinal, _countof(szFinal));
    if (iFinal == 2)
        return TRUE;
    if (iFinal == 1)
    {
        if (IsBelow(szFinal, szStore, cch))
            return TRUE;
        // the store directory itself may be reached through a link or a drive substitution
        szStore[cch - 1] = 0;
        if (FinalPathOf(szStore, szStoreFinal, _countof(szStoreFinal)) == 1 && SUCCEEDED(StringCchCatW(szStoreFinal, _countof(szStoreFinal), L"\\")) &&
            IsBelow(szFinal, szStoreFinal, wcslen(szStoreFinal)))
            return TRUE;
    }
    return FALSE;
}

// The applications of the packages that are staged and registered for the calling user, for the applications
// folder: callback(ctx, "PackageFamilyName!AppId", display name, full path of the executable); FALSE stops.
BOOL SHELL32_EnumPackagedApps(BOOL (*pfnCallback)(PVOID, LPCWSTR, LPCWSTR, LPCWSTR), PVOID pCtx)
{
    HKEY hPackages;
    WCHAR szRoot[MAX_PATH], szName[256];
    BOOL fCont = TRUE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPX_STORE_PACKAGES, 0, KEY_READ | KEY_WOW64_64KEY, &hPackages) != ERROR_SUCCESS)
        return TRUE;
    GetPackageRoot(szRoot);
    for (DWORD i = 0; fCont && RegEnumKeyW(hPackages, i, szName, _countof(szName)) == ERROR_SUCCESS; i++)
    {
        HKEY hPkg, hApps;
        WCHAR szFamily[256], szDir[MAX_PATH];
        DWORD dwState = 0, cb = sizeof(dwState), dwType;

        if (!IsPlainName(szName, 200) || RegOpenKeyExW(hPackages, szName, 0, KEY_READ, &hPkg) != ERROR_SUCCESS)
            continue;
        if (RegQueryValueExW(hPkg, L"State", NULL, &dwType, (LPBYTE)&dwState, &cb) == ERROR_SUCCESS &&
            dwType == REG_DWORD && dwState == APPX_PKG_STAGED &&
            GetRegString(hPkg, L"Family", szFamily, _countof(szFamily)) && IsPlainName(szFamily, 100) &&
            GetRegString(hPkg, L"Directory", szDir, _countof(szDir)) && IsPlainName(szDir, 200) &&
            RegOpenKeyExW(hPkg, L"Applications", 0, KEY_READ, &hApps) == ERROR_SUCCESS)
        {
            WCHAR szApp[256];
            BOOL fRegistered = FALSE, fChecked = FALSE;
            for (DWORD j = 0; fCont && RegEnumKeyW(hApps, j, szApp, _countof(szApp)) == ERROR_SUCCESS; j++)
            {
                HKEY hOne;
                WCHAR szExe[MAX_PATH], szTitle[256], szId[400], szPath[MAX_PATH], szBestExe[MAX_PATH], szBestDir[MAX_PATH], szBestPkg[256];
                DWORD dwListed = 1, cbListed = sizeof(dwListed), dwListType;
                if (!IsPlainName(szApp, 128) || RegOpenKeyExW(hApps, szApp, 0, KEY_QUERY_VALUE, &hOne) != ERROR_SUCCESS)
                    continue;
                // a UWP application has no Executable: not a program, not listed
                if (GetRegString(hOne, L"Executable", szExe, _countof(szExe)) && IsPlainRelativePath(szExe))
                {
                    // AppListEntry "none": the manifest keeps the application out of the app list. It is still started by its id.
                    if (RegQueryValueExW(hOne, L"AppListEntry", NULL, &dwListType, (LPBYTE)&dwListed, &cbListed) != ERROR_SUCCESS ||
                        dwListType != REG_DWORD)
                        dwListed = 1;
                    if (!fChecked)
                    {
                        fChecked = TRUE;
                        fRegistered = IsRegisteredForUser(szName) == ERROR_SUCCESS;
                    }
                    if (!GetRegString(hOne, L"DisplayName", szTitle, _countof(szTitle)) || !szTitle[0])
                        StringCchCopyW(szTitle, _countof(szTitle), szApp);
                    // one item per application: the version the activation of the id starts
                    if (dwListed && fRegistered &&
                        FindBestPackagedApp(hPackages, szFamily, szApp, szBestExe, szBestDir, szBestPkg) && !lstrcmpW(szBestPkg, szName) &&
                        SUCCEEDED(StringCchPrintfW(szId, _countof(szId), L"%s!%s", szFamily, szApp)) &&
                        SUCCEEDED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\WindowsApps\\%s\\%s", szRoot, szDir, szExe)))
                        fCont = pfnCallback(pCtx, szId, szTitle, szPath);
                }
                RegCloseKey(hOne);
            }
            RegCloseKey(hApps);
        }
        RegCloseKey(hPkg);
    }
    RegCloseKey(hPackages);
    return fCont;
}

// Starts the application PackageFamilyName!ApplicationId of an installed package that is registered
// for the calling user. ACTIVATION_ERR_NOT_REGISTERED: no such application for this user.
HRESULT SHELL_ActivatePackagedApp(LPCWSTR pszAumid, LPCWSTR pszArguments, HANDLE *phProcess)
{
    WCHAR szFamily[256], szBestExe[MAX_PATH], szBestDir[MAX_PATH], szBestPkg[256];
    HKEY hPackages = NULL;
    BOOL fFound = FALSE;
    HRESULT hr = ACTIVATION_ERR_NOT_REGISTERED;
    DWORD dwShellPid;

    if (phProcess)
        *phProcess = NULL;

    LPCWSTR pszBang = wcschr(pszAumid, L'!');
    if (!pszBang || pszBang == pszAumid || pszBang - pszAumid >= (int)_countof(szFamily))
        return hr;
    LPCWSTR pszApp = pszBang + 1;
    if (!IsPlainName(pszApp, 128))
        return hr;
    StringCchCopyNW(szFamily, _countof(szFamily), pszAumid, pszBang - pszAumid);

    // who starts it: this process, or the running shell with its own token
    ACTIVATION_ROUTE Route = GetActivationRoute(&dwShellPid);
    if (Route == ROUTE_REFUSE)
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    if (Route == ROUTE_SHELL)
        return ForwardToShell(dwShellPid, pszAumid, pszArguments);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, APPX_STORE_PACKAGES, 0, KEY_READ | KEY_WOW64_64KEY, &hPackages) != ERROR_SUCCESS)
        return hr;

    fFound = FindBestPackagedApp(hPackages, szFamily, pszApp, szBestExe, szBestDir, szBestPkg);
    RegCloseKey(hPackages);
    if (!fFound)
        return hr;

    WCHAR szRoot[MAX_PATH], szPath[MAX_PATH], szWork[MAX_PATH];
    GetPackageRoot(szRoot);
    if (FAILED(StringCchPrintfW(szWork, _countof(szWork), L"%s\\WindowsApps\\%s", szRoot, szBestDir)) ||
        FAILED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", szWork, szBestExe)))
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);

    CStringW strCmd;
    strCmd.Format(L"\"%s\"", szPath);
    if (pszArguments && *pszArguments)
    {
        strCmd += L" ";
        strCmd += pszArguments;
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    // This process's token, which the route above found to be no more than the shell's: a program that asks for
    // elevation is not started by this call
    if (!CreateProcessW(szPath, strCmd.GetBuffer(), NULL, NULL, FALSE, 0, NULL, szWork, &si, &pi))
        return HRESULT_FROM_WIN32(GetLastError());
    CloseHandle(pi.hThread);
    if (phProcess)
        *phProcess = pi.hProcess;
    else
        CloseHandle(pi.hProcess);
    return S_OK;
}

CApplicationActivationManager::CApplicationActivationManager()
{
}

CApplicationActivationManager::~CApplicationActivationManager()
{
}

STDMETHODIMP
CApplicationActivationManager::ActivateApplication(LPCWSTR pszAppUserModelId, LPCWSTR pszArguments,
                                                   ACTIVATEOPTIONS options, DWORD *pdwProcessId)
{
    TRACE("(%p)->(%s, %s, %x, %p)\n", this, debugstr_w(pszAppUserModelId), debugstr_w(pszArguments),
          options, pdwProcessId);

    if (!pszAppUserModelId || !pdwProcessId)
        return E_INVALIDARG;
    *pdwProcessId = 0;

    if (lstrcmpiW(pszAppUserModelId, s_szSettingsAumid))
    {
        HANDLE hProcess;
        HRESULT hrApp = SHELL_ActivatePackagedApp(pszAppUserModelId, pszArguments, &hProcess);
        if (SUCCEEDED(hrApp) && hProcess)
        {
            *pdwProcessId = GetProcessId(hProcess);
            CloseHandle(hProcess);
        }
        return hrApp;
    }

    // Only the "Default apps" pages have something behind them (the browser chooser).
    LPCWSTR pszUri = L"ms-settings:";
    if (pszArguments && !StrCmpNIW(pszArguments, L"page=SettingsPageAppsDefaults", 29))
        pszUri = L"ms-settings:defaultapps";

    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = pszUri;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei))
    {
        DWORD dwError = GetLastError();
        ERR("ShellExecuteEx(%s) failed %lu\n", debugstr_w(pszUri), dwError);
        return HRESULT_FROM_WIN32(dwError ? dwError : ERROR_GEN_FAILURE);
    }
    if (sei.hProcess)
    {
        *pdwProcessId = GetProcessId(sei.hProcess);
        CloseHandle(sei.hProcess);
    }
    return S_OK;
}

STDMETHODIMP
CApplicationActivationManager::ActivateForFile(LPCWSTR pszAppUserModelId, IShellItemArray *pItemArray,
                                               LPCWSTR pszVerb, DWORD *pdwProcessId)
{
    FIXME("(%p)->(%s, %p, %s, %p) stub\n", this, debugstr_w(pszAppUserModelId), pItemArray,
          debugstr_w(pszVerb), pdwProcessId);
    if (pdwProcessId)
        *pdwProcessId = 0;
    return ACTIVATION_ERR_NOT_REGISTERED;
}

STDMETHODIMP
CApplicationActivationManager::ActivateForProtocol(LPCWSTR pszAppUserModelId, IShellItemArray *pItemArray,
                                                   DWORD *pdwProcessId)
{
    FIXME("(%p)->(%s, %p, %p) stub\n", this, debugstr_w(pszAppUserModelId), pItemArray, pdwProcessId);
    if (pdwProcessId)
        *pdwProcessId = 0;
    return ACTIVATION_ERR_NOT_REGISTERED;
}
