/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for a ")" that comes out of an expansion inside a ( ) block of a batch file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (22H2, build 19045): the line "if 1==1 (echo %~1) else (echo no)" with %~1 = "a (b): c" is
 * "if 1==1 (echo a (b): c) else (echo no)" once the argument is expanded. The first ")" ends the block, the rest is a
 * syntax error that names the token that is left over, as "<token> was unexpected at this time."; the whole batch stops (the
 * lines after the error do not run, a command after "&" on the same command line does not run either) and cmd.exe /c exits
 * with 255. The same text without a ")" left over (outside a block, quoted, no close parenthesis) runs to the end.
 * Each case is a batch file run with "cmd.exe /d /c", standard output and error output into one file; the expected output
 * and exit code are in testdata\blockparen.expected (from the Windows 10 run, not from this cmd.exe).
 *
 * Format of blockparen.expected: lines starting with "#" at the top are comments; then for each case a line "@@ <case name>"
 * followed by the exact output (CR LF or LF line ends) and a last line "EXIT=<exit code>", up to the next "@@" line.
 */

#include "precomp.h"
#include <strsafe.h>

static const struct
{
    PCSTR pszName;
    BOOL bPost;             /* run as "go.cmd" & echo post (the command after & must not run when the batch stops) */
    PCSTR pszScript;
} s_Cases[] =
{
    {
        "D01", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D01-START\r\n"
        "call :show \"a (b): c\"\r\n"
        "echo D01-AFTER\r\n"
        "echo RESULT-D01-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D01-SHOW %~1) else (echo D01-ELSE)\r\n"
        "exit /b 0\r\n"
    },
    {
        "D03", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D03-START\r\n"
        "call :show \"a (b) c\"\r\n"
        "echo D03-AFTER\r\n"
        "echo RESULT-D03-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D03-SHOW %~1) else (echo D03-ELSE)\r\n"
        "exit /b 0\r\n"
    },
    {
        "D04", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D04-START\r\n"
        "call :show \"a b) c\"\r\n"
        "echo D04-AFTER\r\n"
        "echo RESULT-D04-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D04-SHOW %~1) else (echo D04-ELSE)\r\n"
        "exit /b 0\r\n"
    },
    {
        "D05", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D05-START\r\n"
        "call :show \"a (b c\"\r\n"
        "echo D05-AFTER\r\n"
        "echo RESULT-D05-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D05-SHOW %~1) else (echo D05-ELSE)\r\n"
        "exit /b 0\r\n"
    },
    {
        "D07", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D07-START\r\n"
        "call :show \"a (b): c\"\r\n"
        "echo D07-AFTER\r\n"
        "echo RESULT-D07-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "echo D07-SHOW %~1\r\n"
        "exit /b 0\r\n"
    },
    {
        "D09", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D09-START\r\n"
        "call :show \"a (b): c\"\r\n"
        "echo D09-AFTER\r\n"
        "echo RESULT-D09-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D09-SHOW \"%~1\") else (echo D09-ELSE)\r\n"
        "exit /b 0\r\n"
    },
    {
        "D11", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D11-START\r\n"
        "if 1==1 (echo D11-SHOW a (b): c) else (echo D11-ELSE)\r\n"
        "echo D11-AFTER\r\n"
        "echo RESULT-D11-END\r\n"
        "exit /b 0\r\n"
    },
    {
        "D12", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D12-START\r\n"
        "if 1==1 (echo D12-SHOW a b) c) else (echo D12-ELSE)\r\n"
        "echo D12-AFTER\r\n"
        "echo RESULT-D12-END\r\n"
        "exit /b 0\r\n"
    },
    {
        "D13", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D13-START\r\n"
        "if 1==1 (echo D13-SHOW a b) : c\r\n"
        "echo D13-AFTER\r\n"
        "echo RESULT-D13-END\r\n"
        "exit /b 0\r\n"
    },
    {
        "D14", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D14-START\r\n"
        "if 1==1 (echo D14-SHOW a b) c\r\n"
        "echo D14-AFTER\r\n"
        "echo RESULT-D14-END\r\n"
        "exit /b 0\r\n"
    },
    {
        "A15", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo A15-START\r\n"
        "call :one aac\r\n"
        "echo A15-AFTER\r\n"
        "echo RESULT-A15-END\r\n"
        "exit /b 0\r\n"
        ":one\r\n"
        "call :two \"%1 enctest x86 (32-bit registry view): every row passes\"\r\n"
        "echo A15-ONE-END\r\n"
        "exit /b 0\r\n"
        ":two\r\n"
        "echo A15-TWO\r\n"
        "exit /b 0\r\n"
    },
    {
        "B01", FALSE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo B01-START\r\n"
        "call :one\r\n"
        "echo B01-AFTER\r\n"
        "echo RESULT-B01-END\r\n"
        "exit /b 0\r\n"
        ":one\r\n"
        "echo B01-ONE\r\n"
        "exit /b 0\r\n"
    },
    {
        "L10-D01", TRUE,
        "@echo off\r\n"
        "cd /d \"%~dp0\"\r\n"
        "echo D01-START\r\n"
        "call :show \"a (b): c\"\r\n"
        "echo D01-AFTER\r\n"
        "echo RESULT-D01-END\r\n"
        "exit /b 0\r\n"
        ":show\r\n"
        "if 1==1 (echo D01-SHOW %~1) else (echo D01-ELSE)\r\n"
        "exit /b 0\r\n"
    },
};

/* The comparison ignores CR (the expected file may be checked out with LF line ends) */
static void StripCR(PSTR psz)
{
    PSTR pDst = psz;
    for (; *psz; psz++)
        if (*psz != '\r')
            *pDst++ = *psz;
    *pDst = 0;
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

/* Runs "cmd.exe /d /c <command>" in pszDir; the standard output and error output go to the file pszOut (when not NULL) */
static DWORD RunCmd(PCWSTR pszComSpec, PCWSTR pszDir, PCWSTR pszCommand, PCWSTR pszOut)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = INVALID_HANDLE_VALUE;
    WCHAR szCmd[2048];
    DWORD dwExit = (DWORD)-1;

    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c \"%s\"", pszComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (pszOut)
    {
        hOut = CreateFileW(pszOut, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = si.hStdError = hOut;
    }
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, pszDir, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        if (hOut != INVALID_HANDLE_VALUE)
            CloseHandle(hOut);
        return dwExit;
    }
    if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (hOut != INVALID_HANDLE_VALUE)
        CloseHandle(hOut);
    return dwExit;
}

/* Finds the text of "@@ <name>" in the expected file; *pcb is its length (up to the next "@@" line) */
static PCSTR FindExpected(PCSTR pszFile, PCSTR pszName, SIZE_T *pcb)
{
    CHAR szKey[80];
    PCSTR p, q;

    StringCchPrintfA(szKey, _countof(szKey), "@@ %s\n", pszName);
    for (p = pszFile; (p = strstr(p, "@@ ")) != NULL; p++)
    {
        if (p != pszFile && p[-1] != '\n')
            continue;
        if (strncmp(p, szKey, strlen(szKey)) != 0)
            continue;
        p += strlen(szKey);
        for (q = p; *q; q++)
            if (q[0] == '@' && q[1] == '@' && q[2] == ' ' && (q == p || q[-1] == '\n'))
                break;
        *pcb = q - p;
        return p;
    }
    return NULL;
}

START_TEST(blockparen)
{
    WCHAR szBase[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024];
    CHAR *pOut, *pExpected, szActual[4200];
    DWORD cch, cbOut, cbExpected, i, dwExit;
    PWSTR pch;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }

    /* The expected output is next to the test, in testdata */
    cch = GetModuleFileNameW(NULL, szFile, _countof(szFile));
    if (!cch || cch >= _countof(szFile))
    {
        skip("Cannot get the path of the test\n");
        return;
    }
    pch = wcsrchr(szFile, L'\\');
    if (pch)
        *pch = UNICODE_NULL;
    if (FAILED(StringCchCatW(szFile, _countof(szFile), L"\\testdata\\blockparen.expected")))
    {
        skip("The path of the expected output is too long\n");
        return;
    }
    pExpected = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16384);
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    cbExpected = pExpected ? ReadAll(szFile, pExpected, 16384) : (DWORD)-1;
    if (!pOut || cbExpected == (DWORD)-1)
    {
        skip("Cannot read testdata\\blockparen.expected\n");
        return;
    }
    StripCR(pExpected);

    cch = GetTempPathW(_countof(szBase), szBase);
    if (!cch || cch >= _countof(szBase) - 40)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"blockparen%lu", GetCurrentProcessId());
    if (!CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }

    for (i = 0; i < _countof(s_Cases); i++)
    {
        SIZE_T cbWant = 0;
        PCSTR pszWant;

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\go.cmd", szBase);
        WriteText(szFile, s_Cases[i].pszScript);
        StringCchPrintfW(szCmd, _countof(szCmd), s_Cases[i].bPost ? L"\"%s\\go.cmd\" & echo post" : L"\"%s\\go.cmd\"", szBase);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        dwExit = RunCmd(szComSpec, szBase, szCmd, szFile);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        if (cbOut == (DWORD)-1)
            cbOut = 0;
        StringCchPrintfA(szActual, sizeof(szActual), "%s" "EXIT=%lu\n", pOut, dwExit);
        StripCR(szActual);

        pszWant = FindExpected(pExpected, s_Cases[i].pszName, &cbWant);
        ok(pszWant != NULL, "%s: no expected output in blockparen.expected\n", s_Cases[i].pszName);
        if (!pszWant)
            continue;
        ok(strlen(szActual) == cbWant && memcmp(szActual, pszWant, cbWant) == 0,
           "%s: got %lu bytes \"%.200s\", wanted %lu bytes \"%.200s\"\n",
           s_Cases[i].pszName, (DWORD)strlen(szActual), szActual, (DWORD)cbWant, pszWant);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\"", szBase);
    RunCmd(szComSpec, NULL, szCmd, NULL);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pExpected);
}
