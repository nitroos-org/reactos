/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecuteEx of the bare name powershell.exe with and without PowerShell 7
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"

/*
 * Programs start "powershell.exe" by that name alone. Where PowerShell 7 is installed, the name starts it; where it is
 * not, the call fails with ERROR_FILE_NOT_FOUND. Windows has a powershell.exe of its own, the test is skipped there.
 * It is skipped too where the name is another owner's (an App Paths entry that names another program), and where
 * PowerShell 7 was put there without the feature manager, which alone makes the entry.
 */
static BOOL InstalledByFeatureManager(void)
{
    WCHAR State[32];
    DWORD Size = sizeof(State), Type = 0;
    HKEY Key;
    BOOL Ret;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\OptionalFeatures\\powershell-7", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        return FALSE;
    Ret = RegQueryValueExW(Key, L"State", NULL, &Type, (LPBYTE)State, &Size) == ERROR_SUCCESS &&
          Type == REG_SZ && !wcsncmp(State, L"Enabled", 8);
    RegCloseKey(Key);
    return Ret;
}

START_TEST(ShellExecutePowerShellName)
{
    WCHAR Path[MAX_PATH], Entry[MAX_PATH] = L"";
    DWORD EntrySize = sizeof(Entry);
    LONG EntryError;
    BOOL Installed, Ret;
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    DWORD Error, ExitCode = 0;

    ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", Path, _countof(Path));
    if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
    {
        skip("this system has a powershell.exe\n");
        return;
    }

    /* the folder of the native programs, also for a 32-bit process of a 64-bit system */
    if (!GetEnvironmentVariableW(L"ProgramW6432", Path, _countof(Path)))
        GetEnvironmentVariableW(L"ProgramFiles", Path, _countof(Path));
    wcscat(Path, L"\\PowerShell\\7\\pwsh.exe");
    Installed = GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
    trace("PowerShell 7 %s\n", Installed ? "is installed" : "is not installed");

    EntryError = RegGetValueW(HKEY_LOCAL_MACHINE,
                              L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\powershell.exe", NULL,
                              RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, Entry, &EntrySize);
    if (EntryError != ERROR_FILE_NOT_FOUND &&
        (EntryError != ERROR_SUCCESS || !Installed || _wcsicmp(Entry, Path)))
    {
        skip("the name powershell.exe is another owner's\n");
        return;
    }
    if (Installed && EntryError != ERROR_SUCCESS && !InstalledByFeatureManager())
    {
        skip("PowerShell 7 was not installed by the feature manager\n");
        return;
    }

    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = L"powershell.exe";
    sei.lpParameters = L"-NoProfile -NonInteractive -Command \"exit 7\"";
    sei.nShow = SW_HIDE;
    SetLastError(0xdeadbeef);
    Ret = ShellExecuteExW(&sei);
    Error = GetLastError();

    if (!Installed)
    {
        ok(!Ret, "ShellExecuteExW succeeded\n");
        ok(Error == ERROR_FILE_NOT_FOUND, "error %lu\n", Error);
    }
    else
    {
        ok(Ret, "ShellExecuteExW failed, error %lu\n", Error);
        ok(sei.hProcess != NULL, "no process\n");
        if (sei.hProcess)
        {
            ok_long(WaitForSingleObject(sei.hProcess, 45000), WAIT_OBJECT_0);
            ok(GetExitCodeProcess(sei.hProcess, &ExitCode), "GetExitCodeProcess failed, %lu\n", GetLastError());
            ok_long(ExitCode, 7);
        }
    }

    if (sei.hProcess)
    {
        TerminateProcess(sei.hProcess, 1);
        CloseHandle(sei.hProcess);
    }
}
