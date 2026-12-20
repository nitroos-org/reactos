/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that a DLL custom action still runs after an earlier one ended the custom action server
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * DLL custom actions run in threads of a custom action server process ("msiexec.exe -Embedding <pid>", one of each
 * architecture per package) that the installation talks to through a pipe. An action that calls ExitProcess or
 * TerminateProcess, or that crashes, ends the server. The next action used to find the pipe closed (error 232) and
 * did not run, without a word about it in the result. The test sends actions to the server of a package opened
 * with MsiOpenPackage: marks, the action that ends the process, marks again. Every mark must be written, and by a
 * new server after the one that was ended. Measured on Windows 10 (64-bit and 32-bit packages, immediate and
 * deferred): an action that ends its server by ExitProcess(0) or TerminateProcess(code 3) is reported as success
 * by MsiDoAction and MsiInstallProduct, the following actions run in a new server process, a deferred one causes
 * no rollback. An action that ends it by an unhandled exception (division by zero here) is not measured: it
 * fails here. The 32-bit run needs the 32-bit msi_cadir.dll of SysWOW64.
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

static BOOL RunQuery(MSIHANDLE hDatabase, LPCWSTR pszQuery, MSIHANDLE hRecord)
{
    MSIHANDLE hView;
    UINT r;

    r = MsiDatabaseOpenViewW(hDatabase, pszQuery, &hView);
    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, hRecord);
        MsiCloseHandle(hView);
    }
    ok(r == ERROR_SUCCESS, "%S failed: %u\n", pszQuery, r);
    return r == ERROR_SUCCESS;
}

static const struct
{
    PCWSTR Action;
    PCWSTR Export;
} Actions[] =
{
    { L"Mark", L"Mark" },
    { L"ExitP", L"EndByExitProcess" },
    { L"TermP", L"EndByTerminateProcess" },
    { L"AV", L"EndByAccessViolation" },
    { L"Div", L"EndByDivideByZero" },
    { L"Leave", L"LeaveThread" },
    { L"Pause", L"Pause" },
    { L"ExitT", L"EndByExitThread" },
};

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszDll, LPCWSTR pszProductCode)
{
    MSIHANDLE hDatabase, hSummary, hRecord;
    WCHAR szQuery[400];
    UINT r;
    UINT i;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '%s')", pszProductCode);
    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQuery(hDatabase, szQuery, 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Custom action server test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)", 0);
    for (i = 0; bOk && i < ARRAYSIZE(Actions); i++)
    {
        /* immediate DLL action of the Binary table (1) and the same deferred (0x400), that goes on when it fails (0x40) */
        StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('%s', 1, 'cadir', '%s')",
                         Actions[i].Action, Actions[i].Export);
        bOk = RunQuery(hDatabase, szQuery, 0);
        if (bOk)
        {
            StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('D%s1', 1089, 'cadir', '%s')",
                             Actions[i].Action, Actions[i].Export);
            bOk = RunQuery(hDatabase, szQuery, 0);
        }
        if (bOk)
        {
            StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('D%s2', 1089, 'cadir', '%s')",
                             Actions[i].Action, Actions[i].Export);
            bOk = RunQuery(hDatabase, szQuery, 0);
        }
    }
    if (bOk)
    {
        hRecord = MsiCreateRecord(1);
        r = MsiRecordSetStreamW(hRecord, 1, pszDll);
        ok(r == ERROR_SUCCESS, "MsiRecordSetStreamW failed: %u\n", r);
        bOk = r == ERROR_SUCCESS &&
              RunQuery(hDatabase, L"INSERT INTO `Binary` (`Name`, `Data`) VALUES ('cadir', ?)", hRecord);
        MsiCloseHandle(hRecord);
    }
    /* the deferred run: a mark, the action that ends the server, two marks (the data of each is "file|mark") */
    bOk = bOk &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('SetDMark1', 51, 'DMark1', '[TempFolder]msi_casrv_d.txt|d1')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('SetDMark2', 51, 'DMark2', '[TempFolder]msi_casrv_d.txt|d2')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('SetDMark1', 100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('SetDMark2', 101)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('DMark1', 1600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('DExitP1', 1700)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('DMark2', 1800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)", 0);
    if (!bOk)
    {
        MsiCloseHandle(hDatabase);
        return FALSE;
    }

    r = MsiGetSummaryInformationW(hDatabase, NULL, 5, &hSummary);
    ok(r == ERROR_SUCCESS, "MsiGetSummaryInformationW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033");
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{2F6A9C14-7D03-4B58-91E6-C0A4D83B5E17}");
        MsiSummaryInfoSetPropertyW(hSummary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL);
        MsiSummaryInfoSetPropertyW(hSummary, PID_WORDCOUNT, VT_I4, 0, NULL, NULL);
        r = MsiSummaryInfoPersist(hSummary);
        ok(r == ERROR_SUCCESS, "MsiSummaryInfoPersist failed: %u\n", r);
        MsiCloseHandle(hSummary);
    }
    if (r == ERROR_SUCCESS)
    {
        r = MsiDatabaseCommit(hDatabase);
        ok(r == ERROR_SUCCESS, "MsiDatabaseCommit failed: %u\n", r);
    }
    MsiCloseHandle(hDatabase);
    return r == ERROR_SUCCESS;
}

/* The lines of the mark file: "<mark> <process id of the server>" */
#define MAX_MARKS 64
static UINT ReadMarks(LPCWSTR pszFile, char Marks[MAX_MARKS][16], DWORD Pids[MAX_MARKS])
{
    char buf[2048];
    DWORD cb = 0;
    UINT n = 0;
    char *p, *e;
    HANDLE hFile = CreateFileW(pszFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
        return 0;
    if (!ReadFile(hFile, buf, sizeof(buf) - 1, &cb, NULL))
        cb = 0;
    CloseHandle(hFile);
    buf[cb] = 0;
    for (p = buf; *p && n < MAX_MARKS; p = e + 1)
    {
        char *sp = strchr(p, ' ');

        e = strchr(p, '\n');
        if (!e || !sp || sp > e)
            break;
        *sp = 0;
        strncpy(Marks[n], p, 15);
        Marks[n][15] = 0;
        Pids[n] = strtoul(sp + 1, NULL, 10);
        n++;
    }
    return n;
}

static UINT DoMark(MSIHANDLE hPackage, LPCWSTR pszMark)
{
    MsiSetPropertyW(hPackage, L"MARK", pszMark);
    return MsiDoActionW(hPackage, L"Mark");
}

static MSIHANDLE OpenTestPackage(LPCWSTR pszPkg, LPCWSTR pszDll, LPCWSTR pszCode, LPCWSTR pszMarkFile)
{
    MSIHANDLE hPackage = 0;
    UINT r;

    if (!CreatePackage(pszPkg, pszDll, pszCode))
        return 0;
    DeleteFileW(pszMarkFile);
    r = MsiOpenPackageW(pszPkg, &hPackage);
    ok(r == ERROR_SUCCESS, "MsiOpenPackageW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return 0;
    MsiSetPropertyW(hPackage, L"MARKFILE", pszMarkFile);
    return hPackage;
}

/* marks m1 <ender> m2 m3: the three marks are written, the last two by another server than the first */
static void TestEnder(LPCWSTR pszPkg, LPCWSTR pszDll, LPCWSTR pszMarkFile, LPCWSTR pszEnder, BOOL bSuccess, PCSTR pszName)
{
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage = OpenTestPackage(pszPkg, pszDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", pszMarkFile);
    UINT r, n;

    if (!hPackage)
    {
        skip("%s: could not create the package\n", pszName);
        return;
    }
    r = DoMark(hPackage, L"m1");
    ok(r == ERROR_SUCCESS, "%s: first mark returned %u\n", pszName, r);
    r = MsiDoActionW(hPackage, pszEnder);
    if (bSuccess)
        ok(r == ERROR_SUCCESS, "%s: the action that ends its process returned %u, expected success\n", pszName, r);
    else
        ok(r != ERROR_SUCCESS, "%s: the action that ends its process returned success\n", pszName);
    r = DoMark(hPackage, L"m2");
    ok(r == ERROR_SUCCESS, "%s: the mark after the end of the server returned %u\n", pszName, r);
    r = DoMark(hPackage, L"m3");
    ok(r == ERROR_SUCCESS, "%s: the second mark after the end of the server returned %u\n", pszName, r);
    MsiCloseHandle(hPackage);

    n = ReadMarks(pszMarkFile, Marks, Pids);
    ok(n == 3, "%s: %u marks written, expected 3\n", pszName, n);
    if (n >= 3)
    {
        ok(!strcmp(Marks[0], "m1") && !strcmp(Marks[1], "m2") && !strcmp(Marks[2], "m3"), "%s: marks %s %s %s\n", pszName, Marks[0], Marks[1], Marks[2]);
        ok(Pids[1] != Pids[0], "%s: the mark after the end ran in the server that was ended (%lu)\n", pszName, Pids[0]);
        ok(Pids[2] == Pids[1], "%s: the two last marks ran in different servers (%lu, %lu)\n", pszName, Pids[1], Pids[2]);
    }
    DeleteFileW(pszMarkFile);
    DeleteFileW(pszPkg);
}

/* an action that ends its own thread with a code that is not the result of an action, while the server goes on: the
 * code is the result (ours), and the next action runs in the same server */
static void TestThreadEnd(LPCWSTR pszPkg, LPCWSTR pszDll, LPCWSTR pszMarkFile, PCSTR pszBits)
{
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage = OpenTestPackage(pszPkg, pszDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", pszMarkFile);
    UINT r, n;

    if (!hPackage)
    {
        skip("%s: could not create the package\n", pszBits);
        return;
    }
    r = DoMark(hPackage, L"m1");
    ok(r == ERROR_SUCCESS, "%s thread end: first mark returned %u\n", pszBits, r);
    r = MsiDoActionW(hPackage, L"ExitT");
    ok(r == ERROR_INSTALL_FAILURE, "%s thread end: the action that ends its thread returned %u, expected %u\n", pszBits, r,
       ERROR_INSTALL_FAILURE);
    r = DoMark(hPackage, L"m2");
    ok(r == ERROR_SUCCESS, "%s thread end: the mark after it returned %u\n", pszBits, r);
    MsiCloseHandle(hPackage);

    n = ReadMarks(pszMarkFile, Marks, Pids);
    ok(n == 2, "%s thread end: %u marks written, expected 2\n", pszBits, n);
    if (n >= 2)
        ok(Pids[1] == Pids[0], "%s thread end: the server was replaced (%lu, %lu)\n", pszBits, Pids[0], Pids[1]);
    DeleteFileW(pszMarkFile);
    DeleteFileW(pszPkg);
}

/* (c) an action that returns and leaves a thread running whose code is in the DLL: the server frees the DLL when the
 * action returns and the thread then runs unmapped code and crashes the server */
static void TestThread(LPCWSTR pszDll, LPCWSTR pszTemp, PCSTR pszBits)
{
    WCHAR szPkg[MAX_PATH], szMarks[MAX_PATH];
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage;
    HANDLE hServer;
    UINT r, n;

    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_casrv.msi", pszTemp);
    StringCchPrintfW(szMarks, ARRAYSIZE(szMarks), L"%smsi_casrv.txt", pszTemp);
    hPackage = OpenTestPackage(szPkg, pszDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", szMarks);
    if (!hPackage)
    {
        skip("%s: could not create the package\n", pszBits);
        return;
    }
    r = DoMark(hPackage, L"m1");
    ok(r == ERROR_SUCCESS, "%s leave thread: first mark returned %u\n", pszBits, r);
    r = MsiDoActionW(hPackage, L"Leave");
    ok(r == ERROR_SUCCESS, "%s leave thread: the action returned %u\n", pszBits, r);
    /* The thread runs into the unmapped code about a second later and the server ends: waited for (30 s at most,
     * on the process of the first mark), not guessed with a fixed time */
    n = ReadMarks(szMarks, Marks, Pids);
    hServer = n >= 1 ? OpenProcess(SYNCHRONIZE, FALSE, Pids[0]) : NULL;
    if (hServer)
    {
        WaitForSingleObject(hServer, 30000);
        CloseHandle(hServer);
    }
    else
        Sleep(3000);
    r = DoMark(hPackage, L"m2");
    ok(r == ERROR_SUCCESS, "%s leave thread: the mark after it returned %u\n", pszBits, r);
    r = DoMark(hPackage, L"m3");
    ok(r == ERROR_SUCCESS, "%s leave thread: the second mark after it returned %u\n", pszBits, r);
    MsiCloseHandle(hPackage);

    n = ReadMarks(szMarks, Marks, Pids);
    ok(n == 3, "%s leave thread: %u marks written, expected 3\n", pszBits, n);
    if (n >= 3)
        ok(Pids[2] == Pids[1], "%s leave thread: the last two marks ran in different servers (%lu, %lu)\n", pszBits, Pids[1], Pids[2]);
    DeleteFileW(szMarks);
    DeleteFileW(szPkg);
}

/* (d) fifty actions in a row, (e) and one after a pause (CASERVER_PAUSE seconds in the environment, none by default) */
static void TestMany(LPCWSTR pszDll, LPCWSTR pszTemp, PCSTR pszBits)
{
    WCHAR szPkg[MAX_PATH], szMarks[MAX_PATH], szMark[16], szPause[16];
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage;
    UINT r = ERROR_SUCCESS, n, i, expect = 50;

    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_casrv.msi", pszTemp);
    StringCchPrintfW(szMarks, ARRAYSIZE(szMarks), L"%smsi_casrv.txt", pszTemp);
    hPackage = OpenTestPackage(szPkg, pszDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", szMarks);
    if (!hPackage)
    {
        skip("%s: could not create the package\n", pszBits);
        return;
    }
    for (i = 0; i < 50; i++)
    {
        StringCchPrintfW(szMark, ARRAYSIZE(szMark), L"r%u", i);
        r = DoMark(hPackage, szMark);
        if (r != ERROR_SUCCESS)
            break;
    }
    ok(i == 50, "%s: action %u of 50 in a row returned %u\n", pszBits, i, r);
    if (GetEnvironmentVariableW(L"CASERVER_PAUSE", szPause, ARRAYSIZE(szPause)))
    {
        MsiSetPropertyW(hPackage, L"PAUSE", szPause);
        r = MsiDoActionW(hPackage, L"Pause");
        ok(r == ERROR_SUCCESS, "%s: the pause action returned %u\n", pszBits, r);
        r = DoMark(hPackage, L"after");
        ok(r == ERROR_SUCCESS, "%s: the action after the pause returned %u\n", pszBits, r);
        expect = 51;
    }
    MsiCloseHandle(hPackage);

    n = ReadMarks(szMarks, Marks, Pids);
    ok(n == expect, "%s: %u marks written, expected %u\n", pszBits, n, expect);
    for (i = 1; i < n; i++)
    {
        if (Pids[i] != Pids[0])
        {
            ok(FALSE, "%s: mark %u ran in server %lu, the first in %lu\n", pszBits, i, Pids[i], Pids[0]);
            break;
        }
    }
    DeleteFileW(szMarks);
    DeleteFileW(szPkg);
}

/* a page fault in an action is caught by the server: the action returns success and the server goes on */
static void TestFault(LPCWSTR pszDll, LPCWSTR pszTemp, PCSTR pszBits)
{
    WCHAR szPkg[MAX_PATH], szMarks[MAX_PATH];
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage;
    UINT r, n;

    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_casrv.msi", pszTemp);
    StringCchPrintfW(szMarks, ARRAYSIZE(szMarks), L"%smsi_casrv.txt", pszTemp);
    hPackage = OpenTestPackage(szPkg, pszDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", szMarks);
    if (!hPackage)
    {
        skip("%s: could not create the package\n", pszBits);
        return;
    }
    r = DoMark(hPackage, L"m1");
    ok(r == ERROR_SUCCESS, "%s access violation: first mark returned %u\n", pszBits, r);
    MsiDoActionW(hPackage, L"AV");
    r = DoMark(hPackage, L"m2");
    ok(r == ERROR_SUCCESS, "%s access violation: the mark after it returned %u\n", pszBits, r);
    MsiCloseHandle(hPackage);
    n = ReadMarks(szMarks, Marks, Pids);
    ok(n == 2, "%s access violation: %u marks written, expected 2\n", pszBits, n);
    if (n >= 2)
        ok(Pids[0] == Pids[1], "%s access violation: the page fault ended the server (%lu, %lu)\n", pszBits, Pids[0], Pids[1]);
    DeleteFileW(szMarks);
    DeleteFileW(szPkg);
}

/* (f) deferred actions of an installation: d1, the action that ends the server, d2 */
static void TestDeferred(LPCWSTR pszDll, LPCWSTR pszTemp, PCSTR pszBits)
{
    WCHAR szPkg[MAX_PATH], szMarks[MAX_PATH];
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    UINT r, n;

    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_casrvd.msi", pszTemp);
    StringCchPrintfW(szMarks, ARRAYSIZE(szMarks), L"%smsi_casrv_d.txt", pszTemp);
    if (!CreatePackage(szPkg, pszDll, L"{9D4B8E26-3A71-4F05-B2C8-7E1A60F95D34}"))
    {
        skip("%s deferred: could not create the package\n", pszBits);
        return;
    }
    DeleteFileW(szMarks);

    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    r = MsiInstallProductW(szPkg, L"");
    ok(r == ERROR_SUCCESS, "%s deferred: MsiInstallProductW failed: %u\n", pszBits, r);
    n = ReadMarks(szMarks, Marks, Pids);
    ok(n == 2, "%s deferred: %u marks written, expected 2 (before and after the action that ends the server)\n", pszBits, n);
    if (n >= 2)
        ok(Pids[0] != Pids[1], "%s deferred: both marks ran in one server (%lu)\n", pszBits, Pids[0]);
    DeleteFileW(szMarks);
    MsiInstallProductW(szPkg, L"REMOVE=ALL");
    DeleteFileW(szPkg);
}

enum { RUN_EXIT, RUN_TERMINATE, RUN_CRASH, RUN_THREAD, RUN_MANY, RUN_DEFERRED, RUN_PACKAGES, RUN_THREADEND };

/* One scenario per test: a package that is not given up (see below) keeps the pipe name of the process */
static void RunScenario(int Run)
{
    WCHAR szExe[MAX_PATH], szDll[MAX_PATH], szWow[MAX_PATH], szTemp[MAX_PATH], szPkg[MAX_PATH], szMarks[MAX_PATH];
    char Marks[MAX_MARKS][16];
    DWORD Pids[MAX_MARKS];
    MSIHANDLE hPackage;
    PWSTR pSlash;
    UINT r, n, pass;
    PCSTR pszBits;

    GetModuleFileNameW(NULL, szExe, ARRAYSIZE(szExe));
    pSlash = wcsrchr(szExe, L'\\');
    if (pSlash)
        pSlash[1] = UNICODE_NULL;
    GetTempPathW(ARRAYSIZE(szTemp), szTemp);

    for (pass = 0; pass < 2; pass++)
    {
        if (pass == 0)
        {
            StringCchPrintfW(szDll, ARRAYSIZE(szDll), L"%smsi_cadir.dll", szExe);
            pszBits = sizeof(void *) == 8 ? "64-bit" : "32-bit";
        }
        else
        {
            /* a 32-bit package on a 64-bit system: the DLL of SysWOW64 */
            if (sizeof(void *) != 8 || !GetSystemWow64DirectoryW(szWow, ARRAYSIZE(szWow)))
                return;
            StringCchPrintfW(szDll, ARRAYSIZE(szDll), L"%s\\msi_cadir.dll", szWow);
            pszBits = "32-bit";
        }
        if (GetFileAttributesW(szDll) == INVALID_FILE_ATTRIBUTES)
        {
            skip("%S not found\n", szDll);
            continue;
        }
        StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_casrv.msi", szTemp);
        StringCchPrintfW(szMarks, ARRAYSIZE(szMarks), L"%smsi_casrv.txt", szTemp);

        switch (Run)
        {
            case RUN_EXIT:
            {
                char szName[64];
                sprintf(szName, "%s ExitProcess", pszBits);
                TestEnder(szPkg, szDll, szMarks, L"ExitP", TRUE, szName);
                break;
            }
            case RUN_TERMINATE:
            {
                char szName[64];
                sprintf(szName, "%s TerminateProcess", pszBits);
                TestEnder(szPkg, szDll, szMarks, L"TermP", TRUE, szName);
                break;
            }
            case RUN_CRASH:
            {
                char szName[64];
                sprintf(szName, "%s division by zero", pszBits);
                TestEnder(szPkg, szDll, szMarks, L"Div", FALSE, szName);
                TestFault(szDll, szTemp, pszBits);
                break;
            }
            case RUN_THREAD:
                TestThread(szDll, szTemp, pszBits);
                break;
            case RUN_THREADEND:
                TestThreadEnd(szPkg, szDll, szMarks, pszBits);
                break;
            case RUN_MANY:
                TestMany(szDll, szTemp, pszBits);
                break;
            case RUN_DEFERRED:
                TestDeferred(szDll, szTemp, pszBits);
                break;
            case RUN_PACKAGES:
                /* the package whose server ended is closed, and the next package of the process runs its actions */
                TestEnder(szPkg, szDll, szMarks, L"ExitP", TRUE, pszBits);
                hPackage = OpenTestPackage(szPkg, szDll, L"{5B3E7A10-9C42-4D68-A1F7-3E80C26D4B95}", szMarks);
                if (hPackage)
                {
                    r = DoMark(hPackage, L"p1");
                    ok(r == ERROR_SUCCESS, "%s: an action of the next package returned %u\n", pszBits, r);
                    MsiCloseHandle(hPackage);
                    n = ReadMarks(szMarks, Marks, Pids);
                    ok(n == 1, "%s: %u marks of the next package, expected 1\n", pszBits, n);
                    DeleteFileW(szMarks);
                    DeleteFileW(szPkg);
                }
                break;
        }
    }
}

START_TEST(CustomActionServerExit)       { RunScenario(RUN_EXIT); }
START_TEST(CustomActionServerTerminate)  { RunScenario(RUN_TERMINATE); }
START_TEST(CustomActionServerCrash)      { RunScenario(RUN_CRASH); }
START_TEST(CustomActionServerThread)     { RunScenario(RUN_THREAD); }
START_TEST(CustomActionServerThreadEnd)  { RunScenario(RUN_THREADEND); }
START_TEST(CustomActionServerMany)       { RunScenario(RUN_MANY); }
START_TEST(CustomActionServerDeferred)   { RunScenario(RUN_DEFERRED); }
START_TEST(CustomActionServerPackages)   { RunScenario(RUN_PACKAGES); }
