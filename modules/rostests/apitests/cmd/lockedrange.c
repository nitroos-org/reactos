/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe copy and more commands on a file with a byte range locked by another process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A byte range of the source is locked by this process (cmd.exe is another process). Measured on Windows 10 with
 * the same lock: copy prints the system text of the error (StdErr for a copy to a file, StdOut for "con" and for a
 * joined copy), "0 file(s) copied." on StdOut, leaves no destination and sets ERRORLEVEL 1; a wildcard copy goes on
 * with the next file; more shows the whole file without an error, also when all of it is locked.
 */

#include "precomp.h"
#include <strsafe.h>

#define BIG_BYTES   19980
#define LINE_BYTES  30
#define LOCK_START  8192
#define LOCK_LEN    4096
#define BUF_BYTES   65536

static WCHAR s_ComSpec[MAX_PATH];

static HANDLE OpenCapture(PCWSTR pszPath)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    return CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

static DWORD ReadAll(PCWSTR pszPath, PCHAR pBuf, DWORD cbBuf)
{
    DWORD cb = 0;
    HANDLE h = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    if (!ReadFile(h, pBuf, cbBuf - 1, &cb, NULL))
        cb = 0;
    CloseHandle(h);
    pBuf[cb] = 0;
    return cb;
}

/* Runs "cmd.exe /d /c <command>", StdOut and StdErr to files; returns the exit code of cmd.exe */
static DWORD RunCmd(PCWSTR pszCommand, PCWSTR pszTmp, PCHAR pOut, PDWORD pcbOut, PCHAR pErr)
{
    WCHAR szCmd[2048], szOutFile[MAX_PATH], szErrFile[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hOut, hErr;
    DWORD dwExit = (DWORD)-1;

    StringCchPrintfW(szOutFile, _countof(szOutFile), L"%s.out", pszTmp);
    StringCchPrintfW(szErrFile, _countof(szErrFile), L"%s.err", pszTmp);
    hOut = OpenCapture(szOutFile);
    hErr = OpenCapture(szErrFile);
    if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE)
    {
        ok(0, "cannot create the capture files, error %lu\n", GetLastError());
        return dwExit;
    }
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c %s", s_ComSpec, pszCommand);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut;
    si.hStdError = hErr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        CloseHandle(hOut);
        CloseHandle(hErr);
        return dwExit;
    }
    CloseHandle(hOut);
    CloseHandle(hErr);
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    *pcbOut = ReadAll(szOutFile, pOut, BUF_BYTES);
    ReadAll(szErrFile, pErr, BUF_BYTES);
    DeleteFileW(szOutFile);
    DeleteFileW(szErrFile);
    return dwExit;
}

static BOOL WriteLines(PCWSTR pszPath, PCSTR pszTag, DWORD cbTotal)
{
    CHAR line[64];
    DWORD i, n, cb;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    for (i = 0, n = 0; i + LINE_BYTES <= cbTotal; i += LINE_BYTES, n++)
    {
        StringCchPrintfA(line, sizeof(line), "%s %06lu abcdefghijklmnop\r\n", pszTag, n);
        WriteFile(h, line, LINE_BYTES, &cb, NULL);
    }
    CloseHandle(h);
    return TRUE;
}

static HANDLE LockedHandle(PCWSTR pszPath, DWORD dwStart, DWORD dwLen)
{
    HANDLE h = CreateFileW(pszPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE && !LockFile(h, dwStart, 0, dwLen, 0))
    {
        CloseHandle(h);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

START_TEST(lockedrange)
{
    WCHAR szDir[MAX_PATH], szBig[MAX_PATH], szGood[MAX_PATH], szSrc[MAX_PATH], szDst[MAX_PATH], szOutDir[MAX_PATH];
    WCHAR szA[MAX_PATH], szB[MAX_PATH], szCap[MAX_PATH], szCmd[4 * MAX_PATH];
    CHAR *pOut, *pErr, *pFile, szMsg[512];
    DWORD cch, cbOut, dwExit, cbFile;
    HANDLE hBig, hA;

    cch = GetEnvironmentVariableW(L"ComSpec", s_ComSpec, _countof(s_ComSpec));
    if (!cch || cch >= _countof(s_ComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szDir), szDir);
    if (!cch || cch >= _countof(szDir) - 80)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szCap, _countof(szCap), L"%scmdlockedC%lu", szDir, GetCurrentProcessId());
    StringCchPrintfW(szOutDir, _countof(szOutDir), L"%scmdlocked%lu", szDir, GetCurrentProcessId());
    StringCchCopyW(szDir, _countof(szDir), szOutDir);
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUF_BYTES);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUF_BYTES);
    pFile = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUF_BYTES);
    if (!pOut || !pErr || !pFile || !CreateDirectoryW(szDir, NULL))
    {
        skip("cannot prepare the directory\n");
        return;
    }
    StringCchPrintfW(szBig, _countof(szBig), L"%s\\big.txt", szDir);
    StringCchPrintfW(szGood, _countof(szGood), L"%s\\good.txt", szDir);
    StringCchPrintfW(szSrc, _countof(szSrc), L"%s\\src", szDir);
    StringCchPrintfW(szDst, _countof(szDst), L"%s\\dst", szDir);
    CreateDirectoryW(szSrc, NULL);
    CreateDirectoryW(szDst, NULL);
    StringCchPrintfW(szA, _countof(szA), L"%s\\a-big.txt", szSrc);
    StringCchPrintfW(szB, _countof(szB), L"%s\\b-good.txt", szSrc);
    if (!WriteLines(szBig, "line", BIG_BYTES) || !WriteLines(szGood, "good", 300) ||
        !WriteLines(szA, "line", BIG_BYTES) || !WriteLines(szB, "good", 300))
    {
        skip("cannot prepare the files\n");
        goto Cleanup;
    }
    cbFile = ReadAll(szBig, pFile, BUF_BYTES);
    ok(cbFile == BIG_BYTES, "file size %lu\n", cbFile);

    cch = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_LOCK_VIOLATION,
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szMsg, sizeof(szMsg), NULL);
    while (cch && (szMsg[cch - 1] == '\r' || szMsg[cch - 1] == '\n' || szMsg[cch - 1] == ' '))
        szMsg[--cch] = 0;
    ok(cch > 0, "no system text for ERROR_LOCK_VIOLATION\n");

    /* Control: nothing locked */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\" \"%s\\ctl.txt\"", szGood, szDst);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 0, "control: exit code %lu\n", dwExit);
    ok(strstr(pOut, "1 file(s) copied") != NULL, "control: StdOut '%s'\n", pOut);
    ok(pErr[0] == 0, "control: StdErr '%s'\n", pErr);

    hBig = LockedHandle(szBig, LOCK_START, LOCK_LEN);
    hA = LockedHandle(szA, LOCK_START, LOCK_LEN);
    if (hBig == INVALID_HANDLE_VALUE || hA == INVALID_HANDLE_VALUE)
    {
        skip("cannot lock a byte range, error %lu\n", GetLastError());
        goto Cleanup;
    }

    /* copy to a file: the text on StdErr, the count on StdOut, no destination, ERRORLEVEL 1 */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\" \"%s\\c1.txt\"", szBig, szDst);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 1, "copy to file: exit code %lu\n", dwExit);
    ok(strstr(pErr, szMsg) != NULL, "copy to file: StdErr does not contain '%s': '%s'\n", szMsg, pErr);
    ok(strstr(pOut, "0 file(s) copied") != NULL, "copy to file: StdOut '%s'\n", pOut);
    ok(strstr(pOut, "Cannot open source") == NULL && strstr(pOut, "Error writing") == NULL,
       "copy to file: old error lines on StdOut '%s'\n", pOut);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\c1.txt", szDst);
    ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "copy to file: a destination was left\n");

    /* copy to con: the text and the count both on StdOut */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\" con", szBig);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 1, "copy to con: exit code %lu\n", dwExit);
    ok(strstr(pOut, szMsg) != NULL, "copy to con: StdOut does not contain '%s': '%s'\n", szMsg, pOut);
    ok(strstr(pOut, "0 file(s) copied") != NULL, "copy to con: StdOut '%s'\n", pOut);

    /* a joined copy: the name, the text on StdOut, nothing copied, the rest is not done */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\"+\"%s\" \"%s\\c3.txt\"", szBig, szGood, szDst);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 1, "joined copy: exit code %lu\n", dwExit);
    ok(strstr(pOut, szMsg) != NULL, "joined copy: StdOut does not contain '%s': '%s'\n", szMsg, pOut);
    ok(strstr(pOut, "0 file(s) copied") != NULL, "joined copy: StdOut '%s'\n", pOut);
    ok(strstr(pOut, "good.txt") == NULL, "joined copy: went on with the next part: '%s'\n", pOut);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\c3.txt", szDst);
    ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "joined copy: a destination was left\n");

    /* a joined copy that fails in its second part leaves no destination either */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\"+\"%s\" \"%s\\c4.txt\"", szGood, szBig, szDst);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 1, "joined copy, locked part second: exit code %lu\n", dwExit);
    ok(strstr(pOut, "0 file(s) copied") != NULL, "joined copy, locked part second: StdOut '%s'\n", pOut);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\c4.txt", szDst);
    ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "joined copy, locked part second: a destination was left\n");

    /* a wildcard copy goes on with the next file */
    StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\\*.txt\" \"%s\\\"", szSrc, szDst);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 1, "wildcard copy: exit code %lu\n", dwExit);
    ok(strstr(pErr, szMsg) != NULL, "wildcard copy: StdErr does not contain '%s': '%s'\n", szMsg, pErr);
    ok(strstr(pOut, "1 file(s) copied") != NULL, "wildcard copy: StdOut '%s'\n", pOut);
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\b-good.txt", szDst);
    ok(GetFileAttributesW(szCmd) != INVALID_FILE_ATTRIBUTES, "wildcard copy: the second file was not copied\n");
    StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\a-big.txt", szDst);
    ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "wildcard copy: a destination was left for the locked file\n");

    /* more shows the whole file without an error: redirected to StdIn and by name */
    StringCchPrintfW(szCmd, _countof(szCmd), L"more < \"%s\"", szBig);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(dwExit == 0, "more < locked: exit code %lu\n", dwExit);
    ok(strstr(pOut, "line 000300 abcdefghijklmnop") != NULL && strstr(pOut, "line 000665 abcdefghijklmnop") != NULL,
       "more < locked: the locked range or the end of the file is missing (%lu bytes)\n", cbOut);
    ok(pErr[0] == 0, "more < locked: StdErr '%s'\n", pErr);
    StringCchPrintfW(szCmd, _countof(szCmd), L"more \"%s\"", szBig);
    dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
    ok(strstr(pOut, "line 000300 abcdefghijklmnop") != NULL && strstr(pOut, "line 000665 abcdefghijklmnop") != NULL,
       "more locked: the locked range or the end of the file is missing (%lu bytes)\n", cbOut);
    UnlockFile(hBig, LOCK_START, 0, LOCK_LEN, 0);
    if (LockFile(hBig, 0, 0, BIG_BYTES, 0)) /* all of the file */
    {
        StringCchPrintfW(szCmd, _countof(szCmd), L"more < \"%s\"", szBig);
        dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
        ok(strstr(pOut, "line 000000 abcdefghijklmnop") != NULL && strstr(pOut, "line 000300 abcdefghijklmnop") != NULL &&
           strstr(pOut, "line 000665 abcdefghijklmnop") != NULL,
           "more < all locked: part of the file is missing (%lu bytes)\n", cbOut);
    }
    else
    {
        skip("cannot lock all of the file\n");
    }

    CloseHandle(hBig);
    CloseHandle(hA);

    /* Other failures of a part of a joined copy (measured on Windows 10): a part that does not exist is skipped without
       a word (the first one stops the copy with the text on StdOut); a part another process holds open exclusively
       fails alone on StdErr and the next part is copied (ERRORLEVEL 1, the count stays 1). */
    {
        CHAR szNf[512], szUsed[512];
        WCHAR szHeld[MAX_PATH];
        HANDLE hHeld;
        DWORD dwSize;

        cch = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_FILE_NOT_FOUND,
                             MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szNf, sizeof(szNf), NULL);
        while (cch && (szNf[cch - 1] == '\r' || szNf[cch - 1] == '\n' || szNf[cch - 1] == ' '))
            szNf[--cch] = 0;
        cch = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_SHARING_VIOLATION,
                             MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szUsed, sizeof(szUsed), NULL);
        while (cch && (szUsed[cch - 1] == '\r' || szUsed[cch - 1] == '\n' || szUsed[cch - 1] == ' '))
            szUsed[--cch] = 0;

        StringCchPrintfW(szHeld, _countof(szHeld), L"%s\\held.txt", szDir);
        WriteLines(szHeld, "held", 300);

        /* a missing part in the middle: skipped silently */
        StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\"+\"%s\\nosuchpart.txt\"+\"%s\" \"%s\\j1.txt\"", szGood, szDir, szGood, szDst);
        dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
        ok(dwExit == 0, "joined copy, missing part: exit code %lu\n", dwExit);
        ok(strstr(pOut, "1 file(s) copied") != NULL, "joined copy, missing part: StdOut '%s'\n", pOut);
        ok(strstr(pOut, szNf) == NULL && strstr(pErr, szNf) == NULL, "joined copy, missing part: the text was printed\n");
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\j1.txt", szDst);
        ok(GetFileAttributesW(szCmd) != INVALID_FILE_ATTRIBUTES, "joined copy, missing part: no destination\n");

        /* the first part missing: the text on StdOut, no count, no destination */
        StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\\nosuchpart.txt\"+\"%s\" \"%s\\j2.txt\"", szDir, szGood, szDst);
        dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
        ok(dwExit == 1, "joined copy, missing first part: exit code %lu\n", dwExit);
        ok(strstr(pOut, szNf) != NULL, "joined copy, missing first part: StdOut does not contain '%s': '%s'\n", szNf, pOut);
        ok(strstr(pOut, "nosuchpart") == NULL, "joined copy, missing first part: the name was printed: '%s'\n", pOut);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\j2.txt", szDst);
        ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "joined copy, missing first part: a destination was left\n");

        hHeld = CreateFileW(szHeld, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (hHeld == INVALID_HANDLE_VALUE)
        {
            skip("cannot hold a file open exclusively, error %lu\n", GetLastError());
        }
        else
        {
            /* a part held open exclusively: its text on StdErr, the next part is copied */
            StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\"+\"%s\"+\"%s\" \"%s\\j3.txt\"", szGood, szHeld, szB, szDst);
            dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
            ok(dwExit == 1, "joined copy, held part: exit code %lu\n", dwExit);
            ok(strstr(pErr, szUsed) != NULL, "joined copy, held part: StdErr does not contain '%s': '%s'\n", szUsed, pErr);
            ok(strstr(pOut, "1 file(s) copied") != NULL, "joined copy, held part: StdOut '%s'\n", pOut);
            ok(strstr(pOut, "Cannot open source") == NULL, "joined copy, held part: old error lines '%s'\n", pOut);
            StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\j3.txt", szDst);
            hA = CreateFileW(szCmd, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            dwSize = hA == INVALID_HANDLE_VALUE ? 0 : GetFileSize(hA, NULL);
            if (hA != INVALID_HANDLE_VALUE) CloseHandle(hA);
            ok(dwSize >= 600 && dwSize <= 602, "joined copy, held part: the destination has %lu bytes (the two other parts are 600)\n", dwSize);

            /* a plain copy of it: the text on StdErr, 0 copied, no destination */
            StringCchPrintfW(szCmd, _countof(szCmd), L"copy \"%s\" \"%s\\j4.txt\"", szHeld, szDst);
            dwExit = RunCmd(szCmd, szCap, pOut, &cbOut, pErr);
            ok(dwExit == 1, "copy of a held file: exit code %lu\n", dwExit);
            ok(strstr(pErr, szUsed) != NULL, "copy of a held file: StdErr does not contain '%s': '%s'\n", szUsed, pErr);
            ok(strstr(pOut, "0 file(s) copied") != NULL, "copy of a held file: StdOut '%s'\n", pOut);
            StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\j4.txt", szDst);
            ok(GetFileAttributesW(szCmd) == INVALID_FILE_ATTRIBUTES, "copy of a held file: a destination was left\n");
            CloseHandle(hHeld);
        }
        StringCchPrintfW(szHeld, _countof(szHeld), L"%s\\held.txt", szDir);
        DeleteFileW(szHeld);
    }

Cleanup:
    {
        static const PCWSTR files[] = { L"ctl.txt", L"b-good.txt", L"c1.txt", L"c3.txt", L"c4.txt", L"j1.txt", L"j2.txt", L"j3.txt", L"j4.txt" };
        UINT i;
        for (i = 0; i < _countof(files); i++)
        {
            StringCchPrintfW(szCmd, _countof(szCmd), L"%s\\dst\\%s", szOutDir, files[i]);
            DeleteFileW(szCmd);
        }
    }
    DeleteFileW(szA);
    DeleteFileW(szB);
    DeleteFileW(szBig);
    DeleteFileW(szGood);
    RemoveDirectoryW(szSrc);
    RemoveDirectoryW(szDst);
    RemoveDirectoryW(szDir);
    if (pOut)
        HeapFree(GetProcessHeap(), 0, pOut);
    if (pErr)
        HeapFree(GetProcessHeap(), 0, pErr);
    if (pFile)
        HeapFree(GetProcessHeap(), 0, pFile);
}
