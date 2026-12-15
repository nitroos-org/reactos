/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the program that CALL runs before a command of cmd.exe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. "call <name>" looks for a program of that name (a file with an extension of PATHEXT, in
 * the current directory, in the directory that was typed, or in PATH) before it takes the command that cmd.exe has
 * of that name; without "call" the command of cmd.exe is taken. The rest of the command line is the one of the
 * program, and so is its exit code.
 */

#include "precomp.h"
#include <strsafe.h>

/* Each case is a batch file that makes its files in the directory w and goes there, and the text it writes */
static const struct
{
    PCSTR pszScript;
    PCSTR pszWantOut;
} s_Cases[] =
{
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin dir> dir.cmd\r\ncall dir /b\r\n",
        "non-builtin dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin dir> dir.cmd\r\ndir /b\r\n",
        "dir.cmd\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin dir> dir.cmd\r\ncall dir.cmd\r\n",
        "non-builtin dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\ncall echo x\r\n",
        "x\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin type> type.cmd\r\necho y> f.txt\r\ncall type f.txt\r\n",
        "non-builtin type\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin type> type.cmd\r\necho y> f.txt\r\ntype f.txt\r\n",
        "y\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin cd> cd.bat\r\ncall cd\r\n",
        "non-builtin cd\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo bat dir> dir.bat\r\ncall dir /b\r\n",
        "bat dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin set> set.cmd\r\ncall set X=1\r\necho X=%X%\r\n",
        "non-builtin set\r\nX=\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin echo> echo.cmd\r\ncall echo hi\r\necho hi2\r\n",
        "non-builtin echo\r\nhi2\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir sub\r\necho echo sub dir> sub\\dir.cmd\r\ncall sub\\dir /b\r\n",
        "sub dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir sub\r\necho echo sub dir> sub\\dir.cmd\r\nset PATH=sub\r\ncall dir /b\r\n",
        "sub dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin dir> dir.cmd\r\necho bf> robinfile\r\ncall dir /b\r\ncall (\r\n  echo Line one\r\n  echo Line two\r\n)\r\n",
        "non-builtin dir\r\nLine one\r\nLine two\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho echo non-builtin dir> dir.cmd\r\ncall dir.cmd arg1 arg2\r\ncall dir /b *.cmd\r\n",
        "non-builtin dir\r\nnon-builtin dir\r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\necho @echo %%1-%%2> dir.cmd\r\ncall dir /b x\r\n",
        "/b-x\r\n"
    },

    /* A first token that is not a command, after an exit code of 7; stderr goes into the text */
#define CALL_SPECIAL(call) "@echo off\r\ncmd /c exit 7\r\n" call " 2>&1\r\necho EL=%errorlevel%\r\n"
    { CALL_SPECIAL("call"), "EL=0\r\n" },
    { CALL_SPECIAL("call ^("), "EL=0\r\n" },
    { CALL_SPECIAL("call ^)"), "EL=1\r\n" },
    { CALL_SPECIAL("call ^&"), "& was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^|"), "| was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^<"), "EL=1\r\n" },
    { CALL_SPECIAL("call ^>"), "EL=1\r\n" },
    { CALL_SPECIAL("call ^&^&"), "&& was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^( echo hi"), "EL=1\r\n" },
    { CALL_SPECIAL("call ^(echo hi^)"), "EL=0\r\n" },
    { CALL_SPECIAL("call ^(^)"), ") was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^) echo hi"), "EL=1\r\n" },
    { CALL_SPECIAL("call ^& echo hi"), "& was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^| echo hi"), "| was unexpected at this time.\r\nEL=1\r\n" },
    { CALL_SPECIAL("call ^> nul"), "EL=1\r\n" },
#undef CALL_SPECIAL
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


START_TEST(callprog)
{
    WCHAR szBase[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024];
    CHAR *pOut;
    DWORD cch, cbOut, dwExit, i;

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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"callprog%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }

    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\go.cmd", szBase);
        WriteText(szFile, s_Cases[i].pszScript);
        StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\\go.cmd\" > so.bin 2> se.bin", szBase);
        dwExit = RunCmd(szComSpec, szBase, szCmd);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);

        ok(dwExit == 0, "case %lu: exit code %lu\n", i, dwExit);
        ok(cbOut == strlen(s_Cases[i].pszWantOut) && memcmp(pOut, s_Cases[i].pszWantOut, cbOut) == 0,
           "case %lu: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", i, cbOut, pOut, s_Cases[i].pszWantOut);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
}
