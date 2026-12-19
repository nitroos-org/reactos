/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test MsiGetLastErrorRecord, directly and from a DLL custom action
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * What the test asserts is what the public documentation of MsiGetLastErrorRecord states (page "MsiGetLastErrorRecord
 * function (msiquery.h)"): the record returned by a function of the documented list that failed describes the error
 * (field 1 is the installer error code), a successful call of such a function leaves no record (the function returns
 * a null handle), and reading the record clears it. The value of the error code of a given failure, and the other
 * fields, are not documented per failure: they are not asserted (WINDOWS-ROWS-NEEDED-MSIERR.md).
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

/* the template of a package that runs natively: a 32-bit build runs on 32-bit Windows (and under WoW64) as "Intel" */
#ifdef _WIN64
#define NATIVE_TEMPLATE L"x64;1033"
#else
#define NATIVE_TEMPLATE L"Intel;1033"
#endif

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

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszTemplate, LPCWSTR pszDll)
{
    MSIHANDLE hDatabase, hSummary, hRecord;
    UINT r;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{3F8A5C12-7D46-4E09-B1A3-62C0D9E4F587}')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Last error record test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('LastError', 1, 'cadll', 'LastError')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('LastErrorOk', 1, 'cadll', 'LastErrorOk')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('LastErrorDup', 1, 'cadll', 'LastErrorDup')", 0);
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
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, pszTemplate);
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{9A1D4B67-2E83-4C50-8F17-D3B6A0C52E94}");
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

static void ExpectRecord(PCSTR pszWhat)
{
    MSIHANDLE hError = MsiGetLastErrorRecord();
    UINT code = 0;

    ok(hError != 0, "%s: MsiGetLastErrorRecord returned no record\n", pszWhat);
    if (hError)
    {
        ok(MsiRecordGetFieldCount(hError) >= 1, "%s: the record has no field\n", pszWhat);
        code = MsiRecordGetInteger(hError, 1);
        ok(code != 0 && code != MSI_NULL_INTEGER, "%s: field 1 (installer error code) is %u\n", pszWhat, code);
        MsiCloseHandle(hError);
    }
    /* the record is released internally after the call */
    hError = MsiGetLastErrorRecord();
    ok(hError == 0, "%s: a second MsiGetLastErrorRecord returned a record\n", pszWhat);
    if (hError)
        MsiCloseHandle(hError);
}

static void ExpectNoRecord(PCSTR pszWhat)
{
    MSIHANDLE hError = MsiGetLastErrorRecord();

    ok(hError == 0, "%s: MsiGetLastErrorRecord returned a record after a successful call\n", pszWhat);
    if (hError)
        MsiCloseHandle(hError);
}

static void TestDirect(LPCWSTR pszPkg, LPCWSTR pszDll)
{
    MSIHANDLE hDatabase, hView, hRecord;
    UINT r;

    ExpectNoRecord("start (before any call)");

    r = MsiOpenDatabaseW(pszPkg, (LPCWSTR)MSIDBOPEN_TRANSACT, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return;
    ExpectNoRecord("MsiOpenDatabase");

    /* MsiOpenDatabase on a file that is no database */
    {
        MSIHANDLE hBad = 0;
        r = MsiOpenDatabaseW(L"C:\\nonexistent-dir\\none.msi", (LPCWSTR)MSIDBOPEN_READONLY, &hBad);
        ok(r != ERROR_SUCCESS, "MsiOpenDatabaseW of a missing file succeeded\n");
        ExpectRecord("MsiOpenDatabase of a missing file");
        if (hBad)
            MsiCloseHandle(hBad);
    }

    /* MsiDatabaseOpenView with a query that is no query */
    hView = 0;
    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT FROM WHERE", &hView);
    ok(r != ERROR_SUCCESS, "MsiDatabaseOpenViewW of a syntax error succeeded\n");
    ExpectRecord("MsiDatabaseOpenView, syntax error");
    if (hView)
        MsiCloseHandle(hView);

    /* a success after a failure leaves nothing */
    r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Property`, `Value` FROM `Property`", &hView);
    ok(r == ERROR_SUCCESS, "MsiDatabaseOpenViewW failed: %u\n", r);
    ExpectNoRecord("MsiDatabaseOpenView after a failure");
    if (r != ERROR_SUCCESS)
        goto done;

    r = MsiViewExecute(hView, 0);
    ok(r == ERROR_SUCCESS, "MsiViewExecute failed: %u\n", r);
    ExpectNoRecord("MsiViewExecute");

    /* an unread record is replaced by the next call of the list: a failure then a success leaves none */
    hRecord = MsiCreateRecord(2);
    MsiRecordSetStringW(hRecord, 1, L"ProductCode");
    MsiRecordSetStringW(hRecord, 2, L"duplicate");
    /* a duplicate key of MSIMODIFY_INSERT_TEMPORARY: measured on Windows: 1627, a record of four fields,
     * field 1 = 2259, fields 2-4 null */
    {
        MSIHANDLE hDup = MsiCreateRecord(2), hError;
        MsiRecordSetStringW(hDup, 1, L"DupTemp");
        MsiRecordSetStringW(hDup, 2, L"value");
        r = MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hDup);
        ok(r == ERROR_SUCCESS, "MsiViewModify INSERT_TEMPORARY of a new key failed: %u\n", r);
        ExpectNoRecord("MsiViewModify INSERT_TEMPORARY of a new key");
        r = MsiViewModify(hView, MSIMODIFY_INSERT_TEMPORARY, hDup);
        ok(r == ERROR_FUNCTION_FAILED, "MsiViewModify INSERT_TEMPORARY of a duplicate key: %u, expected 1627\n", r);
        hError = MsiGetLastErrorRecord();
        ok(hError != 0, "duplicate key: no record\n");
        if (hError)
        {
            ok(MsiRecordGetFieldCount(hError) == 4, "duplicate key: %u fields, expected 4\n", MsiRecordGetFieldCount(hError));
            ok(MsiRecordGetInteger(hError, 1) == 2259, "duplicate key: field 1 is %d, expected 2259\n", MsiRecordGetInteger(hError, 1));
            ok(MsiRecordIsNull(hError, 2) && MsiRecordIsNull(hError, 3) && MsiRecordIsNull(hError, 4), "duplicate key: fields 2-4 are not null\n");
            MsiCloseHandle(hError);
        }
        ExpectNoRecord("duplicate key, second read");
        MsiCloseHandle(hDup);
    }

    /* NOT measured: a duplicate key of MSIMODIFY_INSERT (our record: field 1 the return code, non-zero asserted only) */
    r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
    ok(r != ERROR_SUCCESS, "MsiViewModify with a duplicate key succeeded\n");
    ExpectRecord("MsiViewModify, duplicate key");

    r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
    ok(r != ERROR_SUCCESS, "MsiViewModify with a duplicate key succeeded\n");
    MsiRecordSetStringW(hRecord, 1, L"NewProperty");
    r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
    ok(r == ERROR_SUCCESS, "MsiViewModify of a new key failed: %u\n", r);
    ExpectNoRecord("MsiViewModify after a failure");
    MsiCloseHandle(hRecord);

    r = MsiDatabaseCommit(hDatabase);
    ok(r == ERROR_SUCCESS, "MsiDatabaseCommit failed: %u\n", r);
    ExpectNoRecord("MsiDatabaseCommit");

done:
    if (hView)
        MsiCloseHandle(hView);
    MsiCloseHandle(hDatabase);
}

/* the client's own record is not taken away or replaced by a custom action's database calls (the record is "for the calling process") */
static void TestClientRecord(LPCWSTR pszDll)
{
    WCHAR szPkg[MAX_PATH], szTemp[MAX_PATH];
    MSIHANDLE hPackage, hDatabase, hView, hRecord;
    UINT r;

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%slasterr-client.msi", szTemp);
    if (!CreatePackage(szPkg, NATIVE_TEMPLATE, pszDll))
    {
        skip("Could not create the client package\n");
        return;
    }
    r = MsiOpenPackageW(szPkg, &hPackage);
    ok(r == ERROR_SUCCESS, "MsiOpenPackageW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        hDatabase = MsiGetActiveDatabase(hPackage);
        hView = 0;
        r = MsiDatabaseOpenViewW(hDatabase, L"SELECT `Property`, `Value` FROM `Property`", &hView);
        ok(r == ERROR_SUCCESS, "MsiDatabaseOpenViewW failed: %u\n", r);
        r = MsiViewExecute(hView, 0);
        ok(r == ERROR_SUCCESS, "MsiViewExecute failed: %u\n", r);
        ExpectNoRecord("client, after successful calls");
        hRecord = MsiCreateRecord(2);
        MsiRecordSetStringW(hRecord, 1, L"ProductCode");
        MsiRecordSetStringW(hRecord, 2, L"duplicate");
        r = MsiViewModify(hView, MSIMODIFY_INSERT, hRecord);
        ok(r != ERROR_SUCCESS, "MsiViewModify with a duplicate key succeeded\n");
        MsiCloseHandle(hRecord);

        /* an action that makes successful database calls in its own process, through the installer */
        r = MsiDoActionW(hPackage, L"LastErrorOk");
        ok(r == ERROR_SUCCESS, "the action failed: %u\n", r);
        ExpectRecord("client, after a custom action made successful database calls");

        MsiCloseHandle(hView);
        MsiCloseHandle(hDatabase);
        MsiCloseHandle(hPackage);
    }
    DeleteFileW(szPkg);
}

static void TestAction(LPCWSTR pszTemplate, LPCWSTR pszDll, PCSTR pszWhat)
{
    WCHAR szPkg[MAX_PATH], szTemp[MAX_PATH], szValue[64];
    MSIHANDLE hPackage;
    DWORD cch;
    UINT r;

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%slasterr-%S.msi", szTemp, pszWhat);
    if (!CreatePackage(szPkg, pszTemplate, pszDll))
    {
        skip("Could not create the %s package\n", pszWhat);
        return;
    }
    r = MsiOpenPackageW(szPkg, &hPackage);
    ok(r == ERROR_SUCCESS, "MsiOpenPackageW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        r = MsiDoActionW(hPackage, L"LastError");
        ok(r == ERROR_SUCCESS, "%s: the action failed: %u\n", pszWhat, r);

#define PROP(name, expected) \
        szValue[0] = 0; cch = ARRAYSIZE(szValue); MsiGetPropertyW(hPackage, name, szValue, &cch); \
        ok(!wcscmp(szValue, expected), "%s: %S is '%S', expected '%S'\n", pszWhat, name, szValue, expected)
        szValue[0] = 0; cch = ARRAYSIZE(szValue);
        MsiGetPropertyW(hPackage, L"CA_MODIFY", szValue, &cch);
        ok(szValue[0] && wcscmp(szValue, L"0"), "%s: the duplicate key in MsiViewModify did not fail ('%S')\n", pszWhat, szValue);
        /* the action's own local call (MsiOpenDatabase of a missing file, the documented list): the record of the calling process */
        PROP(L"CA_LOCAL1", L"1");
        szValue[0] = 0; cch = ARRAYSIZE(szValue);
        MsiGetPropertyW(hPackage, L"CA_LOCALCODE", szValue, &cch);
        ok(szValue[0] && wcscmp(szValue, L"0"), "%s: field 1 of the local record is '%S'\n", pszWhat, szValue);
        PROP(L"CA_LOCAL2", L"0");
        /* measured on Windows: a duplicate primary key of MSIMODIFY_INSERT_TEMPORARY in a custom action returns
         * 1627; the record then has four fields, field 1 = 2259, fields 2-4 null; a second read none; after a successful
         * insert none */
        r = MsiDoActionW(hPackage, L"LastErrorDup");
        ok(r == ERROR_SUCCESS, "%s: the action LastErrorDup failed: %u\n", pszWhat, r);
        PROP(L"CA_D1", L"0");        /* the first insert of a new key */
        PROP(L"CA_DREC0", L"0");     /* no record after the successful insert */
        PROP(L"CA_D2", L"1627");     /* the duplicate */
        PROP(L"CA_DREC1", L"1");
        PROP(L"CA_DFC", L"4");
        PROP(L"CA_DF1", L"2259");
        PROP(L"CA_DNULL", L"1");     /* fields 2, 3 and 4 are null */
        PROP(L"CA_DREC2", L"0");     /* the read cleared it */
        /* what the action reads after a failed call that went through the installer is not documented (a Windows row): only reported */
        {
            WCHAR szRec[64] = L"", szCode[64] = L"";
            cch = ARRAYSIZE(szRec); MsiGetPropertyW(hPackage, L"CA_REC1", szRec, &cch);
            cch = ARRAYSIZE(szCode); MsiGetPropertyW(hPackage, L"CA_CODE", szCode, &cch);
            trace("%s: record after the remote MsiViewModify: %S (code %S)\n", pszWhat, szRec, szCode);
        }
#undef PROP
        MsiCloseHandle(hPackage);
    }
    DeleteFileW(szPkg);
}

START_TEST(LastErrorRecord)
{
    WCHAR szExe[MAX_PATH], szDll[MAX_PATH], szDll32[MAX_PATH], szPkg[MAX_PATH], szTemp[MAX_PATH];
    PWSTR pSlash;

    GetModuleFileNameW(NULL, szExe, ARRAYSIZE(szExe));
    pSlash = wcsrchr(szExe, L'\\');
    if (pSlash)
        pSlash[1] = UNICODE_NULL;
    StringCchPrintfW(szDll, ARRAYSIZE(szDll), L"%smsi_cadir.dll", szExe);
    StringCchPrintfW(szDll32, ARRAYSIZE(szDll32), L"%smsi_cadir32.dll", szExe);

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%slasterr.msi", szTemp);
    if (GetFileAttributesW(szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S not found\n", szDll);
        return;
    }
    if (CreatePackage(szPkg, NATIVE_TEMPLATE, szDll))
    {
        TestDirect(szPkg, szDll);
        DeleteFileW(szPkg);
    }
    else
        skip("Could not create the package\n");

    TestAction(NATIVE_TEMPLATE, szDll, "native");
#ifdef _WIN64
    /* a 32-bit action on a 64-bit system needs the i386 build of msi_cadir.dll next to the test as msi_cadir32.dll */
    if (GetFileAttributesW(szDll32) != INVALID_FILE_ATTRIBUTES)
        TestAction(L"Intel;1033", szDll32, "32bit");
    else
        skip("%S not found: no 32-bit action\n", szDll32);
#endif
    TestClientRecord(szDll);
}
