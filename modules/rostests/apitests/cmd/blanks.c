/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the blanks in the side of a pipe that cmd.exe writes out again
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. Each side of a pipe is a command line that cmd writes out again, and Windows puts a
 * blank before every closing parenthesis and before "&", "&&" and "||" in it, unless a blank is there already:
 * "(echo x) | prog" gives prog "x " and a line end, "(echo x )" the same, "(echo x  )" keeps its two blanks,
 * "(echo x& echo y)" gives "x " and "y " as two lines. Without a pipe the command line is not written out again.
 * The program at the right is the probe of the pipe test, which saves what it reads.
 *
 * With a redirection in the side (one of the common ways to write it: "(echo x >f) | prog", "echo x>f | prog")
 * the blanks that echo writes into f (or into the pipe, for 2>) were measured on Windows 10 for every combination
 * of blanks before and after the redirection: a side that is not in parentheses gets a blank before the
 * redirection when the text has none at its end ("echo x>f" and "echo x >f" give one blank, "echo x  >f" two);
 * in parentheses the blank before ")" or an operator follows the name of the file, so there is one more
 * ("(echo x>f)" two blanks, "(echo x >f)" two, "(echo x  >f)" three).
 */

#include "precomp.h"
#include <strsafe.h>

static const struct
{
    PCSTR pszLeft;      /* the command at the left of the pipe */
    PCSTR pszWant;      /* what the program at the right reads */
    PCSTR pszWantF;     /* the bytes of f.txt afterwards, NULL when the command does not write it */
    PCSTR pszWantG;     /* the same for g.txt */
} s_Cases[] =
{
    { "echo x", "x \r\n", NULL, NULL },
    { "(echo x)", "x \r\n", NULL, NULL },
    { "( echo x )", "x \r\n", NULL, NULL },
    { "(echo x )", "x \r\n", NULL, NULL },
    { "(echo x  )", "x  \r\n", NULL, NULL },
    { "(echo x & echo y )", "x \r\ny \r\n", NULL, NULL },
    { "(echo x& echo y)", "x \r\ny \r\n", NULL, NULL },
    { "(echo x && echo y)", "x \r\ny \r\n", NULL, NULL },
    { "(echo x || echo y)", "x \r\n", NULL, NULL },
    { "(if 1==1 echo x)", "x \r\n", NULL, NULL },
    { "((echo x))", "x \r\n", NULL, NULL },
    { "(@echo x)", "x \r\n", NULL, NULL },
    /* redirections: the blank before a redirection is written when the text has none at its end, and the blank
     * before ")" or an operator after it is written as after any other text (the bytes of f.txt and g.txt are the
     * ones the echo wrote) */
    { "(echo a>f.txt)", "", "a  \r\n", NULL },
    { "(echo a>f.txt )", "", "a  \r\n", NULL },
    { "(echo a>f.txt  )", "", "a   \r\n", NULL },
    { "(echo a >f.txt)", "", "a  \r\n", NULL },
    { "(echo a >f.txt )", "", "a   \r\n", NULL },
    { "(echo a >f.txt  )", "", "a    \r\n", NULL },
    { "(echo a  >f.txt)", "", "a   \r\n", NULL },
    { "(echo a  >f.txt )", "", "a    \r\n", NULL },
    { "(echo a  >f.txt  )", "", "a     \r\n", NULL },
    { "(echo a>>f.txt)", "", "a  \r\n", NULL },
    { "(echo a>>f.txt )", "", "a  \r\n", NULL },
    { "(echo a>>f.txt  )", "", "a   \r\n", NULL },
    { "(echo a >>f.txt)", "", "a  \r\n", NULL },
    { "(echo a >>f.txt )", "", "a   \r\n", NULL },
    { "(echo a >>f.txt  )", "", "a    \r\n", NULL },
    { "(echo a  >>f.txt)", "", "a   \r\n", NULL },
    { "(echo a  >>f.txt )", "", "a    \r\n", NULL },
    { "(echo a  >>f.txt  )", "", "a     \r\n", NULL },
    { "(echo a 2>f.txt)", "a  \r\n", "", NULL },
    { "(echo a 2>f.txt )", "a   \r\n", "", NULL },
    { "(echo a 2>f.txt  )", "a    \r\n", "", NULL },
    { "(echo a  2>f.txt)", "a   \r\n", "", NULL },
    { "(echo a  2>f.txt )", "a    \r\n", "", NULL },
    { "(echo a  2>f.txt  )", "a     \r\n", "", NULL },
    { "(echo a>f.txt&echo b>>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a>f.txt& echo b>>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a>f.txt &echo b>>g.txt )", "", "a  \r\n", "b  \r\n" },
    { "(echo a>f.txt & echo b>>g.txt )", "", "a  \r\n", "b  \r\n" },
    { "(echo a >f.txt&echo b >>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a >f.txt& echo b >>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a >f.txt &echo b >>g.txt )", "", "a   \r\n", "b   \r\n" },
    { "(echo a >f.txt & echo b >>g.txt )", "", "a   \r\n", "b   \r\n" },
    { "(echo a>f.txt&&echo b>>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a>f.txt&& echo b>>g.txt)", "", "a  \r\n", "b  \r\n" },
    { "(echo a>f.txt||echo b>>g.txt)", "", "a  \r\n", NULL },
    { "(echo a>f.txt|| echo b>>g.txt)", "", "a  \r\n", NULL },
    { "echo a>f.txt", "", "a \r\n", NULL },
    { "echo a >f.txt", "", "a  \r\n", NULL },
    { "echo a 2>f.txt", "a  \r\n", "", NULL },
    { "echo a  >f.txt", "", "a   \r\n", NULL },
    { "echo a  2>f.txt", "a   \r\n", "", NULL },
    { "(echo a)>f.txt", "", "a \r\n", NULL },
    { "(echo a)>f.txt 2>&1", "", "a \r\n", NULL },
    { "(echo a)2>f.txt", "a \r\n", "", NULL },
    { "(echo a) >f.txt", "", "a \r\n", NULL },
    { "(echo a) >f.txt 2>&1", "", "a \r\n", NULL },
    { "(echo a) 2>f.txt", "a \r\n", "", NULL },
    { "(echo a )>f.txt", "", "a \r\n", NULL },
    { "(echo a )>f.txt 2>&1", "", "a \r\n", NULL },
    { "(echo a )2>f.txt", "a \r\n", "", NULL },
    { "(echo a ) >f.txt", "", "a \r\n", NULL },
    { "(echo a ) >f.txt 2>&1", "", "a \r\n", NULL },
    { "(echo a ) 2>f.txt", "a \r\n", "", NULL },
    { "(if 1==1 echo a>f.txt)", "", "a  \r\n", NULL },
    { "(if 1==1 (echo a>f.txt) else echo c)", "", "a  \r\n", NULL },
    { "if 1==1 echo a>f.txt", "", "a \r\n", NULL },
    { "(if 1==1 echo a >f.txt)", "", "a  \r\n", NULL },
    { "(if 1==1 (echo a >f.txt) else echo c)", "", "a  \r\n", NULL },
    { "if 1==1 echo a >f.txt", "", "a  \r\n", NULL },
    { "((echo a>f.txt))", "", "a  \r\n", NULL },
    { "(echo a & (echo b>g.txt))", "a \r\n", NULL, "b  \r\n" },
    { "(echo a>f.txt & (echo b>g.txt))", "", "a  \r\n", "b  \r\n" },
    { "((echo a >f.txt))", "", "a  \r\n", NULL },
    { "(echo a & (echo b >g.txt))", "a \r\n", NULL, "b  \r\n" },
    { "(echo a >f.txt & (echo b >g.txt))", "", "a   \r\n", "b  \r\n" },
    { "(echo a>f.txt 2>&1)", "", "a  \r\n", NULL },
    { "(>f.txt echo a)", "", "a  \r\n", NULL },
    { "(echo a >f.txt >g.txt)", "", NULL, "a  \r\n" },
    { "(echo a >f.txt 2>&1)", "", "a  \r\n", NULL },
    { "(echo a 2>&1 >f.txt)", "", "a  \r\n", NULL },
    { "(>f.txt echo a )", "", "a  \r\n", NULL },
    { "(echo a >f.txt >g.txt )", "", NULL, "a   \r\n" },
};

/* Runs "cmd.exe /d /c <command>" in pszDir; returns the exit code, which is the one of the command */
/* The bytes of a file as a string; NULL when it is not there */
static BOOL ReadWhole(PCWSTR pszPath, PCHAR pBuf, DWORD cbBuf)
{
    DWORD cb = 0;
    HANDLE h = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!ReadFile(h, pBuf, cbBuf - 1, &cb, NULL))
        cb = 0;
    CloseHandle(h);
    pBuf[cb] = 0;
    return TRUE;
}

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

START_TEST(blanks)
{
    WCHAR szProbe[MAX_PATH], szDir[MAX_PATH], szExe[MAX_PATH], szOut[MAX_PATH], szComSpec[MAX_PATH], szCommand[512];
    WCHAR szFileF[MAX_PATH], szFileG[MAX_PATH];
    CHAR szGot[256], szFile[256];
    PWSTR pch;
    DWORD cch, cbGot, cbIn, i;
    HANDLE h;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetModuleFileNameW(NULL, szProbe, _countof(szProbe));
    if (!cch || cch >= _countof(szProbe))
    {
        skip("Cannot get the path of the test\n");
        return;
    }
    pch = wcsrchr(szProbe, L'\\');
    if (pch)
        *pch = UNICODE_NULL;
    if (FAILED(StringCchCatW(szProbe, _countof(szProbe), L"\\testdata\\cmd_pipe_probe.exe")))
    {
        skip("The path of the probe is too long\n");
        return;
    }
    cch = GetTempPathW(_countof(szDir) - 40, szDir);
    if (!cch)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szDir + cch, _countof(szDir) - cch, L"blanks%lu", GetCurrentProcessId());
    StringCchPrintfW(szExe, _countof(szExe), L"%s\\p.exe", szDir);
    StringCchPrintfW(szOut, _countof(szOut), L"%s\\p.exe.out", szDir);
    if (!CreateDirectoryW(szDir, NULL) || !CopyFileW(szProbe, szExe, FALSE))
    {
        skip("Cannot copy the probe\n");
        return;
    }

    StringCchPrintfW(szFileF, _countof(szFileF), L"%s\\f.txt", szDir);
    StringCchPrintfW(szFileG, _countof(szFileG), L"%s\\g.txt", szDir);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        DeleteFileW(szOut);
        DeleteFileW(szFileF);
        DeleteFileW(szFileG);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S | p.exe > nul", s_Cases[i].pszLeft);
        RunCmd(szComSpec, szDir, szCommand);

        h = CreateFileW(szOut, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
        {
            ok(0, "%s | p.exe: the probe did not run\n", s_Cases[i].pszLeft);
            continue;
        }
        /* the result file of the probe: DWORD parent id, DWORD own id, DWORD size, the input, the command line */
        cbGot = 0;
        SetFilePointer(h, 2 * sizeof(DWORD), NULL, FILE_BEGIN);
        if (!ReadFile(h, &cbIn, sizeof(cbIn), &cch, NULL) || cch != sizeof(cbIn) || cbIn >= sizeof(szGot) ||
            !ReadFile(h, szGot, cbIn, &cbGot, NULL))
        {
            cbIn = 0;
            cbGot = 0;
        }
        CloseHandle(h);
        szGot[cbGot] = 0;
        ok(cbGot == strlen(s_Cases[i].pszWant) && memcmp(szGot, s_Cases[i].pszWant, cbGot) == 0,
           "%s | p.exe: the program read %lu bytes \"%s\", wanted \"%s\"\n", s_Cases[i].pszLeft, cbGot, szGot, s_Cases[i].pszWant);

        /* the files that the command wrote */
        if (s_Cases[i].pszWantF)
        {
            ok(ReadWhole(szFileF, szFile, sizeof(szFile)) && !strcmp(szFile, s_Cases[i].pszWantF),
               "%s | p.exe: f.txt has \"%s\", wanted \"%s\"\n", s_Cases[i].pszLeft, szFile, s_Cases[i].pszWantF);
        }
        if (s_Cases[i].pszWantG)
        {
            ok(ReadWhole(szFileG, szFile, sizeof(szFile)) && !strcmp(szFile, s_Cases[i].pszWantG),
               "%s | p.exe: g.txt has \"%s\", wanted \"%s\"\n", s_Cases[i].pszLeft, szFile, s_Cases[i].pszWantG);
        }
    }

    /* Clean up what the test made */
    DeleteFileW(szOut);
    DeleteFileW(szFileF);
    DeleteFileW(szFileG);
    DeleteFileW(szExe);
    RemoveDirectoryW(szDir);
}
