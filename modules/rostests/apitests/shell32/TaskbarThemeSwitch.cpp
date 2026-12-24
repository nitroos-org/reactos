/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test that the taskbar is sized again when the visual style is switched in a running session
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The frame of the themed taskbar differs from that of the classic one. After switching to a style and back the
 * buttons must still fit, and each look must have the same size as the last time. The toolbar of the task band must
 * also keep a font that exists: with a deleted one it measures its labels wrongly and the taskbar can grow to half
 * of the screen.
 *
 * Switching styles writes the appearance settings of the user. The test saves them and puts them back.
 */

#include "shelltest.h"
#include <commctrl.h>
#include <shlwapi.h>

typedef HRESULT (WINAPI *PFN_SETSYSTEMVISUALSTYLE)(PCWSTR, PCWSTR, PCWSTR, UINT);
typedef BOOL (WINAPI *PFN_ISTHEMEACTIVE)(void);
typedef HRESULT (WINAPI *PFN_GETCURRENTTHEMENAME)(LPWSTR, int, LPWSTR, int, LPWSTR, int);

typedef struct
{
    RECT Window;
    RECT Client;
    INT ButtonHeight;
} TRAYSIZE;

/* An entry of the handle table that GDI shares with every process */
typedef struct
{
    PVOID KernelData;
    DWORD ProcessId;
    USHORT FullUnique;
    UCHAR ObjectType;
    UCHAR Flags;
    PVOID UserData;
} GDI_ENTRY;

typedef GDI_ENTRY * (WINAPI *PFN_GDIQUERYTABLE)(void);

/* The keys of the current user that switching the visual style writes to */
static const PCWSTR s_Keys[] =
{
    L"Control Panel\\Colors",
    L"Control Panel\\Desktop",
    L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
};

#define BACKUP_KEY L"Software\\shell32_apitest_TaskbarThemeSwitch"
#define COLOR_COUNT (COLOR_MENUBAR + 1)

typedef struct
{
    BOOL bThemed;
    WCHAR szStyle[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH];
    NONCLIENTMETRICSW Metrics;
    LOGFONTW IconFont;
    COLORREF Colors[COLOR_COUNT];
    BOOL bKeyExisted[_countof(s_Keys)];
} APPEARANCE;

static PFN_SETSYSTEMVISUALSTYLE pSetSystemVisualStyle;
static PFN_ISTHEMEACTIVE pIsThemeActive;
static PFN_GETCURRENTTHEMENAME pGetCurrentThemeName;

/* GDI of this process does not say anything about an object of another one, the table does */
static void CheckToolbarFont(HWND hwndToolbar)
{
    PFN_GDIQUERYTABLE pGdiQueryTable;
    GDI_ENTRY *pTable, *pEntry;
    DWORD dwProcessId = 0;
    BOOL bWow64 = FALSE;
    ULONG_PTR Font;

    IsWow64Process(GetCurrentProcess(), &bWow64);
    pGdiQueryTable = (PFN_GDIQUERYTABLE)GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "GdiQueryTable");
    pTable = (!bWow64 && pGdiQueryTable) ? pGdiQueryTable() : NULL;
    if (!pTable)
    {
        skip("No handle table to look into\n");
        return;
    }

    Font = (ULONG_PTR)SendMessageW(hwndToolbar, WM_GETFONT, 0, 0);
    if (!Font)
        return;

    GetWindowThreadProcessId(hwndToolbar, &dwProcessId);
    pEntry = &pTable[LOWORD(Font)];
    /* A stock font belongs to no process */
    ok(pEntry->FullUnique == HIWORD(Font) && ((pEntry->ProcessId & ~1) == dwProcessId || !(pEntry->ProcessId & ~1)),
       "The font %p of the toolbar has been deleted (entry: 0x%x, process %lu)\n",
       (PVOID)Font, pEntry->FullUnique, pEntry->ProcessId);
}

/* Returns whether the value of this name is in the key with this type and data */
static BOOL HasValue(HKEY hKey, PCWSTR pszName, DWORD dwType, const BYTE *pData, DWORD cbData)
{
    static BYTE Other[0x4000];
    DWORD dwOtherType, cbOther = sizeof(Other);

    return RegQueryValueExW(hKey, pszName, NULL, &dwOtherType, Other, &cbOther) == ERROR_SUCCESS &&
           dwOtherType == dwType && cbOther == cbData && !memcmp(Other, pData, cbData);
}

/*
 * Makes the values and subkeys of hDst those of hSrc, without deleting a key that stays.
 * With bCompareOnly nothing is written. Returns FALSE if the two differed and could not be, or were not, made equal.
 */
static BOOL SyncKey(HKEY hSrc, HKEY hDst, BOOL bCompareOnly)
{
    static BYTE Data[0x4000];
    WCHAR szName[512];
    DWORD i, cchName, cbData, dwType;
    HKEY hSrcSub, hDstSub;
    BOOL bResult = TRUE;
    LONG error;

    /* Values and subkeys that the source does not have, from the end as deleting renumbers */
    if (RegQueryInfoKeyW(hDst, NULL, NULL, NULL, NULL, NULL, NULL, &i, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
        return FALSE;
    while (i--)
    {
        cchName = _countof(szName);
        if (RegEnumValueW(hDst, i, szName, &cchName, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
            RegQueryValueExW(hSrc, szName, NULL, NULL, NULL, NULL) == ERROR_FILE_NOT_FOUND)
        {
            if (bCompareOnly || RegDeleteValueW(hDst, szName) != ERROR_SUCCESS)
                bResult = FALSE;
        }
    }
    if (RegQueryInfoKeyW(hDst, NULL, NULL, NULL, &i, NULL, NULL, NULL, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
        return FALSE;
    while (i--)
    {
        cchName = _countof(szName);
        if (RegEnumKeyExW(hDst, i, szName, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            continue;
        if (RegOpenKeyExW(hSrc, szName, 0, KEY_READ, &hSrcSub) == ERROR_SUCCESS)
            RegCloseKey(hSrcSub);
        else if (bCompareOnly || SHDeleteKeyW(hDst, szName) != ERROR_SUCCESS)
            bResult = FALSE;
    }

    for (i = 0; ; i++)
    {
        cchName = _countof(szName);
        cbData = sizeof(Data);
        error = RegEnumValueW(hSrc, i, szName, &cchName, NULL, &dwType, Data, &cbData);
        if (error != ERROR_SUCCESS)
            break;
        if (HasValue(hDst, szName, dwType, Data, cbData))
            continue;
        if (bCompareOnly || RegSetValueExW(hDst, szName, 0, dwType, Data, cbData) != ERROR_SUCCESS)
            bResult = FALSE;
    }
    if (error != ERROR_NO_MORE_ITEMS)
        bResult = FALSE;

    for (i = 0; ; i++)
    {
        cchName = _countof(szName);
        error = RegEnumKeyExW(hSrc, i, szName, &cchName, NULL, NULL, NULL, NULL);
        if (error != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(hSrc, szName, 0, KEY_READ, &hSrcSub) != ERROR_SUCCESS)
        {
            bResult = FALSE;
            continue;
        }
        if (bCompareOnly)
            error = RegOpenKeyExW(hDst, szName, 0, KEY_READ, &hDstSub);
        else
            error = RegCreateKeyExW(hDst, szName, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hDstSub, NULL);
        if (error == ERROR_SUCCESS)
        {
            if (!SyncKey(hSrcSub, hDstSub, bCompareOnly))
                bResult = FALSE;
            RegCloseKey(hDstSub);
        }
        else
        {
            bResult = FALSE;
        }
        RegCloseKey(hSrcSub);
    }
    if (error != ERROR_NO_MORE_ITEMS)
        bResult = FALSE;

    return bResult;
}

static BOOL SaveAppearance(APPEARANCE *pSaved)
{
    HKEY hBackup, hKey, hCopy;
    WCHAR szIndex[16];
    BOOL bResult = TRUE;
    INT i;

    ZeroMemory(pSaved, sizeof(*pSaved));
    pSaved->bThemed = pIsThemeActive();
    if (pSaved->bThemed &&
        FAILED(pGetCurrentThemeName(pSaved->szStyle, MAX_PATH, pSaved->szColor, MAX_PATH, pSaved->szSize, MAX_PATH)))
    {
        return FALSE;
    }

    pSaved->Metrics.cbSize = sizeof(pSaved->Metrics);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(pSaved->Metrics), &pSaved->Metrics, 0) ||
        !SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(pSaved->IconFont), &pSaved->IconFont, 0))
    {
        return FALSE;
    }
    for (i = 0; i < COLOR_COUNT; i++)
        pSaved->Colors[i] = GetSysColor(i);

    SHDeleteKeyW(HKEY_CURRENT_USER, BACKUP_KEY);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, BACKUP_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hBackup, NULL))
        return FALSE;
    for (i = 0; i < (INT)_countof(s_Keys); i++)
    {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, s_Keys[i], 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            continue;
        pSaved->bKeyExisted[i] = TRUE;
        wsprintfW(szIndex, L"%d", i);
        if (RegCreateKeyExW(hBackup, szIndex, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hCopy, NULL) == ERROR_SUCCESS)
        {
            if (!SyncKey(hKey, hCopy, FALSE))
                bResult = FALSE;
            RegCloseKey(hCopy);
        }
        else
        {
            bResult = FALSE;
        }
        RegCloseKey(hKey);
    }
    RegCloseKey(hBackup);
    return bResult;
}

/* Puts the saved keys back, or with bCompareOnly tells whether they are as saved */
static void RestoreKeys(const APPEARANCE *pSaved, BOOL bCompareOnly)
{
    HKEY hKey, hCopy;
    WCHAR szCopy[MAX_PATH];
    INT i;

    for (i = 0; i < (INT)_countof(s_Keys); i++)
    {
        if (!pSaved->bKeyExisted[i])
        {
            if (!bCompareOnly)
                SHDeleteKeyW(HKEY_CURRENT_USER, s_Keys[i]);
            continue;
        }

        wsprintfW(szCopy, BACKUP_KEY L"\\%d", i);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, szCopy, 0, KEY_READ, &hCopy) != ERROR_SUCCESS)
        {
            ok(0, "The copy of %s is gone\n", wine_dbgstr_w(s_Keys[i]));
            continue;
        }
        if (RegCreateKeyExW(HKEY_CURRENT_USER, s_Keys[i], 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) == ERROR_SUCCESS)
        {
            BOOL bSame = SyncKey(hCopy, hKey, bCompareOnly);
            ok(bSame, "%s is not %s\n", wine_dbgstr_w(s_Keys[i]), bCompareOnly ? "as it was" : "restored");
            RegCloseKey(hKey);
        }
        else
        {
            ok(0, "Could not open %s\n", wine_dbgstr_w(s_Keys[i]));
        }
        RegCloseKey(hCopy);
    }
}

static BOOL CALLBACK FindToolbarProc(HWND hwnd, LPARAM lParam)
{
    WCHAR szClass[64];

    if (!GetClassNameW(hwnd, szClass, _countof(szClass)) || wcscmp(szClass, L"MSTaskSwWClass"))
        return TRUE;

    *(HWND *)lParam = FindWindowExW(hwnd, NULL, L"ToolbarWindow32", NULL);
    return !*(HWND *)lParam;
}

static void Pump(DWORD dwMilliseconds)
{
    MSG msg;
    DWORD dwStart = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    } while (GetTickCount() - dwStart < dwMilliseconds);
}

static void GetTraySize(HWND hwndTray, HWND hwndToolbar, TRAYSIZE *pSize)
{
    GetWindowRect(hwndTray, &pSize->Window);
    GetClientRect(hwndTray, &pSize->Client);
    pSize->ButtonHeight = HIWORD(SendMessageW(hwndToolbar, TB_GETBUTTONSIZE, 0, 0));
}

static BOOL IsTaskbarThemed(HWND hwndTray)
{
    return (GetWindowLongW(hwndTray, GWL_STYLE) & WS_THICKFRAME) == 0;
}

/* Waits until the taskbar has the frame of the wanted look and its size stays the same for half a second */
static void WaitForTaskbar(HWND hwndTray, HWND hwndToolbar, BOOL bThemed)
{
    DWORD dwStart = GetTickCount(), dwSince = dwStart;
    TRAYSIZE Last, Now;

    GetTraySize(hwndTray, hwndToolbar, &Last);
    while (GetTickCount() - dwStart < 15000)
    {
        Pump(100);
        GetTraySize(hwndTray, hwndToolbar, &Now);
        if (IsTaskbarThemed(hwndTray) != bThemed || !EqualRect(&Now.Window, &Last.Window) ||
            !EqualRect(&Now.Client, &Last.Client) || Now.ButtonHeight != Last.ButtonHeight)
        {
            Last = Now;
            dwSince = GetTickCount();
        }
        else if (GetTickCount() - dwSince >= 500)
        {
            return;
        }
    }
    trace("The taskbar did not settle\n");
}

/*
 * The Themes page of the display settings also sends the metrics of the new look to all windows. Without
 * SPIF_UPDATEINIFILE nothing is written.
 */
static void SendMetrics(void)
{
    NONCLIENTMETRICSW Metrics = { sizeof(Metrics) };

    ok(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0) &&
       SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, SPIF_SENDCHANGE),
       "Could not send the metrics: %lu\n", GetLastError());
}

static void RestoreAppearance(APPEARANCE *pSaved, HWND hwndTray, HWND hwndToolbar)
{
    INT Elements[COLOR_COUNT], i;
    NONCLIENTMETRICSW Metrics = { sizeof(Metrics) };
    HRESULT hr;

    if (pSaved->bThemed)
        hr = pSetSystemVisualStyle(pSaved->szStyle, pSaved->szColor, pSaved->szSize, 0);
    else
        hr = pSetSystemVisualStyle(NULL, NULL, NULL, 0);
    ok(hr == S_OK, "Could not restore the visual style: 0x%lx\n", hr);

    for (i = 0; i < COLOR_COUNT; i++)
        Elements[i] = i;
    ok(SetSysColors(COLOR_COUNT, Elements, pSaved->Colors), "SetSysColors failed: %lu\n", GetLastError());
    ok(SystemParametersInfoW(SPI_SETICONTITLELOGFONT, sizeof(pSaved->IconFont), &pSaved->IconFont, 0),
       "Could not restore the icon font: %lu\n", GetLastError());
    ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(pSaved->Metrics), &pSaved->Metrics, SPIF_SENDCHANGE),
       "Could not restore the metrics: %lu\n", GetLastError());
    WaitForTaskbar(hwndTray, hwndToolbar, pSaved->bThemed);

    /* The keys last: what was done above writes to them */
    RestoreKeys(pSaved, FALSE);

    RestoreKeys(pSaved, TRUE);
    ok(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0) &&
       !memcmp(&Metrics, &pSaved->Metrics, sizeof(Metrics)), "The metrics are not as they were\n");
    for (i = 0; i < COLOR_COUNT; i++)
    {
        ok(GetSysColor(i) == pSaved->Colors[i], "Color %d is 0x%lx, was 0x%lx\n",
           i, GetSysColor(i), pSaved->Colors[i]);
    }
    SHDeleteKeyW(HKEY_CURRENT_USER, BACKUP_KEY);
}

static void Measure(HWND hwndTray, HWND hwndToolbar, TRAYSIZE *pSize)
{
    GetTraySize(hwndTray, hwndToolbar, pSize);
    trace("theme %d: taskbar %s, client %ld x %ld, button %d, %d buttons\n",
          IsTaskbarThemed(hwndTray), wine_dbgstr_rect(&pSize->Window), pSize->Client.right, pSize->Client.bottom,
          pSize->ButtonHeight, (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0));
    CheckToolbarFont(hwndToolbar);
}

START_TEST(TaskbarThemeSwitch)
{
    WCHAR szStyle[MAX_PATH];
    HWND hwndTray, hwndToolbar = NULL, hwnd;
    TRAYSIZE Start, End, Classic[2], Themed[2];
    static APPEARANCE Saved;
    HMODULE hUxTheme;
    DWORD dwStart;
    HRESULT hr;
    INT i;

    hwndTray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (hwndTray)
        EnumChildWindows(hwndTray, FindToolbarProc, (LPARAM)&hwndToolbar);
    if (!hwndToolbar)
    {
        skip("No taskbar\n");
        return;
    }

    GetWindowsDirectoryW(szStyle, _countof(szStyle));
    wcscat(szStyle, L"\\Resources\\Themes\\Lautus\\lautus.msstyles");
    hUxTheme = LoadLibraryW(L"uxtheme.dll");
    pSetSystemVisualStyle = (PFN_SETSYSTEMVISUALSTYLE)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(65));
    pIsThemeActive = (PFN_ISTHEMEACTIVE)GetProcAddress(hUxTheme, "IsThemeActive");
    pGetCurrentThemeName = (PFN_GETCURRENTTHEMENAME)GetProcAddress(hUxTheme, "GetCurrentThemeName");
    if (GetFileAttributesW(szStyle) == INVALID_FILE_ATTRIBUTES || !pSetSystemVisualStyle)
    {
        skip("No Lautus style\n");
        FreeLibrary(hUxTheme);
        return;
    }

    /* The theme hooks reach a process through its first window */
    hwnd = CreateWindowExW(0, L"static", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    Pump(100);

    GetTraySize(hwndTray, hwndToolbar, &Start);
    if (!SaveAppearance(&Saved))
    {
        skip("Could not save the appearance settings\n");
        goto done;
    }

    hr = pSetSystemVisualStyle(NULL, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
    WaitForTaskbar(hwndTray, hwndToolbar, FALSE);

    for (i = 0; i < 2; i++)
    {
        /* A style cannot be set before the hooks are there */
        dwStart = GetTickCount();
        while ((hr = pSetSystemVisualStyle(szStyle, NULL, NULL, 0)) == E_FAIL && GetTickCount() - dwStart < 10000)
            Pump(100);
        ok(hr == S_OK, "SetSystemVisualStyle(Lautus) returned 0x%lx\n", hr);
        SendMetrics();
        WaitForTaskbar(hwndTray, hwndToolbar, TRUE);
        Measure(hwndTray, hwndToolbar, &Themed[i]);

        /* Back to classic: once as a program restoring it does, without new metrics, once as the Themes page does */
        hr = pSetSystemVisualStyle(NULL, NULL, NULL, 0);
        ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
        if (i == 1)
            SendMetrics();
        WaitForTaskbar(hwndTray, hwndToolbar, FALSE);
        Measure(hwndTray, hwndToolbar, &Classic[i]);
    }

    for (i = 0; i < 2; i++)
    {
        ok(Themed[i].Client.bottom >= Themed[i].ButtonHeight,
           "round %d, Lautus: %ld pixels of room for buttons of %d\n", i, Themed[i].Client.bottom, Themed[i].ButtonHeight);
        ok(Classic[i].Client.bottom >= Classic[i].ButtonHeight,
           "round %d, classic: %ld pixels of room for buttons of %d\n", i, Classic[i].Client.bottom, Classic[i].ButtonHeight);
    }
    ok(EqualRect(&Themed[0].Window, &Themed[1].Window), "Lautus: the taskbar went from %s to %s\n",
       wine_dbgstr_rect(&Themed[0].Window), wine_dbgstr_rect(&Themed[1].Window));
    ok(EqualRect(&Classic[0].Window, &Classic[1].Window), "classic: the taskbar went from %s to %s\n",
       wine_dbgstr_rect(&Classic[0].Window), wine_dbgstr_rect(&Classic[1].Window));

    RestoreAppearance(&Saved, hwndTray, hwndToolbar);
    GetTraySize(hwndTray, hwndToolbar, &End);
    ok(EqualRect(&Start.Window, &End.Window), "The taskbar was at %s, is at %s\n",
       wine_dbgstr_rect(&Start.Window), wine_dbgstr_rect(&End.Window));

done:
    if (hwnd)
        DestroyWindow(hwnd);
    FreeLibrary(hUxTheme);
}
