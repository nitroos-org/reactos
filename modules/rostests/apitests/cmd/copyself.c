/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for cmd.exe copy with parts joined by a plus sign when the destination is one of the parts,
 *              or a directory that is not there
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10, with the bytes of the files after each command. When the destination is the first part,
 * it stays and the other parts are added to it (and a Ctrl+Z, unless /b). When it is another part, that part is
 * left out, not read and not listed, and the destination is made new from the rest: its old bytes are gone, as they
 * are on Windows. A directory named without a backslash at the end ("dir1", an absolute path) as the destination makes
 * the destination file the first part when that one is in the directory, and Windows fails with "The process cannot
 * access the file because it is being used by another process." and copies nothing; "dir1\", "." and "dir1\." do not.
 * A destination directory that is not there is "The system cannot find the path specified." on the error stream
 * and "0 file(s) copied.", the first part (or each file of a wildcard) is listed.
 */

#include "precomp.h"
#include <strsafe.h>

#define COPIED "        1 file(s) copied.\r\n"
#define NONE   "        0 file(s) copied.\r\n"
#define SHARING "The process cannot access the file because it is being used by another process.\r\n"
#define PATH    "The system cannot find the path specified.\r\n"
#define Z "\x1a"

static const struct
{
    PCSTR pszCommand;       /* %W is the directory of the test */
    DWORD dwExit;
    PCSTR pszWantOut;
    PCSTR pszWantErr;
    PCSTR pszFile1; PCSTR pszBytes1;
    PCSTR pszFile2; PCSTR pszBytes2;
} s_Cases[] =
{
    { "copy fred+file1 fred", 0, "fred\r\nfile1\r\n" COPIED, "", "fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy /b fred+file1 fred", 0, "fred\r\nfile1\r\n" COPIED, "", "fred", "ddddd\r\n11111\r\n", "file1", "11111\r\n" },
    { "copy fred+file1+file2 file1", 0, "fred\r\nfile2\r\n" COPIED, "", "file1", "ddddd\r\n22222222\r\n" Z, "fred", "ddddd\r\n" },
    { "copy /b fred+file1+file2 file1", 0, "fred\r\nfile2\r\n" COPIED, "", "file1", "ddddd\r\n22222222\r\n", "file2", "22222222\r\n" },
    { "copy fred+file1 file1", 0, "fred\r\n" COPIED, "", "file1", "ddddd\r\n" Z, "fred", "ddddd\r\n" },
    { "copy /a fred+file1 file1", 0, "fred\r\n" COPIED, "", "file1", "ddddd\r\n" Z, "fred", "ddddd\r\n" },
    { "copy /b fred+file1 file1", 0, "fred\r\n" COPIED, "", "file1", "ddddd\r\n", "fred", "ddddd\r\n" },
    { "copy fred+file1+file2 file2", 0, "fred\r\nfile1\r\n" COPIED, "", "file2", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy file*+fred fred", 0, "file1\r\nfile2\r\nfile3\r\n" COPIED, "", "fred", "11111\r\n22222222\r\n33333333333\r\n" Z, "file2", "22222222\r\n" },
    { "copy file* file2", 0, "file1\r\nfile3\r\n" COPIED, "", "file2", "11111\r\n33333333333\r\n" Z, "file3", "33333333333\r\n" },
    { "copy fred+fred fred", 0, "fred\r\n" COPIED, "", "fred", "ddddd\r\n" Z, "file1", "11111\r\n" },
    { "copy dir1\\fred+file1 dir1\\", 0, "dir1\\fred\r\nfile1\r\n" COPIED, "", "dir1\\fred", "yyyy\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy dir1\\fred+file1 dir1\\fred", 0, "dir1\\fred\r\nfile1\r\n" COPIED, "", "dir1\\fred", "yyyy\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy dir1\\fred+file1 dir1\\.", 0, "dir1\\fred\r\nfile1\r\n" COPIED, "", "dir1\\fred", "yyyy\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy fred+file1 .", 0, "fred\r\nfile1\r\n" COPIED, "", "fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy dir1\\*+file1 dir1\\", 0, "dir1\\fred\r\ndir1\\x.txt\r\nfile1\r\n" COPIED, "", "dir1\\fred", "yyyy\r\nxx\r\n11111\r\n" Z, "dir1\\x.txt", "xx\r\n" },
    { "copy file1+dir1\\x.txt+dir1\\fred dir1", 0, "file1\r\ndir1\\x.txt\r\ndir1\\fred\r\n" COPIED, "", "dir1\\file1", "11111\r\nxx\r\nyyyy\r\n" Z, "dir1\\fred", "yyyy\r\n" },
    /* the destination file is the first part, but the directory has no backslash at the end */
    { "copy dir1\\fred+file1 dir1", 1, "dir1\\fred\r\n" NONE, SHARING, "dir1\\fred", "yyyy\r\n", "file1", "11111\r\n" },
    { "copy dir1\\x.txt+dir1\\fred dir1", 1, "dir1\\x.txt\r\n" NONE, SHARING, "dir1\\x.txt", "xx\r\n", "dir1\\fred", "yyyy\r\n" },
    { "copy dir1\\*+file1 dir1", 1, "dir1\\fred\r\n" NONE, SHARING, "dir1\\fred", "yyyy\r\n", "file1", "11111\r\n" },
    { "copy fred+file1 %W", 1, "fred\r\n" NONE, SHARING, "fred", "ddddd\r\n", "file1", "11111\r\n" },
    /* A file that is there is written in place, not taken away and made new: the other name of a hard link sees the
       new data (measured on Windows 10), for a plain copy, an ASCII one and a joined one */
    { "mklink /h hl fred >nul & copy /y file1 fred", 0, COPIED, "", "fred", "11111\r\n", "hl", "11111\r\n" },
    { "mklink /h hl fred >nul & copy /b /y file1 fred", 0, COPIED, "", "fred", "11111\r\n", "hl", "11111\r\n" },
    { "mklink /h hl fred >nul & copy /a /y file1 fred", 0, COPIED, "", "fred", "11111\r\n" Z, "hl", "11111\r\n" Z },
    { "mklink /h hl fred >nul & copy /y file1+file2 fred", 0, "file1\r\nfile2\r\n" COPIED, "", "fred", "11111\r\n22222222\r\n" Z, "hl", "11111\r\n22222222\r\n" Z },
    /* a destination directory that is not there */
    { "copy fred+file* nodir\\", 1, "fred\r\n" NONE, PATH, "fred", "ddddd\r\n", "file1", "11111\r\n" },
    { "copy fred+file1 nodir\\x.txt", 1, "fred\r\n" NONE, PATH, "fred", "ddddd\r\n", "file1", "11111\r\n" },
    { "copy file1 nodir\\", 1, NONE, PATH, "file1", "11111\r\n", "fred", "ddddd\r\n" },
    { "copy file* nodir\\", 1, "file1\r\nfile2\r\nfile3\r\n" NONE, PATH PATH PATH, "file3", "33333333333\r\n", "file1", "11111\r\n" },
    /* a wildcard in the name of the destination: the parts are joined into that directory, the name is made from the
       first part (measured on Windows 10) */
    { "copy fred+file* dir1\\*.txt", 0, "fred\r\nfile1\r\nfile2\r\nfile3\r\n" COPIED, "", "dir1\\fred.txt", "ddddd\r\n11111\r\n22222222\r\n33333333333\r\n" Z, "dir1\\x.txt", "xx\r\n" },
    { "copy fred+file1 dir1\\?", 0, "fred\r\nfile1\r\n" COPIED, "", "dir1\\f", "ddddd\r\n11111\r\n" Z, "dir1\\fred", "yyyy\r\n" },
    { "copy /y fred+file1 dir1\\*", 0, "fred\r\nfile1\r\n" COPIED, "", "dir1\\fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy /y fred+file1 dir1\\*.*", 0, "fred\r\nfile1\r\n" COPIED, "", "dir1\\fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy fred+file1 nodir\\*", 1, "fred\r\n" NONE, PATH, "fred", "ddddd\r\n", "file1", "11111\r\n" },
    /* the destination is the first part and cannot be written: it is listed, and "Access is denied." ends the copy */
    { "attrib +r fred & copy fred+file1 fred", 1, "fred\r\n" NONE, "Access is denied.\r\n", "fred", "ddddd\r\n", "file1", "11111\r\n" },
    { "attrib +r fred & copy fred+file1+file2 fred", 1, "fred\r\n" NONE, "Access is denied.\r\n", "fred", "ddddd\r\n", "file2", "22222222\r\n" },
    { "attrib +r fred & copy /y fred+file1 fred", 1, "fred\r\n" NONE, "Access is denied.\r\n", "fred", "ddddd\r\n", "file1", "11111\r\n" },
};


/* Questions with /-Y (Windows 10): one question for the first part of a joined copy, and with a "no" the copy goes on
 * as if that part had not been given; only a file that is there is asked about. The text of the question holds the
 * path of the file, which differs between systems, so the questions are counted. */
static const struct
{
    PCSTR pszCommand;       /* the answer is read from the file named in the command */
    UINT nAsked;
    PCSTR pszWantCopied;
    PCSTR pszFile1; PCSTR pszBytes1;
    PCSTR pszFile2; PCSTR pszBytes2;
} s_Asks[] =
{
    { "copy /-y fred+file1 dir1 < ..\\no.txt", 1, "1 file(s) copied", "dir1\\fred", "yyyy\r\n", "dir1\\file1", "11111\r\n" },
    { "copy /-y fred+file1 dir1 < ..\\yes.txt", 1, "1 file(s) copied", "dir1\\fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y fred+file1 dir1 < ..\\all.txt", 1, "1 file(s) copied", "dir1\\fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y fred+file1+file2 dir1 < ..\\no.txt", 1, "1 file(s) copied", "dir1\\fred", "yyyy\r\n", "dir1\\file1", "11111\r\n22222222\r\n" Z },
    { "copy /-y fred+file* dir1 < ..\\no.txt", 1, "3 file(s) copied", "dir1\\file3", "33333333333\r\n", "dir1\\fred", "yyyy\r\n" },
    { "copy /-y fred+file1 dir1 < nul", 1, "1 file(s) copied", "dir1\\file1", "11111\r\n", "dir1\\fred", "yyyy\r\n" },
    { "copy /-y fred+file1 dir1\\fred < ..\\no.txt", 2, "0 file(s) copied", "dir1\\fred", "yyyy\r\n", "file1", "11111\r\n" },
    { "copy /-y fred+file1 dir1\\fred < ..\\yes.txt", 1, "1 file(s) copied", "dir1\\fred", "ddddd\r\n11111\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y file1 dir1\\fred < ..\\no.txt", 1, "0 file(s) copied", "dir1\\fred", "yyyy\r\n", "file1", "11111\r\n" },
    { "copy /-y file1 dir1\\newf < ..\\no.txt", 0, "1 file(s) copied", "dir1\\newf", "11111\r\n", "dir1\\fred", "yyyy\r\n" },
    /* with the destination as the first part nothing is asked about the parts added to it; when the first part was
       refused and the one that is left is the destination, it is a join of one part and ends in Ctrl+Z */
    { "copy /-y fred+file1+file2 fred < ..\\no.txt", 0, "1 file(s) copied", "fred", "ddddd\r\n11111\r\n22222222\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y fred+file1+file2 fred < ..\\yes.txt", 0, "1 file(s) copied", "fred", "ddddd\r\n11111\r\n22222222\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y fred+file1+file2 fred < ..\\all.txt", 0, "1 file(s) copied", "fred", "ddddd\r\n11111\r\n22222222\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y fred+file1 file1 < ..\\no.txt", 1, "1 file(s) copied", "file1", "11111\r\n" Z, "fred", "ddddd\r\n" },
    { "copy /-y file1+fred fred < ..\\no.txt", 1, "1 file(s) copied", "fred", "ddddd\r\n" Z, "file1", "11111\r\n" },
    { "copy /-y file1+fred+file2 fred < ..\\no.txt", 1, "1 file(s) copied", "fred", "ddddd\r\n22222222\r\n" Z, "file1", "11111\r\n" },
    /* a batch file asks with /-Y too, and overwrites without a switch */
    { "..\\ask.bat < ..\\no.txt", 1, "0 file(s) copied", "dir1\\fred", "yyyy\r\n", "file1", "11111\r\n" },
    { "..\\plain.bat < ..\\no.txt", 0, "1 file(s) copied", "dir1\\fred", "11111\r\n", "file1", "11111\r\n" },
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


static void WriteText2(PCWSTR pszDir, PCSTR pszName, PCSTR pszText)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszDir, pszName);
    WriteText(szPath, pszText);
}

/* Puts the same files in the directory pszWork before each case */
static void Prepare(PCWSTR pszComSpec, PCWSTR pszBase, PCWSTR pszWork)
{
    static const struct { PCSTR pszName; PCSTR pszText; } Files[] =
    {
        { "file1", "11111\r\n" }, { "file2", "22222222\r\n" }, { "file3", "33333333333\r\n" },
        { "fred", "ddddd\r\n" }, { "dir1\\fred", "yyyy\r\n" }, { "dir1\\x.txt", "xx\r\n" }
    };
    WCHAR szPath[MAX_PATH], szCmd[MAX_PATH * 2];
    UINT i;

    StringCchPrintfW(szCmd, _countof(szCmd), L"attrib -r \"%s\\*\" 2>nul & rd /s /q \"%s\" 2>nul", pszWork, pszWork);
    RunCmd(pszComSpec, pszBase, szCmd);
    CreateDirectoryW(pszWork, NULL);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\dir1", pszWork);
    CreateDirectoryW(szPath, NULL);
    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%S", pszWork, Files[i].pszName);
        WriteText(szPath, Files[i].pszText);
    }
}

/* The bytes of pszFile in the directory must be pszWant, which may hold a Ctrl+Z */
static void CheckFile(PCSTR pszCommand, PCWSTR pszWork, PCSTR pszFile, PCSTR pszWant, PCHAR pBuf)
{
    WCHAR szFile[MAX_PATH];
    DWORD cb;

    StringCchPrintfW(szFile, _countof(szFile), L"%s\\%S", pszWork, pszFile);
    cb = ReadAll(szFile, pBuf, 4096);
    ok(cb == strlen(pszWant) && memcmp(pBuf, pszWant, cb) == 0,
       "%s: %s has %lu bytes (first %02x), wanted %lu\n", pszCommand, pszFile, cb, cb != (DWORD)-1 && cb ? (UCHAR)pBuf[0] : 0, (DWORD)strlen(pszWant));
}

START_TEST(copyself)
{
    WCHAR szBase[MAX_PATH], szWork[MAX_PATH], szFile[MAX_PATH], szComSpec[MAX_PATH], szCmd[1024], szCommand[512];
    CHAR *pOut, *pErr, *pBuf, szCommandA[512], szWorkA[MAX_PATH], szLine[512];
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
    StringCchPrintfW(szBase + cch, _countof(szBase) - cch, L"copyself%lu", GetCurrentProcessId());
    pOut = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pErr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096);
    if (!pOut || !pErr || !pBuf || !CreateDirectoryW(szBase, NULL))
    {
        skip("cannot prepare the test directory\n");
        return;
    }
    StringCchPrintfW(szWork, _countof(szWork), L"%s\\w", szBase);
    StringCchPrintfA(szWorkA, sizeof(szWorkA), "%S", szWork);

    for (i = 0; i < _countof(s_Cases); i++)
    {
        PCSTR pW = strstr(s_Cases[i].pszCommand, "%W");

        if (pW)
            StringCchPrintfA(szCommandA, sizeof(szCommandA), "%.*s%s%s", (int)(pW - s_Cases[i].pszCommand),
                             s_Cases[i].pszCommand, szWorkA, pW + 2);
        else
            StringCchCopyA(szCommandA, sizeof(szCommandA), s_Cases[i].pszCommand);
        Prepare(szComSpec, szBase, szWork);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", szCommandA);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > \"%s\\so.bin\" 2> \"%s\\se.bin\"", szCommand, szBase, szBase);
        dwExit = RunCmd(szComSpec, szWork, szCmd);

        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\se.bin", szBase);
        cbErr = ReadAll(szFile, pErr, 4096);

        StringCchCopyA(szLine, sizeof(szLine), szCommandA);
        ok(dwExit == s_Cases[i].dwExit, "%s: exit code %lu, wanted %lu\n", szLine, dwExit, s_Cases[i].dwExit);
        ok(cbOut == strlen(s_Cases[i].pszWantOut) && memcmp(pOut, s_Cases[i].pszWantOut, cbOut) == 0,
           "%s: output has %lu bytes \"%.100s\", wanted \"%.100s\"\n", szLine, cbOut, pOut, s_Cases[i].pszWantOut);
        ok(cbErr == strlen(s_Cases[i].pszWantErr) && memcmp(pErr, s_Cases[i].pszWantErr, cbErr) == 0,
           "%s: error stream has %lu bytes \"%.80s\"\n", szLine, cbErr, pErr);
        CheckFile(szLine, szWork, s_Cases[i].pszFile1, s_Cases[i].pszBytes1, pBuf);
        CheckFile(szLine, szWork, s_Cases[i].pszFile2, s_Cases[i].pszBytes2, pBuf);
    }

    /* The questions */
    WriteText2(szBase, "no.txt", "n\r\n");
    WriteText2(szBase, "yes.txt", "y\r\n");
    WriteText2(szBase, "all.txt", "a\r\n");
    WriteText2(szBase, "ask.bat", "@copy /-y file1 dir1\\fred\r\n");
    WriteText2(szBase, "plain.bat", "@copy file1 dir1\\fred\r\n");
    for (i = 0; i < _countof(s_Asks); i++)
    {
        UINT nAsked = 0;
        PCSTR p;

        Prepare(szComSpec, szBase, szWork);
        StringCchPrintfW(szCommand, _countof(szCommand), L"%S", s_Asks[i].pszCommand);
        StringCchPrintfW(szCmd, _countof(szCmd), L"%s > \"%s\\so.bin\" 2> \"%s\\se.bin\"", szCommand, szBase, szBase);
        RunCmd(szComSpec, szWork, szCmd);
        StringCchPrintfW(szFile, _countof(szFile), L"%s\\so.bin", szBase);
        cbOut = ReadAll(szFile, pOut, 4096);
        for (p = pOut; (p = strstr(p, "Overwrite ")) != NULL; p++)
            nAsked++;
        StringCchCopyA(szLine, sizeof(szLine), s_Asks[i].pszCommand);
        ok(nAsked == s_Asks[i].nAsked, "%s: asked %u times, wanted %u\n", szLine, nAsked, s_Asks[i].nAsked);
        ok(strstr(pOut, s_Asks[i].pszWantCopied) != NULL, "%s: output \"%.200s\" lacks \"%s\"\n", szLine, pOut, s_Asks[i].pszWantCopied);
        CheckFile(szLine, szWork, s_Asks[i].pszFile1, s_Asks[i].pszBytes1, pBuf);
        CheckFile(szLine, szWork, s_Asks[i].pszFile2, s_Asks[i].pszBytes2, pBuf);
    }

    /* Clean up what the test made */
    StringCchPrintfW(szCmd, _countof(szCmd), L"rd /s /q \"%s\" 2>nul", szBase);
    RunCmd(szComSpec, NULL, szCmd);
    HeapFree(GetProcessHeap(), 0, pOut);
    HeapFree(GetProcessHeap(), 0, pErr);
    HeapFree(GetProcessHeap(), 0, pBuf);
}
