/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the name of the file that cmd.exe copy makes when the parts are joined into a directory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. COPY with parts joined by a plus sign (also with a wildcard in a part), and a
 * destination that is a directory, makes one file in that directory that has the name of the first part and
 * holds all the parts and a Ctrl+Z (the last byte). Without a destination the directory is the current one. Each
 * part is listed as it was typed, and the count is "1 file(s) copied.", as for any joined copy.
 */

#include "precomp.h"
#include <strsafe.h>

#define COPIED "        1 file(s) copied.\r\n"

static const struct
{
    PCSTR pszCommand;
    PCSTR pszCwd;       /* a directory of the test to run in, NULL for the test directory itself */
    PCSTR pszWantOut;
    PCSTR pszFile;      /* the file that must be there, relative to the test directory */
    DWORD cbFile;       /* and its size */
} s_Cases[] =
{
    { "copy fred+file* dir1", NULL, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "dir1\\fred", 38 },
    { "copy fred+file* dir1\\", NULL, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "dir1\\fred", 38 },
    { "copy file*+fred dir1", NULL, "file1\r\nfile2\r\nfile3\r\nfred\r\n" COPIED, "dir1\\file1", 38 },
    { "copy file1+file2 dir1", NULL, "file1\r\nfile2\r\n" COPIED, "dir1\\file1", 18 },
    { "copy file1+file2 dir1\\", NULL, "file1\r\nfile2\r\n" COPIED, "dir1\\file1", 18 },
    { "copy fred+file1+file2 dir1", NULL, "fred\r\nfile1\r\nfile2\r\n" COPIED, "dir1\\fred", 25 },
    { "copy file1+dir1\\x.txt dir1", NULL, "file1\r\ndir1\\x.txt\r\n" COPIED, "dir1\\file1", 12 },
    { "copy fred+file* dir1 /y", NULL, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "dir1\\fred", 38 },
    { "copy ..\\fred+..\\file*", "dir1", "..\\fred\r\n..\\file1\r\n..\\file2\r\n..\\file3\r\n" COPIED, "dir1\\fred", 38 },
    { "copy ..\\fr*+..\\file1", "dir1", "..\\fred\r\n..\\file1\r\n" COPIED, "dir1\\fred", 15 },
    { "copy fred+file* nodir", NULL, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "nodir", 38 },
    { "copy fred+file* .", NULL, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "fred", 38 },
    /* not joined: each file is a copy of its own */
    { "copy file* dir1", NULL, "file1\r\nfile2\r\nfile3\r\n        3 file(s) copied.\r\n", "dir1\\file3", 13 },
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
        { "file1", "11111\r\n" }, { "file2", "22222222\r\n" }, { "file3", "33333333333\r\n" },
        { "fred", "ddddd\r\n" }, { "dir1\\fred", "dddd\r\n" }, { "dir1\\x.txt", "xx\r\n" }
    };
    WCHAR szPath[MAX_PATH], szCmd[MAX_PATH * 2];
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", pszWork);
    RunCmd(pszComSpec, pszBase, szCmd);
    CreateDirectoryW(pszWork, NULL);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\dir1", pszWork);
    CreateDirectoryW(szPath, NULL);
    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Files[i].pszName);
        WriteText(szPath, Files[i].pszText);
    }
}

START_TEST(copyjoin)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[256], szCwd[MAX_PATH];
    CHAR *pOut, *pErr, szCommandA[256];
    DWORD cch, cbOut, cbErr, dwExit, i, cbFile;
    HANDLE h;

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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"copyjoin%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szWork, _countof(szWork), L"%s\\w", szBase);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchCopyA(szCommandA, sizeof(szCommandA), s_Cases[i].pszCommand);
        Prepare(szComSpec, szBase, szWork);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", szCommandA);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > \"%s\\so.bin\" 2> \"%s\\se.bin\"", szCommand, szBase, szBase);
        if (s_Cases[i].pszCwd)
            StringCchPrintfW(szCwd, _countof(szCwd), L"%s\\%S", szWork, s_Cases[i].pszCwd);
        else
            StringCchCopyW(szCwd, _countof(szCwd), szWork);
        dwExit = RunCmd(szComSpec, szCwd, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);

        ok(dwExit == 0, "%s: exit code %lu, wanted 0\n", szCommandA, dwExit);
        ok(cbOut == strlen(s_Cases[i].pszWantOut) && memcmp(pOut, s_Cases[i].pszWantOut, cbOut) == 0,
           "%s: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", szCommandA, cbOut, pOut, s_Cases[i].pszWantOut);
        ok(cbErr == 0, "%s: %lu bytes on the error stream\n", szCommandA, cbErr);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\%S", szWork, s_Cases[i].pszFile);
        h = CreateFileW(szFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
        {
            ok(0, "%s: %s is not there\n", szCommandA, s_Cases[i].pszFile);
            continue;
        }
        cbFile = GetFileSize(h, NULL);
        CloseHandle(h);
        ok(cbFile == s_Cases[i].cbFile, "%s: %s has %lu bytes, wanted %lu\n", szCommandA, s_Cases[i].pszFile, cbFile, s_Cases[i].cbFile);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
