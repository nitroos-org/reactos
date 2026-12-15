/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe type command: a read that fails part-way is reported
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * type ended the output of a file quietly when a read failed in the middle of it. Here a byte range of the
 * file is locked by this process, so the read of cmd.exe fails with ERROR_LOCK_VIOLATION. The output before
 * the range is kept, the system text of the error goes to StdErr, the ERRORLEVEL stays 0 and the next file
 * is still typed (measured on Windows 10 with the same byte-range lock).
 */

#include "precomp.h"
#include <strsafe.h>

#define FILE_BYTES  19980
#define LINE_BYTES  30
#define LOCK_START  8192
#define LOCK_LEN    4096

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

/* Runs "cmd.exe /d /c type <arg>", StdOut and StdErr to files; returns the exit code of cmd.exe */
static DWORD RunType(PCWSTR pszArg, PCWSTR pszTmp, PCHAR pOut, DWORD cbOut, PDWORD pcbOut, PCHAR pErr, DWORD cbErr)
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
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c type %s", s_ComSpec, pszArg);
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
    *pcbOut = ReadAll(szOutFile, pOut, cbOut);
    ReadAll(szErrFile, pErr, cbErr);
    DeleteFileW(szOutFile);
    DeleteFileW(szErrFile);
    return dwExit;
}

static BOOL WriteLines(PCWSTR pszPath, PCSTR pszTag, DWORD cbTotal)
{
    CHAR line[64];
    DWORD i, n, cb;
    HANDLE h = CreateFileW(pszPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    /* Lines of exactly LINE_BYTES bytes: "<tag> <6 digits> abcdefghijklmnop\r\n" with a tag of 4 characters */
    for (i = 0, n = 0; i + LINE_BYTES <= cbTotal; i += LINE_BYTES, n++)
    {
        StringCchPrintfA(line, sizeof(line), "%s %06lu abcdefghijklmnop\r\n", pszTag, n);
        WriteFile(h, line, LINE_BYTES, &cb, NULL);
    }
    CloseHandle(h);
    return TRUE;
}

START_TEST(typefail)
{
    WCHAR szTmp[MAX_PATH], szBig[MAX_PATH], szGood[MAX_PATH], szArg[2 * MAX_PATH + 16];
    CHAR *pOut, *pErr, szMsg[512];
    DWORD cch, cbOut, dwExit;
    HANDLE hBig;
    static CHAR s_Expect[LOCK_START + 1];

    cch = GetEnvironmentVariableW(L"ComSpec", s_ComSpec, _countof(s_ComSpec));
    if (!cch || cch >= _countof(s_ComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szTmp), szTmp);
    if (!cch || cch >= _countof(szTmp) - 64)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szBig, _countof(szBig), L"%scmdtypefailB%lu.txt", szTmp, GetCurrentProcessId());
    StringCchPrintfW(szGood, _countof(szGood), L"%scmdtypefailG%lu.txt", szTmp, GetCurrentProcessId());
    StringCchCatW(szTmp, _countof(szTmp), L"cmdtypefailC");
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 65536);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 65536);
    if (!pOut || !pErr || !WriteLines(szBig, "line", FILE_BYTES) || !WriteLines(szGood, "good", 300))
    {
        skip("cannot prepare the files\n");
        goto Cleanup;
    }

    /* The system text of ERROR_LOCK_VIOLATION as cmd formats it, without the line end */
    cch = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_LOCK_VIOLATION,
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szMsg, sizeof(szMsg), NULL);
    while (cch && (szMsg[cch - 1] == '\r' || szMsg[cch - 1] == '\n' || szMsg[cch - 1] == ' '))
        szMsg[--cch] = 0;
    ok(cch > 0, "no system text for ERROR_LOCK_VIOLATION\n");

    /* Control: nothing locked, the whole file, nothing on StdErr, ERRORLEVEL 0 */
    StringCchPrintfW(szArg, _countof(szArg), L"\"%s\"", szBig);
    dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
    ok(dwExit == 0, "control: exit code %lu\n", dwExit);
    ok(cbOut == FILE_BYTES, "control: %lu bytes on StdOut\n", cbOut);
    ok(pErr[0] == 0, "control: StdErr is not empty: %s\n", pErr);

    /* Lock the middle of the file with this handle: cmd.exe is another process */
    hBig = CreateFileW(szBig, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hBig == INVALID_HANDLE_VALUE || !LockFile(hBig, LOCK_START, 0, LOCK_LEN, 0))
    {
        skip("cannot lock a byte range, error %lu\n", GetLastError());
        goto Cleanup;
    }
    ReadAll(szBig, s_Expect, sizeof(s_Expect)); /* the bytes before the locked range, read by this handle's owner */

    /* A read in the locked range fails for another process: the file is cut at the range, the text goes to StdErr */
    dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
    ok(dwExit == 0, "locked middle: exit code %lu, Windows keeps 0\n", dwExit);
    ok(cbOut > 0 && cbOut <= LOCK_START, "locked middle: %lu bytes on StdOut\n", cbOut);
    ok(cbOut == 0 || memcmp(pOut, s_Expect, cbOut) == 0, "locked middle: the output is not the start of the file\n");
    ok(strstr(pErr, szMsg) != NULL, "locked middle: StdErr does not contain '%s': '%s'\n", szMsg, pErr);

    /* Two files: the locked one first, the next file is still typed */
    StringCchPrintfW(szArg, _countof(szArg), L"\"%s\" \"%s\"", szBig, szGood);
    dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
    ok(dwExit == 0, "locked then good: exit code %lu\n", dwExit);
    ok(strstr(pOut, "good 000009 abcdefghijklmnop") != NULL, "locked then good: the second file is missing on StdOut\n");
    ok(strstr(pErr, szMsg) != NULL, "locked then good: StdErr does not contain '%s'\n", szMsg);

    /* A missing file after the locked one still sets ERRORLEVEL 1 (open failures are unchanged) */
    StringCchPrintfW(szArg, _countof(szArg), L"\"%s\" \"%snosuchfile\"", szBig, szTmp);
    dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
    ok(dwExit == 1, "locked then missing: exit code %lu\n", dwExit);
    ok(strstr(pErr, szMsg) != NULL, "locked then missing: StdErr does not contain '%s'\n", szMsg);
    UnlockFile(hBig, LOCK_START, 0, LOCK_LEN, 0);

    /* The first read fails: nothing on StdOut, the text on StdErr, ERRORLEVEL 0 */
    if (!LockFile(hBig, 0, 0, LOCK_LEN, 0))
    {
        skip("cannot lock the start of the file\n");
    }
    else
    {
        StringCchPrintfW(szArg, _countof(szArg), L"\"%s\"", szBig);
        dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
        ok(dwExit == 0, "locked start: exit code %lu\n", dwExit);
        ok(cbOut == 0, "locked start: %lu bytes on StdOut\n", cbOut);
        ok(strstr(pErr, szMsg) != NULL, "locked start: StdErr does not contain '%s': '%s'\n", szMsg, pErr);

        /* The paging variant (not a Windows switch) reads line by line and reports the same */
        StringCchPrintfW(szArg, _countof(szArg), L"/p \"%s\"", szBig);
        dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
        ok(dwExit == 0, "locked start, /p: exit code %lu\n", dwExit);
        ok(strstr(pErr, szMsg) != NULL, "locked start, /p: StdErr does not contain '%s': '%s'\n", szMsg, pErr);
        UnlockFile(hBig, 0, 0, LOCK_LEN, 0);
    }

    /* Unlocked again: the whole file, no message */
    StringCchPrintfW(szArg, _countof(szArg), L"\"%s\"", szBig);
    dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
    ok(dwExit == 0 && cbOut == FILE_BYTES && pErr[0] == 0, "unlocked again: exit %lu, %lu bytes, StdErr '%s'\n", dwExit, cbOut, pErr);
    CloseHandle(hBig);

    /* A missing file: the system text alone for one file specification (the name is not repeated); with several
       specifications a second line names the one that failed. ERRORLEVEL 1 (measured on Windows 10). */
    {
        CHAR szNf[512];
        WCHAR szNoSuch[MAX_PATH];

        cch = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_FILE_NOT_FOUND,
                             MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), szNf, sizeof(szNf), NULL);
        while (cch && (szNf[cch - 1] == '\r' || szNf[cch - 1] == '\n' || szNf[cch - 1] == ' '))
            szNf[--cch] = 0;
        StringCchPrintfW(szNoSuch, _countof(szNoSuch), L"%snosuchfile.txt", szTmp);

        StringCchPrintfW(szArg, _countof(szArg), L"\"%s\"", szNoSuch);
        dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
        ok(dwExit == 1, "missing: exit code %lu\n", dwExit);
        ok(strstr(pErr, szNf) != NULL, "missing: StdErr does not contain '%s': '%s'\n", szNf, pErr);
        ok(strstr(pErr, " - ") == NULL && strstr(pErr, "Error occurred while processing") == NULL,
           "missing: more than the system text on StdErr: '%s'\n", pErr);

        StringCchPrintfW(szArg, _countof(szArg), L"\"%s\" \"%s\"", szNoSuch, szGood);
        dwExit = RunType(szArg, szTmp, pOut, 65536, &cbOut, pErr, 65536);
        ok(dwExit == 1, "missing and good: exit code %lu\n", dwExit);
        ok(strstr(pErr, szNf) != NULL, "missing and good: StdErr does not contain '%s': '%s'\n", szNf, pErr);
        ok(strstr(pErr, "Error occurred while processing: ") != NULL,
           "missing and good: no 'Error occurred while processing' line: '%s'\n", pErr);
        ok(strstr(pOut, "good 000009 abcdefghijklmnop") != NULL, "missing and good: the good file is missing on StdOut\n");
    }

Cleanup:
    DeleteFileW(szBig);
    DeleteFileW(szGood);
    if (pOut)
        HeapFree(GetProcessHeap(), 0, pOut);
    if (pErr)
        HeapFree(GetProcessHeap(), 0, pErr);
}
