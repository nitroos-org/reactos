/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the name in the question of the cmd.exe commands copy /-Y and move /-Y
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10, the same with cmd /c. The question about a file that is there, "Overwrite <name>?
 * (Yes/No/All): ", of COPY has the destination as it was typed: a name that is typed is shown as it is (also a
 * path with ".", ".." or another drive letter), and when the destination is a directory (typed with or without a
 * backslash, or with a wildcard) the name of the source file is put after what was typed. With no destination the
 * name has the full path of the current directory. MOVE shows the full path in every case. The answer is read from
 * the input; the test answers no. %D is the directory of the test.
 */

#include "precomp.h"
#include <strsafe.h>

static const struct
{
    PCSTR pszCommand;
    DWORD dwExit;
    PCSTR pszWantOut;
} s_Cases[] =
{
    { "copy /-Y a.txt b.txt < ..\\no.txt", 0, "Overwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt .\\b.txt < ..\\no.txt", 0, "Overwrite .\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt ..\\w\\b.txt < ..\\no.txt", 0, "Overwrite ..\\w\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub < ..\\no.txt", 0, "Overwrite sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\ < ..\\no.txt", 0, "Overwrite sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\b.txt < ..\\no.txt", 0, "Overwrite sub\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt %D\\b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt B.TXT < ..\\no.txt", 0, "Overwrite B.TXT? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt SUB\\ < ..\\no.txt", 0, "Overwrite SUB\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y *.txt sub < ..\\no.txt", 0, "a.txt\r\nOverwrite sub\\a.txt? (Yes/No/All): n\r\nb.txt\r\nOverwrite sub\\b.txt? (Yes/No/All): n\r\nc.txt\r\n        1 file(s) copied.\r\n" },
    { "copy /-Y a.txt \"b.txt\" < ..\\no.txt", 0, "Overwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y .\\a.txt b.txt < ..\\no.txt", 0, "Overwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt b.txt < ..\\no.txt", 0, "Overwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\.\\b.txt < ..\\no.txt", 0, "Overwrite sub\\.\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\..\\b.txt < ..\\no.txt", 0, "Overwrite sub\\..\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt C:b.txt < ..\\no.txt", 0, "Overwrite C:b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "move /-Y a.txt b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt .\\b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt ..\\w\\b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt sub < ..\\no.txt", 0, "Overwrite %D\\sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt sub\\ < ..\\no.txt", 0, "Overwrite %D\\sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt sub\\b.txt < ..\\no.txt", 0, "Overwrite %D\\sub\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt %D\\b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt B.TXT < ..\\no.txt", 0, "Overwrite %D\\B.TXT? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt SUB\\ < ..\\no.txt", 0, "Overwrite %D\\SUB\\a.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y *.txt sub < ..\\no.txt", 0, "Overwrite %D\\sub\\a.txt? (Yes/No/All): n\r\nOverwrite %D\\sub\\b.txt? (Yes/No/All): n\r\n%D\\c.txt\r\n        1 file(s) moved.\r\n" },
    { "move /-Y a.txt \"b.txt\" < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y .\\a.txt b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y sub\\a.txt b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt sub\\.\\b.txt < ..\\no.txt", 0, "Overwrite %D\\sub\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt sub\\..\\b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "move /-Y a.txt C:b.txt < ..\\no.txt", 0, "Overwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) moved.\r\n" },
    { "copy /-Y sub\\a.txt . < ..\\no.txt", 0, "Overwrite .\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt .\\ < ..\\no.txt", 0, "Overwrite .\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt ..\\w < ..\\no.txt", 0, "Overwrite ..\\w\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt < ..\\no.txt", 0, "Overwrite %D\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt %D < ..\\no.txt", 0, "Overwrite %D\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt %D\\ < ..\\no.txt", 0, "Overwrite %D\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\a.txt C: < ..\\no.txt", 0, "Overwrite C:a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\\\ < ..\\no.txt", 0, "Overwrite sub\\\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt \"sub\" < ..\\no.txt", 0, "Overwrite sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\*.txt . < ..\\no.txt", 0, "sub\\a.txt\r\nOverwrite .\\a.txt? (Yes/No/All): n\r\nsub\\b.txt\r\nOverwrite .\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y sub\\*.txt < ..\\no.txt", 0, "sub\\a.txt\r\nOverwrite %D\\a.txt? (Yes/No/All): n\r\nsub\\b.txt\r\nOverwrite %D\\b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt+c.txt b.txt < ..\\no.txt", 0, "a.txt\r\nOverwrite b.txt? (Yes/No/All): n\r\nc.txt\r\nOverwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y a.txt sub\\*.txt < ..\\no.txt", 0, "Overwrite sub\\a.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
    { "copy /-Y *.txt sub\\ < ..\\no.txt", 0, "a.txt\r\nOverwrite sub\\a.txt? (Yes/No/All): n\r\nb.txt\r\nOverwrite sub\\b.txt? (Yes/No/All): n\r\nc.txt\r\n        1 file(s) copied.\r\n" },
    { "copy /-Y /B a.txt b.txt < ..\\no.txt", 0, "Overwrite b.txt? (Yes/No/All): n\r\n        0 file(s) copied.\r\n" },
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
        { "a.txt", "aaa\r\n" }, { "b.txt", "bb\r\n" }, { "c.txt", "c\r\n" }, { "sub\\a.txt", "sa\r\n" }, { "sub\\b.txt", "sb\r\n" }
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

/* The wanted text with the directory in it */
static void Expand(PCSTR pszWant, PCSTR pszDir, PCHAR pszOut, SIZE_T cchOut)
{
    SIZE_T cch = 0;

    while (*pszWant && cch + 1 < cchOut)
    {
        if (pszWant[0] == '%' && pszWant[1] == 'D')
        {
            SIZE_T cchDir = strlen(pszDir);

            if (cch + cchDir + 1 >= cchOut)
                break;
            memcpy(pszOut + cch, pszDir, cchDir);
            cch += cchDir;
            pszWant += 2;
        }
        else
        {
            pszOut[cch++] = *pszWant++;
        }
    }
    pszOut[cch] = 0;
}

START_TEST(copyprompt)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[512];
    CHAR *pOut, *pErr, szCommandA[512], szWantOut[2048], szWorkA[MAX_PATH];
    DWORD cch, cbOut, cbErr, dwExit, i;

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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"copyprompt%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szWork, _countof(szWork), L"%s\\w", szBase);
    StringCchPrintfA(szWorkA, sizeof(szWorkA), "%S", szWork);

    StringCchPrintfW(szFile, _countof(szFile), L"%s\\no.txt", szBase);
    WriteText(szFile, "n\r\nn\r\nn\r\nn\r\n");

    for (i = 0; i < _countof(s_Cases); i++)
    {
        PCSTR pDir = strstr(s_Cases[i].pszCommand, "%D");

        if (pDir)
            StringCchPrintfA(szCommandA, sizeof(szCommandA), "%.*s%s%s", (int)(pDir - s_Cases[i].pszCommand),
                             s_Cases[i].pszCommand, szWorkA, pDir + 2);
        else
            StringCchCopyA(szCommandA, sizeof(szCommandA), s_Cases[i].pszCommand);
        Prepare(szComSpec, szBase, szWork);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", szCommandA);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > ..\\so.bin 2> ..\\se.bin", szCommand);
        dwExit = RunCmd(szComSpec, szWork, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);
        Expand(s_Cases[i].pszWantOut, szWorkA, szWantOut, sizeof(szWantOut));

        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", szCommandA, dwExit, s_Cases[i].dwExit);
        ok(cbOut == strlen(szWantOut) && memcmp(pOut, szWantOut, cbOut) == 0,
           "%s: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", szCommandA, cbOut, pOut, szWantOut);
        ok(cbErr == 0, "%s: error stream has %lu bytes\n", szCommandA, cbErr);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
