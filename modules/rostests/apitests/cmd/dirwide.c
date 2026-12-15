/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the wide list of cmd.exe dir, and for dir /S with several entries
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. The wide list (/W, /D) of the entries that stand in one directory is one list: the names
 * of all of them are laid out together, a name has the width of the longest name and 3 more (the brackets of a directory
 * are part of these), as many names as fit in 80 characters are in a line, and the last name of a full line has no blanks
 * after it. With /D the names go down the columns, and the number of lines is the number of names divided by the
 * number of columns, and one more. With /S the entries of a group are listed together in each directory of the tree:
 * each entry has its heading (a wide list has one heading for the directory), the directory has one footer, and the
 * total is the one of the last group. The test reads the output as a list: "H" for each "Directory of" line, "<n>F"
 * for each "File(s)" line, "<n>D" for each "Dir(s)" line and "T" for "Total Files Listed"; the other lines are the
 * lines of names, which it compares for the wide lists.
 */

#include "precomp.h"
#include <strsafe.h>

/* names of 78 characters: with the 3 more of the width of a name they do not fit in 80 characters, so there are no columns,
   a name is alone in a line, and the list of /D has no line more at the end (measured on Windows 10) */
#define P10 "pppppppppp"
#define P78 P10 P10 P10 P10 P10 P10 P10 "pppppppp"
#define Q78 "q" P10 P10 P10 P10 P10 P10 P10 "ppppppp"

static const struct
{
    PCSTR pszCommand;
    DWORD dwExit;
    PCSTR pszWant;      /* the headings and footers */
    PCSTR pszWantLines; /* the lines of names, separated by |, or NULL when the entries have dates and sizes */
} s_Cases[] =
{
    { "dir /w a.txt b.txt", 0, "H;H;2F;0D;", "a.txt   b.txt   " },
    { "dir /w a.txt b.txt c.txt", 0, "H;H;H;3F;0D;", "a.txt   b.txt   c.txt   " },
    { "dir /w a.txt sub\\*.txt", 0, "H;1F;H;4F;0D;", "a.txt   |a.txt   b.txt   s.txt   t.txt   " },
    { "dir /w sub\\s.txt sub\\t.txt a.txt", 0, "H;H;2F;H;1F;0D;", "s.txt   t.txt   |a.txt   " },
    { "dir /w a.txt nofile b.txt", 0, "H;H;H;2F;0D;", "a.txt   b.txt   " },
    { "dir /w *.txt", 0, "H;3F;0D;", "a.txt   b.txt   c.txt   " },
    { "dir /w sub", 0, "H;4F;3D;", "[.]     [..]    a.txt   b.txt   [deep]  s.txt   t.txt   " },
    { "dir /w sub a.txt", 0, "H;4F;H;1F;0D;", "[.]     [..]    a.txt   b.txt   [deep]  s.txt   t.txt   |a.txt   " },
    { "dir /w wd\\*.txt", 0, "H;4F;0D;", "l01_long_file_name.txt   l02_long_file_name.txt   l03_long_file_name.txt|l04_long_file_name.txt   " },
    { "dir /w wd\\l01*.txt wd\\l02*.txt wd\\l03*.txt wd\\l04*.txt", 0, "H;H;H;H;4F;0D;", "l01_long_file_name.txt   l02_long_file_name.txt   l03_long_file_name.txt|l04_long_file_name.txt   " },
    { "dir /w a.txt wd\\l01*.txt", 0, "H;1F;H;1F;0D;", "a.txt   |l01_long_file_name.txt   " },
    { "dir /w wd\\l01*.txt a.txt", 0, "H;1F;H;1F;0D;", "l01_long_file_name.txt   |a.txt   " },
    { "dir /w wd\\a*.txt wd\\l01*.txt", 0, "H;H;1F;0D;", "l01_long_file_name.txt   " },
    { "dir /d wd\\*.txt", 0, "H;4F;0D;", "l01_long_file_name.txt   l03_long_file_name.txt   |l02_long_file_name.txt   l04_long_file_name.txt   " },
    { "dir /d wd\\l01*.txt wd\\l02*.txt wd\\l03*.txt wd\\l04*.txt", 0, "H;H;H;H;4F;0D;", "l01_long_file_name.txt   l03_long_file_name.txt   |l02_long_file_name.txt   l04_long_file_name.txt   " },
    { "dir /w /s sub", 0, "H;4F;H;2F;T;6F;5D;", "[.]     [..]    a.txt   b.txt   [deep]  s.txt   t.txt   |[.]     [..]    a.txt   u.txt   " },
    { "dir /w /s a.txt b.txt", 0, "H;2F;H;2F;H;1F;T;5F;0D;", "a.txt   b.txt   |a.txt   b.txt   |a.txt   " },
    { "dir /s a.txt b.txt", 0, "H;H;2F;H;H;2F;H;1F;T;5F;0D;", NULL },
    { "dir /s a.txt b.txt c.txt", 0, "H;H;H;3F;H;H;2F;H;1F;T;6F;0D;", NULL },
    { "dir /s a.txt sub\\s.txt", 0, "H;1F;H;1F;H;1F;H;1F;T;1F;0D;", NULL },
    { "dir /s sub\\s.txt sub\\t.txt", 0, "H;H;2F;T;2F;0D;", NULL },
    { "dir /s a.txt a.txt", 0, "H;H;2F;H;H;2F;H;H;2F;T;6F;0D;", NULL },
    { "dir /s nofile a.txt", 0, "H;1F;H;1F;H;1F;T;3F;0D;", NULL },
    { "dir /s a.txt nofile b.txt", 0, "H;H;2F;H;H;2F;H;1F;T;5F;0D;", NULL },
    { "dir /s *.txt a.txt", 0, "H;H;4F;H;H;5F;H;H;3F;H;4F;T;16F;0D;", NULL },
    { "dir /w /s *.txt sub", 0, "H;3F;H;4F;H;2F;H;4F;H;4F;H;2F;T;6F;5D;", "a.txt   b.txt   c.txt   |a.txt   b.txt   s.txt   t.txt   |a.txt   u.txt   |l01_long_file_name.txt   l02_long_file_name.txt   l03_long_file_name.txt|l04_long_file_name.txt   |[.]     [..]    a.txt   b.txt   [deep]  s.txt   t.txt   |[.]     [..]    a.txt   u.txt   " },
    { "dir /w /d a.txt b.txt", 0, "H;H;2F;0D;", "a.txt   b.txt   " },
    { "dir /d ln\\*", 0, "H;2F;2D;", "[.]|[..]|" P78 "|" Q78 },
    { "dir /w ln\\*", 0, "H;2F;2D;", "[.]|[..]|" P78 "|" Q78 },
    { "dir /d ln\\p*", 0, "H;1F;0D;", P78 },
    { "dir /d /o:-n ln\\*", 0, "H;2F;2D;", Q78 "|" P78 "|[..]|[.]" },
    { "dir /s /w sub a.txt", 0, "H;4F;H;2F;H;1F;H;1F;H;1F;T;3F;0D;", "[.]     [..]    a.txt   b.txt   [deep]  s.txt   t.txt   |[.]     [..]    a.txt   u.txt   |a.txt   |a.txt   |a.txt   " },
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
        { "a.txt", "a\r\n" }, { "b.txt", "bb\r\n" }, { "c.txt", "c\r\n" },
        { "sub\\s.txt", "s\r\n" }, { "sub\\t.txt", "t\r\n" }, { "sub\\a.txt", "sa\r\n" }, { "sub\\b.txt", "sb\r\n" },
        { "sub\\deep\\u.txt", "u\r\n" }, { "sub\\deep\\a.txt", "da\r\n" },
        { "wd\\l01_long_file_name.txt", "w\r\n" }, { "wd\\l02_long_file_name.txt", "w\r\n" },
        { "wd\\l03_long_file_name.txt", "w\r\n" }, { "wd\\l04_long_file_name.txt", "w\r\n" },
        { "ln\\" P78, "p\r\n" }, { "ln\\" Q78, "q\r\n" }
    };
    static const PCSTR Dirs[] = { "sub", "sub\\deep", "wd", "ln" };
    WCHAR szPath[MAX_PATH], szCmd[MAX_PATH * 2];
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", pszWork);
    RunCmd(pszComSpec, pszBase, szCmd);
    CreateDirectoryW(pszWork, NULL);
    for (i = 0; i < _countof(Dirs); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Dirs[i]);
        CreateDirectoryW(szPath, NULL);
    }
    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Files[i].pszName);
        WriteText(szPath, Files[i].pszText);
    }
}

/* The output as the list that the test wants: the headings and footers, and the lines of names (after |) */
static void Tokens(PCSTR pszOut, PSTR pszList, SIZE_T cchList, PSTR pszLines, SIZE_T cchLines)
{
    CHAR szLine[512];
    BOOL bAfterName = FALSE;

    pszList[0] = 0;
    pszLines[0] = 0;
    while (*pszOut)
    {
        PCSTR pEnd = strchr(pszOut, '\n');
        SIZE_T cchLine = pEnd ? (SIZE_T)(pEnd - pszOut) : strlen(pszOut);
        PCSTR pFound;
        BOOL bName = FALSE;

        if (cchLine >= sizeof(szLine))
            cchLine = sizeof(szLine) - 1;
        memcpy(szLine, pszOut, cchLine);
        szLine[cchLine] = 0;
        if (cchLine && szLine[cchLine - 1] == '\r')
            szLine[--cchLine] = 0;

        if (!cchLine && bAfterName)
        {
            /* a blank line straight after a line of names is part of the list: it is marked as an empty line of names */
            StringCchCatA(pszLines, cchLines, "|<blank>");
            bAfterName = FALSE;
        }
        else if (!cchLine || !strncmp(szLine, " Volume", 7))
        {
            /* nothing */
        }
        else if (!strncmp(szLine, " Directory of", 13))
            StringCchCatA(pszList, cchList, "H;");
        else if (strstr(szLine, "Total Files Listed"))
            StringCchCatA(pszList, cchList, "T;");
        else if ((pFound = strstr(szLine, "File(s)")) != NULL || (pFound = strstr(szLine, "Dir(s)")) != NULL)
        {
            CHAR sz[32];
            PCSTR p = szLine;
            SIZE_T cch = 0;

            while (*p == ' ')
                p++;
            while (((*p >= '0' && *p <= '9') || *p == ',') && cch < sizeof(sz) - 3)
            {
                if (*p != ',')
                    sz[cch++] = *p;
                p++;
            }
            sz[cch++] = (*pFound == 'F') ? 'F' : 'D';
            sz[cch++] = ';';
            sz[cch] = 0;
            StringCchCatA(pszList, cchList, sz);
        }
        else
        {
            if (pszLines[0])
                StringCchCatA(pszLines, cchLines, "|");
            StringCchCatA(pszLines, cchLines, szLine);
            bAfterName = TRUE;
            bName = TRUE;
        }
        if (!bName && cchLine)
            bAfterName = FALSE;     /* a heading or a footer ends the run of names */
        if (!pEnd)
            break;
        pszOut = pEnd + 1;
    }
}

START_TEST(dirwide)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[512];
    CHAR *pOut, *pErr, szGot[256], szLines[2048];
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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"dirwide%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16384);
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
        ReadAll(szFile, pOut, 16384);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);
        Tokens(pOut, szGot, sizeof(szGot), szLines, sizeof(szLines));

        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", s_Cases[i].pszCommand, dwExit, s_Cases[i].dwExit);
        ok(strcmp(szGot, s_Cases[i].pszWant) == 0, "%s: headings and footers \"%s\", wanted \"%s\"\n", s_Cases[i].pszCommand, szGot, s_Cases[i].pszWant);
        if (s_Cases[i].pszWantLines)
            ok(strcmp(szLines, s_Cases[i].pszWantLines) == 0, "%s: lines \"%s\", wanted \"%s\"\n", s_Cases[i].pszCommand, szLines, s_Cases[i].pszWantLines);
        ok(cbErr == 0, "%s: error stream has %lu bytes \"%.60s\"\n", s_Cases[i].pszCommand, cbErr, pErr);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
