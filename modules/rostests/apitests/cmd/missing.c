/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe commands dir and move on a directory, a drive or a file that is not there
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10, the same with cmd /c. DIR of a directory that is not there, with a pattern or without
 * one, prints no heading and no summary: "The system cannot find the file specified." on the error stream, or
 * "The system cannot find the path specified." when the drive is not there, and ends with 1. When the directory
 * is there and nothing matches (or a file stands for the directory) the heading goes to the output and "File Not
 * Found" to the error stream. MOVE of a source that is not there prints on the error stream only the system text,
 * without the file name: "file specified" for a file or a directory that is not there, "drive specified" for a
 * drive that is not there, and for a wildcard that matches nothing in a directory that is there its own text,
 * "A duplicate file name exists, or the file" and "cannot be found." on two lines. They all end with 1.
 */

#include "precomp.h"
#include <strsafe.h>

#define FILE_SPEC  "The system cannot find the file specified.\r\n"
#define PATH_SPEC  "The system cannot find the path specified.\r\n"
#define DRIVE_SPEC "The system cannot find the drive specified.\r\n"
#define DUP_TEXT  "A duplicate file name exists, or the file\r\ncannot be found.\r\n"
#define FNF        "File Not Found\r\n"
#define NAME_BAD   "The filename, directory name, or volume label syntax is incorrect.\r\n"
#define PATH_BAD   "The specified path is invalid.\r\n"

static const struct
{
    PCSTR pszCommand;   /* '%' is the drive that is not there */
    UINT uOut;          /* 0: nothing on the output, 1: a heading, 2: not looked at */
    PCSTR pszWantErr;
    DWORD dwExit;
} s_Cases[] =
{
    { "dir nodir\\*.txt", FALSE, FILE_SPEC, 1 },
    { "dir nodir\\*", FALSE, FILE_SPEC, 1 },
    { "dir /b nodir\\*.txt", FALSE, FILE_SPEC, 1 },
    { "dir /s nodir\\*.txt", FALSE, FILE_SPEC, 1 },
    { "dir nodir\\nofile.txt", FALSE, FILE_SPEC, 1 },
    { "dir %:\\*.txt", FALSE, PATH_SPEC, 1 },
    { "dir sub\\nofile.txt", 1, FNF, 1 },
    { "dir nofile*.txt", 1, FNF, 1 },
    { "dir a.txt\\*.txt", 1, FNF, 1 },
    { "move nofile.txt x.txt", FALSE, FILE_SPEC, 1 },
    { "move /y nofile.txt x", FALSE, FILE_SPEC, 1 },
    { "move nodir\\a.txt x.txt", FALSE, FILE_SPEC, 1 },
    { "move nodir\\*.txt x", FALSE, FILE_SPEC, 1 },
    { "move nofile*.txt x", FALSE, DUP_TEXT, 1 },
    { "move nofile?.txt sub", FALSE, DUP_TEXT, 1 },
    { "move %:\\a.txt x", FALSE, DRIVE_SPEC, 1 },
    /* two backslashes right after the drive are not a path (the drive need not be there) */
    { "dir %:\\\\", FALSE, NAME_BAD, 1 },
    { "dir %:\\\\*.txt", FALSE, NAME_BAD, 1 },
    { "dir /b %:\\\\nodir", FALSE, NAME_BAD, 1 },
    { "dir \\\\ /b", FALSE, NAME_BAD, 1 },
    { "dir %:\\\\sub\\\\ /b", FALSE, PATH_BAD, 1 },
    /* every entry is looked at before one is listed, a missing directory stops it all */
    { "dir /b nofile.txt a.txt", 2, "", 0 },
    { "dir /b a.txt nofile.txt", 2, "", 0 },
    { "dir /b nofile.txt nofile2.txt", FALSE, FNF, 1 },
    /* the entries of one directory are one group: File Not Found and the exit code are for the group, and the
       last group decides */
    { "dir /b a.txt sub\\*.zzz", 2, FNF, 1 },
    { "dir /b sub\\*.zzz a.txt", 2, FNF, 0 },
    { "dir /b a.txt .\\nofile.txt", 2, "", 0 },
    { "dir /b nodir\\x a.txt", FALSE, FILE_SPEC, 1 },
    { "dir /b a.txt nodir\\x", FALSE, FILE_SPEC, 1 },
    { "dir /b nodir\\x nodir\\y", FALSE, FILE_SPEC, 1 },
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

START_TEST(missing)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[256];
    CHAR *pOut, *pErr, szCommandA[256];
    DWORD cch, cbOut, cbErr, dwExit, i;
    WCHAR szRoot[4] = L"?:\\";
    WCHAR wcMissing = 0, wc;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    for (wc = L'Z'; wc >= L'D'; wc--)
    {
        szRoot[0] = wc;
        if (GetDriveTypeW(szRoot) == DRIVE_NO_ROOT_DIR)
        {
            wcMissing = wc;
            break;
        }
    }
    cch = GetTempPathW(_countof(szDir), szDir);
    if (!cch || cch >= _countof(szDir) - 40)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szDir + cch, _countof(szDir) - cch, L"missing%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !CreateDirectoryW(szDir, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\sub", szDir);
    ok(CreateDirectoryW(szFile, NULL), "cannot create sub\n");
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\a.txt", szDir);
    ok(WriteText(szFile, "a\r\n"), "cannot write a.txt\n");

    for (i = 0; i < _countof(s_Cases); i++)
    {
        PCSTR pDrive = strchr(s_Cases[i].pszCommand, '%');

        if (pDrive)
        {
            if (!wcMissing)
            {
                skip("every drive letter is in use\n");
                continue;
            }
            StringCchPrintfA(szCommandA, sizeof(szCommandA), "%.*s%c%s", (int)(pDrive - s_Cases[i].pszCommand),
                             s_Cases[i].pszCommand, (char)wcMissing, pDrive + 1);
        }
        else
        {
            StringCchCopyA(szCommandA, sizeof(szCommandA), s_Cases[i].pszCommand);
        }
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", szCommandA);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > so.bin 2> se.bin", szCommand);
        dwExit = RunCmd(szComSpec, szDir, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szDir);
        cbOut = ReadAll(szFile, pOut, 4096);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szDir);
        cbErr = ReadAll(szFile, pErr, 4096);

        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", szCommandA, dwExit, s_Cases[i].dwExit);
        ok(cbErr == strlen(s_Cases[i].pszWantErr) && memcmp(pErr, s_Cases[i].pszWantErr, cbErr) == 0,
           "%s: error stream has %lu bytes \"%.60s\", wanted \"%.60s\"\n", szCommandA, cbErr, pErr, s_Cases[i].pszWantErr);
        if (s_Cases[i].uOut == 1)
            ok(strstr(pOut, "Directory of ") != NULL, "%s: no heading on the output (%lu bytes)\n", szCommandA, cbOut);
        else if (s_Cases[i].uOut == 0)
            ok(cbOut == 0, "%s: %lu bytes on the output, wanted none\n", szCommandA, cbOut);
    }

    /* The same under another cmd /c: the exit code and the streams do not change */
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c dir nodir\\*.txt > so.bin 2> se.bin", szComSpec);
    dwExit = RunCmd(szComSpec, szDir, szCmd);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szDir);
    cbErr = ReadAll(szFile, pErr, 4096);
    ok(dwExit == 1, "nested cmd /c: exit code %lu, wanted 1\n", dwExit);
    ok(cbErr == strlen(FILE_SPEC) && memcmp(pErr, FILE_SPEC, cbErr) == 0, "nested cmd /c: error stream has %lu bytes\n", cbErr);

    /* Clean up what the test made */
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\a.txt", szDir);
    DeleteFileW(szFile);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\sub", szDir);
    RemoveDirectoryW(szFile);
    RemoveDirectoryW(szDir);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
}
