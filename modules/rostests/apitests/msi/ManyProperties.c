/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the properties of a package that has many of them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <objbase.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define PROPERTIES 1000
#define ROUNDS 10
#define READS 10000
#define QUERIES 2000

/* Reads all properties; of those with a number that can be divided by 3 the state is told by the caller */
static UINT CountWrong(MSIHANDLE hPackage, LPCWSTR pszThird)
{
    WCHAR szName[32], szValue[32], szWant[32];
    UINT i, r, wrong = 0;
    DWORD cch;

    for (i = 0; i < PROPERTIES; i++)
    {
        StringCchPrintfW(szName, _countof(szName), L"PROP%u", i);
        if (i % 3)
            StringCchPrintfW(szWant, _countof(szWant), L"value %u", i / 2);
        else
            StringCchCopyW(szWant, _countof(szWant), pszThird);
        cch = _countof(szValue);
        r = MsiGetPropertyW(hPackage, szName, szValue, &cch);
        if (r != ERROR_SUCCESS || wcscmp(szValue, szWant) || cch != wcslen(szWant))
            wrong++;
    }
    return wrong;
}

static BOOL QueryProperty(MSIHANDLE hDatabase, LPCWSTR pszName, LPWSTR pszValue, DWORD cchValue)
{
    MSIHANDLE hView, hRecord, hName = MsiCreateRecord(1);
    BOOL bResult = FALSE;

    MsiRecordSetStringW(hName, 1, pszName);
    if (MsiDatabaseOpenViewW(hDatabase, L"SELECT `Value` FROM `_Property` WHERE `_Property`=?", &hView) == ERROR_SUCCESS)
    {
        if (MsiViewExecute(hView, hName) == ERROR_SUCCESS && MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS)
        {
            bResult = MsiRecordGetStringW(hRecord, 1, pszValue, &cchValue) == ERROR_SUCCESS && pszValue[0];
            MsiCloseHandle(hRecord);
        }
        MsiCloseHandle(hView);
    }
    MsiCloseHandle(hName);
    return bResult;
}

static ULONGLONG Microseconds(void)
{
    LARGE_INTEGER liNow, liFrequency;

    QueryPerformanceFrequency(&liFrequency);
    QueryPerformanceCounter(&liNow);
    return (ULONGLONG)(liNow.QuadPart * 1000000.0 / liFrequency.QuadPart);
}

START_TEST(ManyProperties)
{
    WCHAR szName[32], szValue[32];
    MSIHANDLE hPackage, hDatabase;
    UINT i, k, r, failed;
    ULONGLONG ullStart;
    DWORD dwTime, dwReads = ~0u, dwQueries = ~0u, cch;

    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    r = MsiOpenPackageW(L"", &hPackage);
    ok(r == ERROR_SUCCESS, "MsiOpenPackageW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return;

    for (i = failed = 0; i < PROPERTIES; i++)
    {
        StringCchPrintfW(szName, _countof(szName), L"PROP%u", i);
        /* Two properties share each value */
        StringCchPrintfW(szValue, _countof(szValue), L"value %u", i / 2);
        if (MsiSetPropertyW(hPackage, szName, szValue))
            failed++;
    }
    ok(failed == 0, "%u properties were not set\n", failed);

    for (i = 0; i < PROPERTIES; i += 3)
    {
        StringCchPrintfW(szName, _countof(szName), L"PROP%u", i);
        MsiSetPropertyW(hPackage, szName, L"changed");
    }
    r = CountWrong(hPackage, L"changed");
    ok(r == 0, "%u properties are wrong after a change\n", r);

    for (i = 0; i < PROPERTIES; i += 3)
    {
        StringCchPrintfW(szName, _countof(szName), L"PROP%u", i);
        MsiSetPropertyW(hPackage, szName, NULL);
    }
    r = CountWrong(hPackage, L"");
    ok(r == 0, "%u properties are wrong after a removal\n", r);

    /* The name of a value or of nothing is not a property, and the case of a name counts */
    cch = _countof(szValue);
    r = MsiGetPropertyW(hPackage, L"value 1", szValue, &cch);
    ok(r == ERROR_SUCCESS && !szValue[0] && cch == 0, "r = %u, \"%S\", %lu\n", r, szValue, cch);
    cch = _countof(szValue);
    r = MsiGetPropertyW(hPackage, L"prop1", szValue, &cch);
    ok(r == ERROR_SUCCESS && !szValue[0] && cch == 0, "r = %u, \"%S\", %lu\n", r, szValue, cch);

    /* A read is much cheaper than a query for the same row. The rounds alternate, and the shortest one
       of each side counts: other work on the machine only makes them longer */
    hDatabase = MsiGetActiveDatabase(hPackage);
    ok(hDatabase != 0, "No active database\n");
    for (k = failed = 0; k < ROUNDS; k++)
    {
        ullStart = Microseconds();
        for (i = 0; i < READS; i++)
        {
            StringCchPrintfW(szName, _countof(szName), L"PROP%u", (i * 7) % PROPERTIES);
            cch = _countof(szValue);
            if (MsiGetPropertyW(hPackage, szName, szValue, &cch))
                failed++;
        }
        dwTime = (DWORD)(Microseconds() - ullStart);
        dwReads = min(dwReads, dwTime);

        ullStart = Microseconds();
        for (i = 0; i < QUERIES; i++)
        {
            /* Every third property is not there any more */
            StringCchPrintfW(szName, _countof(szName), L"PROP%u", (i * 7) % (PROPERTIES / 3) * 3 + 1);
            if (!QueryProperty(hDatabase, szName, szValue, _countof(szValue)))
                failed++;
        }
        dwTime = (DWORD)(Microseconds() - ullStart);
        dwQueries = min(dwQueries, dwTime);
    }
    ok(failed == 0, "%u reads failed\n", failed);
    trace("%u reads in %lu us, %u queries in %lu us\n", READS, dwReads, QUERIES, dwQueries);
    ok(dwReads < dwQueries, "%u reads in %lu us, %u queries in %lu us\n", READS, dwReads, QUERIES, dwQueries);

    MsiCloseHandle(hDatabase);
    MsiCloseHandle(hPackage);
}

static BOOL Run(MSIHANDLE hDatabase, LPCWSTR pszQuery)
{
    MSIHANDLE hView;
    UINT r = MsiDatabaseOpenViewW(hDatabase, pszQuery, &hView);

    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, 0);
        MsiCloseHandle(hView);
    }
    ok(r == ERROR_SUCCESS, "%S failed: %u\n", pszQuery, r);
    return r == ERROR_SUCCESS;
}

/* Opens a package that brings a table of the name that the properties have in memory, with 100 rows. If it is opened,
   the properties "text 1" to "text 100" are read; those that are not empty and those that say their own name are counted */
static UINT OpenWithOwnTable(LPCWSTR pszColumn1, LPCWSTR pszColumn2, LPCWSTR pszRow, UINT *pcFilled, UINT *pcOwn)
{
    WCHAR szDir[MAX_PATH], szPath[MAX_PATH], szQuery[200], szName[32], szValue[64];
    MSIHANDLE hDatabase, hSummary, hPackage;
    DWORD cch;
    UINT i, r;

    *pcFilled = *pcOwn = 0;
    GetTempPathW(_countof(szDir), szDir);
    if (!GetTempFileNameW(szDir, L"num", 0, szPath))
        return GetLastError();
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        goto Delete;

    StringCchPrintfW(szQuery, _countof(szQuery), L"CREATE TABLE `_Property` (`_Property` %s NOT NULL, `Value` %s PRIMARY KEY `_Property`)", pszColumn1, pszColumn2);
    Run(hDatabase, szQuery);
    for (i = 1; i <= 100; i++)
    {
        StringCchPrintfW(szQuery, _countof(szQuery), pszRow, i, i);
        if (!Run(hDatabase, szQuery))
            break;
    }
    r = MsiGetSummaryInformationW(hDatabase, NULL, 5, &hSummary);
    ok(r == ERROR_SUCCESS, "MsiGetSummaryInformationW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033");
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{0B7D3C52-91E4-4A68-B2F5-6C8E1A4D7093}");
        MsiSummaryInfoSetPropertyW(hSummary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL);
        MsiSummaryInfoSetPropertyW(hSummary, PID_WORDCOUNT, VT_I4, 0, NULL, NULL);
        MsiSummaryInfoPersist(hSummary);
        MsiCloseHandle(hSummary);
    }

    StringCchPrintfW(szQuery, _countof(szQuery), L"#%lu", hDatabase);
    r = MsiOpenPackageW(szQuery, &hPackage);
    if (r == ERROR_SUCCESS)
    {
        for (i = 1; i <= 100; i++)
        {
            StringCchPrintfW(szName, _countof(szName), L"text %u", i);
            cch = _countof(szValue);
            if (MsiGetPropertyW(hPackage, szName, szValue, &cch) != ERROR_SUCCESS || cch == 0)
                continue;
            (*pcFilled)++;
            if (!wcscmp(szName, szValue))
                (*pcOwn)++;
        }
        MsiCloseHandle(hPackage);
    }
    MsiCloseHandle(hDatabase);

Delete:
    DeleteFileW(szPath);
    return r;
}

START_TEST(NumberProperties)
{
    static const WCHAR szNumbers[] = L"INSERT INTO `_Property` (`_Property`, `Value`) VALUES (%u, %u)";
    static const WCHAR szTextNumber[] = L"INSERT INTO `_Property` (`_Property`, `Value`) VALUES ('text %u', %u)";
    static const WCHAR szTexts[] = L"INSERT INTO `_Property` (`_Property`, `Value`) VALUES ('text %u', 'text %u')";
    UINT r, filled, own;

    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);

    r = OpenWithOwnTable(L"CHAR(72)", L"CHAR(0)", szTexts, &filled, &own);
    ok(r == ERROR_SUCCESS, "Texts: MsiOpenPackageW returned %u\n", r);
    ok(filled == 100 && own == 100, "Texts: %u properties, %u of them right\n", filled, own);

    r = OpenWithOwnTable(L"LONG", L"LONG", szNumbers, &filled, &own);
    ok(r != ERROR_SUCCESS, "Numbers: MsiOpenPackageW succeeded\n");

    /* A number is not taken for the number of a string */
    r = OpenWithOwnTable(L"CHAR(72)", L"LONG", szTextNumber, &filled, &own);
    ok(filled == 0, "Texts and long numbers: result %u, %u properties\n", r, filled);
    r = OpenWithOwnTable(L"CHAR(72)", L"SHORT", szTextNumber, &filled, &own);
    ok(filled == 0, "Texts and short numbers: result %u, %u properties\n", r, filled);
}
