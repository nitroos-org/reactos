/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe dir command: what it prints for junctions and symbolic links
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 22H2 prints <JUNCTION> for a junction (and a volume mount point), <SYMLINKD> for a symbolic link to a
 * directory and <SYMLINK> for a symbolic link to a file, each followed by " [target]" after the name (the print name
 * of the link). dir /a:l lists only those, dir /a:-l none of them, dir /b and dir /w print the plain names. A reparse
 * point of any other kind (an app execution alias, for one) is an ordinary file or directory to dir.
 */

#include "precomp.h"
#include <strsafe.h>

static WCHAR s_ComSpec[MAX_PATH];

/* Runs "cmd.exe /d /c <command>" in pszCwd and returns its output (ANSI), NUL terminated */
static BOOL RunCmd(PCWSTR pszCwd, PCWSTR pszCommand, char *pszOut, DWORD cbOut)
{
    WCHAR szCmd[2048];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    DWORD cbRead, cbTotal = 0;

    pszOut[0] = 0;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", s_ComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, pszCwd, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return FALSE;
    }
    CloseHandle(hWrite);
    while (cbTotal < cbOut - 1 && ReadFile(hRead, pszOut + cbTotal, cbOut - 1 - cbTotal, &cbRead, NULL) && cbRead)
        cbTotal += cbRead;
    pszOut[cbTotal] = 0;
    WaitForSingleObject(pi.hProcess, 60000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    return TRUE;
}

static BOOL WriteFileData(PCWSTR pszPath, const char *pszData)
{
    HANDLE hFile = CreateFileW(pszPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD cb;

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(hFile, pszData, (DWORD)strlen(pszData), &cb, NULL);
    CloseHandle(hFile);
    return TRUE;
}

/* Is there a line of the listing that ends with pszTail (a name, or a name and its " [target]")? */
static BOOL HasLine(const char *pszOut, const char *pszTail)
{
    const char *p = pszOut;
    size_t cchTail = strlen(pszTail);

    while ((p = strstr(p, pszTail)) != NULL)
    {
        if (p[cchTail] == '\r' || p[cchTail] == '\n' || p[cchTail] == 0)
            return TRUE;
        p += cchTail;
    }
    return FALSE;
}

typedef struct _LINK
{
    PCSTR Name;
    PCSTR Label;        /* NULL: no label, the name is plain */
    PCWSTR Args;        /* mklink arguments, %D = the test directory */
    BOOL Created;
    CHAR Tail[2 * MAX_PATH]; /* what the line ends with */
} LINK;

static LINK s_Links[] =
{
    { "junc",   "<JUNCTION>", L"/j junc tgt" },
    { "juncabs", "<JUNCTION>", L"/j juncabs \"%D\\tgt\"" },
    { "symd",   "<SYMLINKD>", L"/d symd \"%D\\tgt\"" },
    { "symdrel", "<SYMLINKD>", L"/d symdrel tgt" },
    { "symf",   "<SYMLINK>",  L"symf \"%D\\tgt\\f.txt\"" },
};

START_TEST(dirreparse)
{
    WCHAR szBase[MAX_PATH], szDir[MAX_PATH], szPath[MAX_PATH], szCommand[2048];
    static char s_Out[16384];
    char szDirA[MAX_PATH];
    DWORD cch;
    ULONG i;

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
    if (szBase[cch - 1] == L'\\')
        szBase[cch - 1] = 0;
    StringCchPrintfW(szDir, _countof(szDir), L"%s\\cmddirr%lu", szBase, GetCurrentProcessId());
    ok(CreateDirectoryW(szDir, NULL), "cannot create %ls, error %lu\n", szDir, GetLastError());
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\tgt", szDir);
    ok(CreateDirectoryW(szPath, NULL), "cannot create %ls, error %lu\n", szPath, GetLastError());
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\tgt\\f.txt", szDir);
    ok(WriteFileData(szPath, "hello"), "cannot write %ls\n", szPath);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\plain.txt", szDir);
    ok(WriteFileData(szPath, "plain"), "cannot write %ls\n", szPath);
    WideCharToMultiByte(CP_ACP, 0, szDir, -1, szDirA, sizeof(szDirA), NULL, NULL);

    /* The links, made by cmd's own mklink; one that cannot be made (privilege) is skipped */
    for (i = 0; i < _countof(s_Links); i++)
    {
        PCWSTR pszIn = s_Links[i].Args;
        PWCHAR pD;
        char szTarget[MAX_PATH];

        szCommand[0] = 0;
        StringCchCopyW(szCommand, _countof(szCommand), L"mklink ");
        while ((pD = wcsstr(pszIn, L"%D")) != NULL)
        {
            StringCchCatNW(szCommand, _countof(szCommand), pszIn, pD - pszIn);
            StringCchCatW(szCommand, _countof(szCommand), szDir);
            pszIn = pD + 2;
        }
        StringCchCatW(szCommand, _countof(szCommand), pszIn);
        RunCmd(szDir, szCommand, s_Out, sizeof(s_Out));
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", szDir, s_Links[i].Name);
        s_Links[i].Created = (GetFileAttributesW(szPath) & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (!s_Links[i].Created)
        {
            skip("cannot make %s: %s\n", s_Links[i].Name, s_Out);
            continue;
        }
        /* the print name is what mklink was given */
        if (!strcmp(s_Links[i].Name, "symdrel"))
            StringCbPrintfA(szTarget, sizeof(szTarget), "tgt");
        else if (!strcmp(s_Links[i].Name, "symf"))
            StringCbPrintfA(szTarget, sizeof(szTarget), "%s\\tgt\\f.txt", szDirA);
        else
            StringCbPrintfA(szTarget, sizeof(szTarget), "%s\\tgt", szDirA);
        StringCbPrintfA(s_Links[i].Tail, sizeof(s_Links[i].Tail), "%-14s %s [%s]", s_Links[i].Label, s_Links[i].Name, szTarget);
    }

    /* dir: every link with its label and target, the directory and the files as before */
    RunCmd(szDir, L"dir", s_Out, sizeof(s_Out));
    ok(HasLine(s_Out, "<DIR>          tgt"), "dir: tgt is not a plain <DIR>\n%s\n", s_Out);
    ok(HasLine(s_Out, "plain.txt"), "dir: plain.txt is not listed\n%s\n", s_Out);
    for (i = 0; i < _countof(s_Links); i++)
    {
        if (!s_Links[i].Created)
            continue;
        ok(HasLine(s_Out, s_Links[i].Tail), "dir: no line ending with '%s'\n%s\n", s_Links[i].Tail, s_Out);
    }

    /* dir /a:l: only the links */
    RunCmd(szDir, L"dir /a:l", s_Out, sizeof(s_Out));
    ok(!HasLine(s_Out, "<DIR>          tgt") && !HasLine(s_Out, "plain.txt"), "dir /a:l lists what is no link\n%s\n", s_Out);
    for (i = 0; i < _countof(s_Links); i++)
    {
        if (!s_Links[i].Created)
            continue;
        ok(HasLine(s_Out, s_Links[i].Tail), "dir /a:l: no line ending with '%s'\n%s\n", s_Links[i].Tail, s_Out);
    }

    /* dir /a:-l: none of the links */
    RunCmd(szDir, L"dir /a:-l", s_Out, sizeof(s_Out));
    ok(HasLine(s_Out, "<DIR>          tgt") && HasLine(s_Out, "plain.txt"), "dir /a:-l misses the plain entries\n%s\n", s_Out);
    ok(strstr(s_Out, "<JUNCTION>") == NULL && strstr(s_Out, "<SYMLINK") == NULL, "dir /a:-l lists a link\n%s\n", s_Out);

    /* dir /b /a:l: the names only */
    RunCmd(szDir, L"dir /b /a:l", s_Out, sizeof(s_Out));
    for (i = 0; i < _countof(s_Links); i++)
    {
        if (!s_Links[i].Created)
            continue;
        ok(HasLine(s_Out, s_Links[i].Name), "dir /b /a:l: %s is not listed\n%s\n", s_Links[i].Name, s_Out);
        ok(strchr(s_Out, '[') == NULL && strchr(s_Out, '<') == NULL, "dir /b /a:l: more than the names\n%s\n", s_Out);
    }

    /* dir /w: the directories and the links to directories in brackets, a link to a file by its name; no labels */
    RunCmd(szDir, L"dir /w", s_Out, sizeof(s_Out));
    ok(strstr(s_Out, "<JUNCTION>") == NULL && strstr(s_Out, "<SYMLINK") == NULL, "dir /w prints labels\n%s\n", s_Out);
    ok(strstr(s_Out, "[tgt]") != NULL, "dir /w: [tgt]\n%s\n", s_Out);
    for (i = 0; i < _countof(s_Links); i++)
    {
        char szBr[32];

        if (!s_Links[i].Created)
            continue;
        StringCbPrintfA(szBr, sizeof(szBr), s_Links[i].Label[8] == 'D' || s_Links[i].Label[1] == 'J' ? "[%s]" : "%s",
                        s_Links[i].Name);
        ok(strstr(s_Out, szBr) != NULL, "dir /w: %s is not shown as %s\n%s\n", s_Links[i].Name, szBr, s_Out);
    }

    /* Remove: the links first (a directory link is removed as a directory, which does not follow it) */
    for (i = 0; i < _countof(s_Links); i++)
    {
        if (!s_Links[i].Created)
            continue;
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", szDir, s_Links[i].Name);
        if (!DeleteFileW(szPath))
            RemoveDirectoryW(szPath);
    }
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\tgt\\f.txt", szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\plain.txt", szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\tgt", szDir);
    RemoveDirectoryW(szPath);
    RemoveDirectoryW(szDir);
}
