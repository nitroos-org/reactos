/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that "mode con" sets and shows the size of the console of the process even when
 *              its standard output is a file or NUL, not only when it is the console itself
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <strsafe.h>

#define ENV_OUT     L"CMD_MODECON_OUT"

#define OUT_CONSOLE 0   /* standard output is the console */
#define OUT_FILE    1   /* standard output is a file, which the test reads back */
#define OUT_NUL     2   /* standard output is NUL */

typedef struct MODE_ENTRY
{
    INT line;
    PCWSTR pszArgs;     /* after the program name */
    INT iOut;
    INT iCols;          /* the buffer width afterwards, 0 = as before */
    INT iLines;         /* the buffer height afterwards, 0 = as before */
    BOOL bStatus;       /* shows the status: the sizes are in the output, the screen is not cleared */
} MODE_ENTRY;

/* The results of Windows 10 mode.com, measured with the same sequence */
static const MODE_ENTRY s_Entries[] =
{
    { __LINE__, L"con cols=100", OUT_CONSOLE, 100, 0, FALSE },
    { __LINE__, L"con cols=132 lines=50", OUT_CONSOLE, 132, 50, FALSE },
    { __LINE__, L"con lines=40", OUT_CONSOLE, 0, 40, FALSE },
    { __LINE__, L"con cols=100 lines=40", OUT_CONSOLE, 100, 40, FALSE },
    /* The output stream does not matter: the console is the one that is changed */
    { __LINE__, L"con cols=100", OUT_FILE, 100, 0, FALSE },
    { __LINE__, L"con cols=132 lines=50", OUT_FILE, 132, 50, FALSE },
    { __LINE__, L"con lines=40", OUT_NUL, 0, 40, FALSE },
    { __LINE__, L"con cols=80", OUT_NUL, 80, 0, FALSE },
    { __LINE__, L"con cols=100 lines=40", OUT_FILE, 100, 40, FALSE },
    /* The old syntax */
    { __LINE__, L"120,50", OUT_CONSOLE, 120, 50, FALSE },
    { __LINE__, L"100,50", OUT_FILE, 100, 50, FALSE },
    /* The status lists the size of the console, redirected or not, and leaves the screen alone */
    { __LINE__, L"con", OUT_FILE, 0, 0, TRUE },
    { __LINE__, L"con /status", OUT_FILE, 0, 0, TRUE },
};

/* Each check of the child is a line of the result file: "1" passed, "0 message" failed */
#define CHECKS_PER_ENTRY 5

static HANDLE s_hResult = INVALID_HANDLE_VALUE;
static WCHAR s_ComSpec[MAX_PATH];

static void Report(BOOL bOk, PCSTR pszFormat, ...)
{
    char sz[512];
    DWORD cb;
    va_list args;

    if (bOk)
    {
        WriteFile(s_hResult, "1\r\n", 3, &cb, NULL);
        return;
    }
    StringCchCopyA(sz, sizeof(sz), "0 ");
    va_start(args, pszFormat);
    StringCchVPrintfA(sz + 2, sizeof(sz) - 2, pszFormat, args);
    va_end(args);
    StringCchCatA(sz, sizeof(sz), "\r\n");
    WriteFile(s_hResult, sz, (DWORD)strlen(sz), &cb, NULL);
}

/* The number after the label ("Columns:") in the text, or -1 */
static INT FindNumber(PCSTR pszText, PCSTR pszLabel)
{
    PCSTR psz = strstr(pszText, pszLabel);

    if (!psz)
        return -1;
    psz += strlen(pszLabel);
    while (*psz == ' ')
        psz++;
    if (*psz < '0' || *psz > '9')
        return -1;
    return atoi(psz);
}

/* Runs in the child, which has a console of its own whose size the test may change */
static void DoEntry(const MODE_ENTRY *pEntry, HANDLE hOut, HANDLE hIn)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    COORD pos = { 0, 0 };
    HANDLE hStdOut = hOut, hFile = INVALID_HANDLE_VALUE;
    WCHAR szCmd[MAX_PATH + 64], szFile[MAX_PATH];
    DWORD dwWritten, dwExit = 0xDEAD, dwWait = WAIT_FAILED, dwRead = 0;
    INT cxBefore, cyBefore, cxWant, cyWant;
    WCHAR wchHome = 0;
    char szText[1024] = "";

    GetConsoleScreenBufferInfo(hOut, &csbi);
    cxBefore = csbi.dwSize.X;
    cyBefore = csbi.dwSize.Y;
    cxWant = pEntry->iCols ? pEntry->iCols : cxBefore;
    cyWant = pEntry->iLines ? pEntry->iLines : cyBefore;

    /* A mark on the screen shows whether it is cleared */
    WriteConsoleOutputCharacterW(hOut, L"M", 1, pos, &dwWritten);

    if (pEntry->iOut == OUT_NUL)
    {
        hStdOut = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_EXISTING, 0, NULL);
    }
    else if (pEntry->iOut == OUT_FILE)
    {
        if (!GetTempPathW(_countof(szFile), szFile) ||
            FAILED(StringCchPrintfW(szFile + wcslen(szFile), _countof(szFile) - wcslen(szFile),
                                    L"cmdmodecon-%lu.out", GetCurrentProcessId())))
            szFile[0] = 0;
        hStdOut = CreateFileW(szFile, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    }

    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hIn;
    si.hStdOutput = hStdOut;
    si.hStdError = hOut;
    StringCchPrintfW(szCmd, _countof(szCmd), L"\"%s\" /c mode %s", s_ComSpec, pEntry->pszArgs);
    if (hStdOut != INVALID_HANDLE_VALUE &&
        CreateProcessW(NULL, szCmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        dwWait = WaitForSingleObject(pi.hProcess, 30000);
        if (dwWait != WAIT_OBJECT_0)
        {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
        }
        GetExitCodeProcess(pi.hProcess, &dwExit);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (pEntry->iOut != OUT_CONSOLE && hStdOut != INVALID_HANDLE_VALUE)
        CloseHandle(hStdOut);

    Report(dwWait == WAIT_OBJECT_0, "Line %d: mode did not finish", pEntry->line);
    Report(dwExit == 0, "Line %d: exit code %lu, expected 0", pEntry->line, dwExit);

    GetConsoleScreenBufferInfo(hOut, &csbi);
    if (pEntry->bStatus)
    {
        hFile = CreateFileW(szFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            if (!ReadFile(hFile, szText, sizeof(szText) - 1, &dwRead, NULL))
                dwRead = 0;
            szText[dwRead] = 0;
            CloseHandle(hFile);
        }
        Report(FindNumber(szText, "Lines:") == csbi.dwSize.Y, "Line %d: status shows %d lines, the console has %d",
               pEntry->line, FindNumber(szText, "Lines:"), csbi.dwSize.Y);
        Report(FindNumber(szText, "Columns:") == csbi.dwSize.X, "Line %d: status shows %d columns, the console has %d",
               pEntry->line, FindNumber(szText, "Columns:"), csbi.dwSize.X);
    }
    else
    {
        Report(csbi.dwSize.X == cxWant, "Line %d: console is %d columns wide, expected %d",
               pEntry->line, csbi.dwSize.X, cxWant);
        Report(csbi.dwSize.Y == cyWant, "Line %d: console is %d lines high, expected %d",
               pEntry->line, csbi.dwSize.Y, cyWant);
    }
    if (pEntry->iOut == OUT_FILE)
        DeleteFileW(szFile);

    /* Changing the size clears the screen, showing the status does not */
    ReadConsoleOutputCharacterW(hOut, &wchHome, 1, pos, &dwWritten);
    Report(pEntry->bStatus ? (wchHome == L'M') : (wchHome == L' '),
           "Line %d: the screen %s cleared", pEntry->line, pEntry->bStatus ? "was" : "was not");
    (void)cxBefore;
    (void)cyBefore;
}

static void RunChild(PCWSTR pszResultFile)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut, hIn;
    UINT i;

    s_hResult = CreateFileW(pszResultFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_hResult == INVALID_HANDLE_VALUE)
        return;
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       &sa, OPEN_EXISTING, 0, NULL);
    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      &sa, OPEN_EXISTING, 0, NULL);
    if (hOut != INVALID_HANDLE_VALUE && hIn != INVALID_HANDLE_VALUE)
    {
        for (i = 0; i < _countof(s_Entries); i++)
            DoEntry(&s_Entries[i], hOut, hIn);
    }
    CloseHandle(s_hResult);
}

START_TEST(modecon)
{
    WCHAR szSelf[MAX_PATH], szResult[MAX_PATH], szCmdLine[MAX_PATH + 16], szMode[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hFile;
    DWORD cch, cbFile = 0, cbRead = 0, dwWait;
    PSTR pszFile, pch;
    UINT cChecks = 0;

    cch = GetEnvironmentVariableW(L"ComSpec", s_ComSpec, _countof(s_ComSpec));
    if (!cch || cch >= _countof(s_ComSpec))
        StringCchCopyW(s_ComSpec, _countof(s_ComSpec), L"cmd.exe");

    /* The child instance of the test changes the size of the console of its own */
    if (GetEnvironmentVariableW(ENV_OUT, szMode, _countof(szMode)))
    {
        RunChild(szMode);
        return;
    }

    cch = GetModuleFileNameW(NULL, szSelf, _countof(szSelf));
    if (!cch || cch >= _countof(szSelf) ||
        !GetTempPathW(_countof(szResult), szResult) ||
        FAILED(StringCchPrintfW(szResult + wcslen(szResult), _countof(szResult) - wcslen(szResult),
                                L"cmdmodecon-%lu.txt", GetCurrentProcessId())) ||
        FAILED(StringCchPrintfW(szCmdLine, _countof(szCmdLine), L"\"%s\" modecon", szSelf)))
    {
        skip("Cannot name the test\n");
        return;
    }
    SetEnvironmentVariableW(ENV_OUT, szResult);
    if (!CreateProcessW(NULL, szCmdLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi))
    {
        skip("CreateProcessW failed: %lu\n", GetLastError());
        SetEnvironmentVariableW(ENV_OUT, NULL);
        return;
    }
    SetEnvironmentVariableW(ENV_OUT, NULL);
    dwWait = WaitForSingleObject(pi.hProcess, 300000);
    if (dwWait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ok(dwWait == WAIT_OBJECT_0, "The test with its own console did not finish\n");

    hFile = CreateFileW(szResult, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        ok(FALSE, "No result of the test with its own console\n");
        return;
    }
    cbFile = GetFileSize(hFile, NULL);
    pszFile = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbFile + 1);
    if (pszFile && ReadFile(hFile, pszFile, cbFile, &cbRead, NULL))
    {
        for (pch = pszFile; *pch; )
        {
            PSTR pszEnd = strchr(pch, '\n');
            if (pszEnd)
            {
                if (pszEnd > pch && pszEnd[-1] == '\r')
                    pszEnd[-1] = 0;
                *pszEnd = 0;
            }
            cChecks++;
            ok(pch[0] == '1', "%s\n", pch + 2);
            pch = pszEnd ? pszEnd + 1 : pch + strlen(pch);
        }
    }
    CloseHandle(hFile);
    DeleteFileW(szResult);
    ok(cChecks == _countof(s_Entries) * CHECKS_PER_ENTRY, "%u checks, expected %u\n",
       cChecks, (UINT)(_countof(s_Entries) * CHECKS_PER_ENTRY));
    if (pszFile)
        HeapFree(GetProcessHeap(), 0, pszFile);
}
