/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test how the string table of a database file is loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <objbase.h>
#include <msi.h>
#include <msiquery.h>
#include <strsafe.h>

#define TEXT_CHARS 10
#define MANY_STRINGS 400000
#define COUNT_STRINGS 1000
#define ROWS 3000

/* The names of the two streams as a database file has them */
static const WCHAR szStringData[] = { 0x4840, 0x3f3f, 0x4577, 0x446c, 0x3b6a, 0x45e4, 0x4824, 0 };
static const WCHAR szStringPool[] = { 0x4840, 0x3f3f, 0x4577, 0x446c, 0x3e6a, 0x44b2, 0x482f, 0 };

static BOOL WriteStream(IStorage *pStorage, LPCWSTR pszName, const void *pvData, ULONG cbData)
{
    IStream *pStream;
    ULONG cbWritten = 0;
    HRESULT hr;

    hr = IStorage_CreateStream(pStorage, pszName, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &pStream);
    if (FAILED(hr))
        return FALSE;
    hr = IStream_Write(pStream, pvData, cbData, &cbWritten);
    IStream_Release(pStream);
    return SUCCEEDED(hr) && cbWritten == cbData;
}

/* Every value of 0..n-1 once, in an order of no use for a sorted table */
static UINT Shuffled(UINT i, UINT n)
{
    return (UINT)(((ULONGLONG)i * 7919 + 13) % n);
}

/* Makes a database without tables, whose string table has the strings "s000000000" and so on, all with the same count,
   in this or in a mixed order */
static BOOL MakeFile(LPCWSTR pszPath, UINT cStrings, USHORT wCount, BOOL bMixed)
{
    MSIHANDLE hDatabase;
    IStorage *pStorage;
    USHORT *pPool;
    char *pData;
    BOOL bResult = FALSE;
    HRESULT hr;
    UINT i;

    if (MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase) != ERROR_SUCCESS)
        return FALSE;
    i = MsiDatabaseCommit(hDatabase);
    MsiCloseHandle(hDatabase);
    if (i != ERROR_SUCCESS)
        return FALSE;

    hr = StgOpenStorage(pszPath, NULL, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, NULL, 0, &pStorage);
    if (FAILED(hr))
        return FALSE;

    pPool = calloc(cStrings + 1, 2 * sizeof(USHORT));
    pData = malloc(cStrings * TEXT_CHARS + 1);
    if (pPool && pData)
    {
        /* The first entry is the header: code page 0, and references of three bytes when there are many strings */
        pPool[1] = cStrings > 0xffff ? 0x8000 : 0;
        for (i = 0; i < cStrings; i++)
        {
            StringCchPrintfA(pData + i * TEXT_CHARS, TEXT_CHARS + 1, "s%09u", bMixed ? Shuffled(i, cStrings) : i);
            pPool[2 * i + 2] = TEXT_CHARS;
            pPool[2 * i + 3] = wCount;
        }
        bResult = WriteStream(pStorage, szStringData, pData, cStrings * TEXT_CHARS) &&
                  WriteStream(pStorage, szStringPool, pPool, (cStrings + 1) * 2 * sizeof(USHORT));
    }
    free(pPool);
    free(pData);
    IStorage_Release(pStorage);
    return bResult;
}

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

static UINT Insert(MSIHANDLE hDatabase, UINT nKey, UINT nText)
{
    MSIHANDLE hRecord = MsiCreateRecord(2);
    WCHAR szText[32];
    UINT r;

    StringCchPrintfW(szText, _countof(szText), L"s%09u", nText);
    MsiRecordSetInteger(hRecord, 1, nKey);
    MsiRecordSetStringW(hRecord, 2, szText);
    r = Run(hDatabase, L"INSERT INTO `T` (`K`, `V`) VALUES (?, ?)", hRecord);
    MsiCloseHandle(hRecord);
    return r;
}

/* Counts the rows whose text is not the one of their key; keys from nShared on have the text of nShared */
static UINT CountWrong(MSIHANDLE hDatabase, UINT nShared, UINT *pcRows)
{
    WCHAR szText[32], szWant[32];
    MSIHANDLE hView, hRecord;
    UINT key, wrong = 0;
    DWORD cch;

    *pcRows = 0;
    if (MsiDatabaseOpenViewW(hDatabase, L"SELECT `K`, `V` FROM `T`", &hView) != ERROR_SUCCESS)
        return ~0u;
    MsiViewExecute(hView, 0);
    while (MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS)
    {
        key = MsiRecordGetInteger(hRecord, 1);
        StringCchPrintfW(szWant, _countof(szWant), L"s%09u", min(key, nShared));
        cch = _countof(szText);
        if (MsiRecordGetStringW(hRecord, 2, szText, &cch) != ERROR_SUCCESS || wcscmp(szText, szWant))
            wrong++;
        (*pcRows)++;
        MsiCloseHandle(hRecord);
    }
    MsiCloseHandle(hView);
    return wrong;
}

/* Fills a table of a database whose string table came with the count, and reads it again, also from the file */
static void TestCount(LPCWSTR pszPath, UINT cStrings, USHORT wCount, UINT cRows, UINT nShared)
{
    MSIHANDLE hDatabase;
    UINT i, r, failed, rows;

    ok(MakeFile(pszPath, cStrings, wCount, FALSE), "Count %u: no file: %lu\n", wCount, GetLastError());
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_TRANSACT, &hDatabase);
    ok(r == ERROR_SUCCESS, "Count %u: MsiOpenDatabaseW failed: %u\n", wCount, r);
    if (r != ERROR_SUCCESS)
        return;

    r = Run(hDatabase, L"CREATE TABLE `T` (`K` LONG NOT NULL, `V` CHAR(0) PRIMARY KEY `K`)", 0);
    ok(r == ERROR_SUCCESS, "Count %u: CREATE TABLE failed: %u\n", wCount, r);
    for (i = failed = 0; i < cRows; i++)
    {
        if (Insert(hDatabase, i, min(i, nShared)) != ERROR_SUCCESS)
            failed++;
    }
    ok(failed == 0, "Count %u: %u inserts failed\n", wCount, failed);
    r = CountWrong(hDatabase, nShared, &rows);
    ok(r == 0 && rows == cRows, "Count %u: %u of %u rows are wrong\n", wCount, r, rows);

    r = MsiDatabaseCommit(hDatabase);
    ok(r == ERROR_SUCCESS, "Count %u: MsiDatabaseCommit failed: %u\n", wCount, r);
    MsiCloseHandle(hDatabase);

    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_READONLY, &hDatabase);
    ok(r == ERROR_SUCCESS, "Count %u: MsiOpenDatabaseW failed: %u\n", wCount, r);
    if (r != ERROR_SUCCESS)
        return;
    r = CountWrong(hDatabase, nShared, &rows);
    ok(r == 0 && rows == cRows, "Count %u: %u of %u rows are wrong in the file\n", wCount, r, rows);
    MsiCloseHandle(hDatabase);
}

/* The name of a table is counted once for each column. It came with the count 65535 and must not get lost by one more */
static void TestFullCount(LPCWSTR pszPath)
{
    static const WCHAR szSelect[] = L"SELECT `K` FROM `s000000000`";
    MSIHANDLE hDatabase;
    UINT r;

    ok(MakeFile(pszPath, 1, 0xffff, FALSE), "No file: %lu\n", GetLastError());
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_TRANSACT, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return;
    r = Run(hDatabase, L"CREATE TABLE `s000000000` (`K` LONG NOT NULL PRIMARY KEY `K`)", 0);
    ok(r == ERROR_SUCCESS, "CREATE TABLE failed: %u\n", r);
    r = Run(hDatabase, szSelect, 0);
    ok(r == ERROR_SUCCESS, "SELECT failed: %u\n", r);
    r = MsiDatabaseCommit(hDatabase);
    ok(r == ERROR_SUCCESS, "MsiDatabaseCommit failed: %u\n", r);
    MsiCloseHandle(hDatabase);

    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_READONLY, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return;
    r = Run(hDatabase, szSelect, 0);
    ok(r == ERROR_SUCCESS, "SELECT from the file failed: %u\n", r);
    MsiCloseHandle(hDatabase);
}

static BOOL TempFile(LPWSTR pszPath)
{
    WCHAR szDir[MAX_PATH];

    GetTempPathW(_countof(szDir), szDir);
    if (GetTempFileNameW(szDir, L"str", 0, pszPath))
        return TRUE;
    skip("No temporary file: %lu\n", GetLastError());
    return FALSE;
}

static DWORD OpenTime(LPCWSTR pszPath)
{
    LARGE_INTEGER liStart, liEnd, liFrequency;
    MSIHANDLE hDatabase;
    UINT r;

    QueryPerformanceFrequency(&liFrequency);
    QueryPerformanceCounter(&liStart);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_READONLY, &hDatabase);
    QueryPerformanceCounter(&liEnd);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
        MsiCloseHandle(hDatabase);
    return (DWORD)((liEnd.QuadPart - liStart.QuadPart) * 1000 / liFrequency.QuadPart);
}

/* A database whose strings are in no order does not take much longer to open than one that has them sorted */
START_TEST(StringTableTime)
{
    WCHAR szSorted[MAX_PATH], szMixed[MAX_PATH];
    DWORD dwSorted = ~0u, dwMixed = ~0u;
    UINT i;

    if (!TempFile(szSorted))
        return;
    if (!TempFile(szMixed))
        goto Delete;
    ok(MakeFile(szSorted, MANY_STRINGS, 1, FALSE), "No file: %lu\n", GetLastError());
    ok(MakeFile(szMixed, MANY_STRINGS, 1, TRUE), "No file: %lu\n", GetLastError());

    /* The shortest of some times, other work on the machine only makes them longer */
    for (i = 0; i < 3; i++)
    {
        DWORD dwTime = OpenTime(szSorted);

        dwSorted = min(dwSorted, dwTime);
        dwTime = OpenTime(szMixed);
        dwMixed = min(dwMixed, dwTime);
    }
    trace("%u strings: %lu ms sorted, %lu ms mixed\n", MANY_STRINGS, dwSorted, dwMixed);
    ok(dwMixed < 6 * dwSorted, "%u strings: %lu ms sorted, %lu ms mixed\n", MANY_STRINGS, dwSorted, dwMixed);
    DeleteFileW(szMixed);

Delete:
    DeleteFileW(szSorted);
}

START_TEST(StringTableCounts)
{
    WCHAR szPath[MAX_PATH];

    if (!TempFile(szPath))
        return;
    /* Strings with a length and no reference: their numbers are used again */
    TestCount(szPath, COUNT_STRINGS, 0, ROWS, ~0u);
    /* The same, but the file has a reference for each string */
    TestCount(szPath, COUNT_STRINGS, 1, ROWS, ~0u);
    /* A full count, and rows that all have the same string */
    TestCount(szPath, 3, 0xffff, 20, 2);
    TestFullCount(szPath);
    DeleteFileW(szPath);
}
