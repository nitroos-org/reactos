/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the line ends that the more command writes to a file or a pipe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: whatever the line ends of its input (CR LF or LF only, ANSI or UTF-16 with a byte
 * order mark), more writes ANSI text with CR LF at the end of every line: 300 bytes for ten lines of 28
 * characters. It used to write CR CR LF. Read from a pipe, it adds one more CR LF at the end (302 bytes), and a
 * text that does not end in a line end, or an empty StdIn that is a device (nul), gets one; an empty file gets nothing.
 */

#include "precomp.h"
#include <strsafe.h>

#define LINES       10
#define TEXT_BYTES  300     /* LINES lines of "line NNNNNN abcdefghijklmnop" and CR LF */
#define BUF_BYTES   4096

static CHAR s_Expected[TEXT_BYTES + 1];

static BOOL WriteFileBytes(PCWSTR pszPath, const BYTE *pData, DWORD cb)
{
    DWORD dwWritten;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    if (cb)
        WriteFile(h, pData, cb, &dwWritten, NULL);
    CloseHandle(h);
    return TRUE;
}

/* The ten lines, with the line end given (CR LF or LF), as ANSI or as UTF-16 with a byte order mark */
static BOOL WriteInput(PCWSTR pszPath, BOOL bCrLf, BOOL bUtf16)
{
    BYTE buf[2 * (TEXT_BYTES + 2)];
    CHAR line[64];
    DWORD i, j, cb = 0;

    if (bUtf16)
    {
        buf[cb++] = 0xFF;
        buf[cb++] = 0xFE;
    }
    for (i = 0; i < LINES; i++)
    {
        StringCchPrintfA(line, sizeof(line), "line %06lu abcdefghijklmnop%s", i, bCrLf ? "\r\n" : "\n");
        for (j = 0; line[j]; j++)
        {
            buf[cb++] = (BYTE)line[j];
            if (bUtf16)
                buf[cb++] = 0;
        }
    }
    return WriteFileBytes(pszPath, buf, cb);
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

/*
 * Runs a command line with StdIn from a file (when pszIn is not NULL), and StdOut to a file or to a pipe that is
 * read here. Returns the number of bytes that were written to StdOut.
 */
static DWORD RunCapture(PCWSTR pszCmdLine, PCWSTR pszIn, PCWSTR pszOutFile, BOOL bPipe, PCHAR pOut)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR szCmd[1024];
    HANDLE hIn = INVALID_HANDLE_VALUE, hOut = INVALID_HANDLE_VALUE, hRead = INVALID_HANDLE_VALUE;
    DWORD cb = 0, dwRead, dwExit = (DWORD)-1;

    StringCchCopyW(szCmd, _countof(szCmd), pszCmdLine);
    if (pszIn)
        hIn = CreateFileW(pszIn, GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    else
        hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (bPipe)
    {
        if (!CreatePipe(&hRead, &hOut, &sa, 0))
            return 0;
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    }
    else
    {
        hOut = CreateFileW(pszOutFile, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE)
    {
        ok(0, "cannot prepare the handles, error %lu\n", GetLastError());
        return 0;
    }

    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hIn;
    si.hStdOutput = hOut;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess '%ls' failed, error %lu\n", pszCmdLine, GetLastError());
        return 0;
    }
    if (pszIn)
        CloseHandle(hIn);
    CloseHandle(hOut);

    if (bPipe)
    {
        /* Read until the writer has gone */
        while (cb < BUF_BYTES - 1 && ReadFile(hRead, pOut + cb, BUF_BYTES - 1 - cb, &dwRead, NULL) && dwRead)
            cb += dwRead;
        pOut[cb] = 0;
        CloseHandle(hRead);
    }
    if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (!bPipe)
        cb = ReadAll(pszOutFile, pOut, BUF_BYTES);
    return cb;
}

static void CheckText(PCSTR pszWhat, PCSTR pszInput, PCHAR pOut, DWORD cb, PCSTR pszTail)
{
    CHAR szWant[TEXT_BYTES + 8];

    StringCchPrintfA(szWant, sizeof(szWant), "%s%s", s_Expected, pszTail);
    ok(cb == strlen(szWant), "%s of %s: %lu bytes, expected %lu\n", pszWhat, pszInput, cb, (DWORD)strlen(szWant));
    ok(cb == strlen(szWant) && memcmp(pOut, szWant, cb) == 0, "%s of %s: the text is not as expected\n", pszWhat, pszInput);
}

static void CheckExact(PCSTR pszWhat, PCHAR pOut, DWORD cb, PCSTR pszWant)
{
    ok(cb == strlen(pszWant) && memcmp(pOut, pszWant, cb) == 0,
       "%s: got %lu bytes, expected '%s' (%lu bytes)\n", pszWhat, cb, pszWant, (DWORD)strlen(pszWant));
}

START_TEST(moreeol)
{
    static const struct { PCSTR pszName; BOOL bCrLf; BOOL bUtf16; } inputs[] =
    {
        { "CR LF ANSI", TRUE, FALSE },
        { "LF ANSI", FALSE, FALSE },
        { "CR LF UTF-16", TRUE, TRUE },
        { "LF UTF-16", FALSE, TRUE },
    };
    WCHAR szDir[MAX_PATH], szIn[MAX_PATH], szOutF[MAX_PATH], szCmd[2 * MAX_PATH], szComSpec[MAX_PATH];
    CHAR *pOut;
    DWORD cch, cb, i, n;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szDir), szDir);
    if (!cch || cch >= _countof(szDir) - 60)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szDir + cch, _countof(szDir) - cch, L"moreeol%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUF_BYTES);
    if (!pOut || !CreateDirectoryW(szDir, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    for (i = 0, n = 0; i < LINES; i++, n += 30)
        StringCchPrintfA(s_Expected + n, sizeof(s_Expected) - n, "line %06lu abcdefghijklmnop\r\n", i);
    ok(n == TEXT_BYTES, "internal: %lu\n", n);
    StringCchPrintfW(szIn, _countof(szIn), L"%s\\in.txt", szDir);
    StringCchPrintfW(szOutF, _countof(szOutF), L"%s\\out.bin", szDir);

    for (i = 0; i < _countof(inputs); i++)
    {
        ok(WriteInput(szIn, inputs[i].bCrLf, inputs[i].bUtf16), "cannot write the input\n");

        /* StdIn from a file, StdOut to a file, then to a pipe */
        cb = RunCapture(L"more.com", szIn, szOutF, FALSE, pOut);
        CheckText("more < file > file", inputs[i].pszName, pOut, cb, "");
        cb = RunCapture(L"more.com", szIn, NULL, TRUE, pOut);
        CheckText("more < file | pipe", inputs[i].pszName, pOut, cb, "");

        /* The file by name */
        StringCchPrintfW(szCmd, _countof(szCmd), L"more.com \"%s\"", szIn);
        cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
        CheckText("more file > file", inputs[i].pszName, pOut, cb, "");

        /* The text of type through a pipe into more: one more line end at the end */
        StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c type \"%s\" | more", szComSpec, szIn);
        cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
        CheckText("type file | more > file", inputs[i].pszName, pOut, cb, "\r\n");
    }

    /* A text without a last line end, an empty StdIn and an empty file, as measured on Windows 10 */
    ok(WriteFileBytes(szIn, (const BYTE *)"abc", 3), "cannot write the input\n");
    cb = RunCapture(L"more.com", szIn, szOutF, FALSE, pOut);
    CheckExact("more < file without a last line end", pOut, cb, "abc\r\n");
    StringCchPrintfW(szCmd, _countof(szCmd), L"more.com \"%s\"", szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("more file without a last line end", pOut, cb, "abc\r\n");
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c type \"%s\" | more", szComSpec, szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("type file without a last line end | more", pOut, cb, "abc\r\n");

    ok(WriteFileBytes(szIn, NULL, 0), "cannot write the input\n");
    cb = RunCapture(L"more.com", szIn, szOutF, FALSE, pOut);
    CheckExact("more < empty file", pOut, cb, "");
    StringCchPrintfW(szCmd, _countof(szCmd), L"more.com \"%s\"", szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("more empty file", pOut, cb, "");
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c type \"%s\" | more", szComSpec, szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("type empty file | more", pOut, cb, "\r\n");

    /* An empty StdIn that is a device gives a line end */
    cb = RunCapture(L"more.com", L"NUL", szOutF, FALSE, pOut);
    CheckExact("more < nul", pOut, cb, "\r\n");

    /* A single byte is text, not the start of a byte order mark that never came */
    ok(WriteFileBytes(szIn, (const BYTE *)"z", 1), "cannot write the input\n");
    cb = RunCapture(L"more.com", szIn, szOutF, FALSE, pOut);
    CheckExact("more < one byte", pOut, cb, "z\r\n");
    cb = RunCapture(L"more.com", szIn, NULL, TRUE, pOut);
    CheckExact("more < one byte | pipe", pOut, cb, "z\r\n");
    StringCchPrintfW(szCmd, _countof(szCmd), L"more.com \"%s\"", szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("more one byte", pOut, cb, "z\r\n");
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /d /c type \"%s\" | more", szComSpec, szIn);
    cb = RunCapture(szCmd, NULL, szOutF, FALSE, pOut);
    CheckExact("type one byte | more", pOut, cb, "z\r\n");
    ok(WriteFileBytes(szIn, (const BYTE *)"xyz", 3), "cannot write the input\n");
    cb = RunCapture(L"more.com", szIn, szOutF, FALSE, pOut);
    CheckExact("more < three bytes", pOut, cb, "xyz\r\n");

    DeleteFileW(szIn);
    DeleteFileW(szOutF);
    RemoveDirectoryW(szDir);
    HeapFree(GetProcessHeap(), 0, pOut);
}
