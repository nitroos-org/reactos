/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Windows version that the properties VersionNT, VersionNT64 and WindowsBuild have in the
 *              execute sequence of an installation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Measured on Windows 10 22H2 (build 19045), with a package made for the probe (the table LaunchCondition and a
 * sequence of its own; internal UI none): the execute sequence is evaluated by the Installer service, and the
 * service reports VersionNT 603, VersionNT64 603 and WindowsBuild 9600 whatever the manifest of the program that
 * asks for the installation says (a program without a Windows 10 entry, one with a Windows 8.1 entry and one with
 * a Windows 10 entry gave the same): a launch condition "VersionNT64 >= 1000" fails the installation with 1603 for
 * all three. The properties of the UI sequence, which the program's own process evaluates, follow its manifest.
 * The conditions that ask for more than 6.2 (VersionNT > 602) follow from the numbers above.
 * The packages install nothing; the test needs an elevated administrator and the Installer service, and is not run
 * on the Windows reference (an installation registers a product there).
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

static BOOL RunQuery(MSIHANDLE hDatabase, LPCWSTR pszQuery)
{
    MSIHANDLE hView;
    UINT r;

    r = MsiDatabaseOpenViewW(hDatabase, pszQuery, &hView);
    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, 0);
        MsiCloseHandle(hView);
    }
    ok(r == ERROR_SUCCESS, "%S failed: %u\n", pszQuery, r);
    return r == ERROR_SUCCESS;
}

/* A package with one launch condition and nothing to install */
static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszCondition)
{
    MSIHANDLE hDatabase, hSummary;
    WCHAR szQuery[400];
    UINT r;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    StringCchPrintfW(szQuery, ARRAYSIZE(szQuery),
                     L"INSERT INTO `LaunchCondition` (`Condition`, `Description`) VALUES ('%s', 'The version is not the service version')",
                     pszCondition);
    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)") &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{6C1F8A47-2D93-4B5E-A0C6-3E97D2B41F58}')") &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Execute sequence version test')") &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')") &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')") &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')") &&
          RunQuery(hDatabase, L"CREATE TABLE `LaunchCondition` (`Condition` CHAR(255) NOT NULL, `Description` CHAR(255) NOT NULL PRIMARY KEY `Condition`)") &&
          RunQuery(hDatabase, szQuery) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)") &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('LaunchConditions', 100)") &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)") &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)");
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
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{9E3B6D12-5A47-4F80-B1C9-7D02E8A5C364}");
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

static BOOL IsElevatedAdministrator(void)
{
    HANDLE hToken;
    TOKEN_ELEVATION Elevation;
    DWORD cb;
    BOOL bOk = FALSE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        if (GetTokenInformation(hToken, TokenElevation, &Elevation, sizeof(Elevation), &cb))
            bOk = Elevation.TokenIsElevated;
        CloseHandle(hToken);
    }
    return bOk;
}

typedef struct
{
    PCWSTR Condition;
    UINT Result;        /* of MsiInstallProduct */
} ROW;

static const ROW s_Rows[] =
{
    /* the service version */
    { L"VersionNT = 603 And WindowsBuild = 9600", ERROR_SUCCESS },
    /* the condition of the Adobe Reader package (in its x64 build: VersionNT64 > 602) */
    { L"VersionNT > 602", ERROR_SUCCESS },
#ifdef _WIN64
    { L"VersionNT64 = 603", ERROR_SUCCESS },
    { L"VersionNT64 > 602", ERROR_SUCCESS },
    { L"VersionNT64 >= 1000", ERROR_INSTALL_FAILURE },
#endif
    { L"VersionNT >= 1000", ERROR_INSTALL_FAILURE },
};

START_TEST(MsiExecVersion)
{
    WCHAR szPkg[MAX_PATH], szTemp[MAX_PATH];
    SC_HANDLE hScm, hService;
    UINT r, i;

    if (!IsElevatedAdministrator())
    {
        skip("not an elevated administrator\n");
        return;
    }
    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    hService = hScm ? OpenServiceW(hScm, L"MSIServer", SERVICE_QUERY_STATUS) : NULL;
    if (hService)
        CloseServiceHandle(hService);
    if (hScm)
        CloseServiceHandle(hScm);
    if (!hService)
    {
        skip("no Installer service\n");
        return;
    }

    GetTempPathW(ARRAYSIZE(szTemp), szTemp);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%smsi_execver.msi", szTemp);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);

    for (i = 0; i < ARRAYSIZE(s_Rows); i++)
    {
        if (!CreatePackage(szPkg, s_Rows[i].Condition))
        {
            skip("Could not create the package for '%S'\n", s_Rows[i].Condition);
            continue;
        }
        r = MsiInstallProductW(szPkg, L"");
        ok(r == s_Rows[i].Result, "launch condition '%S': MsiInstallProductW returned %u, expected %u\n",
           s_Rows[i].Condition, r, s_Rows[i].Result);
        if (r == ERROR_SUCCESS)
            MsiInstallProductW(szPkg, L"REMOVE=ALL");
        DeleteFileW(szPkg);
    }
}
