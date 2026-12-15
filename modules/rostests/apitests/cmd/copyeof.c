/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe copy command: the ASCII mode (Ctrl+Z) of a joined copy, and a read-only destination
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. A joined copy (a+b, or a wildcard) is in ASCII mode unless told otherwise: a part
 * stops at a Ctrl+Z of its own, and the destination ends in one Ctrl+Z when its last part was in ASCII mode.
 * A /A or /B in front of the first file is for all of them, behind a file it is for that file and the ones that
 * follow, the destination included: it has the mode of the last /A or /B of the line, and gets the Ctrl+Z when it
 * is ASCII. A copy of a single file is binary, except with /A, which stops at a Ctrl+Z of the source and ends in
 * one when the destination is ASCII too. A joined copy into one of its own parts goes on with the other parts. A
 * read-only destination is not overwritten: "Access is denied." once, and "0 file(s) copied."; a hidden or system one
 * is not either, except by a joined copy and by a copy whose source is in ASCII mode; those keep its attributes.
 */

#include "precomp.h"
#include <strsafe.h>

#define A_TXT   "alpha 1\r\nalpha 2\r\n"
#define C_TXT   "gamma 1\r\ngamma 2\r\n"
#define Z_HEAD  "zeta 1\r\n"
#define Z_TXT   Z_HEAD "\x1a" "zeta 2\r\n"
#define EOFC    "\x1a"

static const struct
{
    PCSTR pszArgs;      /* the arguments of copy; '@' is where the destination goes, else it is put at the end */
    PCSTR pszWant;
    DWORD cbWant;
} s_Cases[] =
{
#define CASE(args, want) { args, want, sizeof(want) - 1 }
    CASE("a.txt+c.txt", A_TXT C_TXT EOFC),
    CASE("/b a.txt+c.txt", A_TXT C_TXT),
    CASE("/a a.txt+c.txt", A_TXT C_TXT EOFC),
    CASE("a.txt+c.txt /b", A_TXT C_TXT),
    CASE("/a a.txt", A_TXT EOFC),
    CASE("a.txt", A_TXT),
    CASE("z.txt", Z_TXT),
    CASE("/a z.txt", Z_HEAD EOFC),
    CASE("z.txt+c.txt", Z_HEAD C_TXT EOFC),
    CASE("/b z.txt+c.txt", Z_TXT C_TXT),
    CASE("a.txt+z.txt", A_TXT Z_HEAD EOFC),
    CASE("a.txt /a + c.txt /b", A_TXT C_TXT),
    CASE("a.txt /b + c.txt /a", A_TXT C_TXT EOFC),
    CASE("a.txt+a.txt+a.txt", A_TXT A_TXT A_TXT EOFC),
    CASE("z*.txt", Z_HEAD EOFC),
    CASE("a.txt @ /a", A_TXT),
    CASE("/b z.txt @ /a", Z_TXT),
    CASE("z.txt /a + c.txt /b", Z_HEAD C_TXT),
    CASE("z.txt /b + c.txt /a", Z_TXT C_TXT EOFC),
    CASE("z.txt+c.txt /b", Z_HEAD C_TXT),
    CASE("a.txt /b + z.txt", A_TXT Z_TXT),
    CASE("a.txt /a + z.txt /b + c.txt", A_TXT Z_TXT C_TXT),
    CASE("z.txt /a @ /b", Z_HEAD),
    CASE("/b a.txt+c.txt @ /a", A_TXT C_TXT EOFC),
    CASE("a.txt /a + z.txt /b + c.txt @ /a", A_TXT Z_TXT C_TXT EOFC),
    CASE("a.txt /a + c.txt /a @ /b", A_TXT C_TXT),
    CASE("/b z*.txt @ /a", Z_TXT EOFC),
#undef CASE
};

static BOOL WriteFileBytes(PCWSTR pszPath, PCSTR pData, DWORD cb)
{
    DWORD dwWritten;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(h, pData, cb, &dwWritten, NULL);
    CloseHandle(h);
    return TRUE;
}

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

/* Runs "cmd.exe /d /c <command>" in pszDir, StdOut and StdErr to one file; returns the exit code */
static DWORD RunCmd(PCWSTR pszComSpec, PCWSTR pszDir, PCWSTR pszCommand, PCWSTR pszCapture)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR szCmd[4096];
    HANDLE hOut = CreateFileW(pszCapture, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD dwExit = (DWORD)-1;

    if (hOut == INVALID_HANDLE_VALUE)
    {
        ok(0, "cannot create the capture file, error %lu\n", GetLastError());
        return dwExit;
    }
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", pszComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut;
    si.hStdError = hOut;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, pszDir, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        CloseHandle(hOut);
        return dwExit;
    }
    CloseHandle(hOut);
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwExit;
}

static PCSTR CountText(PCSTR pszText, PCSTR pszWhat, unsigned *pnCount)
{
    PCSTR p = pszText, pFirst = NULL;

    *pnCount = 0;
    while ((p = strstr(p, pszWhat)) != NULL)
    {
        if (!pFirst)
            pFirst = p;
        ++*pnCount;
        p += strlen(pszWhat);
    }
    return pFirst;
}

START_TEST(copyeof)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH], szCap[MAX_PATH], szComSpec[MAX_PATH], szOne[512];
    WCHAR szBatch[8192];
    CHAR *pBuf, szDest[32], szMsg[512];
    DWORD cch, cb, dwExit, i, k;
    unsigned nCount;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szDir), szDir);
    if (!cch || cch >= _countof(szDir) - 60)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szCap, _countof(szCap), L"%scopyeofC%lu", szDir, GetCurrentProcessId());
    StringCchPrintfW(szDir + cch, _countof(szDir) - cch, L"copyeof%lu", GetCurrentProcessId());
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pBuf || !CreateDirectoryW(szDir, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\a.txt", szDir);
    ok(WriteFileBytes(szFile, A_TXT, sizeof(A_TXT) - 1), "cannot write a.txt\n");
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\c.txt", szDir);
    ok(WriteFileBytes(szFile, C_TXT, sizeof(C_TXT) - 1), "cannot write c.txt\n");
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\z.txt", szDir);
    ok(WriteFileBytes(szFile, Z_TXT, sizeof(Z_TXT) - 1), "cannot write z.txt\n");

    /* All the copies in one command line; each one gets a destination of its own */
    szBatch[0] = 0;
    for (i = 0; i < _countof(s_Cases); i++)
    {
        PCSTR pAt = strchr(s_Cases[i].pszArgs, '@');

        if (pAt)
            StringCchPrintfW(szOne, _countof(szOne), L"copy /y %.*S d%lu.dat%S >nul", (int)(pAt - s_Cases[i].pszArgs),
                             s_Cases[i].pszArgs, i, pAt + 1);
        else
            StringCchPrintfW(szOne, _countof(szOne), L"copy /y %S d%lu.dat >nul", s_Cases[i].pszArgs, i);
        StringCchCatW(szBatch, _countof(szBatch), szOne);
        StringCchCatW(szBatch, _countof(szBatch), L" 2>&1 & ");
    }
    StringCchCatW(szBatch, _countof(szBatch), L"rem");
    /* A joined copy to a destination that is already there starts the file again */
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\d0.dat", szDir);
    ok(WriteFileBytes(szFile, "old old old old old old old old old old old old\r\n", 48), "cannot write d0.dat\n");
    dwExit = RunCmd(szComSpec, szDir, szBatch, szCap);
    ok(dwExit == 0, "the copies: exit code %lu\n", dwExit);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\d%lu.dat", szDir, i);
        cb = ReadAll(szFile, pBuf, 4096);
        StringCchPrintfA(szDest, sizeof(szDest), "d%lu.dat", i);
        StringCchPrintfA(szMsg, sizeof(szMsg), "copy %s", s_Cases[i].pszArgs);
        ok(cb == s_Cases[i].cbWant && memcmp(pBuf, s_Cases[i].pszWant, cb) == 0,
           "%s: %ld bytes, expected %lu\n", szMsg, (LONG)cb, s_Cases[i].cbWant);
    }

    /* A joined copy into its first part adds the others to it; into a later part it replaces that part */
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\s1.txt", szDir);
    ok(WriteFileBytes(szFile, A_TXT, sizeof(A_TXT) - 1), "cannot write s1.txt\n");
    RunCmd(szComSpec, szDir, L"copy /y /b s1.txt+c.txt+a.txt s1.txt >nul 2>&1", szCap);
    cb = ReadAll(szFile, pBuf, 4096);
    ok(cb == sizeof(A_TXT C_TXT A_TXT) - 1 && memcmp(pBuf, A_TXT C_TXT A_TXT, cb) == 0,
       "copy /b s1+c+a s1: %ld bytes, expected %lu\n", (LONG)cb, (DWORD)sizeof(A_TXT C_TXT A_TXT) - 1);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\s2.txt", szDir);
    ok(WriteFileBytes(szFile, Z_TXT, sizeof(Z_TXT) - 1), "cannot write s2.txt\n");
    RunCmd(szComSpec, szDir, L"copy /y /b a.txt+s2.txt+c.txt s2.txt >nul 2>&1", szCap);
    cb = ReadAll(szFile, pBuf, 4096);
    ok(cb == sizeof(A_TXT C_TXT) - 1 && memcmp(pBuf, A_TXT C_TXT, cb) == 0,
       "copy /b a+s2+c s2: %ld bytes, expected %lu\n", (LONG)cb, (DWORD)sizeof(A_TXT C_TXT) - 1);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\s1.txt", szDir);
    DeleteFileW(szFile);

    /* A destination that is read-only is never overwritten. One that is hidden or a system file is not either,
       unless the copy is a joined one or its source is read in ASCII mode; then the copy is made. Whatever
       happens, the attributes stay. (The matrix was measured on Windows 10: all the modes in front of and
       behind the source and the destination, with and without /Y.) */
    for (k = 0; k < 4; k++)
    {
        static const DWORD attrs[4] = { FILE_ATTRIBUTE_READONLY, FILE_ATTRIBUTE_HIDDEN, FILE_ATTRIBUTE_SYSTEM,
                                        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM };
        static const struct { PCWSTR pszCmd; PCSTR pszWant; DWORD cbWant; } hs[] =
        {
#define HS(cmd, want) { cmd, want, sizeof(want) - 1 }
            { L"copy /y a.txt ro.txt", NULL, 0 },
            { L"copy /b /y a.txt ro.txt", NULL, 0 },
            { L"copy /y a.txt /b ro.txt", NULL, 0 },
            { L"copy /y a.txt ro.txt /a", NULL, 0 },
            { L"copy /y a.txt ro.txt /b", NULL, 0 },
            { L"copy /a /y a.txt /b ro.txt", NULL, 0 },
            { L"copy a.txt ro.txt", NULL, 0 },
            HS(L"copy /a a.txt ro.txt", A_TXT EOFC),
            HS(L"copy a.txt+c.txt ro.txt", A_TXT C_TXT EOFC),
            HS(L"copy /a /y a.txt ro.txt", A_TXT EOFC),
            HS(L"copy /y a.txt /a ro.txt", A_TXT EOFC),
            HS(L"copy /a /y a.txt /a ro.txt", A_TXT EOFC),
            HS(L"copy /a /y a.txt ro.txt /b", A_TXT),
            HS(L"copy /y a.txt+c.txt ro.txt", A_TXT C_TXT EOFC),
            HS(L"copy /b /y a.txt+c.txt ro.txt", A_TXT C_TXT),
            HS(L"copy /y a.txt+c.txt /b ro.txt", A_TXT C_TXT),
            HS(L"copy /y a.txt+c.txt ro.txt /b", A_TXT C_TXT),
            HS(L"copy /a /y a.txt+c.txt /b ro.txt", A_TXT C_TXT),
#undef HS
        };

        for (i = 0; i < _countof(hs); i++)
        {
            BOOL bRefused = (k == 0) || hs[i].pszWant == NULL;
            PCWSTR pszCmd = hs[i].pszCmd;

            StringCchPrintfW(szFile, _countof(szFile), L"%s\\ro.txt", szDir);
            SetFileAttributesW(szFile, FILE_ATTRIBUTE_NORMAL);
            ok(WriteFileBytes(szFile, "old\r\n", 5), "cannot write ro.txt\n");
            SetFileAttributesW(szFile, attrs[k]);
            dwExit = RunCmd(szComSpec, szDir, pszCmd, szCap);
            cb = ReadAll(szCap, pBuf, 4096);
            if (bRefused)
            {
                ok(dwExit == 1, "%ls (attribute %lx): exit code %lu\n", pszCmd, attrs[k], dwExit);
                CountText(pBuf, "Access is denied.", &nCount);
                ok(nCount == 1, "%ls (attribute %lx): 'Access is denied.' is there %u times: '%s'\n", pszCmd, attrs[k], nCount, pBuf);
                CountText(pBuf, "0 file(s) copied.", &nCount);
                ok(nCount == 1, "%ls (attribute %lx): '0 file(s) copied.' is there %u times: '%s'\n", pszCmd, attrs[k], nCount, pBuf);
                CountText(pBuf, "Error writing", &nCount);
                ok(nCount == 0, "%ls (attribute %lx): an extra error line: '%s'\n", pszCmd, attrs[k], pBuf);
                cb = ReadAll(szFile, pBuf, 4096);
                ok(cb == 5 && memcmp(pBuf, "old\r\n", 5) == 0, "%ls (attribute %lx): the file was changed (%ld bytes)\n", pszCmd, attrs[k], (LONG)cb);
            }
            else
            {
                ok(dwExit == 0, "%ls (attribute %lx): exit code %lu\n", pszCmd, attrs[k], dwExit);
                cb = ReadAll(szFile, pBuf, 4096);
                ok(cb == hs[i].cbWant && memcmp(pBuf, hs[i].pszWant, cb) == 0,
                   "%ls (attribute %lx): the file has %ld bytes, expected %lu\n", pszCmd, attrs[k], (LONG)cb, hs[i].cbWant);
            }
            ok((GetFileAttributesW(szFile) & attrs[k]) == attrs[k], "%ls (attribute %lx): the attribute is gone\n", pszCmd, attrs[k]);
        }
    }
    SetFileAttributesW(szFile, FILE_ATTRIBUTE_NORMAL);

    /* Clean up */
    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\d%lu.dat", szDir, i);
        DeleteFileW(szFile);
    }
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\a.txt", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\c.txt", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\z.txt", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\ro.txt", szDir);
    DeleteFileW(szFile);
    DeleteFileW(szCap);
    RemoveDirectoryW(szDir);
    HeapFree(GetProcessHeap(), 0, pBuf);
}
