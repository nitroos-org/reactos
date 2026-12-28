/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     iexplore.exe must not offer to install the HTML engine when it is installed
 * COPYRIGHT:   Copyright 2026 ReactOS contributors
 */

#include <apitest.h>
#include <shlwapi.h>
#include <strsafe.h>

/* The version of the engine the system uses; the same string as GECKO_VERSION of mshtml */
#define GECKO_KEY L"Software\\Wine\\MSHTML\\2.47.4"

typedef struct FIND_STATE
{
    UINT cDialogs;
} FIND_STATE;

static BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lParam)
{
    FIND_STATE *pState = (FIND_STATE *)lParam;
    WCHAR szTitle[64];

    if (IsWindowVisible(hwnd) && GetWindowTextW(hwnd, szTitle, ARRAYSIZE(szTitle)) &&
        wcsstr(szTitle, L"Gecko Installer"))
    {
        DWORD pid = 0;
        HANDLE hProcess;

        pState->cDialogs++;
        /* the dialog belongs to a helper process (rundll32) of the browser: remove it by its own process id */
        GetWindowThreadProcessId(hwnd, &pid);
        hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (hProcess)
        {
            TerminateProcess(hProcess, 0);
            CloseHandle(hProcess);
        }
    }
    return TRUE;
}

START_TEST(IexploreGecko)
{
    WCHAR szExe[MAX_PATH], szTemp[MAX_PATH], szCmd[MAX_PATH + 32];
    HKEY hKey = NULL;
    BOOL bCreatedKey = FALSE, bCreatedDir = FALSE, bWow64 = FALSE;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    FIND_STATE state = { 0 };
    LONG lError;
    DWORD dwStart;

    if (IsWow64Process(GetCurrentProcess(), &bWow64) && bWow64)
    {
        skip("a 32-bit program of a 64-bit system sees the other registry view\n");
        return;
    }
    if (!GetEnvironmentVariableW(L"ProgramFiles", szExe, ARRAYSIZE(szExe)))
    {
        skip("no ProgramFiles\n");
        return;
    }
    StringCchCatW(szExe, ARRAYSIZE(szExe), L"\\Internet Explorer\\iexplore.exe");
    if (GetFileAttributesW(szExe) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is not installed\n", szExe);
        return;
    }

    /* The browser finds the engine that Setup installed by its VERSION file in the system directory, without a registry
     * value. Without it the engine is registered under the version the system uses: either really (Features) or by this
     * test with an empty directory, which is all the browser looks at before it decides whether to offer the installer */
    szTemp[0] = UNICODE_NULL;
    GetSystemDirectoryW(szCmd, ARRAYSIZE(szCmd));
    StringCchCatW(szCmd, ARRAYSIZE(szCmd), L"\\gecko\\2.47.4\\wine_gecko\\VERSION");
    if (GetFileAttributesW(szCmd) != INVALID_FILE_ATTRIBUTES)
    {
        trace("the engine is in the system directory\n");
    }
    else if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, GECKO_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        RegCloseKey(hKey);
    }
    else
    {
        GetTempPathW(ARRAYSIZE(szTemp), szTemp);
        StringCchCatW(szTemp, ARRAYSIZE(szTemp), L"iexgecko.dir");
        bCreatedDir = CreateDirectoryW(szTemp, NULL);
        if (!bCreatedDir)
        {
            skip("cannot create %S, error %lu\n", szTemp, GetLastError());
            return;
        }
        lError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, GECKO_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
        if (lError != ERROR_SUCCESS)
        {
            skip("cannot register the engine, error %ld\n", lError);
            RemoveDirectoryW(szTemp);
            return;
        }
        bCreatedKey = TRUE;
        lError = RegSetValueExW(hKey, L"GeckoPath", 0, REG_SZ, (const BYTE *)szTemp, (lstrlenW(szTemp) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
        ok_long(lError, ERROR_SUCCESS);
    }

    StringCchPrintfW(szCmd, ARRAYSIZE(szCmd), L"\"%s\" about:blank", szExe);
    if (!CreateProcessW(szExe, szCmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("cannot start the browser, error %lu\n", GetLastError());
    }
    else
    {
        /* the offer comes up within a second or two of the start when it is going to come up */
        dwStart = GetTickCount();
        while (GetTickCount() - dwStart < 8000)
        {
            Sleep(250);
            EnumWindows(EnumProc, (LPARAM)&state);
            if (state.cDialogs)
                break;
        }
        ok(state.cDialogs == 0, "the browser offers to install an HTML engine that is installed (%u dialogs)\n", state.cDialogs);

        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    if (bCreatedKey)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, GECKO_KEY);
    if (bCreatedDir)
        RemoveDirectoryW(szTemp);
}
