/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An install that fails after InstallFiles leaves the side-by-side store and the published assembly
 *              values as they were before it started
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The side-by-side assemblies of a package are installed when InstallFiles has put their files in place, so that a
 * deferred action sequenced after it finds them. When a later action fails, the installation is rolled back; this
 * contract is ReactOS's own (what Windows leaves after a failed upgrade is not measured):
 *  - an assembly identity (name, version, architecture, key token) that the store did not have before the install is
 *    removed again, also when its component was installed before (an upgrade or a repair);
 *  - one that was there before stays;
 *  - the values of HKCR\Installer\Win32Assemblies\Global are as before;
 *  - a failed uninstall is rolled back to the installed state: the assembly it took out is back.
 * Each test uses its own packages and its own assemblies (the names contain the process id, the product and component
 * codes are made from it and the tick count, so a run that crashed cannot break the next). It needs an elevated
 * administrator and the Installer service; not run on the Windows reference (it would install a product there).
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
#define TEST_ARCH L"amd64"
#define TEST_TEMPLATE L"x64;1033"
#define TEST_COMPONENT_ATTRIBUTES L"256"
#else
#define TEST_ARCH L"x86"
#define TEST_TEMPLATE L"Intel;1033"
#define TEST_COMPONENT_ATTRIBUTES L"0"
#endif
#define TEST_TOKEN L"0123456789abcdef"

/* what the package has besides the assembly */
#define PKG_FAIL_INSTALL    1   /* a deferred action after InstallFiles and MsiPublishAssemblies fails (not REMOVE) */
#define PKG_FAIL_COMMIT     2   /* a commit action fails (not REMOVE) */
#define PKG_FAIL_REMOVE     4   /* a deferred action fails when REMOVE is set */

struct TestPackage
{
    WCHAR szDir[MAX_PATH];
    WCHAR szDll[MAX_PATH];      /* msi_cadir.dll: the custom actions, and the file of the assembly */
    WCHAR szProduct[40];
    WCHAR szComponent[40];
    WCHAR szAssembly[64];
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

static BOOL WriteTextFile(LPCWSTR pszPath, LPCSTR pszText)
{
    HANDLE hFile;
    DWORD cbWritten;
    BOOL bOk;

    hFile = CreateFileW(pszPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW(%S) failed: %lu\n", pszPath, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    bOk = WriteFile(hFile, pszText, lstrlenA(pszText), &cbWritten, NULL);
    CloseHandle(hFile);
    return bOk;
}

static DWORD FileSize(LPCWSTR pszPath)
{
    WIN32_FILE_ATTRIBUTE_DATA Data;
    return GetFileAttributesExW(pszPath, GetFileExInfoStandard, &Data) ? Data.nFileSizeLow : 0;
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

/* The manifest of an assembly of the test: one file, any file (nothing loads it) */
static void WriteAssemblyManifest(const struct TestPackage *p, LPCWSTR pszVersion)
{
    WCHAR szPath[MAX_PATH];
    char szText[1024];

    StringCchPrintfA(szText, ARRAYSIZE(szText),
                     "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                     "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
                     "  <assemblyIdentity type=\"win32\" name=\"%S\" version=\"%S\" processorArchitecture=\"%S\" publicKeyToken=\"%S\"/>\r\n"
                     "  <file name=\"os2asm.dll\"/>\r\n"
                     "</assembly>\r\n", p->szAssembly, pszVersion, TEST_ARCH, TEST_TOKEN);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.manifest", p->szDir);
    WriteTextFile(szPath, szText);
}

static BOOL CreatePackage(const struct TestPackage *p, LPCWSTR pszFile, LPCWSTR pszVersion, UINT uFlags)
{
    WCHAR szFile[MAX_PATH], szPath[MAX_PATH];
    MSIHANDLE hDatabase, hSummary;
    DWORD cbDll, cbManifest;
    UINT r;
    BOOL bOk;

    StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\os2asm.dll", p->szDir);
    CopyFileW(p->szDll, szFile, FALSE);
    WriteAssemblyManifest(p, pszVersion);
    cbDll = FileSize(szFile);
    StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\os2asm.manifest", p->szDir);
    cbManifest = FileSize(szFile);

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", p->szDir, pszFile);
    DeleteFileW(szPath);
    r = MsiOpenDatabaseW(szPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '%s')", p->szProduct) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Side-by-side rollback test')", 0) &&
          /* the product keeps its version whatever the assembly's is: a package with another assembly version is a
             reinstall of the same product, and a later removal with the first package still finds it registered */
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ALLUSERS', '1')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('ProgramFilesFolder', 'TARGETDIR', '.')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'ProgramFilesFolder', 'os2rb:.')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('AsmComp', '%s', 'INSTALLDIR', %s, 'os2asm.dll')", p->szComponent, TEST_COMPONENT_ATTRIBUTES) &&
          RunQuery(hDatabase, L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Feature` (`Feature`, `Level`, `Attributes`) VALUES ('Main', 1, 0)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('Main', 'AsmComp')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` SHORT NOT NULL PRIMARY KEY `File`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('os2asm.dll', 'AsmComp', 'os2asm.dll', %lu, 0, 1)", cbDll) &&
          RunQueryF(hDatabase, L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('os2asm.manifest', 'AsmComp', 'os2asm.manifest', %lu, 0, 2)", cbManifest) &&
          RunQuery(hDatabase, L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 2)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `MsiAssembly` (`Component_` CHAR(72) NOT NULL, `Feature_` CHAR(38) NOT NULL, `File_Manifest` CHAR(72), `File_Application` CHAR(72), `Attributes` SHORT PRIMARY KEY `Component_`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssembly` (`Component_`, `Feature_`, `File_Manifest`, `Attributes`) VALUES ('AsmComp', 'Main', 'os2asm.manifest', 1)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `MsiAssemblyName` (`Component_` CHAR(72) NOT NULL, `Name` CHAR(255) NOT NULL, `Value` CHAR(255) NOT NULL PRIMARY KEY `Component_`, `Name`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'name', '%s')", p->szAssembly) &&
          RunQueryF(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'version', '%s')", pszVersion) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'type', 'win32')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'processorArchitecture', '" TEST_ARCH L"')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'publicKeyToken', '" TEST_TOKEN L"')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          /* deferred (0x400) + DLL in the Binary table (1); the commit variant adds 0x200 */
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('FailNow', 1025, 'cadir', 'FailInstall')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('FailCommit', 1537, 'cadir', 'FailInstall')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 900)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 1000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 1400)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('ProcessComponents', 1600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('MsiUnpublishAssemblies', 1750)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RemoveFiles', 3500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFiles', 4000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RegisterProduct', 6100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('MsiPublishAssemblies', 6250)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishFeatures', 6300)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishProduct', 6400)", 0) &&
          (!(uFlags & PKG_FAIL_INSTALL) ||
           RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('FailNow', 'NOT REMOVE', 6500)", 0)) &&
          (!(uFlags & PKG_FAIL_COMMIT) ||
           RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('FailCommit', 'NOT REMOVE', 6510)", 0)) &&
          (!(uFlags & PKG_FAIL_REMOVE) ||
           RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('FailNow', 'REMOVE AND FAILREMOVE=1', 6500)", 0)) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)", 0) &&
          AddStream(hDatabase, L"cadir", p->szDll);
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
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{C3E8A510-7F2B-4D94-A6C1-0B5E3D9F2A74}");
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

/* Is this exact assembly identity in the side-by-side store: a manifest that depends on it gets an activation context */
static BOOL IsAssemblyInStore(const struct TestPackage *p, LPCWSTR pszVersion)
{
    WCHAR szPath[MAX_PATH];
    char szText[1024];
    ACTCTXW ActCtx = { sizeof(ActCtx) };
    HANDLE hActCtx;

    StringCchPrintfA(szText, ARRAYSIZE(szText),
                     "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                     "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
                     "  <assemblyIdentity type=\"win32\" name=\"Os2.SxsRollback.Client\" version=\"1.0.0.0\" processorArchitecture=\"%S\"/>\r\n"
                     "  <dependency><dependentAssembly>\r\n"
                     "    <assemblyIdentity type=\"win32\" name=\"%S\" version=\"%S\" processorArchitecture=\"%S\" publicKeyToken=\"%S\"/>\r\n"
                     "  </dependentAssembly></dependency>\r\n"
                     "</assembly>\r\n", TEST_ARCH, p->szAssembly, pszVersion, TEST_ARCH, TEST_TOKEN);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\client.manifest", p->szDir);
    WriteTextFile(szPath, szText);
    ActCtx.lpSource = szPath;
    hActCtx = CreateActCtxW(&ActCtx);
    DeleteFileW(szPath);
    if (hActCtx == INVALID_HANDLE_VALUE)
        return FALSE;
    ReleaseActCtx(hActCtx);
    return TRUE;
}

/* Is the assembly published in HKCR\Installer\Win32Assemblies\Global (the value name is its identity string) */
static BOOL IsAssemblyPublished(const struct TestPackage *p, LPCWSTR pszVersion)
{
    WCHAR szName[300];
    HKEY hKey;
    LONG res;

    StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s,version=\"%s\",type=\"win32\",processorArchitecture=\"%s\",publicKeyToken=\"%s\"",
                     p->szAssembly, pszVersion, TEST_ARCH, TEST_TOKEN);
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Installer\\Win32Assemblies\\Global", 0, KEY_QUERY_VALUE, &hKey))
        return FALSE;
    res = RegQueryValueExW(hKey, szName, NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

static BOOL InitPackage(struct TestPackage *p)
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
    StringCchPrintfW(p->szDll, ARRAYSIZE(p->szDll), L"%smsi_cadir.dll", szExe);
    if (GetFileAttributesW(p->szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is missing\n", p->szDll);
        return FALSE;
    }
    GetTempPathW(ARRAYSIZE(p->szDir), p->szDir);
    StringCchPrintfW(p->szProduct, ARRAYSIZE(p->szProduct), L"{5D1E7A30-%04lX-4C2B-9E64-%012lX}", dwId & 0xFFFF, dwTick);
    StringCchPrintfW(p->szComponent, ARRAYSIZE(p->szComponent), L"{8B4F2C19-%04lX-4A7D-B3E5-%012lX}", dwId & 0xFFFF, dwTick);
    StringCchPrintfW(p->szAssembly, ARRAYSIZE(p->szAssembly), L"Os2.SxsRollback.Test%lu", dwId);
    StringCchCatW(p->szDir, ARRAYSIZE(p->szDir), L"msi_sxsrollback");
    CreateDirectoryW(p->szDir, NULL);
    return TRUE;
}

static void CleanupPackage(const struct TestPackage *p)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.dll", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.manifest", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\fresh.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\commit.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\v1.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\v1fail.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\v2fail.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\helper.msi", p->szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\removefail.msi", p->szDir);
    DeleteFileW(szPath);
    RemoveDirectoryW(p->szDir);
}

static UINT Install(const struct TestPackage *p, LPCWSTR pszPackage, LPCWSTR pszProperties)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", p->szDir, pszPackage);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    return MsiInstallProductW(szPath, pszProperties);
}

/* A fresh install that fails after InstallFiles leaves nothing: not the store, not the registry, not the product */
START_TEST(SxsRollbackFresh)
{
    struct TestPackage Pkg;
    UINT r;

    if (!IsReactOS())
    {
        skip("the store and the product state after a failed install are not measured on Windows\n");
        return;
    }
    if (!InitPackage(&Pkg))
        return;

    /* a deferred action after InstallFiles fails */
    if (CreatePackage(&Pkg, L"fresh.msi", L"1.0.0.0", PKG_FAIL_INSTALL))
    {
        r = Install(&Pkg, L"fresh.msi", L"");
        ok(r == ERROR_INSTALL_FAILURE, "failing deferred action: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
        ok(!IsAssemblyInStore(&Pkg, L"1.0.0.0"), "the assembly of the failed install is in the store\n");
        if (IsReactOS())
            ok(!IsAssemblyPublished(&Pkg, L"1.0.0.0"), "the assembly of the failed install is published\n");
        ok(MsiQueryProductStateW(Pkg.szProduct) != INSTALLSTATE_DEFAULT, "the product of the failed install is installed\n");
    }

    /* a commit action fails: after the whole install script */
    if (CreatePackage(&Pkg, L"commit.msi", L"1.0.0.0", PKG_FAIL_COMMIT))
    {
        r = Install(&Pkg, L"commit.msi", L"");
        ok(r == ERROR_INSTALL_FAILURE, "failing commit action: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
        ok(!IsAssemblyInStore(&Pkg, L"1.0.0.0"), "the assembly of the failed commit is in the store\n");
        if (IsReactOS())
            ok(!IsAssemblyPublished(&Pkg, L"1.0.0.0"), "the assembly of the failed commit is published\n");
        ok(MsiQueryProductStateW(Pkg.szProduct) != INSTALLSTATE_DEFAULT, "the product of the failed commit is installed\n");
    }

    CleanupPackage(&Pkg);
}

/* A reinstall or an upgrade of an installed component that fails after InstallFiles takes out what it added to the
   store and keeps what was there before */
START_TEST(SxsRollbackUpgrade)
{
    struct TestPackage Pkg;
    UINT r;

    if (!IsReactOS())
    {
        skip("the store and the product state after a failed reinstall are not measured on Windows\n");
        return;
    }
    if (!InitPackage(&Pkg))
        return;

    if (CreatePackage(&Pkg, L"v1.msi", L"1.0.0.0", 0))
    {
        r = Install(&Pkg, L"v1.msi", L"");
        ok(r == ERROR_SUCCESS, "install of 1.0.0.0: %u\n", r);
        if (r == ERROR_SUCCESS)
        {
            ok(IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is not in the store after its install\n");

            /* the same version again (a repair) with a failing action: it was there before, it stays */
            if (CreatePackage(&Pkg, L"v1fail.msi", L"1.0.0.0", PKG_FAIL_INSTALL))
            {
                r = Install(&Pkg, L"v1fail.msi", L"REINSTALL=ALL REINSTALLMODE=vomus");
                ok(r == ERROR_INSTALL_FAILURE, "failing repair: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
                ok(IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is gone after a failed repair\n");
                if (IsReactOS())
                    ok(IsAssemblyPublished(&Pkg, L"1.0.0.0"), "1.0.0.0 is not published after a failed repair\n");
            }

            /* a new version with a failing action: the store and the registry are as before */
            if (CreatePackage(&Pkg, L"v2fail.msi", L"2.0.0.0", PKG_FAIL_INSTALL))
            {
                r = Install(&Pkg, L"v2fail.msi", L"REINSTALL=ALL REINSTALLMODE=vomus");
                ok(r == ERROR_INSTALL_FAILURE, "failing reinstall with 2.0.0.0: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
                ok(!IsAssemblyInStore(&Pkg, L"2.0.0.0"), "2.0.0.0 of the failed reinstall is in the store\n");
                ok(IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is gone after a failed reinstall with 2.0.0.0\n");
                if (IsReactOS())
                {
                    ok(!IsAssemblyPublished(&Pkg, L"2.0.0.0"), "2.0.0.0 of the failed reinstall is published\n");
                    ok(IsAssemblyPublished(&Pkg, L"1.0.0.0"), "1.0.0.0 is not published after the failed reinstall\n");
                }
            }

            /* The removal after a failed reinstall takes out the assembly of the package that failed (2.0.0.0, which
               is not in the store), not the installed one: the installed 1.0.0.0 stays behind. That is how the
               installation has behaved before this change too (the failed reinstall leaves the new package as the
               product's package), and it is not what the rows here are about; so the test removes 1.0.0.0 with a
               second product that has the same assembly, to leave nothing of its own behind. */
            r = Install(&Pkg, L"v1.msi", L"REMOVE=ALL");
            ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
            if (IsAssemblyInStore(&Pkg, L"1.0.0.0"))
            {
                Pkg.szProduct[1] = L'6';
                Pkg.szComponent[1] = L'6';
                if (CreatePackage(&Pkg, L"helper.msi", L"1.0.0.0", 0))
                {
                    r = Install(&Pkg, L"helper.msi", L"");
                    ok(r == ERROR_SUCCESS, "install of the helper product: %u\n", r);
                    r = Install(&Pkg, L"helper.msi", L"REMOVE=ALL");
                    ok(r == ERROR_SUCCESS, "removal of the helper product: %u\n", r);
                }
            }
            ok(!IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is in the store after the cleanup\n");
        }
    }

    CleanupPackage(&Pkg);
}

/* An uninstall that fails is rolled back to the installed state: the assembly it took out is back */
START_TEST(SxsRollbackUninstall)
{
    struct TestPackage Pkg;
    UINT r;

    if (!IsReactOS())
    {
        skip("the store and the product state after a failed uninstall are not measured on Windows\n");
        return;
    }
    if (!InitPackage(&Pkg))
        return;

    /* the installed package is the one that fails when its removal asks for it (FAILREMOVE=1): a removal runs the
       package that was installed, not the one that is named */
    if (CreatePackage(&Pkg, L"removefail.msi", L"1.0.0.0", PKG_FAIL_REMOVE))
    {
        r = Install(&Pkg, L"removefail.msi", L"");
        ok(r == ERROR_SUCCESS, "install of 1.0.0.0: %u\n", r);
        if (r == ERROR_SUCCESS)
        {
            ok(IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is not in the store after its install\n");

            r = Install(&Pkg, L"removefail.msi", L"REMOVE=ALL FAILREMOVE=1");
            ok(r == ERROR_INSTALL_FAILURE, "failing uninstall: %u, expected %u\n", r, ERROR_INSTALL_FAILURE);
            ok(MsiQueryProductStateW(Pkg.szProduct) == INSTALLSTATE_DEFAULT, "the product is not installed after the failed uninstall\n");
            ok(IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is not in the store after the failed uninstall\n");
            if (IsReactOS())
                ok(IsAssemblyPublished(&Pkg, L"1.0.0.0"), "1.0.0.0 is not published after the failed uninstall\n");

            r = Install(&Pkg, L"removefail.msi", L"REMOVE=ALL");
            ok(r == ERROR_SUCCESS, "removal of the product: %u\n", r);
            ok(!IsAssemblyInStore(&Pkg, L"1.0.0.0"), "1.0.0.0 is in the store after the product was removed\n");
        }
    }

    CleanupPackage(&Pkg);
}
