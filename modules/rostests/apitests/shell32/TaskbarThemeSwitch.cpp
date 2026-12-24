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
 * Switching styles writes the appearance settings of the user. The test saves them and puts them back. If it is
 * ended before it can, the next run puts the saved keys back first.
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
/* Written after the copy is whole: a bit for each key that existed, and COPY_COMPLETE */
#define BACKUP_MARK L"Complete"
#define COPY_COMPLETE 0x80000000
#define COLOR_COUNT (COLOR_MENUBAR + 1)

/* The whole test ends within ROW_LIMIT; after SWITCH_LIMIT no style is switched any more, only put back */
#define ROW_LIMIT 45000
#define SWITCH_LIMIT 40000
static DWORD s_dwStart;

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

/* Explorer may hang: never wait for the toolbar without a limit. Returns -1 if it did not answer. */
static LRESULT AskToolbar(HWND hwndToolbar, UINT uMsg)
{
    DWORD_PTR Result = 0;

    if (!SendMessageTimeoutW(hwndToolbar, uMsg, 0, 0, SMTO_ABORTIFHUNG, 1000, &Result))
        return -1;
    return (LRESULT)Result;
}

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

    Font = (ULONG_PTR)AskToolbar(hwndToolbar, WM_GETFONT);
    ok(Font != (ULONG_PTR)-1, "The toolbar did not answer\n");
    if (!Font || Font == (ULONG_PTR)-1)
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
    DWORD dwMark = COPY_COMPLETE;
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
        LONG error = RegOpenKeyExW(HKEY_CURRENT_USER, s_Keys[i], 0, KEY_READ, &hKey);
        if (error != ERROR_SUCCESS)
        {
            /* Only a key that is not there may be deleted afterwards */
            if (error != ERROR_FILE_NOT_FOUND)
                bResult = FALSE;
            continue;
        }
        pSaved->bKeyExisted[i] = TRUE;
        dwMark |= 1 << i;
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
    if (bResult && RegSetValueExW(hBackup, BACKUP_MARK, 0, REG_DWORD, (BYTE *)&dwMark, sizeof(dwMark)) != ERROR_SUCCESS)
        bResult = FALSE;
    RegCloseKey(hBackup);
    if (!bResult)
        SHDeleteKeyW(HKEY_CURRENT_USER, BACKUP_KEY);
    return bResult;
}

/* Puts the saved keys back, or with bCompareOnly tells whether they are as saved */
static BOOL RestoreKeys(const APPEARANCE *pSaved, BOOL bCompareOnly)
{
    HKEY hKey, hCopy;
    WCHAR szCopy[MAX_PATH];
    BOOL bResult = TRUE;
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
            bResult = FALSE;
            continue;
        }
        if (RegCreateKeyExW(HKEY_CURRENT_USER, s_Keys[i], 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) == ERROR_SUCCESS)
        {
            BOOL bSame = SyncKey(hCopy, hKey, bCompareOnly);
            ok(bSame, "%s is not %s\n", wine_dbgstr_w(s_Keys[i]), bCompareOnly ? "as it was" : "restored");
            if (!bSame)
                bResult = FALSE;
            RegCloseKey(hKey);
        }
        else
        {
            ok(0, "Could not open %s\n", wine_dbgstr_w(s_Keys[i]));
            bResult = FALSE;
        }
        RegCloseKey(hCopy);
    }
    return bResult;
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
    LRESULT ButtonSize = AskToolbar(hwndToolbar, TB_GETBUTTONSIZE);
    pSize->ButtonHeight = (ButtonSize == -1) ? -1 : HIWORD(ButtonSize);
}

static BOOL IsTaskbarThemed(HWND hwndTray)
{
    return (GetWindowLongW(hwndTray, GWL_STYLE) & WS_THICKFRAME) == 0;
}

/* Whether this much time of the whole test has passed */
static BOOL IsPast(DWORD dwLimit)
{
    return GetTickCount() - s_dwStart >= dwLimit;
}

/*
 * Waits until the taskbar has the frame of the wanted look and its size stays the same for half a second.
 * Returns FALSE if the test reached dwLimit first.
 */
static BOOL WaitForTaskbar(HWND hwndTray, HWND hwndToolbar, BOOL bThemed, DWORD dwLimit)
{
    DWORD dwStart = GetTickCount(), dwSince = dwStart;
    TRAYSIZE Last, Now;

    GetTraySize(hwndTray, hwndToolbar, &Last);
    while (GetTickCount() - dwStart < 15000)
    {
        if (IsPast(dwLimit))
            return FALSE;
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
            return TRUE;
        }
    }
    trace("The taskbar did not settle\n");
    return TRUE;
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
    WCHAR szStyle[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH];
    BOOL bKeys;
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
    WaitForTaskbar(hwndTray, hwndToolbar, pSaved->bThemed, ROW_LIMIT);

    /* The keys last: what was done above writes to them */
    RestoreKeys(pSaved, FALSE);

    bKeys = RestoreKeys(pSaved, TRUE);
    ok(pIsThemeActive() == pSaved->bThemed, "The style is %s\n", pSaved->bThemed ? "off" : "on");
    if (pSaved->bThemed)
    {
        hr = pGetCurrentThemeName(szStyle, MAX_PATH, szColor, MAX_PATH, szSize, MAX_PATH);
        ok(hr == S_OK && !_wcsicmp(szStyle, pSaved->szStyle) && !_wcsicmp(szColor, pSaved->szColor) &&
           !_wcsicmp(szSize, pSaved->szSize), "The style is %s, %s, %s (0x%lx)\n",
           wine_dbgstr_w(SUCCEEDED(hr) ? szStyle : L""), wine_dbgstr_w(SUCCEEDED(hr) ? szColor : L""),
           wine_dbgstr_w(SUCCEEDED(hr) ? szSize : L""), hr);
    }
    ok(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0) &&
       !memcmp(&Metrics, &pSaved->Metrics, sizeof(Metrics)), "The metrics are not as they were\n");
    for (i = 0; i < COLOR_COUNT; i++)
    {
        ok(GetSysColor(i) == pSaved->Colors[i], "Color %d is 0x%lx, was 0x%lx\n",
           i, GetSysColor(i), pSaved->Colors[i]);
    }
    /* If the keys differ, the next run tries again */
    if (bKeys)
        SHDeleteKeyW(HKEY_CURRENT_USER, BACKUP_KEY);
}

static void Measure(HWND hwndTray, HWND hwndToolbar, TRAYSIZE *pSize)
{
    GetTraySize(hwndTray, hwndToolbar, pSize);
    trace("theme %d: taskbar %s, client %ld x %ld, button %d, %d buttons\n",
          IsTaskbarThemed(hwndTray), wine_dbgstr_rect(&pSize->Window), pSize->Client.right, pSize->Client.bottom,
          pSize->ButtonHeight, (INT)AskToolbar(hwndToolbar, TB_BUTTONCOUNT));
    CheckToolbarFont(hwndToolbar);
}

/* Switches to the style of this file, or to classic without one. Returns FALSE if the test ran out of time. */
static BOOL SwitchLook(HWND hwndTray, HWND hwndToolbar, PCWSTR pszStyle, BOOL bSendMetrics)
{
    DWORD dwStart = GetTickCount();
    HRESULT hr;

    if (IsPast(SWITCH_LIMIT))
        return FALSE;

    /* A style cannot be set before the hooks are there */
    while ((hr = pSetSystemVisualStyle(pszStyle, NULL, NULL, 0)) == E_FAIL && pszStyle &&
           GetTickCount() - dwStart < 10000 && !IsPast(SWITCH_LIMIT))
    {
        Pump(100);
    }
    ok(hr == S_OK, "SetSystemVisualStyle(%s) returned 0x%lx\n", pszStyle ? "Lautus" : "NULL", hr);
    if (bSendMetrics)
        SendMetrics();
    return WaitForTaskbar(hwndTray, hwndToolbar, pszStyle != NULL, SWITCH_LIMIT);
}

/* Lautus and back to classic, twice */
static BOOL RunRounds(HWND hwndTray, HWND hwndToolbar, PCWSTR pszStyle, TRAYSIZE *pThemed, TRAYSIZE *pClassic)
{
    INT i;

    if (!SwitchLook(hwndTray, hwndToolbar, NULL, FALSE))
        return FALSE;

    for (i = 0; i < 2; i++)
    {
        if (!SwitchLook(hwndTray, hwndToolbar, pszStyle, TRUE))
            return FALSE;
        Measure(hwndTray, hwndToolbar, &pThemed[i]);

        /* Back to classic: once as a program restoring it does, without new metrics, once as the Themes page does */
        if (!SwitchLook(hwndTray, hwndToolbar, NULL, i == 1))
            return FALSE;
        Measure(hwndTray, hwndToolbar, &pClassic[i]);
    }
    return TRUE;
}

/* Switches to the look that the ThemeManager key describes: the screen may still show what an ended run left */
static void ShowLookOfKeys(HWND hwndTray, HWND hwndToolbar)
{
    static const PCWSTR pszKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager";
    WCHAR szActive[16] = L"0", szStyle[MAX_PATH] = L"", szColor[MAX_PATH] = L"", szSize[MAX_PATH] = L"";
    DWORD cb, dwStart = GetTickCount();
    BOOL bThemed;
    HRESULT hr;

    cb = sizeof(szActive);
    SHGetValueW(HKEY_CURRENT_USER, pszKey, L"ThemeActive", NULL, szActive, &cb);
    cb = sizeof(szStyle);
    SHGetValueW(HKEY_CURRENT_USER, pszKey, L"DllName", NULL, szStyle, &cb);
    cb = sizeof(szColor);
    SHGetValueW(HKEY_CURRENT_USER, pszKey, L"ColorName", NULL, szColor, &cb);
    cb = sizeof(szSize);
    SHGetValueW(HKEY_CURRENT_USER, pszKey, L"SizeName", NULL, szSize, &cb);
    bThemed = (szActive[0] == L'1' && szStyle[0]);

    while ((hr = pSetSystemVisualStyle(bThemed ? szStyle : NULL, bThemed ? szColor : NULL,
                                       bThemed ? szSize : NULL, 0)) == E_FAIL &&
           bThemed && GetTickCount() - dwStart < 10000 && !IsPast(SWITCH_LIMIT))
    {
        Pump(100);
    }
    ok(hr == S_OK, "Could not switch to the earlier look: 0x%lx\n", hr);
    SendMetrics();
    WaitForTaskbar(hwndTray, hwndToolbar, bThemed, SWITCH_LIMIT);
}

/*
 * A copy that is still there was left by a run that was ended before it could put the settings back: do that now.
 * A copy without the mark was never whole, and nothing was switched after it. Returns FALSE if the keys could not be
 * put back; the copy stays then.
 */
static BOOL RecoverEarlierRun(HWND hwndTray, HWND hwndToolbar)
{
    APPEARANCE Earlier;
    DWORD dwMark = 0, cbMark = sizeof(dwMark), dwType = 0;
    HKEY hBackup;
    INT i;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, BACKUP_KEY, 0, KEY_READ, &hBackup) != ERROR_SUCCESS)
        return TRUE;
    if (RegQueryValueExW(hBackup, BACKUP_MARK, NULL, &dwType, (BYTE *)&dwMark, &cbMark) != ERROR_SUCCESS ||
        dwType != REG_DWORD)
    {
        dwMark = 0;
    }
    RegCloseKey(hBackup);

    if (dwMark & COPY_COMPLETE)
    {
        trace("An earlier run did not finish: putting back the settings it saved\n");
        for (i = 0; i < (INT)_countof(s_Keys); i++)
            Earlier.bKeyExisted[i] = !!(dwMark & (1 << i));
        if (!RestoreKeys(&Earlier, FALSE))
            return FALSE;
        ShowLookOfKeys(hwndTray, hwndToolbar);
        /* Switching wrote to the keys again */
        if (!RestoreKeys(&Earlier, FALSE))
            return FALSE;
    }
    SHDeleteKeyW(HKEY_CURRENT_USER, BACKUP_KEY);
    return TRUE;
}

START_TEST(TaskbarThemeSwitch)
{
    WCHAR szStyle[MAX_PATH];
    HWND hwndTray, hwndToolbar = NULL, hwnd;
    TRAYSIZE Start, End, Classic[2], Themed[2];
    static APPEARANCE Saved;
    HMODULE hUxTheme;
    BOOL bFinished;
    INT i;

    s_dwStart = GetTickCount();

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

    if (!RecoverEarlierRun(hwndTray, hwndToolbar))
    {
        skip("The settings an earlier run saved could not be put back\n");
        goto done;
    }

    GetTraySize(hwndTray, hwndToolbar, &Start);
    if (!SaveAppearance(&Saved))
    {
        skip("Could not save the appearance settings\n");
        goto done;
    }

    bFinished = RunRounds(hwndTray, hwndToolbar, szStyle, Themed, Classic);
    ok(bFinished, "The taskbar did not follow the style switches within %d seconds\n", SWITCH_LIMIT / 1000);

    for (i = 0; bFinished && i < 2; i++)
    {
        ok(Themed[i].ButtonHeight > 0 && Themed[i].Client.bottom >= Themed[i].ButtonHeight,
           "round %d, Lautus: %ld pixels of room for buttons of %d\n", i, Themed[i].Client.bottom, Themed[i].ButtonHeight);
        ok(Classic[i].ButtonHeight > 0 && Classic[i].Client.bottom >= Classic[i].ButtonHeight,
           "round %d, classic: %ld pixels of room for buttons of %d\n", i, Classic[i].Client.bottom, Classic[i].ButtonHeight);
    }
    if (bFinished)
    {
        ok(EqualRect(&Themed[0].Window, &Themed[1].Window), "Lautus: the taskbar went from %s to %s\n",
           wine_dbgstr_rect(&Themed[0].Window), wine_dbgstr_rect(&Themed[1].Window));
        ok(EqualRect(&Classic[0].Window, &Classic[1].Window), "classic: the taskbar went from %s to %s\n",
           wine_dbgstr_rect(&Classic[0].Window), wine_dbgstr_rect(&Classic[1].Window));
    }

    RestoreAppearance(&Saved, hwndTray, hwndToolbar);
    if (bFinished)
    {
        GetTraySize(hwndTray, hwndToolbar, &End);
        ok(EqualRect(&Start.Window, &End.Window), "The taskbar was at %s, is at %s\n",
           wine_dbgstr_rect(&Start.Window), wine_dbgstr_rect(&End.Window));
    }

done:
    if (hwnd)
        DestroyWindow(hwnd);
    FreeLibrary(hUxTheme);
}
