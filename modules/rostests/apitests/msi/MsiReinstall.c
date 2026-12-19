/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A reinstall with another package that fails leaves the installed package as the product's package
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A reinstall with REINSTALLMODE containing "v" re-caches the package: the package it is started with becomes the
 * product's package. When the installation fails and is rolled back, the product is as before this contract is
 * ReactOS's own (what Windows leaves is not measured): the package the product has is still the installed one, so a
 * removal removes what the installed package put there, not what the failed one would have put there.
 * The packages here have a file and a registry value each (no assembly), and a deferred action that fails (the
 * FailInstall export of msi_cadir.dll) in the one that is to fail. The product, component and file names are made
 * from the process id and the tick count. It needs an elevated administrator and the Installer service; not run on
 * the Windows reference (it would install a product there).
 */

#include <apitest.h>

#include <winnls.h>
#include <versionhelpers.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#ifdef _WIN64
#define TEST_TEMPLATE L"x64;1033"
#define TEST_COMPONENT_ATTRIBUTES L"256"
#define TEST_VIEW KEY_WOW64_64KEY
#else
#define TEST_TEMPLATE L"Intel;1033"
#define TEST_COMPONENT_ATTRIBUTES L"0"
#define TEST_VIEW 0
#endif

struct TestIds
{
    WCHAR szDir[MAX_PATH];
    WCHAR szDll[MAX_PATH];
    WCHAR szProduct[40];
    WCHAR szComponent1[40];
    WCHAR szComponent2[40];
    WCHAR szComponent3[40]; /* a component of no feature (never installed), in the packages made while bNever is set */
    BOOL bNever;
    WCHAR szKey[80];
    WCHAR szName1[40];  /* the file and the registry value of the package v1 */
    WCHAR szName2[40];  /* those of the package v2 */
};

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

static BOOL RunQueryF(MSIHANDLE hDatabase, LPCWSTR pszFormat, ...)
{
    WCHAR szQuery[1024];
    va_list args;

    va_start(args, pszFormat);
    StringCchVPrintfW(szQuery, ARRAYSIZE(szQuery), pszFormat, args);
    va_end(args);
    return RunQuery(hDatabase, szQuery, 0);
}

static BOOL AddStream(MSIHANDLE hDatabase, LPCWSTR pszName, LPCWSTR pszFile)
{
    WCHAR szQuery[160];
    MSIHANDLE hRecord = MsiCreateRecord(1);
    UINT r = MsiRecordSetStreamW(hRecord, 1, pszFile);
    BOOL bOk;

    ok(r == ERROR_SUCCESS, "MsiRecordSetStreamW(%S) failed: %u\n", pszFile, r);
    StringCchPrintfW(szQuery, ARRAYSIZE(szQuery), L"INSERT INTO `Binary` (`Name`, `Data`) VALUES ('%s', ?)", pszName);
    bOk = (r == ERROR_SUCCESS) && RunQuery(hDatabase, szQuery, hRecord);
    MsiCloseHandle(hRecord);
    return bOk;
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
            bOk = Elevation.TokenIsElevated != 0;
        CloseHandle(hToken);
    }
    return bOk;
}

static BOOL InitIds(struct TestIds *t)
{
    WCHAR szExe[MAX_PATH];
    LPWSTR pszSlash;
    DWORD dwId = GetCurrentProcessId(), dwTick = GetTickCount();

    if (!IsElevatedAdministrator())
    {
        skip("needs an elevated administrator\n");
        return FALSE;
    }
    GetModuleFileNameW(NULL, szExe, ARRAYSIZE(szExe));
    pszSlash = wcsrchr(szExe, L'\\');
    if (pszSlash) pszSlash[1] = UNICODE_NULL;
    StringCchPrintfW(t->szDll, ARRAYSIZE(t->szDll), L"%smsi_cadir.dll", szExe);
    if (GetFileAttributesW(t->szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is missing\n", t->szDll);
        return FALSE;
    }
    GetTempPathW(ARRAYSIZE(t->szDir), t->szDir);
    StringCchCatW(t->szDir, ARRAYSIZE(t->szDir), L"msi_reinstall");
    CreateDirectoryW(t->szDir, NULL);
    StringCchPrintfW(t->szProduct, ARRAYSIZE(t->szProduct), L"{3C9A5E10-%04lX-4B7D-A2F8-%012lX}", dwId & 0xFFFF, dwTick);
    StringCchPrintfW(t->szComponent1, ARRAYSIZE(t->szComponent1), L"{3C9A5E11-%04lX-4B7D-A2F8-%012lX}", dwId & 0xFFFF, dwTick);
    StringCchPrintfW(t->szComponent2, ARRAYSIZE(t->szComponent2), L"{3C9A5E12-%04lX-4B7D-A2F8-%012lX}", dwId & 0xFFFF, dwTick);
    StringCchPrintfW(t->szComponent3, ARRAYSIZE(t->szComponent3), L"{3C9A5E13-%04lX-4B7D-A2F8-%012lX}", dwId & 0xFFFF, dwTick);
    t->bNever = FALSE;
    StringCchPrintfW(t->szKey, ARRAYSIZE(t->szKey), L"Software\\Os2Reinstall%lu", dwId);
    StringCchPrintfW(t->szName1, ARRAYSIZE(t->szName1), L"os2r%lua", dwId);
    StringCchPrintfW(t->szName2, ARRAYSIZE(t->szName2), L"os2r%lub", dwId);
    return TRUE;
}

/* A package of the product: one component with one file and one registry value. which = 1 or 2: the package v1 or v2
   (its ProductName); names = 1 or 2: whose component, file and value it has; bFail: a deferred action after
   InstallFiles fails the installation (not when removing) */
static BOOL CreatePackage(const struct TestIds *t, LPCWSTR pszFile, int which, int names, BOOL bFail)
{
    WCHAR szPath[MAX_PATH];
    MSIHANDLE hDatabase, hSummary;
    LPCWSTR pszName = names == 1 ? t->szName1 : t->szName2;
    LPCWSTR pszComponent = names == 1 ? t->szComponent1 : t->szComponent2;
    UINT r;
    BOOL bOk;

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, pszName);
    {
        HANDLE hFile = CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD cb;
        if (hFile != INVALID_HANDLE_VALUE)
        {
            WriteFile(hFile, "x", 1, &cb, NULL);
            CloseHandle(hFile);
        }
    }
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, pszFile);
    DeleteFileW(szPath);
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '%s')", t->szProduct) &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Reinstall test v%d')", which) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ALLUSERS', '1')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('ProgramFilesFolder', 'TARGETDIR', '.')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'ProgramFilesFolder', 'os2reinst:.')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('FileComp', '%s', 'INSTALLDIR', %s, 'TheFile')", pszComponent, TEST_COMPONENT_ATTRIBUTES) &&
          (!t->bNever || RunQueryF(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`) VALUES ('NeverComp', '%s', 'INSTALLDIR', %s)", t->szComponent3, TEST_COMPONENT_ATTRIBUTES)) &&
          RunQuery(hDatabase, L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Feature` (`Feature`, `Level`, `Attributes`) VALUES ('Main', 1, 0)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('Main', 'FileComp')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` SHORT NOT NULL PRIMARY KEY `File`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('TheFile', 'FileComp', '%s', 1, 0, 1)", pszName) &&
          RunQuery(hDatabase, L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 1)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Registry` (`Registry` CHAR(72) NOT NULL, `Root` SHORT NOT NULL, `Key` CHAR(255) NOT NULL, `Name` CHAR(255), `Value` CHAR(0), `Component_` CHAR(72) NOT NULL PRIMARY KEY `Registry`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Registry` (`Registry`, `Root`, `Key`, `Name`, `Value`, `Component_`) VALUES ('Reg1', 2, '%s', '%s', '1', 'FileComp')", t->szKey, pszName) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('FailNow', 1025, 'cadir', 'FailInstall')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('SwapSource', 1, 'cadir', 'ReplaceSource')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('SetOtherValue', 51, 'OtherValue', '[CA_COMPKEY]')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('OtherValue', 1025, 'cadir', 'AddOtherValue')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 900)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 1000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 1400)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('SwapSource', 'CA_PLANT', 1450)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('SetOtherValue', 'CA_COMPKEY', 1460)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('OtherValue', 'CA_COMPKEY', 6000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('ProcessComponents', 1600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RemoveRegistryValues', 2600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RemoveFiles', 3500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFiles', 4000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('WriteRegistryValues', 5000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RegisterProduct', 6100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishFeatures', 6300)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishProduct', 6400)", 0) &&
          (!bFail || RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('FailNow', 'NOT REMOVE', 6500)", 0)) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)", 0) &&
          AddStream(hDatabase, L"cadir", t->szDll);
    if (!bOk)
    {
        MsiCloseHandle(hDatabase);
        return FALSE;
    }

    r = MsiGetSummaryInformationW(hDatabase, NULL, 5, &hSummary);
    ok(r == ERROR_SUCCESS, "MsiGetSummaryInformationW failed: %u\n", r);
    if (r == ERROR_SUCCESS)
    {
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, TEST_TEMPLATE);
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{C3E8A510-7F2B-4D94-A6C1-0B5E3D9F2A75}");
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

static void DeletePackages(const struct TestIds *t)
{
    static const LPCWSTR apszFiles[] = { L"v1.msi", L"v2.msi", L"v2fail.msi", L"v3.msi" };
    WCHAR szPath[MAX_PATH];
    UINT i;

    for (i = 0; i < ARRAYSIZE(apszFiles); i++)
    {
        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, apszFiles[i]);
        DeleteFileW(szPath);
    }
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, t->szName1);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, t->szName2);
    DeleteFileW(szPath);
    RemoveDirectoryW(t->szDir);
}

static UINT Install(const struct TestIds *t, LPCWSTR pszPackage, LPCWSTR pszProperties)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", t->szDir, pszPackage);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    return MsiInstallProductW(szPath, pszProperties);
}

/* Is the file of the component there, as the engine knows its path */
static BOOL IsFileInstalled(const struct TestIds *t, LPCWSTR pszComponent)
{
    WCHAR szPath[MAX_PATH];
    DWORD cch = ARRAYSIZE(szPath);
    INSTALLSTATE State = MsiGetComponentPathW(t->szProduct, pszComponent, szPath, &cch);

    return (State == INSTALLSTATE_LOCAL || State == INSTALLSTATE_SOURCE) &&
           GetFileAttributesW(szPath) != INVALID_FILE_ATTRIBUTES;
}

static BOOL IsValueSet(const struct TestIds *t, LPCWSTR pszName)
{
    HKEY hKey;
    LONG res;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, t->szKey, 0, KEY_QUERY_VALUE | TEST_VIEW, &hKey))
        return FALSE;
    res = RegQueryValueExW(hKey, pszName, NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

/* {AAAAAAAA-BBBB-CCCC-DDEE-FFGGHHIIJJKK} as the installer's registry keys write it: the first three groups reversed,
   the bytes of the rest with their digits swapped */
static void SquashGuid(LPCWSTR pszGuid, WCHAR *pszOut)
{
    WCHAR szHex[33];
    int i, n = 0, k = 0;

    for (i = 0; pszGuid[i] && n < 32; i++)
    {
        if (pszGuid[i] != L'{' && pszGuid[i] != L'}' && pszGuid[i] != L'-')
            szHex[n++] = pszGuid[i];
    }
    szHex[n] = UNICODE_NULL;
    for (i = 7; i >= 0; i--) pszOut[k++] = szHex[i];
    for (i = 11; i >= 8; i--) pszOut[k++] = szHex[i];
    for (i = 15; i >= 12; i--) pszOut[k++] = szHex[i];
    for (i = 16; i < 32; i += 2)
    {
        pszOut[k++] = szHex[i + 1];
        pszOut[k++] = szHex[i];
    }
    pszOut[k] = UNICODE_NULL;
}

/* The registered local package of the product (InstallProperties) */
static BOOL GetLocalPackagePath(const struct TestIds *t, WCHAR *pszPath, DWORD cb)
{
    WCHAR szSquashed[40], szKey[300];
    DWORD dwType;
    HKEY hKey;
    LONG res;

    SquashGuid(t->szProduct, szSquashed);
    StringCchPrintfW(szKey, ARRAYSIZE(szKey),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Products\\%s\\InstallProperties",
                     szSquashed);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &hKey))
        return FALSE;
    res = RegQueryValueExW(hKey, L"LocalPackage", NULL, &dwType, (LPBYTE)pszPath, &cb);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

/* The ProductName of the package the product has (the registered local package of InstallProperties) */
static BOOL GetProductPackageName(const struct TestIds *t, WCHAR *pszName, DWORD cch)
{
    WCHAR szPath[MAX_PATH];
    MSIHANDLE hDatabase, hView, hRecord;
    BOOL bOk = FALSE;

    if (!GetLocalPackagePath(t, szPath, sizeof(szPath)))
        return FALSE;
    if (MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_READONLY, &hDatabase) != ERROR_SUCCESS)
        return FALSE;
    if (MsiDatabaseOpenViewW(hDatabase, L"SELECT `Value` FROM `Property` WHERE `Property`='ProductName'", &hView) == ERROR_SUCCESS)
    {
        if (MsiViewExecute(hView, 0) == ERROR_SUCCESS && MsiViewFetch(hView, &hRecord) == ERROR_SUCCESS)
        {
            bOk = MsiRecordGetStringW(hRecord, 1, pszName, &cch) == ERROR_SUCCESS;
            MsiCloseHandle(hRecord);
        }
        MsiCloseHandle(hView);
    }
    MsiCloseHandle(hDatabase);
    return bOk;
}

/* What the registration of the product says (ReactOS's own contract: the layout is the Installer's, what Windows
   leaves after a failed reinstall is not measured) */
struct Registration
{
    WCHAR szDisplayName[100];   /* InstallProperties */
    WCHAR szUninstallName[100]; /* the Uninstall key */
    WCHAR szProductName[100];   /* Installer\Products */
    WCHAR szPackageName[100];
    WCHAR szFeature[200];       /* Installer\Features, the value of the feature Main */
};

static void ReadRegistryString(LPCWSTR pszKey, LPCWSTR pszValue, WCHAR *psz, DWORD cch)
{
    HKEY hKey;
    DWORD cb = cch * sizeof(WCHAR), dwType;

    psz[0] = UNICODE_NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, pszKey, 0, KEY_QUERY_VALUE | TEST_VIEW, &hKey))
        return;
    if (RegQueryValueExW(hKey, pszValue, NULL, &dwType, (LPBYTE)psz, &cb))
        psz[0] = UNICODE_NULL;
    RegCloseKey(hKey);
}

static void ReadRegistration(const struct TestIds *t, struct Registration *p)
{
    WCHAR szSquashed[40], szKey[300];

    SquashGuid(t->szProduct, szSquashed);
    StringCchPrintfW(szKey, ARRAYSIZE(szKey),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Products\\%s\\InstallProperties", szSquashed);
    ReadRegistryString(szKey, L"DisplayName", p->szDisplayName, ARRAYSIZE(p->szDisplayName));
    StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\%s", t->szProduct);
    ReadRegistryString(szKey, L"DisplayName", p->szUninstallName, ARRAYSIZE(p->szUninstallName));
    StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"SOFTWARE\\Classes\\Installer\\Products\\%s", szSquashed);
    ReadRegistryString(szKey, L"ProductName", p->szProductName, ARRAYSIZE(p->szProductName));
    ReadRegistryString(szKey, L"PackageName", p->szPackageName, ARRAYSIZE(p->szPackageName));
    StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"SOFTWARE\\Classes\\Installer\\Features\\%s", szSquashed);
    ReadRegistryString(szKey, L"Main", p->szFeature, ARRAYSIZE(p->szFeature));
}

/* Has the component a registration key (the clients of the component are its values) */
static BOOL HasComponentRegistration(LPCWSTR pszComponent)
{
    WCHAR szSquashed[40], szKey[300];
    HKEY hKey;

    SquashGuid(pszComponent, szSquashed);
    StringCchPrintfW(szKey, ARRAYSIZE(szKey),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Components\\%s", szSquashed);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE | TEST_VIEW, &hKey))
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

/* The installed v1 is reinstalled with v2 and the installation fails: the product has v1 still, the installed
   file and value are there, and a removal takes out v1's file and value (not v2's, which were never there); the
   registration is as before the reinstall (ReactOS's contract) */
START_TEST(MsiReinstallFailed)
{
    struct TestIds Ids;
    struct Registration Before, After;
    WCHAR szName[100];
    UINT r;

    if (!InitIds(&Ids))
        return;

    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        if (r == ERROR_SUCCESS)
        {
            ok(IsFileInstalled(&Ids, Ids.szComponent1), "the file of v1 is not installed\n");
            ok(IsValueSet(&Ids, Ids.szName1), "the value of v1 is not set\n");
            ReadRegistration(&Ids, &Before);

            if (CreatePackage(&Ids, L"v2fail.msi", 2, 2, TRUE))
            {
                r = Install(&Ids, L"v2fail.msi", L"REINSTALL=ALL REINSTALLMODE=vomus");
                ok(r == ERROR_INSTALL_FAILURE, "failing reinstall with v2: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
                if (IsReactOS())
                {
                    ReadRegistration(&Ids, &After);
                    ok(!wcscmp(Before.szDisplayName, L"Reinstall test v1"), "the display name before: \"%S\"\n", Before.szDisplayName);
                    ok(!wcscmp(After.szDisplayName, Before.szDisplayName), "display name after: \"%S\", before: \"%S\"\n",
                       After.szDisplayName, Before.szDisplayName);
                    ok(!wcscmp(After.szUninstallName, Before.szUninstallName), "uninstall name after: \"%S\", before: \"%S\"\n",
                       After.szUninstallName, Before.szUninstallName);
                    ok(!wcscmp(After.szProductName, Before.szProductName), "product name after: \"%S\", before: \"%S\"\n",
                       After.szProductName, Before.szProductName);
                    ok(!wcscmp(After.szPackageName, Before.szPackageName), "package name after: \"%S\", before: \"%S\"\n",
                       After.szPackageName, Before.szPackageName);
                    ok(!wcscmp(After.szFeature, Before.szFeature), "feature after: \"%S\", before: \"%S\"\n",
                       After.szFeature, Before.szFeature);
                    ok(HasComponentRegistration(Ids.szComponent1), "the component of v1 lost its registration\n");
                    ok(!HasComponentRegistration(Ids.szComponent2), "the component of v2 is registered after the failed reinstall\n");
                }
                ok(IsFileInstalled(&Ids, Ids.szComponent1), "the file of v1 is gone after the failed reinstall\n");
                ok(IsValueSet(&Ids, Ids.szName1), "the value of v1 is gone after the failed reinstall\n");
                ok(!IsFileInstalled(&Ids, Ids.szComponent2), "the file of v2 is there after the failed reinstall\n");
                ok(!IsValueSet(&Ids, Ids.szName2), "the value of v2 is set after the failed reinstall\n");
                szName[0] = UNICODE_NULL;
                ok(GetProductPackageName(&Ids, szName, ARRAYSIZE(szName)), "the package of the product cannot be read\n");
                ok(!wcscmp(szName, L"Reinstall test v1"), "the product's package is \"%S\", expected the installed one (v1)\n", szName);
            }

            /* the removal with the package that is installed takes out what it installed */
            r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
            ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
            ok(MsiQueryProductStateW(Ids.szProduct) != INSTALLSTATE_DEFAULT, "the product is installed after its removal\n");
            ok(!IsValueSet(&Ids, Ids.szName1), "the value of v1 is still set after the removal\n");
            if (IsReactOS())
            {
                ok(!HasComponentRegistration(Ids.szComponent1), "the component of v1 is registered after the removal\n");
                ok(!HasComponentRegistration(Ids.szComponent2), "the component of v2 is registered after the removal\n");
            }
        }
    }

    DeletePackages(&Ids);
}

/* The same reinstall that succeeds makes v2 the product's package: the removal after it takes out v2's file and value */
START_TEST(MsiReinstallGood)
{
    struct TestIds Ids;
    WCHAR szName[100];
    UINT r;

    if (!InitIds(&Ids))
        return;

    /* both packages have the same component, file and value: only the package (its ProductName) differs */
    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        if (r == ERROR_SUCCESS)
        {
            if (CreatePackage(&Ids, L"v2.msi", 2, 1, FALSE))
            {
                r = Install(&Ids, L"v2.msi", L"REINSTALL=ALL REINSTALLMODE=vomus");
                ok(r == ERROR_SUCCESS, "reinstall with v2: %u\n", r);
                ok(IsFileInstalled(&Ids, Ids.szComponent1), "the file is not installed after the reinstall\n");
                ok(IsValueSet(&Ids, Ids.szName1), "the value is not set after the reinstall\n");
                szName[0] = UNICODE_NULL;
                ok(GetProductPackageName(&Ids, szName, ARRAYSIZE(szName)), "the package of the product cannot be read\n");
                ok(!wcscmp(szName, L"Reinstall test v2"), "the product's package is \"%S\", expected the new one (v2)\n", szName);
            }
            r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
            ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
            ok(MsiQueryProductStateW(Ids.szProduct) != INSTALLSTATE_DEFAULT, "the product is installed after its removal\n");
            ok(!IsValueSet(&Ids, Ids.szName1), "the value is still set after the removal\n");
        }
    }

    DeletePackages(&Ids);
}

/* A 64 bit FNV-1a hash of a file (0 when it cannot be read) */
static ULONGLONG FileHash(LPCWSTR pszPath)
{
    ULONGLONG ullHash = 0xcbf29ce484222325ULL;
    HANDLE hFile = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    BYTE abBuf[4096];
    DWORD cb, i;

    if (hFile == INVALID_HANDLE_VALUE)
        return 0;
    while (ReadFile(hFile, abBuf, sizeof(abBuf), &cb, NULL) && cb)
    {
        for (i = 0; i < cb; i++)
            ullHash = (ullHash ^ abBuf[i]) * 0x100000001b3ULL;
    }
    CloseHandle(hFile);
    return ullHash;
}

/* The package the reinstall was started with is replaced by another valid package while the install runs: the
   package the product registers is the one that ran (the bytes the engine opened), not the one at the path at the
   end */
START_TEST(MsiReinstallSourceChanged)
{
    struct TestIds Ids;
    WCHAR szName[100], szLocal[MAX_PATH], szProps[2 * MAX_PATH + 100];
    ULONGLONG ullRan, ullPlanted, ullAfter, ullRegistered;
    UINT r;

    if (!IsReactOS())
    {
        skip("which package a reinstall registers when the source changes is not measured on Windows\n");
        return;
    }
    if (!InitIds(&Ids))
        return;

    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        if (r == ERROR_SUCCESS && CreatePackage(&Ids, L"v2.msi", 2, 1, FALSE) && CreatePackage(&Ids, L"v3.msi", 3, 1, FALSE))
        {
            WCHAR szV2[MAX_PATH], szV3[MAX_PATH];

            StringCchPrintfW(szV2, ARRAYSIZE(szV2), L"%s\\v2.msi", Ids.szDir);
            StringCchPrintfW(szV3, ARRAYSIZE(szV3), L"%s\\v3.msi", Ids.szDir);
            ullRan = FileHash(szV2);
            ullPlanted = FileHash(szV3);
            ok(ullRan && ullPlanted && ullRan != ullPlanted, "the two packages of the row are the same file\n");

            StringCchPrintfW(szProps, ARRAYSIZE(szProps), L"REINSTALL=ALL REINSTALLMODE=vomus CA_SOURCE=\"%s\" CA_PLANT=\"%s\"", szV2, szV3);
            r = Install(&Ids, L"v2.msi", szProps);
            ok(r == ERROR_SUCCESS, "reinstall with v2: %u\n", r);

            ullAfter = FileHash(szV2);
            ok(ullAfter == ullPlanted, "the package at the source path was not replaced during the install\n");
            szLocal[0] = UNICODE_NULL;
            ok(GetLocalPackagePath(&Ids, szLocal, sizeof(szLocal)), "the registered package cannot be read\n");
            ullRegistered = FileHash(szLocal);
            ok(ullRegistered == ullRan, "the registered package is not the package the install ran (hash %I64x, ran %I64x, replaced by %I64x)\n",
               ullRegistered, ullRan, ullPlanted);
            szName[0] = UNICODE_NULL;
            ok(GetProductPackageName(&Ids, szName, ARRAYSIZE(szName)), "the package of the product cannot be read\n");
            ok(!wcscmp(szName, L"Reinstall test v2"), "the product's package is \"%S\", expected the one that ran (v2)\n", szName);
        }
        r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
        ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
        ok(MsiQueryProductStateW(Ids.szProduct) != INSTALLSTATE_DEFAULT, "the product is installed after its removal\n");
        ok(!IsValueSet(&Ids, Ids.szName1), "the value is still set after the removal\n");
    }

    DeletePackages(&Ids);
}

/* The registered package cannot be replaced (another process holds it without allowing it to be deleted or renamed):
   the reinstall fails, and the installation is as before: the old package is the product's package, the files and
   values of the old package are there and those of the new one are not */
START_TEST(MsiReinstallCopyFails)
{
    struct TestIds Ids;
    WCHAR szName[100], szLocal[MAX_PATH];
    HANDLE hHold;
    UINT r;

    if (!IsReactOS())
    {
        skip("a reinstall whose cached package cannot be replaced is not measured on Windows\n");
        return;
    }
    if (!InitIds(&Ids))
        return;

    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        szLocal[0] = UNICODE_NULL;
        if (r == ERROR_SUCCESS && GetLocalPackagePath(&Ids, szLocal, sizeof(szLocal)) &&
            CreatePackage(&Ids, L"v2.msi", 2, 2, FALSE))
        {
            hHold = CreateFileW(szLocal, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            ok(hHold != INVALID_HANDLE_VALUE, "the registered package cannot be opened: %lu\n", GetLastError());

            r = Install(&Ids, L"v2.msi", L"REINSTALL=ALL REINSTALLMODE=vomus");
            ok(r != ERROR_SUCCESS, "the reinstall succeeded, with the old package still registered\n");
            if (hHold != INVALID_HANDLE_VALUE)
                CloseHandle(hHold);
            ok(IsFileInstalled(&Ids, Ids.szComponent1), "the file of v1 is gone after the failed reinstall\n");
            ok(IsValueSet(&Ids, Ids.szName1), "the value of v1 is gone after the failed reinstall\n");
            ok(!IsFileInstalled(&Ids, Ids.szComponent2), "the file of v2 is there after the failed reinstall\n");
            ok(!IsValueSet(&Ids, Ids.szName2), "the value of v2 is set after the failed reinstall\n");
            szName[0] = UNICODE_NULL;
            ok(GetProductPackageName(&Ids, szName, ARRAYSIZE(szName)), "the package of the product cannot be read\n");
            ok(!wcscmp(szName, L"Reinstall test v1"), "the product's package is \"%S\", expected the installed one (v1)\n", szName);
        }
        r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
        ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
        ok(!IsValueSet(&Ids, Ids.szName1), "the value of v1 is still set after the removal\n");
    }

    DeletePackages(&Ids);
}

static const WCHAR szComponents[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Components\\";

/* The registration key of a component of the product: HKLM\...\UserData\S-1-5-18\Components\<squashed id> */
static void GetComponentKeyPath(LPCWSTR pszComponent, WCHAR *pszPath, DWORD cch)
{
    WCHAR szSquashed[40];

    SquashGuid(pszComponent, szSquashed);
    StringCchPrintfW(pszPath, cch, L"%s%s", szComponents, szSquashed);
}

static BOOL KeyExists(LPCWSTR pszPath)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, pszPath, 0, READ_CONTROL | KEY_WOW64_64KEY, &hKey))
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

/* With DISABLEROLLBACK the install keeps no undo log: it leaves no registration key of a component that is not
   installed, not after the reinstall and not after the removal (a reinstall of an installed product is the case
   that gives back the registration; the rollback script's own actions are not involved) */
START_TEST(MsiReinstallNoRollbackKeys)
{
    struct TestIds Ids;
    WCHAR szKey[300];
    UINT r;

    if (!IsReactOS())
    {
        skip("the registration after a reinstall is not measured on Windows\n");
        return;
    }
    if (!InitIds(&Ids))
        return;
    GetComponentKeyPath(Ids.szComponent3, szKey, ARRAYSIZE(szKey));

    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        Ids.bNever = TRUE;
        if (r == ERROR_SUCCESS && CreatePackage(&Ids, L"v2.msi", 2, 1, FALSE))
        {
            r = Install(&Ids, L"v2.msi", L"REINSTALL=ALL REINSTALLMODE=vomus DISABLEROLLBACK=1");
            ok(r == ERROR_SUCCESS, "reinstall with v2: %u\n", r);
            ok(!KeyExists(szKey), "a registration key was made for a component that is not installed\n");
        }
        r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
        ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
        ok(!KeyExists(szKey), "the registration key of a component that was never installed is there after the removal\n");
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, szKey, KEY_WOW64_64KEY, 0);
    }

    DeletePackages(&Ids);
}

/* Another product writes a value into the registration key of a component this product shares, while this
   product's reinstall runs, and the reinstall fails: the undo gives back the values of this product, not the key,
   so the other product's value stays */
START_TEST(MsiReinstallSharedValue)
{
    struct TestIds Ids;
    WCHAR szKey[300], szProps[600];
    HKEY hKey;
    UINT r;

    if (!IsReactOS())
    {
        skip("the registration after a failed reinstall is not measured on Windows\n");
        return;
    }
    if (!InitIds(&Ids))
        return;
    GetComponentKeyPath(Ids.szComponent1, szKey, ARRAYSIZE(szKey));

    if (CreatePackage(&Ids, L"v1.msi", 1, 1, FALSE))
    {
        r = Install(&Ids, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of v1: %u\n", r);
        if (r == ERROR_SUCCESS && CreatePackage(&Ids, L"v2fail.msi", 2, 1, TRUE))
        {
            StringCchPrintfW(szProps, ARRAYSIZE(szProps), L"REINSTALL=ALL REINSTALLMODE=vomus CA_COMPKEY=\"%s\"", szKey);
            r = Install(&Ids, L"v2fail.msi", szProps);
            ok(r == ERROR_INSTALL_FAILURE, "failing reinstall with v2: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
            hKey = NULL;
            ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS,
               "the component's registration key is gone after the failed reinstall\n");
            if (hKey)
            {
                ok(RegQueryValueExW(hKey, L"Os2OtherProduct", NULL, NULL, NULL, NULL) == ERROR_SUCCESS,
                   "the value another product wrote during the failed reinstall is gone\n");
                RegCloseKey(hKey);
            }
        }
        r = Install(&Ids, L"v1.msi", L"REMOVE=ALL");
        ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
        /* the other product's value kept the key; the test removes it */
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, szKey, KEY_WOW64_64KEY, 0);
    }

    DeletePackages(&Ids);
}
