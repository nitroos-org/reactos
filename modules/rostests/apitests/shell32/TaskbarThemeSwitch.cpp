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
 */

#include "shelltest.h"
#include <commctrl.h>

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

/* What the Themes page of the display settings does; without a file it selects the classic look */
static void ActivateStyle(PCWSTR pszStyle)
{
    WCHAR szCmd[2 * MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    wsprintfW(szCmd, L"rundll32.exe shell32.dll,Control_RunDLL desk.cpl,,2 /Action:ActivateMSTheme%s%s",
              pszStyle ? L" /file:" : L"", pszStyle ? pszStyle : L"");
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }
    /* It tells all windows of the new metrics, ours included: keep reading messages */
    DWORD dwStart = GetTickCount(), dwWait = WAIT_TIMEOUT;
    while (dwWait != WAIT_OBJECT_0 && GetTickCount() - dwStart < 30000)
    {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 500, QS_ALLINPUT);
        dwWait = WaitForSingleObject(pi.hProcess, 0);
    }
    ok(dwWait == WAIT_OBJECT_0, "The display settings did not end\n");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static void Measure(HWND hwndTray,HWND hwndToolbar, TRAYSIZE *pSize)
{
    GetWindowRect(hwndTray, &pSize->Window);
    GetClientRect(hwndTray, &pSize->Client);
    pSize->ButtonHeight = HIWORD(SendMessageW(hwndToolbar, TB_GETBUTTONSIZE, 0, 0));
    trace("theme %d: taskbar %s, client %ld x %ld, button %d, %d buttons\n",
          (GetWindowLongW(hwndTray, GWL_STYLE) & WS_THICKFRAME) == 0, wine_dbgstr_rect(&pSize->Window),
          pSize->Client.right, pSize->Client.bottom, pSize->ButtonHeight,
          (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0));
    CheckToolbarFont(hwndToolbar);
}

START_TEST(TaskbarThemeSwitch)
{
    PFN_SETSYSTEMVISUALSTYLE pSetSystemVisualStyle;
    PFN_ISTHEMEACTIVE pIsThemeActive;
    PFN_GETCURRENTTHEMENAME pGetCurrentThemeName;
    WCHAR szStyle[MAX_PATH], szOld[MAX_PATH] = L"", szColor[MAX_PATH] = L"", szSize[MAX_PATH] = L"";
    HWND hwndTray, hwndToolbar = NULL, hwnd;
    TRAYSIZE Classic[2], Themed[2];
    HMODULE hUxTheme;
    BOOL bWasActive;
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
    Pump(2000);

    bWasActive = pIsThemeActive();
    if (bWasActive)
        pGetCurrentThemeName(szOld, _countof(szOld), szColor, _countof(szColor), szSize, _countof(szSize));

    hr = pSetSystemVisualStyle(NULL, NULL, NULL, 0);
    ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
    Pump(2000);

    for (i = 0; i < 2; i++)
    {
        ActivateStyle(szStyle);
        Pump(3000);
        Measure(hwndTray, hwndToolbar, &Themed[i]);

        /* Back to classic: once as a program restoring it does, without new metrics, once through the Themes page */
        if (i == 0)
        {
            hr = pSetSystemVisualStyle(NULL, NULL, NULL, 0);
            ok(hr == S_OK, "SetSystemVisualStyle(NULL) returned 0x%lx\n", hr);
        }
        else
        {
            ActivateStyle(NULL);
        }
        Pump(3000);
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

    if (bWasActive && szOld[0])
        pSetSystemVisualStyle(szOld, szColor, szSize, 0);
    if (hwnd)
        DestroyWindow(hwnd);
    FreeLibrary(hUxTheme);
}
