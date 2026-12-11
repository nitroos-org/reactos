/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe dir command: the exit code when nothing matches, and the /A:L attribute
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 22H2 with cmd /c dir: "File Not Found" ends the command
 * with exit code 1 (the exit code of the last entry when there are several), and /A:L selects reparse points.
 */

#include "precomp.h"
#include <strsafe.h>

static WCHAR s_ComSpec[MAX_PATH];

/* Runs "cmd.exe /d /c <args>" hidden, stdout and stderr into pszOut (may be NULL); returns the exit code */
static DWORD RunCmd(PCWSTR pszArgs, PCWSTR pszOut)
{
    WCHAR szCmd[2048];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = INVALID_HANDLE_VALUE;
    DWORD dwExit = (DWORD)-1;

    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", s_ComSpec, pszArgs);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    hOut = CreateFileW(pszOut ? pszOut : L"NUL", GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, NULL);
    si.hStdOutput = si.hStdError = hOut;
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        CloseHandle(hOut);
        return dwExit;
    }
    CloseHandle(hOut);
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwExit;
}

static BOOL OutputHas(PCWSTR pszFile, const char *pszText)
{
    char sz[4096];
    DWORD cb = 0;
    HANDLE h = CreateFileW(pszFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ReadFile(h, sz, sizeof(sz) - 1, &cb, NULL);
    CloseHandle(h);
    sz[cb] = 0;
    return strstr(sz, pszText) != NULL;
}

START_TEST(direxit)
{
    WCHAR szBase[MAX_PATH], szSub[MAX_PATH], szFile[MAX_PATH], szLink[MAX_PATH], szOut[MAX_PATH], szArgs[2048];
    DWORD dwExit, cch;
    UINT i;
    static const struct { INT line; DWORD dwExit; PCWSTR pszArgs; } s_Missing[] =
    {
        /* Windows 10: "File Not Found" ends with 1, whether the directory or the file is missing, with /b,
         * with /s, with a filter that excludes everything, and with the output redirected */
        { __LINE__, 1, L"dir C:\\nonexistent_dir_x" },
        { __LINE__, 1, L"dir C:\\Windows\\nonexistent_file_x.zzz" },
        { __LINE__, 1, L"dir C:\\nonexistent_dir_x > NUL" },
        { __LINE__, 1, L"dir /b C:\\nonexistent_dir_x" },
        { __LINE__, 1, L"dir /s C:\\Windows\\System32\\drivers\\etc\\*.zzz" },
        { __LINE__, 1, L"dir /ad C:\\Windows\\win.ini" },
        { __LINE__, 0, L"dir C:\\Windows" },
        /* Several entries: the last one decides */
        { __LINE__, 1, L"dir C:\\Windows\\win.ini C:\\nonexistent_dir_x" },
        { __LINE__, 0, L"dir C:\\nonexistent_dir_x C:\\Windows\\win.ini" },
        /* Other commands keep theirs */
        { __LINE__, 1, L"type C:\\nonexistent.txt" },
        { __LINE__, 3, L"exit 3" },
    };

    cch = GetEnvironmentVariableW(L"ComSpec", s_ComSpec, _countof(s_ComSpec));
    if (!cch || cch >= _countof(s_ComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szBase), szBase);
    if (!cch || cch >= _countof(szBase) - 60)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchCatW(szBase, _countof(szBase), L"cmddirexit");
    StringCchPrintfW(szBase + lstrlenW(szBase), 20, L"%lu", GetCurrentProcessId());
    StringCchPrintfW(szSub, _countof(szSub), L"%s\\sub", szBase);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\file.txt", szBase);
    StringCchPrintfW(szLink, _countof(szLink), L"%s\\link", szBase);
    StringCchPrintfW(szOut, _countof(szOut), L"%s.out", szBase);

    for (i = 0; i < _countof(s_Missing); i++)
    {
        dwExit = RunCmd(s_Missing[i].pszArgs, NULL);
        ok(dwExit == s_Missing[i].dwExit, "line %d: '%ls' exit code %lu, expected %lu\n",
           s_Missing[i].line, s_Missing[i].pszArgs, dwExit, s_Missing[i].dwExit);
    }

    /* The exit code of dir becomes the ERRORLEVEL in a batch file */
    {
        static const char Batch[] =
            "@echo off\r\n"
            "dir C:\\nonexistent_dir_x >nul 2>nul\r\necho batch-errorlevel=%errorlevel%\r\n"
            "cmd /c dir C:\\nonexistent_dir_x >nul 2>nul\r\necho nested-errorlevel=%errorlevel%\r\n"
            "dir C:\\Windows\\nonexistent_file_x.zzz >nul 2>nul\r\necho file-errorlevel=%errorlevel%\r\n"
            "dir C:\\Windows >nul 2>nul\r\necho ok-errorlevel=%errorlevel%\r\n";
        WCHAR szBat[MAX_PATH];
        DWORD cb;
        HANDLE h;

        StringCchPrintfW(szBat, _countof(szBat), L"%s.cmd", szBase);
        h = CreateFileW(szBat, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            WriteFile(h, Batch, sizeof(Batch) - 1, &cb, NULL);
            CloseHandle(h);
            StringCchPrintfW(szArgs, _countof(szArgs), L"\"%s\"", szBat);
            dwExit = RunCmd(szArgs, szOut);
            ok(dwExit == 0, "batch exit code %lu\n", dwExit);
            ok(OutputHas(szOut, "batch-errorlevel=1"), "dir in a batch file does not set ERRORLEVEL 1\n");
            ok(OutputHas(szOut, "nested-errorlevel=1"), "cmd /c dir in a batch file does not set ERRORLEVEL 1\n");
            ok(OutputHas(szOut, "file-errorlevel=1"), "dir of a missing file does not set ERRORLEVEL 1\n");
            ok(OutputHas(szOut, "ok-errorlevel=0"), "dir of an existing directory does not set ERRORLEVEL 0\n");
            DeleteFileW(szBat);
        }
        else
            skip("cannot write the batch file\n");
    }

    /* /A:L: a directory with a file, a subdirectory and a junction to it */
    if (!CreateDirectoryW(szBase, NULL) || !CreateDirectoryW(szSub, NULL))
    {
        skip("cannot create %ls\n", szBase);
        goto done;
    }
    {
        HANDLE h = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    StringCchPrintfW(szArgs, _countof(szArgs), L"mklink /j \"%s\" \"%s\" >NUL", szLink, szSub);
    if (RunCmd(szArgs, NULL) != 0 || !(GetFileAttributesW(szLink) & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        skip("cannot create the junction\n");
        goto done;
    }

    /* Windows 10: /al and /a:l list only the junction; /a:-l lists the rest; /a:ld the same as /a:l (a
     * junction is a directory too); /a:l-d matches nothing; a file is not a reparse point */
    {
        static const struct
        {
            INT line; PCWSTR pszSwitch; DWORD dwExit; BOOL bFile, bSub, bLink;
        } s_Attr[] =
        {
            { __LINE__, L"/al",     0, FALSE, FALSE, TRUE },
            { __LINE__, L"/a:l",    0, FALSE, FALSE, TRUE },
            { __LINE__, L"/a:-l",   0, TRUE,  TRUE,  FALSE },
            { __LINE__, L"/a:ld",   0, FALSE, FALSE, TRUE },
            { __LINE__, L"/a:l-d",  1, FALSE, FALSE, FALSE },
        };

        for (i = 0; i < _countof(s_Attr); i++)
        {
            StringCchPrintfW(szArgs, _countof(szArgs), L"dir /b %s \"%s\"", s_Attr[i].pszSwitch, szBase);
            dwExit = RunCmd(szArgs, szOut);
            ok(dwExit == s_Attr[i].dwExit, "line %d: '%ls' exit code %lu, expected %lu\n",
               s_Attr[i].line, szArgs, dwExit, s_Attr[i].dwExit);
            ok(OutputHas(szOut, "file.txt") == s_Attr[i].bFile, "line %d: '%ls' file.txt listed: %d\n",
               s_Attr[i].line, szArgs, !s_Attr[i].bFile);
            ok(OutputHas(szOut, "sub") == s_Attr[i].bSub, "line %d: '%ls' sub listed: %d\n",
               s_Attr[i].line, szArgs, !s_Attr[i].bSub);
            ok(OutputHas(szOut, "link") == s_Attr[i].bLink, "line %d: '%ls' link listed: %d\n",
               s_Attr[i].line, szArgs, !s_Attr[i].bLink);
        }
        StringCchPrintfW(szArgs, _countof(szArgs), L"dir /b /a:l \"%s\"", szFile);
        dwExit = RunCmd(szArgs, NULL);
        ok(dwExit == 1, "'%ls' exit code %lu, expected 1\n", szArgs, dwExit);
    }

done:
    /* RemoveDirectory on the junction removes the link, not its target */
    RemoveDirectoryW(szLink);
    RemoveDirectoryW(szSub);
    DeleteFileW(szFile);
    RemoveDirectoryW(szBase);
    DeleteFileW(szOut);
}
