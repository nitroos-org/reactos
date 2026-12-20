/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the range of a SHORT column of a package table, Media.LastSequence in particular
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Measured on Windows 10 (build 19045): a package whose Media table declares LastSequence as SHORT cannot take
 * the value 100000: the call fails with error 1627 (ERROR_FUNCTION_FAILED); 30000 is accepted. The route the
 * measurement took to put the value in is not recorded.
 * The other cells are ours: they apply the same range (-32767..32767 stored in 16 bits, see table.c) to every
 * SHORT column and every way of writing a value into it. A stored table cannot hold a value outside the range
 * (it is kept in 16 bits), so opening a package never meets one: the range is only checked when a value is
 * written.
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

static UINT Run(MSIHANDLE hDatabase, LPCWSTR pszQuery, MSIHANDLE hRecord)
{
    MSIHANDLE hView;
    UINT r;

    r = MsiDatabaseOpenViewW(hDatabase, pszQuery, &hView);
    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, hRecord);
        MsiCloseHandle(hView);
    }
    return r;
}

static void MustRun(MSIHANDLE hDatabase, LPCWSTR pszQuery)
{
    UINT r = Run(hDatabase, pszQuery, 0);
    ok(r == ERROR_SUCCESS, "%S failed: %u\n", pszQuery, r);
}

/* The value of a SHORT column of the row with key 1, or -99999 when there is no such row */
static int GetKey(MSIHANDLE hDatabase, LPCWSTR pszTable, LPCWSTR pszKey, LPCWSTR pszColumn)
{
    WCHAR szQuery[160];
    MSIHANDLE hView, hRecord;
    int iValue = -99999;

    StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"SELECT `%s` FROM `%s` WHERE `%s` = 1", pszColumn, pszTable, pszKey);
    if (MsiDatabaseOpenViewW(hDatabase, szQuery, &hView) == ERROR_SUCCESS)
    {
        if (MsiViewExecute(hView, 0) == ERROR_SUCCESS && MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS)
        {
            iValue = MsiRecordGetInteger(hRecord, 1);
            MsiCloseHandle(hRecord);
        }
        MsiCloseHandle(hView);
    }
    return iValue;
}

#define Get(db, table, column) GetKey(db, table, L"K", column)

static UINT ViewModify(MSIHANDLE hDatabase, LPCWSTR pszTable, MSIMODIFY Mode, int iKey, int iValue)
{
    WCHAR szQuery[160];
    MSIHANDLE hView, hRecord;
    UINT r;

    StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"SELECT * FROM `%s`", pszTable);
    r = MsiDatabaseOpenViewW(hDatabase, szQuery, &hView);
    if (r != ERROR_SUCCESS)
        return r;
    r = MsiViewExecute(hView, 0);
    if (r == ERROR_SUCCESS)
    {
        hRecord = MsiCreateRecord(2);
        MsiRecordSetInteger(hRecord, 1, iKey);
        MsiRecordSetInteger(hRecord, 2, iValue);
        r = MsiViewModify(hView, Mode, hRecord);
        MsiCloseHandle(hRecord);
    }
    MsiCloseHandle(hView);
    return r;
}

START_TEST(MediaLastSequence)
{
    WCHAR szPath[MAX_PATH], szQuery[200];
    MSIHANDLE hDatabase, hRecord;
    UINT r;
    static const int Bad[] = { 32768, 100000, -32769, -100000 };
    unsigned int i;

    GetTempPathW(ARRAYSIZE(szPath), szPath);
    StringCchCatW(szPath, ARRAYSIZE(szPath), L"msi_mediaseq.msi");
    DeleteFileW(szPath);
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return;

    MustRun(hDatabase, L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT, `DiskPrompt` CHAR(64) LOCALIZABLE, `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)");
    MustRun(hDatabase, L"CREATE TABLE `ShortT` (`K` SHORT NOT NULL, `V` SHORT PRIMARY KEY `K`)");
    MustRun(hDatabase, L"CREATE TABLE `LongT` (`K` SHORT NOT NULL, `V` LONG PRIMARY KEY `K`)");

    /* measured on Windows 10: Media.LastSequence 100000 is refused with 1627, 30000 is taken */
    r = Run(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 100000)", 0);
    ok(r == ERROR_FUNCTION_FAILED, "Media.LastSequence 100000: %u, expected 1627\n", r);
    /* ours: the refused value leaves no row behind (not measured on Windows) */
    ok(GetKey(hDatabase, L"Media", L"DiskId", L"DiskId") == -99999, "the refused Media row is in the table\n");
    r = Run(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 30000)", 0);
    ok(r == ERROR_SUCCESS, "Media.LastSequence 30000: %u\n", r);

    /* ours: the same range for every SHORT column and every way of writing a value */
    MustRun(hDatabase, L"INSERT INTO `ShortT` (`K`, `V`) VALUES (1, 32767)");
    ok(Get(hDatabase, L"ShortT", L"V") == 32767, "32767 not stored\n");
    MustRun(hDatabase, L"INSERT INTO `ShortT` (`K`, `V`) VALUES (2, -32767)");
    MustRun(hDatabase, L"DELETE FROM `ShortT`");

    for (i = 0; i < ARRAYSIZE(Bad); i++)
    {
        StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `ShortT` (`K`, `V`) VALUES (1, %d)", Bad[i]);
        r = Run(hDatabase, szQuery, 0);
        ok(r == ERROR_FUNCTION_FAILED, "SQL insert of %d: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == -99999, "SQL insert of %d left a row\n", Bad[i]);

        hRecord = MsiCreateRecord(1);
        MsiRecordSetInteger(hRecord, 1, Bad[i]);
        r = Run(hDatabase, L"INSERT INTO `ShortT` (`K`, `V`) VALUES (1, ?)", hRecord);
        MsiCloseHandle(hRecord);
        ok(r == ERROR_FUNCTION_FAILED, "SQL insert of %d with a parameter: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == -99999, "parameter insert of %d left a row\n", Bad[i]);

        r = ViewModify(hDatabase, L"ShortT", MSIMODIFY_INSERT, 1, Bad[i]);
        ok(r == ERROR_FUNCTION_FAILED, "MsiViewModify INSERT of %d: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == -99999, "MsiViewModify INSERT of %d left a row\n", Bad[i]);

        r = ViewModify(hDatabase, L"ShortT", MSIMODIFY_ASSIGN, 1, Bad[i]);
        ok(r == ERROR_FUNCTION_FAILED, "MsiViewModify ASSIGN of %d: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == -99999, "MsiViewModify ASSIGN of %d left a row\n", Bad[i]);

        r = ViewModify(hDatabase, L"ShortT", MSIMODIFY_MERGE, 1, Bad[i]);
        ok(r == ERROR_FUNCTION_FAILED, "MsiViewModify MERGE of %d: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == -99999, "MsiViewModify MERGE of %d left a row\n", Bad[i]);
    }

    /* an update of a stored value */
    MustRun(hDatabase, L"INSERT INTO `ShortT` (`K`, `V`) VALUES (1, 5)");
    for (i = 0; i < ARRAYSIZE(Bad); i++)
    {
        StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"UPDATE `ShortT` SET `V` = %d WHERE `K` = 1", Bad[i]);
        r = Run(hDatabase, szQuery, 0);
        ok(r == ERROR_FUNCTION_FAILED, "SQL update to %d: %u, expected 1627\n", Bad[i], r);
        ok(Get(hDatabase, L"ShortT", L"V") == 5, "SQL update to %d changed the value to %d\n", Bad[i], Get(hDatabase, L"ShortT", L"V"));

        r = ViewModify(hDatabase, L"ShortT", MSIMODIFY_UPDATE, 1, Bad[i]);
        ok(r != ERROR_SUCCESS, "MsiViewModify UPDATE to %d: success\n", Bad[i]);
        ok(Get(hDatabase, L"ShortT", L"V") == 5, "MsiViewModify UPDATE to %d changed the value to %d\n", Bad[i], Get(hDatabase, L"ShortT", L"V"));
    }

    /* a LONG column takes the value (control) */
    r = Run(hDatabase, L"INSERT INTO `LongT` (`K`, `V`) VALUES (1, 100000)", 0);
    ok(r == ERROR_SUCCESS, "LONG column, 100000: %u\n", r);
    ok(Get(hDatabase, L"LongT", L"V") == 100000, "100000 not stored in a LONG column\n");

    /* ours: a text import of a value outside the range fails and adds no row */
    {
        WCHAR szDir[MAX_PATH];
        const char idt[] = "K\tV\r\ni2\ti2\r\nImported\tK\r\n1\t100000\r\n";
        DWORD cb;
        HANDLE hFile;

        GetTempPathW(ARRAYSIZE(szDir), szDir);
        StringCchCatW(szDir, ARRAYSIZE(szDir), L"msi_mediaseq.idt");
        hFile = CreateFileW(szDir, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            WriteFile(hFile, idt, sizeof(idt) - 1, &cb, NULL);
            CloseHandle(hFile);
            GetTempPathW(ARRAYSIZE(szDir), szDir);
            r = MsiDatabaseImportW(hDatabase, szDir, L"msi_mediaseq.idt");
            ok(r != ERROR_SUCCESS, "import of 100000 into an i2 column: success\n");
            ok(Get(hDatabase, L"Imported", L"V") == -99999, "the import left a row\n");
            StringCchCatW(szDir, ARRAYSIZE(szDir), L"msi_mediaseq.idt");
            DeleteFileW(szDir);
        }
    }

    MsiCloseHandle(hDatabase);
    DeleteFileW(szPath);
}
