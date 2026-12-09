/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe SET /P command reading from a redirected file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * SET /P reads one line of the standard input. When that is a file it must return with the first line and
 * leave the rest of the file unread for the next reader, instead of waiting for a console or taking the whole
 * file. What the variable holds after a file without a line end or an empty file is only reported: those
 * Windows rows are not recorded.
 */

#include "precomp.h"
#include <strsafe.h>

static WCHAR s_ComSpec[MAX_PATH];

static BOOL WriteBytes(PCWSTR pszPath, const char *pData, DWORD cb)
{
    DWORD cbWritten = 0;
    HANDLE hFile = CreateFileW(pszPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    if (cb)
        WriteFile(hFile, pData, cb, &cbWritten, NULL);
    CloseHandle(hFile);
    return cbWritten == cb;
}

/* The text of a small ANSI file, without the line end; "" when it is not there */
static void ReadText(PCWSTR pszPath, char *pszOut, DWORD cbOut)
{
    DWORD cb = 0;
    HANDLE hFile = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    pszOut[0] = 0;
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(hFile, pszOut, cbOut - 1, &cb, NULL))
        cb = 0;
    CloseHandle(hFile);
    pszOut[cb] = 0;
    while (cb && (pszOut[cb - 1] == '\r' || pszOut[cb - 1] == '\n'))
        pszOut[--cb] = 0;
}

/* Runs a batch file hidden and waits at most 30 seconds. Returns FALSE when it did not end. */
static BOOL RunBatch(PCWSTR pszBatch)
{
    WCHAR szCmd[2048];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD dwWait;

    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /q /c \"%s\"", s_ComSpec, pszBatch);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        return TRUE;
    }
    dwWait = WaitForSingleObject(pi.hProcess, 30000);
    if (dwWait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return dwWait == WAIT_OBJECT_0;
}

/*
 * Writes the input file, reads it with SET /P (once into X, or twice into A and B from one redirection) in
 * a batch file and compares what the three variables hold. pszExpect NULL: only report it.
 */
static void
CheckCase(PCWSTR pszDir, PCSTR pszName, const char *pData, DWORD cb, BOOL bTwoReads, PCSTR pszExpect)
{
    WCHAR szIn[MAX_PATH], szBat[MAX_PATH], szOut[MAX_PATH];
    char szBatch[1024], szResult[128];
    BOOL bEnded;

    StringCchPrintfW(szIn, _countof(szIn), L"%s\\in.txt", pszDir);
    StringCchPrintfW(szBat, _countof(szBat), L"%s\\t.cmd", pszDir);
    StringCchPrintfW(szOut, _countof(szOut), L"%s\\out.txt", pszDir);
    DeleteFileW(szOut);

    ok(WriteBytes(szIn, pData, cb), "%s: cannot write the input\n", pszName);

    /* The variables are set before: an input without a line leaves them as they are */
    StringCchPrintfA(szBatch, sizeof(szBatch),
                     "@echo off\r\nset X=old\r\nset A=oldA\r\nset B=oldB\r\n%s\"%S\"\r\necho [%%X%%][%%A%%][%%B%%]>\"%S\"\r\n",
                     bTwoReads ? "(set /p A=& set /p B=)<" : "set /p X=<", szIn, szOut);
    ok(WriteBytes(szBat, szBatch, (DWORD)strlen(szBatch)), "%s: cannot write the batch file\n", pszName);

    bEnded = RunBatch(szBat);
    ok(bEnded, "%s: SET /P did not return\n", pszName);
    ReadText(szOut, szResult, sizeof(szResult));
    if (pszExpect)
        ok(strcmp(szResult, pszExpect) == 0, "%s: got '%s', expected '%s'\n", pszName, szResult, pszExpect);
    else
        trace("%s: got '%s' (not compared: the Windows row is not recorded)\n", pszName, szResult);

    DeleteFileW(szIn);
    DeleteFileW(szBat);
    DeleteFileW(szOut);
}

START_TEST(setp)
{
    WCHAR szBase[MAX_PATH], szDir[MAX_PATH];
    DWORD cch;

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
    StringCchPrintfW(szDir, _countof(szDir), L"%s\\cmdsetp%lu", szBase, GetCurrentProcessId());
    ok(CreateDirectoryW(szDir, NULL), "cannot create %ls, error %lu\n", szDir, GetLastError());

    CheckCase(szDir, "line with CR LF", "abc\r\n", 5, FALSE, "[abc][oldA][oldB]");
    CheckCase(szDir, "line with LF", "abc\n", 4, FALSE, "[abc][oldA][oldB]");
    CheckCase(szDir, "first of two lines", "abc\r\ndef\r\n", 10, FALSE, "[abc][oldA][oldB]");
    CheckCase(szDir, "text with spaces", "a b  c\r\n", 8, FALSE, "[a b  c][oldA][oldB]");
    /* a read takes one line: the next read of the same input gets the next line */
    CheckCase(szDir, "two reads", "abc\r\ndef\r\n", 10, TRUE, "[old][abc][def]");
    /* The Windows rows for a file without a line end and for an empty file are not recorded: both must return */
    CheckCase(szDir, "no line end", "abc", 3, FALSE, NULL);
    CheckCase(szDir, "empty file", "", 0, FALSE, NULL);

    RemoveDirectoryW(szDir);
}
