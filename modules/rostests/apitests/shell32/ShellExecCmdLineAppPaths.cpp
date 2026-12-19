/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecCmdLine (SHELL32.265) with the flags of the Run box: a name that App Paths knows, with an argument
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The Run box (RunFileDlg) tries ShellExecCmdLine(SECL_ALLOW_NONEXE | SECL_NO_UI) first. For "name argument" with a
 * name registered under App Paths it returned ERROR_FILE_NOT_FOUND and the box then gave the whole text to
 * ShellExecuteEx as a file name ("The filename, directory name, or volume label syntax is incorrect").
 * Windows behaviour of every row below is ASSUMED (documented: App Paths is consulted by ShellExecute); it was not
 * measured by this lane. VERIFY ON ORACLE: see WINDOWS-ROWS-NEEDED-PYRUN.md.
 */

#include "shelltest.h"
#include <shlwapi.h>
#include <stdio.h>

#define SECL_NO_UI          0x2
#define SECL_ALLOW_NONEXE   0x20

typedef HRESULT (WINAPI *SHELLEXECCMDLINE)(HWND, LPCWSTR, LPCWSTR, int, LPVOID, DWORD);

static const WCHAR s_KeyName[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\ShExecAppPathsTest.exe";

static BOOL
WaitForFile(PCWSTR Path)
{
    int i;

    for (i = 0; i < 100; i++)
    {
        if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

START_TEST(ShellExecCmdLineAppPaths)
{
    SHELLEXECCMDLINE pShellExecCmdLine;
    WCHAR Cmd[MAX_PATH], Marker[MAX_PATH], Line[2 * MAX_PATH];
    HKEY hKey;
    HRESULT hr;
    LONG Error;

    pShellExecCmdLine = (SHELLEXECCMDLINE)GetProcAddress(GetModuleHandleW(L"shell32.dll"), (LPCSTR)(INT_PTR)265);
    if (!pShellExecCmdLine)
    {
        skip("ShellExecCmdLine is not found\n");
        return;
    }

    GetSystemDirectoryW(Cmd, _countof(Cmd));
    PathAppendW(Cmd, L"cmd.exe");
    GetTempPathW(_countof(Marker), Marker);
    PathAppendW(Marker, L"ShExecAppPathsTest.marker");
    DeleteFileW(Marker);

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, s_KeyName, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("Cannot create the App Paths key (error %lu)\n", Error);
        return;
    }
    RegSetValueExW(hKey, NULL, 0, REG_SZ, (const BYTE *)Cmd, (lstrlenW(Cmd) + 1) * sizeof(WCHAR));
    RegCloseKey(hKey);

    /* name and an argument: the program runs with the argument */
    wsprintfW(Line, L"ShExecAppPathsTest /c echo ran> \"%s\"", Marker);
    hr = pShellExecCmdLine(NULL, Line, NULL, SW_HIDE, NULL, SECL_NO_UI | SECL_ALLOW_NONEXE);
    ok(hr == S_OK, "name with an argument: hr 0x%08lx\n", hr);
    ok(WaitForFile(Marker), "the program did not run with the argument\n");
    DeleteFileW(Marker);

    /* name.exe and an argument */
    wsprintfW(Line, L"ShExecAppPathsTest.exe /c echo ran> \"%s\"", Marker);
    hr = pShellExecCmdLine(NULL, Line, NULL, SW_HIDE, NULL, SECL_NO_UI | SECL_ALLOW_NONEXE);
    ok(hr == S_OK, "name.exe with an argument: hr 0x%08lx\n", hr);
    ok(WaitForFile(Marker), "the program did not run with the argument (name.exe)\n");
    DeleteFileW(Marker);

    /* a name that nothing knows is still a missing file */
    hr = pShellExecCmdLine(NULL, L"ShExecNoSuchAppPathsName /c exit", NULL, SW_HIDE, NULL,
                           SECL_NO_UI | SECL_ALLOW_NONEXE);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "unknown name: hr 0x%08lx\n", hr);

    RegDeleteKeyW(HKEY_LOCAL_MACHINE, s_KeyName);
    DeleteFileW(Marker);
}
