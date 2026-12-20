/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the time of MsiViewModify(INSERT_TEMPORARY) from a DLL custom action and in-process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A package with a table of ROWS rows runs the custom action TimeTempInserts (msi_cadir.dll): 448 times OpenView,
 * Execute, two INSERT_TEMPORARY of new keys, close, through the custom action's remote handles. The test runs the same
 * loop in-process on the package's database. Our rule: a temporary-row insert through a custom action's remote handle
 * takes at least 2 ms, as such a call does on Windows 10 (measured: about 2 ms each, on a table of 52000 rows); an
 * in-process one is not slowed down.
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#ifdef _WIN64
#define NATIVE_TEMPLATE L"x64;1033"
#else
#define NATIVE_TEMPLATE L"Intel;1033"
#endif

#define ITERATIONS 448
#define REMOTE_MIN_US 2000
#define LOCAL_MAX_US 1000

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

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszDll, UINT Rows)
{
    MSIHANDLE hDatabase, hSummary, hRecord, hView;
    WCHAR szKey[32];
    UINT r, i;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{6C21E8B4-93F0-4D57-A1B2-7E9C04F3D586}')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Temporary insert time test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('TI_TABLE', 'TiReg')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `TiReg` (`Key` CHAR(72) NOT NULL, `Value` CHAR(0) PRIMARY KEY `Key`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('TimeTempInserts', 1, 'cadll', 'TimeTempInserts')", 0);
    /* the permanent rows of the table */
    if (bOk && Rows)
    {
        hView = 0;
        r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Key`, `Value` FROM `TiReg`", &hView);
        if (r == ERROR_SUCCESS)
            r = MsiViewExecute(hView, 0);
        hRecord = MsiCreateRecord(2);
        for (i = 0; r == ERROR_SUCCESS && i < Rows; i++)
        {
            StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"row%06u", i);
            MsiRecordSetStringW(hRecord, 1, szKey);
            MsiRecordSetStringW(hRecord, 2, L"permanent");
            r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
        }
        ok(r == ERROR_SUCCESS, "inserting %u rows failed: %u\n", Rows, r);
        bOk = r == ERROR_SUCCESS;
        MsiCloseHandle(hRecord);
        MsiCloseHandle(hView);
    }
    if (bOk)
    {
        hRecord = MsiCreateRecord(1);
        r = MsiRecordSetStreamW(hRecord, 1, pszDll);
        ok(r == ERROR_SUCCESS, "MsiRecordSetStreamW failed: %u\n", r);
        bOk = r == ERROR_SUCCESS &&
              RunQuery(hDatabase, L"INSERT INTO `Binary` (`Name`, `Data`) VALUES ('cadll', ?)", hRecord);
        MsiCloseHandle(hRecord);
    }
    if (!bOk)
    {
        MsiCloseHandle(hDatabase);
        return FALSE;
    }

    r = MsiGetSummaryInformationW(hDatabase, NULL, 5, &hSummary);
    ok(r == ERROR_SUCCESS, "MsiGetSummaryInformationW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, NATIVE_TEMPLATE);
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{0F3B7A92-1C64-4E8D-B5A0-29D7E6C1F438}");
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

/* The loop of the custom action, in-process: the average of one MsiViewModify in microseconds, or -1 */
static LONGLONG LocalLoop(MSIHANDLE hDatabase, PCWSTR Prefix)
{
    LARGE_INTEGER Freq, t0, t1;
    LONGLONG Total = 0;
    MSIHANDLE hView, hRecord = MsiCreateRecord(2);
    WCHAR szKey[32];
    UINT i, j, Fail = 0;

    QueryPerformanceFrequency(&Freq);
    for (i = 0; i < ITERATIONS; i++)
    {
        hView = 0;
        if (MsiDatabaseOpenViewW(hDatabase, L"SELECT `Key`, `Value` FROM `TiReg`", &hView) != ERROR_SUCCESS ||
            MsiViewExecute(hView, 0) != ERROR_SUCCESS)
        {
            Fail++;
            MsiCloseHandle(hView);
            continue;
        }
        for (j = 0; j < 2; j++)
        {
            StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"%s%u_%u", Prefix, i, j);
            MsiRecordSetStringW(hRecord, 1, szKey);
            MsiRecordSetStringW(hRecord, 2, L"value");
            QueryPerformanceCounter(&t0);
            if (MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hRecord) != ERROR_SUCCESS)
                Fail++;
            QueryPerformanceCounter(&t1);
            Total += t1.QuadPart - t0.QuadPart;
        }
        MsiCloseHandle(hView);
    }
    MsiCloseHandle(hRecord);
    ok(Fail == 0, "%u in-process calls failed\n", Fail);
    return Fail ? -1 : Total * 1000000 / Freq.QuadPart / (2 * ITERATIONS);
}

static LONGLONG GetNumber(MSIHANDLE hPackage, LPCWSTR pszName)
{
    WCHAR szValue[32] = L"";
    DWORD cch = ARRAYSIZE(szValue);

    MsiGetPropertyW(hPackage, pszName, szValue, &cch);
    return szValue[0] ? _wtoi64(szValue) : -1;
}

static void TestTable(LPCWSTR pszDll, UINT Rows)
{
    WCHAR szPkg[MAX_PATH], szTemp[MAX_PATH];
    MSIHANDLE hPackage, hDatabase;
    LONGLONG Local;
    UINT r;

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%stmpinsert%u.msi", szTemp, Rows);
    if (!CreatePackage(szPkg, pszDll, Rows))
    {
        skip("Could not create the package\n");
        return;
    }
    r = MsiOpenPackageW(szPkg, &hPackage);
    ok(r == ERROR_SUCCESS, "MsiOpenPackageW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        r = MsiDoActionW(hPackage, L"TimeTempInserts");
        ok(r == ERROR_SUCCESS, "TimeTempInserts returned %u\n", r);
        ok(GetNumber(hPackage, L"TI_FAIL") == 0, "%I64d calls of the action failed\n", GetNumber(hPackage, L"TI_FAIL"));
        hDatabase = MsiGetActiveDatabase(hPackage);
        Local = LocalLoop(hDatabase, L"local");
        MsiCloseHandle(hDatabase);
        trace("%u rows: custom action: loop %I64d us, MsiViewModify average %I64d us, max %I64d us; in-process: average %I64d us\n",
              Rows, GetNumber(hPackage, L"TI_TOTAL_US"), GetNumber(hPackage, L"TI_MOD_US"),
              GetNumber(hPackage, L"TI_MOD_MAX_US"), Local);
        ok(GetNumber(hPackage, L"TI_MOD_US") >= REMOTE_MIN_US, "%u rows: a temporary insert from the custom action took %I64d us on average, expected at least %u\n",
           Rows, GetNumber(hPackage, L"TI_MOD_US"), REMOTE_MIN_US);
        ok(Local >= 0 && Local < LOCAL_MAX_US, "%u rows: an in-process temporary insert took %I64d us on average, expected less than %u\n",
           Rows, Local, LOCAL_MAX_US);
        MsiCloseHandle(hPackage);
    }
    DeleteFileW(szPkg);
}

START_TEST(TemporaryInsertTime)
{
    WCHAR szExe[MAX_PATH], szDll[MAX_PATH];
    PWSTR pSlash;

    GetModuleFileNameW(NULL, szExe, ARRAYSIZE(szExe));
    pSlash = wcsrchr(szExe, L'\\');
    if (pSlash)
        pSlash[1] = UNICODE_NULL;
    StringCchPrintfW(szDll, ARRAYSIZE(szDll), L"%smsi_cadir.dll", szExe);
    if (GetFileAttributesW(szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S not found\n", szDll);
        return;
    }
    TestTable(szDll, 0);
    TestTable(szDll, 52000);
}
