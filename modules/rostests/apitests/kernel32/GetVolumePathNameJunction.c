/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetVolumePathNameW for paths below a junction to a directory of the same volume
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 with a junction (mklink /j) and a directory symbolic link made in the temporary
 * folder: every path through them, existing or not, a wildcard or a relative path, gives the drive root of
 * the path ("C:\"). It succeeds and leaves GetLastError() at 234 (also on Windows, so that is not tested).
 */

#include "precomp.h"
#include <strsafe.h>

static void RunHidden(PCWSTR pszCmd)
{
    WCHAR szCmd[1024];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    StringCchCopyW(szCmd, _countof(szCmd), pszCmd);
    if (CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 30000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

static BOOL IsLink(PCWSTR pszPath)
{
    DWORD dwAttr = GetFileAttributesW(pszPath);

    return dwAttr != INVALID_FILE_ATTRIBUTES && (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT);
}

static void Check(PCWSTR pszRoot, PCWSTR pszLabel, PCWSTR pszPath)
{
    WCHAR szOut[MAX_PATH] = L"#";
    BOOL bRet = GetVolumePathNameW(pszPath, szOut, _countof(szOut));

    ok(bRet, "%ls: failed, error %lu\n", pszLabel, GetLastError());
    ok(!lstrcmpiW(szOut, pszRoot), "%ls: '%ls', expected '%ls'\n", pszLabel, szOut, pszRoot);
}

START_TEST(GetVolumePathNameJunction)
{
    WCHAR szTemp[MAX_PATH], szBase[MAX_PATH], szPath[MAX_PATH], szCmd[1024], szRoot[4], szOld[MAX_PATH];
    static const PCWSTR s_Tails[] =
    {
        L"\\real\\f.txt", L"\\jn", L"\\jn\\f.txt", L"\\jn\\nomatch", L"\\jn\\nomatch*.zzz", L"\\jn\\sub\\x"
    };
    UINT i;
    DWORD cch = GetTempPathW(_countof(szTemp), szTemp);

    if (!cch || cch >= _countof(szTemp) - 40 || szTemp[1] != L':')
    {
        skip("the temporary folder is not on a drive letter: %ls\n", szTemp);
        return;
    }
    szRoot[0] = szTemp[0]; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;
    StringCchPrintfW(szBase, _countof(szBase), L"%sgvpnjunction%lu", szTemp, GetCurrentProcessId());
    GetCurrentDirectoryW(_countof(szOld), szOld);

    StringCchPrintfW(szPath, _countof(szPath), L"%s", szBase);
    if (!CreateDirectoryW(szPath, NULL))
    {
        skip("cannot create %ls\n", szPath);
        return;
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real", szBase);
    CreateDirectoryW(szPath, NULL);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real\\f.txt", szBase);
    CloseHandle(CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mklink /j \"%s\\jn\" \"%s\\real\" >NUL", szBase, szBase);
    RunHidden(szCmd);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    if (!IsLink(szPath))
    {
        skip("cannot create a junction\n");
        goto done;
    }

    for (i = 0; i < _countof(s_Tails); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s%s", szBase, s_Tails[i]);
        Check(szRoot, s_Tails[i], szPath);
    }

    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    if (SetCurrentDirectoryW(szPath))
    {
        Check(szRoot, L"'.' in the junction", L".");
        Check(szRoot, L"'f.txt' in the junction", L"f.txt");
        SetCurrentDirectoryW(szOld);
    }

    /* The directory symbolic link, when this account may make one */
    StringCchPrintfW(szCmd, _countof(szCmd), L"cmd.exe /c mklink /d \"%s\\sl\" \"%s\\real\" >NUL", szBase, szBase);
    RunHidden(szCmd);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\sl\\nomatch", szBase);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\sl", szBase);
    if (IsLink(szCmd))
    {
        Check(szRoot, L"symlink \\sl\\nomatch", szPath);
        RemoveDirectoryW(szCmd);
    }
    else
        skip("cannot create a directory symbolic link\n");

done:
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\jn", szBase);
    RemoveDirectoryW(szPath);   /* the link itself, not its target */
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real\\f.txt", szBase);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\real", szBase);
    RemoveDirectoryW(szPath);
    RemoveDirectoryW(szBase);
}
