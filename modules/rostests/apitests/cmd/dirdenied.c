/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe dir command: a search that fails names its error, not "File Not Found"
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * dir printed "File Not Found" whenever FindFirstFile failed, also for a directory the caller may not list.
 * Here the directory has a deny entry for everyone; dir must print the system text of the error. A pattern that
 * only matches nothing keeps the old text.
 */

#include "precomp.h"
#include <strsafe.h>
#include <sddl.h>

static WCHAR s_ComSpec[MAX_PATH];

/* Runs "cmd.exe /d /u /c dir <arg>" with its output (UTF-16) captured; returns the exit code (not checked here) */
static DWORD RunDir(PCWSTR pszArg, WCHAR *pszOut, DWORD cchOut)
{
    WCHAR szCmd[2048];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    DWORD dwExit = (DWORD)-1, cb, total = 0;
    BYTE buf[4096];

    pszOut[0] = 0;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return dwExit;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /u /c dir %s", s_ComSpec, pszArg);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return dwExit;
    }
    CloseHandle(hWrite);
    while (ReadFile(hRead, buf, sizeof(buf), &cb, NULL) && cb)
    {
        DWORD cch = cb / sizeof(WCHAR);
        if (total + cch < cchOut)
        {
            memcpy(pszOut + total, buf, cch * sizeof(WCHAR));
            total += cch;
        }
    }
    pszOut[total] = 0;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    return dwExit;
}

START_TEST(dirdenied)
{
    WCHAR szBase[MAX_PATH], szDir[MAX_PATH], szArg[MAX_PATH + 8], szOut[16384], szSystemText[512];
    PSECURITY_DESCRIPTOR pSd = NULL;
    DWORD cch;

    cch = GetEnvironmentVariableW(L"ComSpec", s_ComSpec, _countof(s_ComSpec));
    if (!cch || cch >= _countof(s_ComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szBase), szBase);
    if (!cch || cch >= _countof(szBase) - 40)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szDir, _countof(szDir), L"%scmddirdenied%lu", szBase, GetCurrentProcessId());
    if (!CreateDirectoryW(szDir, NULL))
    {
        skip("cannot create %ls, error %lu\n", szDir, GetLastError());
        return;
    }

    /* The system text of ERROR_ACCESS_DENIED as cmd formats it, without the line end */
    cch = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_ACCESS_DENIED,
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szSystemText, _countof(szSystemText), NULL);
    while (cch && (szSystemText[cch - 1] == L'\r' || szSystemText[cch - 1] == L'\n' || szSystemText[cch - 1] == L' '))
        szSystemText[--cch] = 0;
    ok(cch > 0, "no system text for ERROR_ACCESS_DENIED\n");

    /* A name that matches nothing in a directory that can be listed: the old text */
    StringCchPrintfW(szArg, _countof(szArg), L"\"%s\\nosuchfile.txt\"", szDir);
    RunDir(szArg, szOut, _countof(szOut));
    ok(wcsstr(szOut, L"File Not Found") != NULL, "no 'File Not Found' for a missing file: %ls\n", szOut);

    /* Nobody may list the directory */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:PAI(D;;0x1;;;WD)(D;;0x1;;;BA)(D;;0x1;;;SY)(A;;FA;;;WD)",
                                                               SDDL_REVISION_1, &pSd, NULL) ||
        !SetFileSecurityW(szDir, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, pSd))
    {
        skip("cannot deny the directory, error %lu\n", GetLastError());
    }
    else
    {
        WIN32_FIND_DATAW fd;
        HANDLE h;
        WCHAR szPat[MAX_PATH + 8];

        StringCchPrintfW(szPat, _countof(szPat), L"%s\\*", szDir);
        h = FindFirstFileW(szPat, &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            FindClose(h);
            skip("the directory can still be listed by this caller\n");
        }
        else
        {
            ok(GetLastError() == ERROR_ACCESS_DENIED, "FindFirstFile error %lu\n", GetLastError());
            StringCchPrintfW(szArg, _countof(szArg), L"\"%s\"", szDir);
            RunDir(szArg, szOut, _countof(szOut));
            ok(wcsstr(szOut, szSystemText) != NULL, "dir does not print '%ls': %ls\n", szSystemText, szOut);
            ok(wcsstr(szOut, L"File Not Found") == NULL, "dir says 'File Not Found' for a denied directory: %ls\n", szOut);
        }
    }

    /* Let the directory go */
    if (pSd)
    {
        LocalFree(pSd);
        pSd = NULL;
    }
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &pSd, NULL))
    {
        SetFileSecurityW(szDir, DACL_SECURITY_INFORMATION, pSd);
        LocalFree(pSd);
    }
    RemoveDirectoryW(szDir);
}
