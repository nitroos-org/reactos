/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the rows of a database table when many are inserted, deleted and looked up by their key
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define ROWS 600
#define MANY_ROWS 10000
#define SMALL_TABLES 100
#define STRING_ROWS 10000
#define STRING_COLUMNS 10

static UINT Run(MSIHANDLE hDatabase, LPCWSTR pszQuery, MSIHANDLE hRecord)
{
    MSIHANDLE hView;
    UINT r = MsiDatabaseOpenViewW(hDatabase, pszQuery, &hView);

    if (r != ERROR_SUCCESS)
        return r;
    r = MsiViewExecute(hView, hRecord);
    MsiCloseHandle(hView);
    return r;
}

/* Every value of 0..n-1 once, in an order of no use for a sorted table */
static UINT Shuffled(UINT i, UINT n)
{
    return (UINT)(((ULONGLONG)i * 7919 + 13) % n);
}

static void StringText(UINT i, LPWSTR pszText, SIZE_T cchText)
{
    StringCchPrintfW(pszText, cchText, L"%05u text", Shuffled(i, STRING_ROWS * STRING_COLUMNS));
}

static MSIHANDLE KeyRecord(UINT i, LPCWSTR pszValue)
{
    MSIHANDLE hRecord = MsiCreateRecord(3);
    WCHAR szName[32];

    /* Two rows share each name, names and numbers come in different orders */
    StringCchPrintfW(szName, _countof(szName), L"name%u", (i / 2 * 31) % 9973);
    MsiRecordSetStringW(hRecord, 1, szName);
    MsiRecordSetInteger(hRecord, 2, (i & 1) ? -(INT)(i % 30000) : (INT)(i % 30000));
    MsiRecordSetStringW(hRecord, 3, pszValue);
    return hRecord;
}

static UINT RunKey(MSIHANDLE hDatabase, LPCWSTR pszQuery, UINT i, LPCWSTR pszValue)
{
    MSIHANDLE hRecord = KeyRecord(i, pszValue);
    UINT r = Run(hDatabase, pszQuery, hRecord);

    MsiCloseHandle(hRecord);
    return r;
}

/* The value of the row with this key, or an empty string */
static UINT Fetch(MSIHANDLE hDatabase, UINT i, LPWSTR pszValue, DWORD cchValue)
{
    MSIHANDLE hView, hRecord, hKey = KeyRecord(i, L"");
    UINT r;

    pszValue[0] = 0;
    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `V` FROM `R` WHERE `K` = ? AND `N` = ?", &hView);
    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, hKey);
        if (r == ERROR_SUCCESS)
            r = MsiViewFetch(hView, &hRecord);
        if (r == ERROR_SUCCESS)
        {
            r = MsiRecordGetStringW(hRecord, 1, pszValue, &cchValue);
            MsiCloseHandle(hRecord);
            if (r == ERROR_SUCCESS && MsiViewFetch(hView, &hRecord) != ERROR_NO_MORE_ITEMS)
                r = ERROR_MORE_DATA;
        }
        MsiCloseHandle(hView);
    }
    MsiCloseHandle(hKey);
    return r;
}

static UINT Count(MSIHANDLE hDatabase)
{
    MSIHANDLE hView, hRecord;
    UINT n = 0;

    if (MsiDatabaseOpenViewW(hDatabase, L"SELECT `K` FROM `R`", &hView) != ERROR_SUCCESS)
        return ~0u;
    MsiViewExecute(hView, 0);
    while (MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS)
    {
        n++;
        MsiCloseHandle(hRecord);
    }
    MsiCloseHandle(hView);
    return n;
}

static void CheckAll(MSIHANDLE hDatabase, LPCWSTR pszWhen, BOOL bHalf)
{
    UINT i, r, wrong = 0, dup = 0, count = 0;
    WCHAR szValue[32], szWant[32];

    for (i = 0; i < ROWS; i++)
    {
        BOOL bThere = !bHalf || i % 3;

        StringCchPrintfW(szWant, _countof(szWant), L"value %u", i);
        r = Fetch(hDatabase, i, szValue, _countof(szValue));
        if (bThere ? (r != ERROR_SUCCESS || wcscmp(szValue, szWant)) : r != ERROR_NO_MORE_ITEMS)
            wrong++;
        if (bThere)
        {
            count++;
            if (RunKey(hDatabase, L"INSERT INTO `R` (`K`, `N`, `V`) VALUES (?, ?, ?)", i, L"twice") == ERROR_SUCCESS)
                dup++;
        }
    }
    ok(wrong == 0, "%S: %u rows are wrong\n", pszWhen, wrong);
    ok(dup == 0, "%S: %u keys were taken twice\n", pszWhen, dup);
    ok(Count(hDatabase) == count, "%S: %u rows, expected %u\n", pszWhen, Count(hDatabase), count);
}

/* Inserts rows in mixed order into the table of this number and returns the time in microseconds; without rows it makes the table */
static UINT InsertNumbers(MSIHANDLE hDatabase, UINT nTable, UINT nFirst, UINT cRows, UINT *pcFailed)
{
    MSIHANDLE hView, hRecord;
    WCHAR szQuery[100];
    LARGE_INTEGER liStart, liEnd, liFrequency;
    UINT i;

    if (cRows == 0)
    {
        StringCchPrintfW(szQuery, _countof(szQuery), L"CREATE TABLE `Many%u` (`K` LONG NOT NULL, `V` CHAR(0) PRIMARY KEY `K`)", nTable);
        if (Run(hDatabase, szQuery, 0) != ERROR_SUCCESS)
            (*pcFailed)++;
        return 0;
    }
    StringCchPrintfW(szQuery, _countof(szQuery), L"INSERT INTO `Many%u` (`K`, `V`) VALUES (?, ?)", nTable);
    if (MsiDatabaseOpenViewW(hDatabase, szQuery, &hView) != ERROR_SUCCESS)
    {
        (*pcFailed)++;
        return 0;
    }
    hRecord = MsiCreateRecord(2);
    MsiRecordSetStringW(hRecord, 2, L"value");
    QueryPerformanceFrequency(&liFrequency);
    QueryPerformanceCounter(&liStart);
    for (i = nFirst; i < nFirst + cRows; i++)
    {
        MsiRecordSetInteger(hRecord, 1, Shuffled(i, MANY_ROWS));
        if (MsiViewExecute(hView, hRecord))
            (*pcFailed)++;
        MsiViewClose(hView);
    }
    QueryPerformanceCounter(&liEnd);
    MsiCloseHandle(hRecord);
    MsiCloseHandle(hView);
    return (UINT)((liEnd.QuadPart - liStart.QuadPart) * 1000000 / liFrequency.QuadPart);
}

START_TEST(TableRows)
{
    WCHAR szDir[MAX_PATH], szPath[MAX_PATH], szValue[32];
    MSIHANDLE hDatabase, hView, hRecord;
    UINT i, k, r, failed;
    UINT nSmall, nLarge, nTable, nLargeTable;

    GetTempPathW(_countof(szDir), szDir);
    if (!GetTempFileNameW(szDir, L"row", 0, szPath))
    {
        skip("No temporary file: %lu\n", GetLastError());
        return;
    }
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        goto Delete;

    r = Run(hDatabase, L"CREATE TABLE `R` (`K` CHAR(72) NOT NULL, `N` SHORT NOT NULL, `V` CHAR(0) PRIMARY KEY `K`, `N`)", 0);
    ok(r == ERROR_SUCCESS, "CREATE TABLE failed: %u\n", r);

    /* Insert, look up, change, delete, insert again */
    for (i = failed = 0; i < ROWS; i++)
    {
        k = Shuffled(i, ROWS);
        StringCchPrintfW(szValue, _countof(szValue), L"value %u", k);
        /* some rows are temporary */
        if (RunKey(hDatabase, k % 5 ? L"INSERT INTO `R` (`K`, `N`, `V`) VALUES (?, ?, ?)"
                                    : L"INSERT INTO `R` (`K`, `N`, `V`) VALUES (?, ?, ?) TEMPORARY", k, szValue))
            failed++;
    }
    ok(failed == 0, "%u inserts failed\n", failed);
    CheckAll(hDatabase, L"inserted", FALSE);

    for (i = failed = 0; i < ROWS; i++)
    {
        k = Shuffled(i, ROWS);
        if (k % 3 == 0 && RunKey(hDatabase, L"DELETE FROM `R` WHERE `K` = ? AND `N` = ?", k, L""))
            failed++;
    }
    ok(failed == 0, "%u deletes failed\n", failed);
    CheckAll(hDatabase, L"deleted", TRUE);

    for (i = failed = 0; i < ROWS; i++)
    {
        k = Shuffled(i, ROWS);
        StringCchPrintfW(szValue, _countof(szValue), L"value %u", k);
        if (k % 3 == 0 && RunKey(hDatabase, L"INSERT INTO `R` (`K`, `N`, `V`) VALUES (?, ?, ?)", k, szValue))
            failed++;
    }
    ok(failed == 0, "%u inserts failed\n", failed);
    CheckAll(hDatabase, L"inserted again", FALSE);

    /* The rows that are not temporary are in the file, in any order that finds them again */
    r = MsiDatabaseCommit(hDatabase);
    ok(r == ERROR_SUCCESS, "MsiDatabaseCommit failed: %u\n", r);
    MsiCloseHandle(hDatabase);
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_TRANSACT, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        goto Delete;
    k = Count(hDatabase);
    for (i = failed = 0; i < ROWS; i++)
    {
        StringCchPrintfW(szValue, _countof(szValue), L"value %u", i);
        r = RunKey(hDatabase, L"INSERT INTO `R` (`K`, `N`, `V`) VALUES (?, ?, ?)", i, szValue);
        if (r != ERROR_SUCCESS)
            failed++;
    }
    ok(failed == k, "%u of %u keys were found in the file again\n", failed, k);
    CheckAll(hDatabase, L"read again", FALSE);

    /* The time of an insert does not grow with the table: many small tables of the same sum of rows are the measure.
       The two take turns, and one round of three is enough, because other work on the machine can slow only one of them */
    for (i = failed = 0, nTable = 1; i < 3; i++)
    {
        nLarge = nSmall = 0;
        nLargeTable = nTable++;
        InsertNumbers(hDatabase, nLargeTable, 0, 0, &failed);
        for (k = 0; k < SMALL_TABLES; k++, nTable++)
        {
            InsertNumbers(hDatabase, nTable, 0, 0, &failed);
            nSmall += InsertNumbers(hDatabase, nTable, 0, MANY_ROWS / SMALL_TABLES, &failed);
            nLarge += InsertNumbers(hDatabase, nLargeTable, k * (MANY_ROWS / SMALL_TABLES), MANY_ROWS / SMALL_TABLES, &failed);
        }
        trace("%u rows: %u us in one table, %u us in %u tables\n", MANY_ROWS, nLarge, nSmall, SMALL_TABLES);
        if (nLarge < 15 * nSmall)
            break;
    }
    ok(failed == 0, "%u inserts failed\n", failed);
    ok(nLarge < 15 * nSmall, "%u rows: %u us in one table, %u us in %u tables\n", MANY_ROWS, nLarge, nSmall, SMALL_TABLES);

    /* The strings of a file that has more of them than a reference of two bytes can tell apart */
    r = Run(hDatabase, L"CREATE TABLE `Strings` (`K` LONG NOT NULL, `S0` CHAR(0), `S1` CHAR(0), `S2` CHAR(0), `S3` CHAR(0), "
                       L"`S4` CHAR(0), `S5` CHAR(0), `S6` CHAR(0), `S7` CHAR(0), `S8` CHAR(0), `S9` CHAR(0) PRIMARY KEY `K`)", 0);
    ok(r == ERROR_SUCCESS, "CREATE TABLE failed: %u\n", r);
    r = MsiDatabaseOpenViewW(hDatabase, L"INSERT INTO `Strings` (`K`, `S0`, `S1`, `S2`, `S3`, `S4`, `S5`, `S6`, `S7`, `S8`, `S9`) "
                                        L"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)", &hView);
    ok(r == ERROR_SUCCESS, "MsiDatabaseOpenViewW failed: %u\n", r);
    hRecord = MsiCreateRecord(1 + STRING_COLUMNS);
    for (i = failed = 0; i < STRING_ROWS; i++)
    {
        MsiRecordSetInteger(hRecord, 1, i);
        for (k = 0; k < STRING_COLUMNS; k++)
        {
            StringText(i * STRING_COLUMNS + k, szValue, _countof(szValue));
            MsiRecordSetStringW(hRecord, 2 + k, szValue);
        }
        if (MsiViewExecute(hView, hRecord))
            failed++;
        MsiViewClose(hView);
    }
    ok(failed == 0, "%u inserts failed\n", failed);
    MsiCloseHandle(hRecord);
    MsiCloseHandle(hView);
    r = MsiDatabaseCommit(hDatabase);
    ok(r == ERROR_SUCCESS, "MsiDatabaseCommit failed: %u\n", r);
    MsiCloseHandle(hDatabase);

    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_READONLY, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        goto Delete;

    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT * FROM `Strings`", &hView);
    ok(r == ERROR_SUCCESS, "MsiDatabaseOpenViewW failed: %u\n", r);
    MsiViewExecute(hView, 0);
    for (i = failed = 0; MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS; i++)
    {
        for (k = 0; k < STRING_COLUMNS; k++)
        {
            WCHAR szWant[32];
            DWORD cch = _countof(szValue);

            StringText(MsiRecordGetInteger(hRecord, 1) * STRING_COLUMNS + k, szWant, _countof(szWant));
            if (MsiRecordGetStringW(hRecord, 2 + k, szValue, &cch) || wcscmp(szValue, szWant))
                failed++;
        }
        MsiCloseHandle(hRecord);
    }
    ok(i == STRING_ROWS && failed == 0, "%u rows, %u strings are wrong\n", i, failed);
    MsiCloseHandle(hView);
    MsiCloseHandle(hDatabase);

Delete:
    DeleteFileW(szPath);
}
