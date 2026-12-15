/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the cmd.exe type command and the find program with UTF-16 little-endian input
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10. TYPE of a file with a UTF-16 little-endian byte order mark writes it converted to the
 * console code page ('?' for a character the page does not have), without the mark and with the line ends as they
 * are in the file; a file without a mark, and a file that holds only a mark, are not converted (the second one
 * shows nothing). FIND takes a UTF-16 little-endian file or standard input, with a mark or without one, converts
 * it the same way and ends every line in CR LF, also the last one; a pipe is not looked at. A file that is not
 * UTF-16 passes through as it is.
 */

#include "precomp.h"
#include <strsafe.h>


static const struct
{
    PCSTR pszName;
    BOOL bMark;
    PCSTR pszText;      /* ASCII; '@' is U+00E9, '#' is U+20AC, '$' is U+0416 */
} s_Files[] =
{
    { "bom.txt",     TRUE,  "line 1\r\nline 2\r\n" },
    { "lf.txt",      TRUE,  "line 1\nline 2\n" },
    { "nobom.txt",   FALSE, "line 1\r\nline 2\r\n" },
    { "uni.txt",     TRUE,  "caf@ # $ line\r\n" },
    { "uninb.txt",   FALSE, "caf@ # $ line\r\n" },
    { "nonl.txt",    TRUE,  "abc" },
    { "bomonly.txt", TRUE,  "" },
};

static const struct
{
    UINT uCodePage;
    PCSTR pszCommand;
    PCSTR pszWant;
    BOOL bWide;         /* the file is expected back as it is, so as 16-bit text */
} s_Cases[] =
{
#define CASE(cp, cmd, want) { cp, cmd, want, FALSE }
    CASE(437,  "type bom.txt", "line 1\r\nline 2\r\n"),
    CASE(437,  "type lf.txt", "line 1\nline 2\n"),
    { 437,     "type nobom.txt", "line 1\r\nline 2\r\n", TRUE },
    CASE(437,  "type uni.txt", "caf\x82 ? ? line\r\n"),
    CASE(1252, "type uni.txt", "caf\xe9 \x80 ? line\r\n"),
    CASE(437,  "type nonl.txt", "abc"),
    CASE(437,  "type bomonly.txt", ""),
    CASE(437,  "type ansi.txt", "caf\xe9 line\r\n"),
    CASE(437,  "type bom.txt | find \"line\"", "line 1\r\nline 2\r\n"),
    CASE(437,  "find \"line\" bom.txt", "\r\n---------- BOM.TXT\r\nline 1\r\nline 2\r\n"),
    CASE(437,  "find \"line\" < bom.txt", "line 1\r\nline 2\r\n"),
    CASE(437,  "find \"line\" < lf.txt", "line 1\r\nline 2\r\n"),
    CASE(437,  "find \"line\" nobom.txt", "\r\n---------- NOBOM.TXT\r\nline 1\r\nline 2\r\n"),
    CASE(437,  "find \"line\" < nobom.txt", "line 1\r\nline 2\r\n"),
    CASE(437,  "find /c \"line\" lf.txt", "\r\n---------- LF.TXT: 2\r\n"),
    CASE(437,  "find \"line\" < uni.txt", "caf\x82 ? ? line\r\n"),
    CASE(1252, "find \"line\" < uni.txt", "caf\xe9 \x80 ? line\r\n"),
    CASE(437,  "find \"line\" < uninb.txt", "caf\x82 ? ? line\r\n"),
    CASE(437,  "find /v \"\" < nonl.txt", "abc\r\n"),
    CASE(437,  "find \"line\" < bomonly.txt", ""),
    CASE(437,  "find \"line\" ansi.txt", "\r\n---------- ANSI.TXT\r\ncaf\xe9 line\r\n"),
    CASE(437,  "type nobom.txt | find \"line\"", ""),
#undef CASE
};

static BOOL WriteFileBytes(PCWSTR pszPath, const void *pData, DWORD cb)
{
    DWORD dwWritten;
    HANDLE h = CreateFileW(pszPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(h, pData, cb, &dwWritten, NULL);
    CloseHandle(h);
    return TRUE;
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

static DWORD RunCmd(PCWSTR pszComSpec, PCWSTR pszDir, PCWSTR pszCommand)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR szCmd[8192];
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

static DWORD MakeUtf16(PWCHAR pOut, BOOL bMark, PCSTR pszText)
{
    DWORD n = 0;

    if (bMark)
        pOut[n++] = 0xFEFF;
    for (; *pszText; pszText++)
    {
        WCHAR wc = (UCHAR)*pszText;

        if (wc == '@')
            wc = 0x00E9;
        else if (wc == '#')
            wc = 0x20AC;
        else if (wc == '$')
            wc = 0x0416;
        pOut[n++] = wc;
    }
    return n * sizeof(WCHAR);
}

START_TEST(utf16)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szOne[1024], wbuf[256];
    WCHAR *pBatch;
    CHAR *pBuf, *pWant;
    DWORD cch, cb, cbWant, i, j;

    cch = GetEnvironmentVariableW(L"ComSpec", szComSpec, _countof(szComSpec));
    if (!cch || cch >= _countof(szComSpec))
    {
        skip("no ComSpec\n");
        return;
    }
    cch = GetTempPathW(_countof(szDir), szDir);
    if (!cch || cch >= _countof(szDir) - 40)
    {
        skip("no temp directory\n");
        return;
    }
    StringCchPrintfW(szDir + cch, _countof(szDir) - cch, L"utf16t%lu", GetCurrentProcessId());
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pWant = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pBatch = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 65536 * sizeof(WCHAR));
    if (!pBuf || !pWant || !pBatch || !CreateDirectoryW(szDir, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }

    for (i = 0; i < _countof(s_Files); i++)
    {
        cb = MakeUtf16(wbuf, s_Files[i].bMark, s_Files[i].pszText);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\%S", szDir, s_Files[i].pszName);
        ok(WriteFileBytes(szFile, wbuf, cb), "cannot write %s\n", s_Files[i].pszName);
    }
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\ansi.txt", szDir);
    ok(WriteFileBytes(szFile, "caf\xe9 line\r\n", 11), "cannot write ansi.txt\n");

    /* Every command with its own code page and its own output file, all in one command line */
    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szOne, _countof(szOne), L"chcp %u >nul & %S > o%lu.bin 2>&1 & ",
                         s_Cases[i].uCodePage, s_Cases[i].pszCommand, i);
        StringCchCatW(pBatch, 65536, szOne);
    }
    StringCchCatW(pBatch, 65536, L"rem");
    cb = RunCmd(szComSpec, szDir, pBatch);
    ok(cb == 0, "the commands: exit code %lu\n", cb);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\o%lu.bin", szDir, i);
        cb = ReadAll(szFile, pBuf, 4096);
        cbWant = 0;
        for (j = 0; s_Cases[i].pszWant[j]; j++)
        {
            pWant[cbWant++] = s_Cases[i].pszWant[j];
            if (s_Cases[i].bWide)
                pWant[cbWant++] = 0;
        }
        ok(cb == cbWant && memcmp(pBuf, pWant, cb) == 0,
           "[cp %u] %s: %lu bytes, wanted %lu; first bytes %02x %02x %02x %02x\n",
           s_Cases[i].uCodePage, s_Cases[i].pszCommand, cb, cbWant,
           (UCHAR)pBuf[0], (UCHAR)pBuf[1], (UCHAR)pBuf[2], (UCHAR)pBuf[3]);
    }

    /* Clean up what the test made */
    for (i = 0; i < _countof(s_Cases); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\o%lu.bin", szDir, i);
        DeleteFileW(szFile);
    }
    for (i = 0; i < _countof(s_Files); i++)
    {
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\%S", szDir, s_Files[i].pszName);
        DeleteFileW(szFile);
    }
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\ansi.txt", szDir);
    DeleteFileW(szFile);
    RemoveDirectoryW(szDir);
    HeapFree(GetProcessHeap(), 0, pBuf);
    HeapFree(GetProcessHeap(), 0, pWant);
    HeapFree(GetProcessHeap(), 0, pBatch);
}
