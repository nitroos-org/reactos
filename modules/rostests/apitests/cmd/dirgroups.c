/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the footers of cmd.exe dir when it has several entries
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. Every entry has its heading. The entries that stand in one directory are a group, and
 * a group has one footer ("N File(s)  M bytes", with the sums of its entries), and a group that found nothing has
 * none. The line with the number of directories and the free space comes once, after the footer of the last group,
 * and not at all when the last group found nothing ("File Not Found" on the error stream, exit code 1). With /S the
 * total is said once, after the last entry. A single entry is as it always was. The test reads the output as a
 * list of the footer lines: "<n>F" for each "File(s)" line, "<n>D" for each "Dir(s)" line, "T" for "Total Files Listed".
 */

#include "precomp.h"
#include <strsafe.h>

#define FNF "File Not Found\r\n"

static const struct
{
    PCSTR pszCommand;
    DWORD dwExit;
    PCSTR pszWant;      /* the footers */
    PCSTR pszWantErr;
} s_Cases[] =
{
    { "dir a.txt", 0, "1F;0D;", "" },
    { "dir sub", 0, "2F;2D;", "" },
    { "dir a.txt b.txt", 0, "2F;0D;", "" },
    { "dir a.txt a.txt", 0, "2F;0D;", "" },
    { "dir a.txt nofile", 0, "1F;0D;", "" },
    { "dir nofile a.txt", 0, "1F;0D;", "" },
    { "dir nofile nofile2", 1, "", FNF },
    { "dir a.txt b.txt nofile c.txt", 0, "3F;0D;", "" },
    { "dir a.txt sub\\*.txt", 0, "1F;2F;0D;", "" },
    { "dir sub\\*.txt a.txt", 0, "2F;1F;0D;", "" },
    { "dir *.txt sub", 0, "3F;2F;2D;", "" },
    { "dir a.txt sub", 0, "1F;2F;2D;", "" },
    { "dir sub a.txt", 0, "2F;1F;0D;", "" },
    { "dir a.txt sub\\nofile", 1, "1F;", FNF },
    { "dir a.txt sub\\s.txt nofile.zzz", 1, "1F;1F;", FNF },
    { "dir sub\\s.txt sub\\nofile", 0, "1F;0D;", "" },
    { "dir /b a.txt b.txt", 0, "", "" },
    { "dir /s sub", 0, "2F;T;2F;2D;", "" },
    { "dir /s *.txt sub", 0, "3F;2F;2F;T;2F;2D;", "" },
};

static DWORD ReadAll(PCWSTR pszPath, PCHAR pBuf, DWORD cbBuf)
{
    DWORD cb = 0;
    HANDLE h = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return (DWORD)-1;
    if (!ReadFile(h, pBuf, cbBuf - 1, &cb, NULL))
        cb = 0;
    CloseHandle(h);
    pBuf[cb] = 0;
    return cb;
}

/* Runs "cmd.exe /d /c <command>" in pszDir; returns the exit code, which is the one of the command */
static DWORD RunCmd(PCWSTR pszComSpec, PCWSTR pszDir, PCWSTR pszCommand)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR szCmd[2048];
    DWORD dwExit = (DWORD)-1;

    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", pszComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, pszDir, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        return dwExit;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwExit;
}

static BOOL WriteText(PCWSTR pszPath, PCSTR pszText)
{
    DWORD dwWritten;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(h, pszText, (DWORD)strlen(pszText), &dwWritten, NULL);
    CloseHandle(h);
    return TRUE;
}

/* Puts the same files in the directory pszWork before each case */
static void Prepare(PCWSTR pszComSpec, PCWSTR pszBase, PCWSTR pszWork)
{
    static const struct { PCSTR pszName; PCSTR pszText; } Files[] =
    {
        { "a.txt", "a\r\n" }, { "b.txt", "bb\r\n" }, { "c.txt", "c\r\n" }, { "sub\\s.txt", "s\r\n" }, { "sub\\t.txt", "t\r\n" }
    };
    WCHAR szPath[MAX_PATH], szCmd[MAX_PATH * 2];
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", pszWork);
    RunCmd(pszComSpec, pszBase, szCmd);
    CreateDirectoryW(pszWork, NULL);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\sub", pszWork);
    CreateDirectoryW(szPath, NULL);
    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Files[i].pszName);
        WriteText(szPath, Files[i].pszText);
    }
}

/* The footers of an output as the list that the test wants */
static void Footers(PCSTR pszOut, PSTR pszList, SIZE_T cchList)
{
    CHAR szLine[256];
    SIZE_T cch = 0;

    pszList[0] = 0;
    while (*pszOut)
    {
        PCSTR pEnd = strchr(pszOut, '\n');
        SIZE_T cchLine = pEnd ? (SIZE_T)(pEnd - pszOut) : strlen(pszOut);
        PCSTR pFound;

        if (cchLine >= sizeof(szLine))
            cchLine = sizeof(szLine) - 1;
        memcpy(szLine, pszOut, cchLine);
        szLine[cchLine] = 0;
        if (strstr(szLine, "Total Files Listed"))
            StringCchCatA(pszList, cchList, "T;");
        else if ((pFound = strstr(szLine, "File(s)")) != NULL || (pFound = strstr(szLine, "Dir(s)")) != NULL)
        {
            CHAR sz[32];
            PCSTR p = szLine;

            while (*p == ' ')
                p++;
            cch = 0;
            while (*p >= '0' && *p <= '9' && cch < sizeof(sz) - 3)
                sz[cch++] = *p++;
            sz[cch++] = (*pFound == 'F') ? 'F' : 'D';
            sz[cch++] = ';';
            sz[cch] = 0;
            StringCchCatA(pszList, cchList, sz);
        }
        if (!pEnd)
            break;
        pszOut = pEnd + 1;
    }
}

START_TEST(dirgroups)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[512];
    CHAR *pOut, *pErr, szGot[256];
    DWORD cch, cbErr, dwExit, i;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"dirgroups%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 8192);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szWork, _countof(szWork), L"%s\\w", szBase);
    Prepare(szComSpec, szBase, szWork);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", s_Cases[i].pszCommand);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > \"%s\\so.bin\" 2> \"%s\\se.bin\"", szCommand, szBase, szBase);
        dwExit = RunCmd(szComSpec, szWork, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        ReadAll(szFile, pOut, 8192);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);
        Footers(pOut, szGot, sizeof(szGot));

        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", s_Cases[i].pszCommand, dwExit, s_Cases[i].dwExit);
        ok(strcmp(szGot, s_Cases[i].pszWant) == 0, "%s: footers \"%s\", wanted \"%s\"\n", s_Cases[i].pszCommand, szGot, s_Cases[i].pszWant);
        ok(cbErr == strlen(s_Cases[i].pszWantErr) && memcmp(pErr, s_Cases[i].pszWantErr, cbErr) == 0,
           "%s: error stream has %lu bytes \"%.60s\"\n", s_Cases[i].pszCommand, cbErr, pErr);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
