/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the quotes in the directories of PATH for cmd.exe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. A directory of PATH may be quoted: a ";" inside quotes is part of the directory, the quotes
 * are not, a quote that is not closed lasts to the end of PATH, and an empty quoted directory ends the search.
 * Each case sets PATH and calls two batch files that stand in the directories "folder" and "fol;der" and "a;folder".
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
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=nothing;\"fol;der\"\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"fol;der\"\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=nothing;\"folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=folder\"\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=fo\"l\"der\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=fol\"der\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=a\"b;folder\"\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        ""
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"a;folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "in a;folder \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"fol;der\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"fol;der;x\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        ""
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=fol\"der\";x\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=x;\"folder\";y\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"x\";folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=x\"y\";folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=;folder;\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=x;;folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        "I'm here! \r\n"
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"\"\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        ""
    },
    {
        "@echo off\r\nrd /s /q w 2>nul\r\nmkdir w\r\ncd w\r\nmkdir folder\r\nmkdir \"fol;der\"\r\nmkdir \"a;folder\"\r\necho echo I'm here! > \"fol;der\\sub1.bat\"\r\necho echo I'm here! > folder\\sub1.bat\r\necho echo in a;folder > \"a;folder\\sub2.bat\"\r\nset PATH_BACKUP=%PATH%\r\nset PATH=\"\";folder\r\ncall sub1 2>nul\r\ncall sub2 2>nul\r\n",
        ""
    },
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


START_TEST(pathquote)
{
    WCHAR szBase[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024];
    CHAR *pOut;
    DWORD cch, cbOut, i;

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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"pathquote%lu", GetCurrentProcessId());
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
        /* The exit code of the script is the one of its last command; it was not measured, only the text is */
        RunCmd(szComSpec, szBase, szCmd);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);

        ok(cbOut == strlen(s_Cases[i].pszWantOut) && memcmp(pOut, s_Cases[i].pszWantOut, cbOut) == 0,
           "case %lu: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", i, cbOut, pOut, s_Cases[i].pszWantOut);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
}
